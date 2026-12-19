// import.c - models from files: glTF 2.0 (.gltf with embedded or external buffers, .glb) and Wavefront OBJ (with its
// .mtl), each set down as one whole object standing on a base point.
//
// A model is read into its own frame first (all its nodes' transforms applied, y up, the file's units), then sized
// (its largest side becomes `size` metres), centred on x/z with its lowest point on the base, and turned.  Both
// formats are right-handed (x right, y up, +z toward the viewer of the model's front); the scene's frame (x right, y
// up, z away from the eye) is left-handed, so z is mirrored on the way in: the model's front faces the eyes, its right
// stays on the right, and writing on it reads the right way round.
//
// Materials come in as the file means them: the base colour image (PNG, JPEG, BMP or TGA, decoded by the vendored
// stb_image.h), tangent-space normal maps (with the file's tangents, or tangents made from the texture coordinates),
// metal-roughness, emission and occlusion images, vertex colours, cut-outs (MASK) and coverage (BLEND, dithered so
// that the right share of light gets through), each texture's sampler and KHR_texture_transform, and the material
// extensions the engine has an answer for (transmission and volume as glass, ior, emissive strength, sheen,
// clearcoat, the old specular-glossiness).  Every material keeps a little fine detail (PAT_PLAIN, or PAT_IMAGE) so
// even a model of plain colour gives the eyes something to fuse.  What the engine cannot use is left out and said in
// the report, model by model.
#include "sm.h"
#include "sheartrace.h"           // (ST_F_SHADOW only)
#include <limits.h>

#define EMIT_GAIN 5.0f        // emitted radiance of an emissive factor of 1: about a white surface in full sun
#define TEX_MAX 2048          // larger images are halved until they fit: a model never fills more of the picture
#define AO_SHARE 0.5f         // how much of an occlusion image is applied (the path tracer finds the rest itself)

// stb_image: public domain / MIT (its licence is at the end of stb_image.h).  Only the formats models carry, from
// memory, every function private to this file.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_NO_FAILURE_STRINGS
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-value"
#include "stb_image.h"
#pragma GCC diagnostic pop

// ------------------------------------------------------------------------------------------------------------- files
static unsigned char *file_read(const char *path, long *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long k = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = k >= 0 ? malloc((size_t)k + 1) : 0;
    if (!b || fread(b, 1, (size_t)k, f) != (size_t)k) {
        free(b);
        fclose(f);
        return 0;
    }
    fclose(f);
    b[k] = 0;
    *n = k;
    return b;
}

// a file named by another file: relative to that file's folder
static void path_beside(const char *file, const char *name, char *out, size_t n) {
    const char *slash = strrchr(file, '/');
    if (!slash || name[0] == '/') snprintf(out, n, "%s", name);
    else snprintf(out, n, "%.*s/%s", (int)(slash - file), file, name);
}

// %20 and the like in a uri
static void uri_unescape(char *s) {
    char *o = s;
    for (; *s; s++) {
        int hi, lo;
        if (s[0] == '%' && s[1] && s[2] && sscanf(s + 1, "%1x%1x", &hi, &lo) == 2) { *o++ = (char)(hi * 16 + lo); s += 2; }
        else *o++ = *s;
    }
    *o = 0;
}

// ------------------------------------------------------------------------------------------------- a model being read
typedef struct {
    V3 p, n, t, b, col;            // t, b: the directions of +u and of up-the-image (normal maps), col: linear colour
    float u, v;
    int hasn, hast, hasc, grp;     // grp >= 0: shares its computed normal with that group
} MV;
typedef struct {
    const char *file;
    char base[48];                 // the file's name without folder or extension
    int serial;                    // (which model read this is: images counted once per model)
    MV *v; int nv, cv;
    int *t, *tm; int nt, ct;       // triangles (3 vertices each) and their materials
    int ngrp;                      // normal groups (OBJ positions that smooth together)
    int over;                      // material for all of it (-1: its own)
    int tangents, colors;          // a material of it has a normal map; some vertices have colours
    // what it used, and what was left out
    int nimg, njpeg, maps;         // images read, of them JPEG; MAP_* bits of the maps in use
    int lines, draco, meshopt, other, badimg, webp, ktx, uvset, skins, morphs, lights;
    char extn[200];                // material extensions left out
} Model;
enum { MAP_BASE = 1, MAP_NORMAL = 2, MAP_MR = 4, MAP_EMIT = 8, MAP_AO = 16, MAP_CUT = 32, MAP_BLEND = 64, MAP_VCOL = 128,
       MAP_GLASS = 256, MAP_BUMP = 512 };

static void left_out(Model *M, const char *what) {
    if (strstr(M->extn, what)) return;
    size_t l = strlen(M->extn);
    snprintf(M->extn + l, sizeof M->extn - l, "%s%s", l ? ", " : "", what);
}

static int mv_add(Model *M, V3 p, V3 n, int hasn, float u, float v, int grp) {
    if (M->nv == M->cv) { M->cv = M->cv ? M->cv * 2 : 1024; M->v = realloc(M->v, sizeof(MV) * M->cv); }
    MV *w = &M->v[M->nv];
    memset(w, 0, sizeof *w);
    w->p = p; w->n = n; w->u = u; w->v = v; w->grp = grp;
    w->hasn = hasn && dot(n, n) > 1e-12f && dot(n, n) < 1e30f;   // (also NaN)
    if (w->hasn) w->n = norm(n);
    w->col = vs(1);
    return M->nv++;
}
static void mt_add(Model *M, int a, int b, int c, int mat) {
    if (M->nt == M->ct) {
        M->ct = M->ct ? M->ct * 2 : 1024;
        M->t = realloc(M->t, sizeof(int) * 3 * M->ct);
        M->tm = realloc(M->tm, sizeof(int) * M->ct);
    }
    M->t[M->nt * 3] = a; M->t[M->nt * 3 + 1] = b; M->t[M->nt * 3 + 2] = c;
    M->tm[M->nt++] = mat;
}

// normals for the vertices that came without: the area-weighted sum of their faces', over their group if they have
// one (smooth), else over the faces that use the vertex itself (flat when every face has its own vertices)
static void fill_normals(Model *M) {
    int need = 0;
    for (int i = 0; i < M->nv; i++) need |= !M->v[i].hasn;
    if (!need) return;
    V3 *acc = calloc((size_t)M->nv + M->ngrp + 1, sizeof(V3));
    for (int t = 0; t < M->nt; t++) {
        int *q = M->t + t * 3;
        V3 f = cross(sub(M->v[q[1]].p, M->v[q[0]].p), sub(M->v[q[2]].p, M->v[q[0]].p));
        for (int k = 0; k < 3; k++) {
            const MV *w = &M->v[q[k]];
            if (w->hasn) continue;
            int slot = w->grp >= 0 ? M->nv + w->grp : q[k];
            acc[slot] = add(acc[slot], f);
        }
    }
    for (int i = 0; i < M->nv; i++) {
        MV *w = &M->v[i];
        if (w->hasn) continue;
        V3 a = acc[w->grp >= 0 ? M->nv + w->grp : i];
        w->n = dot(a, a) > 0 ? norm(a) : v3(0, 1, 0);
    }
    free(acc);
}

// Tangents for the vertices of normal-mapped triangles that came without (Lengyel's: each triangle's dp/du and
// up-the-image -dp/dv, summed over the triangles that share a vertex, as MikkTSpace does for a smooth mesh), in the
// model's frame.  The bitangent is kept as a direction, not a handedness sign, so that no later mirror can flip it.
static void fill_tangents(Model *M) {
    if (!M->tangents) return;
    for (int t = 0; t < M->nt; t++) {
        if (M->tm[t] < 0 || M->tm[t] >= SC.nmat || SC.mat[M->tm[t]].tex_n < 0) continue;
        int *q = M->t + t * 3;
        MV *a = &M->v[q[0]], *b = &M->v[q[1]], *c = &M->v[q[2]];
        V3 e1 = sub(b->p, a->p), e2 = sub(c->p, a->p);
        float du1 = b->u - a->u, dv1 = b->v - a->v, du2 = c->u - a->u, dv2 = c->v - a->v, det = du1 * dv2 - du2 * dv1;
        if (!(fabsf(det) > 1e-20f)) continue;
        float r = det > 0 ? 1 : -1;                     // (each triangle counts by its area, not by its uv's)
        V3 tu = scl(sub(scl(e1, dv2), scl(e2, dv1)), r), up = scl(sub(scl(e1, du2), scl(e2, du1)), r);
        for (int k = 0; k < 3; k++) {
            MV *w = &M->v[q[k]];
            if (w->hast == 1) continue;                 // (the file's own)
            w->t = add(w->t, tu); w->b = add(w->b, up); w->hast = 2;
        }
    }
}

// ------------------------------------------------------------------------------------------------------------ images
static int is_jpeg(const unsigned char *b, long n) { return n > 3 && b[0] == 0xFF && b[1] == 0xD8; }
static int is_webp(const unsigned char *b, long n) { return n > 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4); }
static int is_ktx(const unsigned char *b, long n) { return n > 12 && b[0] == 0xAB && !memcmp(b + 1, "KTX", 3); }

// RGBA8 pixels of image bytes (malloc'd), halved until no side is over TEX_MAX; 0 if they cannot be decoded
static unsigned char *img_decode(Model *M, const unsigned char *b, long n, int *w, int *h) {
    if (!b || n <= 0 || n > INT_MAX) return 0;
    int comp;
    unsigned char *px = stbi_load_from_memory(b, (int)n, w, h, &comp, 4);
    if (!px) {
        if (is_webp(b, n)) M->webp++;
        else if (is_ktx(b, n)) M->ktx++;
        else M->badimg++;
        return 0;
    }
    M->njpeg += is_jpeg(b, n);
    while (*w > TEX_MAX || *h > TEX_MAX) {                  // a box filter, 2 x 2 (or 2 x 1 on a thin image)
        int W = *w > 1 ? *w / 2 : 1, H = *h > 1 ? *h / 2 : 1, sx = *w > 1 ? 2 : 1, sy = *h > 1 ? 2 : 1;
        unsigned char *o = malloc((size_t)W * H * 4);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                for (int c = 0; c < 4; c++) {
                    int s = 0;
                    for (int j = 0; j < sy; j++) for (int i = 0; i < sx; i++) s += px[(((size_t)(y * sy + j)) * *w + x * sx + i) * 4 + c];
                    o[((size_t)y * W + x) * 4 + c] = (unsigned char)((s + sx * sy / 2) / (sx * sy));
                }
        free(px);
        px = o; *w = W; *h = H;
    }
    return px;
}

// The textures already made, by their source (a file, or a model's image), so a model read twice shares them.
// amin: the least alpha in the image (whether it cuts anything out).
typedef struct { char key[600]; int tex, serial; float amin; } TexCache;
static TexCache *TC;
static int NTC, SERIAL;

static int tex_cached(Model *M, const char *key, float *amin) {
    for (int i = 0; i < NTC; i++)
        if (!strcmp(TC[i].key, key)) {
            if (TC[i].serial != M->serial) { TC[i].serial = M->serial; M->nimg += TC[i].tex >= 0; }
            if (amin) *amin = TC[i].amin;
            return TC[i].tex;
        }
    return -2;
}
// a texture of decoded pixels (taken: freed here), remembered by key
static int tex_keep(Model *M, const char *key, unsigned char *px, int w, int h, float *amin) {
    int t = tex_add(px, w, h);
    unsigned char a = 255;
    for (size_t i = 0; i < (size_t)w * h; i++) if (px[i * 4 + 3] < a) a = px[i * 4 + 3];
    free(px);
    TC = realloc(TC, sizeof(TexCache) * (NTC + 1));
    snprintf(TC[NTC].key, sizeof TC[NTC].key, "%s", key);
    TC[NTC].tex = t; TC[NTC].amin = a / 255.0f; TC[NTC].serial = M->serial;
    NTC++;
    M->nimg++;
    if (amin) *amin = a / 255.0f;
    return t;
}
// a texture from image bytes: its index, -1 if they cannot be decoded (remembered too: said once)
static int texture_from(Model *M, const char *key, const unsigned char *b, long n, float *amin) {
    int t = tex_cached(M, key, amin);
    if (t >= -1) return t;
    int w, h;
    unsigned char *px = img_decode(M, b, n, &w, &h);
    if (px) return tex_keep(M, key, px, w, h, amin);
    TC = realloc(TC, sizeof(TexCache) * (NTC + 1));
    snprintf(TC[NTC].key, sizeof TC[NTC].key, "%s", key);
    TC[NTC].tex = -1; TC[NTC].amin = 1; TC[NTC].serial = M->serial;
    NTC++;
    return -1;
}

// a grey height image to a tangent-space normal map (in place): slopes by central differences, +y up the image, as
// steep as k per unit of height per texel
static void height_to_normal(unsigned char *px, int w, int h, float k) {
    float *H = malloc(sizeof(float) * (size_t)w * h);
    for (size_t i = 0; i < (size_t)w * h; i++) H[i] = (px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2]) / (3 * 255.0f);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float dx = (H[(size_t)y * w + (x + 1) % w] - H[(size_t)y * w + (x + w - 1) % w]) * 0.5f;
            float dy = (H[(size_t)((y + h - 1) % h) * w + x] - H[(size_t)((y + 1) % h) * w + x]) * 0.5f;   // (up)
            V3 n = norm(v3(-dx * k, -dy * k, 1));
            unsigned char *o = px + ((size_t)y * w + x) * 4;
            o[0] = (unsigned char)(127.5f + 127.5f * n.x); o[1] = (unsigned char)(127.5f + 127.5f * n.y);
            o[2] = (unsigned char)(127.5f + 127.5f * n.z); o[3] = 255;
        }
    free(H);
}
// whether an image is already a normal map (bluish, x and y about a half) rather than heights (grey)
static int looks_normal(const unsigned char *px, int w, int h) {
    double s[3] = {0, 0, 0}, grey = 0;
    size_t n = (size_t)w * h, step = n > 65536 ? n / 65536 : 1, k = 0;
    for (size_t i = 0; i < n; i += step, k++) {
        const unsigned char *p = px + i * 4;
        for (int c = 0; c < 3; c++) s[c] += p[c];
        grey += abs(p[0] - p[2]) + abs(p[1] - p[2]);
    }
    return s[2] / k > 180 && s[0] / k > 90 && s[0] / k < 165 && s[1] / k > 90 && s[1] / k < 165 && grey / k > 40;
}

// ------------------------------------------------------------------------------------------------- the model's materials
static Material model_mat(const Model *M, const char *name) {
    Material m = mat_default();
    snprintf(m.name, sizeof m.name, "%.15s:%.15s", M->base, name && *name ? name : "material");
    m.pat = PAT_PLAIN;
    m.color = vs(0.7f);
    m.rough = 0.6f;
    m.bump = 0.25f;
    m.scale = 0.08f;
    return m;
}
// the scene's material for one of the model's (the same one made before is shared)
static int model_mat_add(Model *M, Material *m) {
    int img = m->tex >= 0 || m->tex_n >= 0 || m->tex_mr >= 0 || m->tex_e >= 0 || m->tex_ao >= 0 || m->vcolor;
    m->pat = img || m->alpha > 0 ? PAT_IMAGE : m->transmit >= 0.5f ? PAT_GLASS : PAT_PLAIN;
    m->detail = m->transmit >= 0.5f ? 0 : m->tex >= 0 ? 0.6f : 1;
    if (m->transmit >= 0.5f) {                    // glass: tinted by its image (stained glass), but clear of detail
        m->bump = 0;
        m->tex_mr = m->tex_ao = -1;
    }
    m->color = vclamp0(m->color); m->color2 = scl(m->color, 0.75f); m->color3 = m->color;
    m->rough = clampf(m->rough, 0.03f, 1);
    m->metal = clampf(m->metal, 0, 1);
    m->ior = m->ior > 1 ? m->ior : 1.5f;
    m->emit = vclamp0(m->emit);
    m->transmit = clampf(m->transmit, 0, 1);
    if (m->tex >= 0) M->maps |= MAP_BASE;
    if (m->tex_n >= 0) { M->maps |= MAP_NORMAL; M->tangents = 1; }
    if (m->tex_mr >= 0) M->maps |= MAP_MR;
    if (m->tex_e >= 0) M->maps |= MAP_EMIT;
    if (m->tex_ao >= 0) M->maps |= MAP_AO;
    if (m->vcolor) M->maps |= MAP_VCOL;
    if (m->transmit >= 0.5f) M->maps |= MAP_GLASS;
    if (m->alpha > 0) M->maps |= m->cutoff < 0 ? MAP_BLEND : MAP_CUT;
    for (int i = 0; i < SC.nmat; i++) if (!memcmp(&SC.mat[i], m, sizeof *m)) return i;   // (read before: the same)
    return mat_add(m);
}
static int default_material(Model *M, int vcol) {
    if (M->over >= 0) return M->over;
    Material m = model_mat(M, vcol ? "vertex colours" : "default");
    if (vcol) { m.color = vs(1); m.vcolor = 1; }
    return model_mat_add(M, &m);
}

// ---------------------------------------------------------------------------------------------------------------- OBJ
static int obj_index(const char *s, int n, int *out) {
    if (!*s || *s == '/') return 0;
    int i = atoi(s);
    *out = i > 0 ? i - 1 : n + i;
    return i != 0 && *out >= 0 && *out < n;
}

typedef struct { char path[1024]; float uvm[6]; int xf, clamp; float bm; } ObjMap;
typedef struct {
    char name[64];
    V3 kd, ks, ke;
    float ns, d, ni, pr, pm, pc;
    int has_pr, has_pm;
    ObjMap kd_map, d_map, bump, norm, ke_map, pr_map, pm_map;
    int scene;
} ObjMat;

// a map line's options and file (`map_Kd -s 2 2 -o 0.5 0 tex/wood stain.png`): the file is all after the options
static void obj_map(const char *mtl, char *s, ObjMap *m) {
    float S[3] = {1, 1, 1}, O[3] = {0, 0, 0};
    m->bm = 1; m->clamp = 0;
    for (;;) {
        while (*s == ' ' || *s == '\t') s++;
        if (*s != '-' || (s[1] >= '0' && s[1] <= '9')) break;
        char opt[16] = "";
        int k = 0;
        while (*s && *s != ' ' && *s != '\t' && k < 15) opt[k++] = *s++;
        opt[k] = 0;
        float *dst = !strcmp(opt, "-s") ? S : !strcmp(opt, "-o") ? O : 0;
        int nums = dst || !strcmp(opt, "-t") ? 3 : !strcmp(opt, "-mm") ? 2 : 1;
        for (int i = 0; i < nums; i++) {
            while (*s == ' ' || *s == '\t') s++;
            char *e;
            float v = strtof(s, &e);
            if (e == s) {                                   // a word: on, off, a channel
                if (i > 0 || dst) break;
                if (!strcmp(opt, "-clamp")) m->clamp = !strncmp(s, "on", 2);
                while (*s && *s != ' ' && *s != '\t') s++;
                continue;
            }
            if (dst) dst[i] = v;
            if (!strcmp(opt, "-bm")) m->bm = v;
            s = e;
        }
    }
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    char f[1024];
    snprintf(f, sizeof f, "%.*s", (int)(e - s), s);
    for (char *c = f; *c; c++) if (*c == '\\') *c = '/';
    if (*f) path_beside(mtl, f, m->path, sizeof m->path);
    // OBJ's v runs up the image and the importer turns it (v = 1 - v'): the map's -s and -o, in that turned v
    m->xf = S[0] != 1 || S[1] != 1 || O[0] != 0 || O[1] != 0;
    float uvm[6] = {S[0], 0, O[0], 0, S[1], 1 - S[1] - O[1]};
    memcpy(m->uvm, uvm, sizeof uvm);
}

static void obj_mtl(const char *path, ObjMat **mats, int *nm) {
    long n;
    char *t = (char *)file_read(path, &n);
    if (!t) { say("warning", "model: cannot open the material library '%s'; plain grey used", path); return; }
    ObjMat *m = 0;
    char *save = 0;
    for (char *s = strtok_r(t, "\n", &save); s; s = strtok_r(0, "\n", &save)) {
        while (*s == ' ' || *s == '\t') s++;
        char a[1024] = "", key[32] = "";
        if (!strncmp(s, "newmtl", 6) && sscanf(s + 6, "%63s", a) == 1) {
            *mats = realloc(*mats, sizeof(ObjMat) * (*nm + 1));
            m = &(*mats)[(*nm)++];
            memset(m, 0, sizeof *m);
            snprintf(m->name, sizeof m->name, "%.63s", a);
            m->kd = vs(0.8f); m->ks = vs(0); m->ns = 10; m->d = 1; m->ni = 1.5f;
            m->scene = -1;
            continue;
        }
        if (!m || sscanf(s, "%31s", key) != 1) continue;
        char *rest = s + strlen(key);
        for (char *c = key; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
        if (!strcmp(key, "kd")) sscanf(rest, "%f %f %f", &m->kd.x, &m->kd.y, &m->kd.z);
        else if (!strcmp(key, "ks")) sscanf(rest, "%f %f %f", &m->ks.x, &m->ks.y, &m->ks.z);
        else if (!strcmp(key, "ke")) sscanf(rest, "%f %f %f", &m->ke.x, &m->ke.y, &m->ke.z);
        else if (!strcmp(key, "ns")) sscanf(rest, "%f", &m->ns);
        else if (!strcmp(key, "ni")) sscanf(rest, "%f", &m->ni);
        else if (!strcmp(key, "d")) sscanf(rest, "%f", &m->d);
        else if (!strcmp(key, "tr") && sscanf(rest, "%f", &m->d) == 1) m->d = 1 - m->d;
        else if (!strcmp(key, "pr")) m->has_pr = sscanf(rest, "%f", &m->pr) == 1;
        else if (!strcmp(key, "pm")) m->has_pm = sscanf(rest, "%f", &m->pm) == 1;
        else if (!strcmp(key, "pc")) sscanf(rest, "%f", &m->pc);
        else if (!strcmp(key, "map_kd")) obj_map(path, rest, &m->kd_map);
        else if (!strcmp(key, "map_d")) obj_map(path, rest, &m->d_map);
        else if (!strcmp(key, "map_bump") || !strcmp(key, "bump")) obj_map(path, rest, &m->bump);
        else if (!strcmp(key, "norm") || !strcmp(key, "map_kn")) obj_map(path, rest, &m->norm);
        else if (!strcmp(key, "map_ke")) obj_map(path, rest, &m->ke_map);
        else if (!strcmp(key, "map_pr")) obj_map(path, rest, &m->pr_map);
        else if (!strcmp(key, "map_pm")) obj_map(path, rest, &m->pm_map);
    }
    free(t);
}

// an OBJ map's pixels (0: none, or it cannot be read, said in the report)
static unsigned char *obj_pixels(Model *M, const ObjMap *m, int *w, int *h) {
    if (!m->path[0]) return 0;
    long n = 0;
    unsigned char *b = file_read(m->path, &n), *px = b ? img_decode(M, b, n, w, h) : 0;
    if (!b) say("warning", "model %s: cannot open the image '%s'; left out", M->base, m->path);
    free(b);
    return px;
}
// an OBJ map as a texture (keyed by its file and what was made of it), viewed with its options
static int obj_texture(Model *M, const ObjMap *m, int flags, int as_normal, float *amin) {
    if (!m->path[0]) return -1;
    char key[600];
    snprintf(key, sizeof key, "%.560s%s", m->path, as_normal ? "#normal" : "");
    int t = tex_cached(M, key, amin), w, h;
    if (t < -1) {
        unsigned char *px = obj_pixels(M, m, &w, &h);
        if (px && as_normal && !looks_normal(px, w, h)) { height_to_normal(px, w, h, 2 * m->bm * w / 512.0f); M->maps |= MAP_BUMP; }
        t = px ? tex_keep(M, key, px, w, h, amin) : -1;
    }
    return t >= 0 ? tex_view(t, m->xf ? m->uvm : 0, m->clamp, m->clamp, flags) : -1;
}
// the base colour with map_d's cut-out in its alpha (both scaled to the larger), or the colour alone
static int obj_colour_texture(Model *M, ObjMat *om, float *amin) {
    if (!om->d_map.path[0]) return obj_texture(M, &om->kd_map, 0, 0, amin);
    char key[1200];
    snprintf(key, sizeof key, "%.560s|%.560s", om->kd_map.path, om->d_map.path);
    int t = tex_cached(M, key, amin);
    if (t < -1) {
        int w = 0, h = 0, wd, hd;
        unsigned char *px = obj_pixels(M, &om->kd_map, &w, &h), *pd = obj_pixels(M, &om->d_map, &wd, &hd);
        if (!pd) { t = px ? tex_keep(M, key, px, w, h, amin) : -1; }
        else {
            if (!px) { w = wd; h = hd; px = malloc((size_t)w * h * 4); memset(px, 255, (size_t)w * h * 4); }
            int grey = 1;                               // (an alpha channel of its own, else its grey)
            for (size_t i = 0; i < (size_t)wd * hd && grey; i++) grey = pd[i * 4 + 3] == 255;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const unsigned char *s = pd + ((size_t)(y * hd / h) * wd + x * wd / w) * 4;
                    px[((size_t)y * w + x) * 4 + 3] = grey ? (unsigned char)((s[0] + s[1] + s[2]) / 3) : s[3];
                }
            free(pd);
            t = tex_keep(M, key, px, w, h, amin);
        }
    }
    const ObjMap *m = &om->kd_map;
    return t >= 0 ? tex_view(t, m->xf ? m->uvm : 0, m->clamp, m->clamp, 0) : -1;
}
// map_Pr and map_Pm, made one metal-roughness image (G roughness, B metalness) at the larger size
static int obj_mr_texture(Model *M, ObjMat *om) {
    if (!om->pr_map.path[0] && !om->pm_map.path[0]) return -1;
    char key[1200];
    snprintf(key, sizeof key, "%.560s|%.560s#mr", om->pr_map.path, om->pm_map.path);
    int t = tex_cached(M, key, 0);
    if (t < -1) {
        int wr = 0, hr = 0, wm = 0, hm = 0;
        unsigned char *pr = obj_pixels(M, &om->pr_map, &wr, &hr), *pm = obj_pixels(M, &om->pm_map, &wm, &hm);
        int w = wr > wm ? wr : wm, h = hr > hm ? hr : hm;
        t = -1;
        if (pr || pm) {
            unsigned char *px = malloc((size_t)w * h * 4);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    unsigned char *o = px + ((size_t)y * w + x) * 4;
                    o[0] = 0; o[3] = 255;
                    o[1] = pr ? pr[((size_t)(y * hr / h) * wr + x * wr / w) * 4 + 1] : 255;
                    o[2] = pm ? pm[((size_t)(y * hm / h) * wm + x * wm / w) * 4 + 2] : 255;
                }
            t = tex_keep(M, key, px, w, h, 0);
        }
        free(pr); free(pm);
    }
    const ObjMap *m = om->pr_map.path[0] ? &om->pr_map : &om->pm_map;
    return t >= 0 ? tex_view(t, m->xf ? m->uvm : 0, m->clamp, m->clamp, TEX_LINEAR) : -1;
}

// the scene's material for an OBJ material (made on first use)
static int obj_material(Model *M, ObjMat *om) {
    if (M->over >= 0) return M->over;
    if (om->scene >= 0) return om->scene;
    Material m = model_mat(M, om->name);
    float amin = 1;
    m.color = om->kd;
    m.tex = obj_colour_texture(M, om, &amin);
    if (om->kd_map.path[0] && m.tex < 0) m.color = scl(m.color, 0.5f);   // a mid tone stands in for the picture
    if (amin < 0.5f) m.alpha = 1;                                     // (OBJ cuts at a half)
    m.tex_n = obj_texture(M, om->norm.path[0] ? &om->norm : &om->bump, TEX_LINEAR, 1, 0);
    m.tex_e = obj_texture(M, &om->ke_map, 0, 0, 0);
    m.emit = scl(om->ke, EMIT_GAIN);
    if (m.tex_e >= 0 && maxc(om->ke) <= 0) m.emit = vs(EMIT_GAIN);
    if (om->has_pr || om->has_pm || om->pr_map.path[0] || om->pm_map.path[0]) {
        // the PBR extension of the format (Pr, Pm and their maps), as glTF has them
        m.rough = om->pr_map.path[0] ? 1 : om->has_pr ? om->pr : 0.5f;
        m.metal = om->pm_map.path[0] ? 1 : om->has_pm ? om->pm : 0;
        m.tex_mr = obj_mr_texture(M, om);
        if (!om->pr_map.path[0]) m.rough = om->has_pr ? om->pr : 0.5f;
    } else {
        // Phong to the engine's: roughness from the shininess; no specular at all reads as matte; a bright specular
        // over a dark diffuse is a metal of the specular's colour
        m.rough = sqrtf(2 / (fmaxf(om->ns, 0) + 2));
        if (maxc(om->ks) < 0.02f) m.rough = fmaxf(m.rough, 0.85f);
        if (lum(om->ks) > 0.4f && lum(m.color) < 0.1f && m.tex < 0) { m.metal = 1; m.color = om->ks; }
    }
    if (om->pc > 0.5f) m.rough = fminf(m.rough, 0.15f);              // (a clear coat)
    m.transmit = om->d < 0.5f && !om->d_map.path[0] ? 1 : 0;         // dissolve below a half is glass
    m.ior = om->ni;
    om->scene = model_mat_add(M, &m);
    return om->scene;
}

// (position, texcoord, normal) -> model vertex, so that corners that are the same share a vertex
typedef struct { int vi, ti, ni, mv; } ObjKey;
typedef struct { ObjKey *k; int cap, n; } ObjHash;
static int obj_vertex(Model *M, ObjHash *H, int vi, int ti, int ni, const float *v, const float *vt, const float *vn,
                      const float *vc, int smooth) {
    // flat faces (no normals, no smoothing) get vertices of their own
    int share = ni >= 0 || smooth;
    uint32_t h = 0;
    if (share) {
        if (H->n * 2 >= H->cap) {
            ObjHash G = {calloc((size_t)(H->cap ? H->cap * 2 : 4096), sizeof(ObjKey)), H->cap ? H->cap * 2 : 4096, 0};
            for (int i = 0; i < G.cap; i++) G.k[i].mv = -1;
            for (int i = 0; i < H->cap; i++) if (H->k[i].mv >= 0) {
                ObjKey *e = &H->k[i];
                uint32_t g = hash3i(e->vi, e->ti, e->ni) % (uint32_t)G.cap;
                while (G.k[g].mv >= 0) g = (g + 1) % (uint32_t)G.cap;
                G.k[g] = *e;
                G.n++;
            }
            free(H->k);
            *H = G;
        }
        h = hash3i(vi, ti, ni) % (uint32_t)H->cap;
        while (H->k[h].mv >= 0) {
            ObjKey *e = &H->k[h];
            if (e->vi == vi && e->ti == ti && e->ni == ni) return e->mv;
            h = (h + 1) % (uint32_t)H->cap;
        }
    }
    V3 p = v3(v[vi * 3], v[vi * 3 + 1], v[vi * 3 + 2]);
    V3 n = ni >= 0 ? v3(vn[ni * 3], vn[ni * 3 + 1], vn[ni * 3 + 2]) : vs(0);
    float u = ti >= 0 ? vt[ti * 2] : 0, w = ti >= 0 ? 1 - vt[ti * 2 + 1] : 0;   // OBJ's v runs up the image
    int mv = mv_add(M, p, n, ni >= 0, u, w, ni < 0 && smooth ? vi : -1);
    if (vc && vc[vi * 3] >= 0) { M->v[mv].col = v3(vc[vi * 3], vc[vi * 3 + 1], vc[vi * 3 + 2]); M->v[mv].hasc = 1; }
    if (share) {
        ObjKey e = {vi, ti, ni, mv};
        H->k[h] = e;
        H->n++;
    }
    return mv;
}

static int import_obj(Model *M, char *err, int errn) {
    long n;
    char *t = (char *)file_read(M->file, &n);
    if (!t) { snprintf(err, errn, "cannot open the model '%s'", M->file); return 0; }
    int nv = 0, nt = 0, nn = 0, cv = 1024, ct = 1024, cn = 1024, smooth = 0, mat = -1, ncol = 0;
    float *v = malloc(sizeof(float) * 3 * cv), *vt = malloc(sizeof(float) * 2 * ct), *vn = malloc(sizeof(float) * 3 * cn);
    float *vc = malloc(sizeof(float) * 3 * cv);         // vertex colours ("v x y z r g b"; -1: none)
    ObjMat *mats = 0;
    int nm = 0, bad = 0;
    ObjHash H = {0, 0, 0};
    enum { MAXP = 256 };
    int vi[MAXP], ti[MAXP], ni[MAXP];
    for (char *s = t, *next; s && *s; s = next) {
        next = strchr(s, '\n');
        if (next) *next++ = 0;
        while (*s == ' ' || *s == '\t') s++;
        char *cr = strchr(s, '\r');
        if (cr) *cr = 0;
        if (s[0] == 'v' && (s[1] == ' ' || s[1] == '\t')) {
            if (nv == cv) { cv *= 2; v = realloc(v, sizeof(float) * 3 * cv); vc = realloc(vc, sizeof(float) * 3 * cv); }
            float c[3];
            int k = sscanf(s + 2, "%f %f %f %f %f %f", v + nv * 3, v + nv * 3 + 1, v + nv * 3 + 2, c, c + 1, c + 2);
            if (k >= 3) {
                vc[nv * 3] = -1;
                if (k == 6) {                           // (0..1, or 0..255 from some scanners)
                    float sc = c[0] > 1.001f || c[1] > 1.001f || c[2] > 1.001f ? 1 / 255.0f : 1;
                    for (int i = 0; i < 3; i++) vc[nv * 3 + i] = powf(clampf(c[i] * sc, 0, 1), 2.2f);
                    ncol++;
                }
                nv++;
            }
        } else if (s[0] == 'v' && s[1] == 't') {
            if (nt == ct) vt = realloc(vt, sizeof(float) * 2 * (ct *= 2));
            vt[nt * 2 + 1] = 0;
            if (sscanf(s + 2, "%f %f", vt + nt * 2, vt + nt * 2 + 1) >= 1) nt++;
        } else if (s[0] == 'v' && s[1] == 'n') {
            if (nn == cn) vn = realloc(vn, sizeof(float) * 3 * (cn *= 2));
            if (sscanf(s + 2, "%f %f %f", vn + nn * 3, vn + nn * 3 + 1, vn + nn * 3 + 2) == 3) nn++;
        } else if (!strncmp(s, "mtllib", 6)) {
            char lib[1024], path[1200];
            char *a = s + 6;
            while (*a == ' ' || *a == '\t') a++;
            snprintf(lib, sizeof lib, "%s", a);
            for (char *c = lib; *c; c++) if (*c == '\\') *c = '/';
            for (char *e = lib + strlen(lib); e > lib && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
            if (*lib) { path_beside(M->file, lib, path, sizeof path); obj_mtl(path, &mats, &nm); }
        } else if (!strncmp(s, "usemtl", 6)) {
            char a[64] = "";
            sscanf(s + 6, "%63s", a);
            mat = -1;
            for (int i = 0; i < nm; i++) if (!strcmp(mats[i].name, a)) { mat = obj_material(M, &mats[i]); break; }
            if (mat < 0) say("warning", "model %s: no material \"%s\" in its library; plain grey used", M->base, a);
        } else if (s[0] == 's' && (s[1] == ' ' || s[1] == '\t')) {
            char a[32] = "";
            sscanf(s + 2, "%31s", a);
            smooth = strcmp(a, "off") && strcmp(a, "0");
        } else if (s[0] == 'f' && (s[1] == ' ' || s[1] == '\t')) {
            int k = 0, okt = 1, okn = 1;
            char *save = 0;
            for (char *w = strtok_r(s + 2, " \t", &save); w; w = strtok_r(0, " \t", &save)) {
                if (k == MAXP) { bad++; break; }
                char *a = strchr(w, '/'), *b = a ? strchr(a + 1, '/') : 0;
                if (!obj_index(w, nv, &vi[k])) { bad++; k = 0; break; }
                ti[k] = ni[k] = -1;
                okt &= a && obj_index(a + 1, nt, &ti[k]);
                okn &= b && obj_index(b + 1, nn, &ni[k]);
                k++;
            }
            if (k > 0 && k < 3) M->lines++;
            if (k < 3) continue;
            if (mat < 0) mat = default_material(M, 0);
            int c[MAXP];
            for (int e = 0; e < k; e++)
                c[e] = obj_vertex(M, &H, vi[e], okt ? ti[e] : -1, okn ? ni[e] : -1, v, vt, vn, ncol ? vc : 0, smooth);
            for (int j = 1; j + 1 < k; j++) mt_add(M, c[0], c[j], c[j + 1], mat);   // a fan of the polygon
        } else if ((s[0] == 'l' || s[0] == 'p') && (s[1] == ' ' || s[1] == '\t')) M->lines++;
    }
    M->ngrp = nv;
    if (bad) say("warning", "model %s: %d face(s) with indices out of range or too many corners left out", M->base, bad);
    // vertex colours tint every material of it (a vertex without is white)
    if (ncol && M->over < 0) {
        M->colors = 1;
        for (int i = 0; i < M->nt; i++) {
            Material m = SC.mat[M->tm[i]];
            if (m.vcolor || m.pat == PAT_GLASS) continue;
            m.vcolor = 1;
            int to = model_mat_add(M, &m), from = M->tm[i];
            for (int j = i; j < M->nt; j++) if (M->tm[j] == from) M->tm[j] = to;
        }
    }
    free(t); free(v); free(vt); free(vn); free(vc); free(mats); free(H.k);
    return 1;
}

// --------------------------------------------------------------------------------------------------------------- JSON
// as much as glTF needs: a flat list of tokens, each knowing where its subtree ends
enum { J_OBJ, J_ARR, J_STR, J_NUM, J_LIT };
typedef struct { int type, start, end, size, next; } Jt;
typedef struct { const char *s; long n, p; Jt *t; int nt, ct, depth; } Json;

static void json_ws(Json *J) {
    while (J->p < J->n && (J->s[J->p] == ' ' || J->s[J->p] == '\n' || J->s[J->p] == '\r' || J->s[J->p] == '\t')) J->p++;
}
static int json_tok(Json *J, int type) {
    if (J->nt == J->ct) J->t = realloc(J->t, sizeof(Jt) * (J->ct = J->ct ? J->ct * 2 : 1024));
    Jt *t = &J->t[J->nt];
    t->type = type;
    t->start = (int)J->p;
    t->size = 0;
    return J->nt++;
}
static int json_value(Json *J) {
    json_ws(J);
    if (J->p >= J->n || J->depth > 200) return -1;
    char c = J->s[J->p];
    int k;
    if (c == '{' || c == '[') {
        k = json_tok(J, c == '{' ? J_OBJ : J_ARR);
        J->p++;
        J->depth++;
        for (;;) {
            json_ws(J);
            if (J->p >= J->n) return -1;
            if (J->s[J->p] == (c == '{' ? '}' : ']')) { J->p++; break; }
            if (J->t[k].size && J->s[J->p++] != ',') return -1;
            if (c == '{') {
                if (json_value(J) < 0) return -1;              // the key
                json_ws(J);
                if (J->p >= J->n || J->s[J->p++] != ':') return -1;
            }
            if (json_value(J) < 0) return -1;
            J->t[k].size++;
        }
        J->depth--;
    } else if (c == '"') {
        k = json_tok(J, J_STR);
        J->t[k].start = (int)++J->p;
        while (J->p < J->n && J->s[J->p] != '"') J->p += J->s[J->p] == '\\' ? 2 : 1;
        if (J->p >= J->n) return -1;
        J->t[k].end = (int)J->p++;
        J->t[k].next = J->nt;
        return k;
    } else {
        k = json_tok(J, (c == '-' || (c >= '0' && c <= '9')) ? J_NUM : J_LIT);
        while (J->p < J->n && !strchr(",]} \n\r\t", J->s[J->p])) J->p++;
    }
    J->t[k].end = (int)J->p;
    J->t[k].next = J->nt;
    return k;
}
// member key of object o (-1: none); element i of array a
static int jget(const Json *J, int o, const char *key) {
    if (o < 0 || J->t[o].type != J_OBJ) return -1;
    int k = o + 1;
    for (int i = 0; i < J->t[o].size; i++) {
        const Jt *t = &J->t[k];
        int v = t->next;
        if ((int)strlen(key) == t->end - t->start && !memcmp(J->s + t->start, key, t->end - t->start)) return v;
        k = J->t[v].next;
    }
    return -1;
}
static int jat(const Json *J, int a, int i) {
    if (a < 0 || J->t[a].type != J_ARR || i < 0 || i >= J->t[a].size) return -1;
    int k = a + 1;
    while (i--) k = J->t[k].next;
    return k;
}
static int jsize(const Json *J, int a) { return a >= 0 && J->t[a].type == J_ARR ? J->t[a].size : 0; }
static double jnum(const Json *J, int t, double def) { return t >= 0 && J->t[t].type == J_NUM ? atof(J->s + J->t[t].start) : def; }
static int jint(const Json *J, int o, const char *key, int def) { return (int)jnum(J, jget(J, o, key), def); }
static float jf(const Json *J, int o, const char *key, float def) { return (float)jnum(J, jget(J, o, key), def); }
static V3 jvec3(const Json *J, int t, float def) {
    return v3((float)jnum(J, jat(J, t, 0), def), (float)jnum(J, jat(J, t, 1), def), (float)jnum(J, jat(J, t, 2), def));
}
// a string, its escapes undone (\uXXXX: ASCII only; anything else becomes '?')
static int jstr(const Json *J, int t, char *out, int n) {
    if (t < 0 || J->t[t].type != J_STR || n <= 0) return 0;
    const char *s = J->s + J->t[t].start, *e = J->s + J->t[t].end;
    int k = 0;
    for (; s < e && k < n - 1; s++) {
        char c = *s;
        if (c == '\\' && s + 1 < e) {
            c = *++s;
            if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
            else if (c == 'b' || c == 'f') c = ' ';
            else if (c == 'u' && s + 4 < e) { unsigned x = 0; sscanf(s + 1, "%4x", &x); c = x < 128 ? (char)x : '?'; s += 4; }
        }
        out[k++] = c;
    }
    out[k] = 0;
    return 1;
}
static int jbool(const Json *J, int t) { return t >= 0 && J->t[t].type == J_LIT && !strncmp(J->s + J->t[t].start, "true", 4); }

// --------------------------------------------------------------------------------------------------------------- glTF
static unsigned char *base64_decode(const char *s, long len, long *n) {
    static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    signed char map[256];
    memset(map, -1, sizeof map);
    for (int i = 0; i < 64; i++) map[(unsigned char)A[i]] = (signed char)i;
    unsigned char *o = malloc(len * 3 / 4 + 3);
    long k = 0;
    unsigned v = 0;
    int bits = 0;
    for (long i = 0; i < len; i++) {
        int c = map[(unsigned char)s[i]];
        if (c < 0) continue;
        v = v << 6 | (unsigned)c;
        bits += 6;
        if (bits >= 8) { bits -= 8; o[k++] = (unsigned char)(v >> bits); }
    }
    *n = k;
    return o;
}

typedef struct {
    Json J;
    Model *M;
    unsigned char **buf; long *blen; int nbuf;
    int *mat;                      // per glTF material and whether it is tinted by vertex colours, the scene's (-1: not yet)
    int sparse;
} Gltf;

// the bytes of a uri (a file beside the model, or data: base64)
static unsigned char *gltf_uri(const Gltf *G, int tok, long *n) {
    const Json *J = &G->J;
    const Jt *t = &J->t[tok];
    if (t->type != J_STR) return 0;
    const char *s = J->s + t->start;
    long len = t->end - t->start;
    if (len > 5 && !strncmp(s, "data:", 5)) {
        const char *c = memchr(s, ',', (size_t)len);
        if (!c || c - s < 7 || strncmp(c - 7, ";base64", 7)) return 0;
        return base64_decode(c + 1, len - (c + 1 - s), n);
    }
    char uri[2048], path[2600];
    jstr(J, tok, uri, sizeof uri);
    uri_unescape(uri);
    path_beside(G->M->file, uri, path, sizeof path);
    return file_read(path, n);
}

// accessor a: its count, components, first element's bytes, stride, component type and normalization
typedef struct { int count, comps, stride, ctype, normalized; const unsigned char *base; } Acc;
static int gltf_acc(Gltf *G, int a, Acc *A) {
    const Json *J = &G->J;
    int acc = jat(J, jget(J, 0, "accessors"), a);
    if (acc < 0) return 0;
    int bv = jat(J, jget(J, 0, "bufferViews"), jint(J, acc, "bufferView", -1));
    char type[16] = "";
    jstr(J, jget(J, acc, "type"), type, sizeof type);
    static const char *TYPES[] = {"SCALAR", "VEC2", "VEC3", "VEC4"};
    A->comps = !strcmp(type, "MAT4") ? 16 : 0;
    for (int i = 0; i < 4; i++) if (!strcmp(type, TYPES[i])) A->comps = i + 1;
    A->count = jint(J, acc, "count", 0);
    A->ctype = jint(J, acc, "componentType", 5126);
    A->normalized = jbool(J, jget(J, acc, "normalized"));
    int csize = A->ctype == 5126 || A->ctype == 5125 ? 4 : A->ctype == 5123 || A->ctype == 5122 ? 2 : 1;
    if (jget(J, acc, "sparse") >= 0) { G->sparse++; return 0; }
    if (bv < 0 || !A->comps) return 0;
    int b = jint(J, bv, "buffer", 0);
    if (b < 0 || b >= G->nbuf || !G->buf[b]) return 0;
    long off = (long)jnum(J, jget(J, bv, "byteOffset"), 0) + (long)jnum(J, jget(J, acc, "byteOffset"), 0);
    A->stride = jint(J, bv, "byteStride", 0);
    if (!A->stride) A->stride = A->comps * csize;
    if (A->count <= 0 || off < 0 || off + (long)(A->count - 1) * A->stride + A->comps * csize > G->blen[b]) return 0;
    A->base = G->buf[b] + off;
    return 1;
}
// component c of element i, as a float (normalized integers to 0..1 or -1..1)
static float acc_f(const Acc *A, long i, int c) {
    const unsigned char *p = A->base + i * A->stride;
    int nz = A->normalized;
    switch (A->ctype) {
    case 5126: { float f; memcpy(&f, p + c * 4, 4); return f; }
    case 5125: { uint32_t u; memcpy(&u, p + c * 4, 4); return (float)u; }
    case 5123: { uint16_t u; memcpy(&u, p + c * 2, 2); return nz ? u / 65535.0f : u; }
    case 5122: { int16_t u; memcpy(&u, p + c * 2, 2); return nz ? fmaxf(u / 32767.0f, -1) : u; }
    case 5121: return nz ? p[c] / 255.0f : p[c];
    default: return nz ? fmaxf((signed char)p[c] / 127.0f, -1) : (signed char)p[c];
    }
}
static uint32_t acc_index(const Acc *A, long i) {
    const unsigned char *p = A->base + i * A->stride;
    if (A->ctype == 5125) { uint32_t u; memcpy(&u, p, 4); return u; }
    if (A->ctype == 5123) { uint16_t u; memcpy(&u, p, 2); return u; }
    return p[0];
}

// the bytes of image img (a buffer view or a uri), or 0
static unsigned char *gltf_image(Gltf *G, int src, long *n) {
    const Json *J = &G->J;
    int img = jat(J, jget(J, 0, "images"), src);
    *n = 0;
    if (img < 0) return 0;
    int u = jget(J, img, "uri");
    if (u >= 0) return gltf_uri(G, u, n);
    int bv = jat(J, jget(J, 0, "bufferViews"), jint(J, img, "bufferView", -1));
    if (bv < 0) return 0;
    int bi = jint(J, bv, "buffer", 0);
    long off = (long)jnum(J, jget(J, bv, "byteOffset"), 0), len = (long)jnum(J, jget(J, bv, "byteLength"), 0);
    if (bi < 0 || bi >= G->nbuf || !G->buf[bi] || off < 0 || len <= 0 || off + len > G->blen[bi]) return 0;
    unsigned char *b = malloc((size_t)len);
    memcpy(b, G->buf[bi] + off, (size_t)len);
    *n = len;
    return b;
}

// the texture coordinate set a textureInfo reads (KHR_texture_transform may name another)
static int gltf_texcoord(const Json *J, int ti) {
    int x = jget(J, jget(J, ti, "extensions"), "KHR_texture_transform");
    return jint(J, x, "texCoord", jint(J, ti, "texCoord", 0));
}
// The texture a textureInfo ti shows, as a view with its sampler and transform; -1 if its image cannot be read, or it
// reads another set of texture coordinates than the material's uvset (only one set is kept per vertex).
static int gltf_texture(Gltf *G, int ti, int flags, int uvset, float *amin) {
    const Json *J = &G->J;
    int tex = jint(J, ti, "index", -1);
    if (ti < 0 || tex < 0) return -1;
    if (gltf_texcoord(J, ti) != uvset) { G->M->uvset++; return -1; }
    int t = jat(J, jget(J, 0, "textures"), tex), src = jint(J, t, "source", -1);
    if (src < 0) {                                  // only in a format of an extension (WebP, KTX2, DDS)
        int ext = jget(J, t, "extensions");
        const char *E[] = {"EXT_texture_webp", "KHR_texture_basisu", "MSFT_texture_dds"};
        for (int i = 0; i < 3 && src < 0; i++) src = jint(J, jget(J, ext, E[i]), "source", -1);
    }
    long n;
    char key[600];
    snprintf(key, sizeof key, "%.560s#image%d", G->M->file, src);
    int base = tex_cached(G->M, key, amin);
    if (base < -1) {
        unsigned char *b = gltf_image(G, src, &n);
        if (!b) G->M->badimg++;
        base = texture_from(G->M, key, b, n, amin);
        free(b);
    }
    if (base < 0) return -1;
    // the sampler: wrapping (33071 clamp, 33648 mirror, 10497 repeat) and a nearest magnification (9728)
    int smp = jat(J, jget(J, 0, "samplers"), jint(J, t, "sampler", -1));
    int ws = jint(J, smp, "wrapS", 10497), wt = jint(J, smp, "wrapT", 10497);
    int wu = ws == 33071 ? 1 : ws == 33648 ? 2 : 0, wv = wt == 33071 ? 1 : wt == 33648 ? 2 : 0;
    if (jint(J, smp, "magFilter", 9729) == 9728) flags |= TEX_NEAREST;
    // KHR_texture_transform: uv' = translation * rotation * scale * uv
    int x = jget(J, jget(J, ti, "extensions"), "KHR_texture_transform");
    float m[6], *mp = 0;
    if (x >= 0) {
        int o = jget(J, x, "offset"), s = jget(J, x, "scale");
        float ox = (float)jnum(J, jat(J, o, 0), 0), oy = (float)jnum(J, jat(J, o, 1), 0);
        float sx = (float)jnum(J, jat(J, s, 0), 1), sy = (float)jnum(J, jat(J, s, 1), 1), r = jf(J, x, "rotation", 0);
        float c = cosf(r), sn = sinf(r);
        m[0] = sx * c; m[1] = sy * sn; m[2] = ox; m[3] = -sx * sn; m[4] = sy * c; m[5] = oy;
        mp = m;
    }
    return tex_view(base, mp, wu, wv, flags);
}

// the set of texture coordinates a material's vertices carry: its base colour's (else its normal map's, emission's)
static int gltf_uvset(const Json *J, int o) {
    int pbr = jget(J, o, "pbrMetallicRoughness");
    int t = jget(J, pbr, "baseColorTexture");
    if (t < 0) t = jget(J, jget(J, jget(J, o, "extensions"), "KHR_materials_pbrSpecularGlossiness"), "diffuseTexture");
    if (t < 0) t = jget(J, o, "normalTexture");
    if (t < 0) t = jget(J, o, "emissiveTexture");
    return t >= 0 ? gltf_texcoord(J, t) : 0;
}

// The scene's material for glTF material m (vcol: tinted by vertex colours), made on first use.
static int gltf_material(Gltf *G, int m, int vcol) {
    const Json *J = &G->J;
    Model *M = G->M;
    if (M->over >= 0) return M->over;
    int mats = jget(J, 0, "materials");
    if (m < 0 || m >= jsize(J, mats)) return default_material(M, vcol);
    if (G->mat[m * 2 + vcol] >= 0) return G->mat[m * 2 + vcol];
    int o = jat(J, mats, m), pbr = jget(J, o, "pbrMetallicRoughness"), ext = jget(J, o, "extensions");
    int uvs = gltf_uvset(J, o);
    char name[64] = "";
    jstr(J, jget(J, o, "name"), name, sizeof name);
    if (!*name) snprintf(name, sizeof name, "%d", m);
    Material x = model_mat(M, name);
    float amin = 1;
    int sg = jget(J, ext, "KHR_materials_pbrSpecularGlossiness"), bt;
    if (sg >= 0 && pbr < 0) {
        // the old specular-glossiness: its diffuse as the base, roughness from the glossiness, no metal
        int df = jget(J, sg, "diffuseFactor");
        x.color = df >= 0 ? jvec3(J, df, 1) : vs(1);
        x.opacity = (float)jnum(J, jat(J, df, 3), 1);
        x.rough = 1 - jf(J, sg, "glossinessFactor", 1);
        x.metal = 0;
        bt = jget(J, sg, "diffuseTexture");
        if (jget(J, sg, "specularGlossinessTexture") >= 0) left_out(M, "specular-glossiness image");
    } else {
        int bcf = jget(J, pbr, "baseColorFactor");
        x.color = bcf >= 0 ? jvec3(J, bcf, 1) : vs(1);
        x.opacity = (float)jnum(J, jat(J, bcf, 3), 1);
        x.rough = jf(J, pbr, "roughnessFactor", 1);
        x.metal = jf(J, pbr, "metallicFactor", 1);
        bt = jget(J, pbr, "baseColorTexture");
        x.tex_mr = gltf_texture(G, jget(J, pbr, "metallicRoughnessTexture"), TEX_LINEAR, uvs, 0);
        if (jget(J, pbr, "metallicRoughnessTexture") >= 0 && x.tex_mr < 0) x.metal = 0;   // (unread: not metal)
    }
    if (bt >= 0) {
        x.tex = gltf_texture(G, bt, 0, uvs, &amin);
        if (x.tex < 0) x.color = scl(x.color, 0.5f);                 // a mid tone stands in for the picture
    }
    int nt = jget(J, o, "normalTexture"), ot = jget(J, o, "occlusionTexture"), et = jget(J, o, "emissiveTexture");
    x.tex_n = gltf_texture(G, nt, TEX_LINEAR, uvs, 0);
    x.nscale = jf(J, nt, "scale", 1);
    x.tex_ao = gltf_texture(G, ot, TEX_LINEAR, uvs, 0);
    x.ao = AO_SHARE * clampf(jf(J, ot, "strength", 1), 0, 1);
    x.emit = scl(jvec3(J, jget(J, o, "emissiveFactor"), 0),
                 EMIT_GAIN * jf(J, jget(J, ext, "KHR_materials_emissive_strength"), "emissiveStrength", 1));
    if (et >= 0 && maxc(x.emit) > 0) {
        x.tex_e = gltf_texture(G, et, 0, uvs, 0);
        if (x.tex_e < 0) x.emit = vs(0);                              // (an unread image must not glow all over)
    }
    // cut-outs: MASK below its cutoff; BLEND as coverage (dithered), when anything is less than opaque
    char mode[16] = "OPAQUE";
    jstr(J, jget(J, o, "alphaMode"), mode, sizeof mode);
    float a = x.opacity * amin;
    if (!strcmp(mode, "MASK")) {
        x.cutoff = fmaxf(jf(J, o, "alphaCutoff", 0.5f), 1e-3f);
        if (a < x.cutoff) x.alpha = 1;
    } else if (!strcmp(mode, "BLEND") && a < 0.97f) { x.alpha = 1; x.cutoff = -1; }
    if (x.alpha <= 0) x.opacity = 1;
    // the extensions: transmission (and volume) as the engine's clear glass, ior, sheen, clearcoat
    float tr = jf(J, jget(J, ext, "KHR_materials_transmission"), "transmissionFactor", 0);
    x.ior = jf(J, jget(J, ext, "KHR_materials_ior"), "ior", 1.5f);
    if (tr >= 0.5f) {
        x.transmit = 1;
        int vol = jget(J, ext, "KHR_materials_volume");
        float th = jf(J, vol, "thicknessFactor", 0), ad = jf(J, vol, "attenuationDistance", 0);
        if (vol >= 0 && th > 0 && ad > 0) {
            // no volumes here: the absorption along a typical path (half the thickness), split over the two faces
            // it crosses, and never more than one attenuation colour a face (thin parts stay bright)
            V3 ac = jvec3(J, jget(J, vol, "attenuationColor"), 1);
            float e = fminf(0.25f * th / ad, 1);
            x.color = mul(x.color, v3(powf(fmaxf(ac.x, 1e-3f), e), powf(fmaxf(ac.y, 1e-3f), e), powf(fmaxf(ac.z, 1e-3f), e)));
        }
        x.color = scl(x.color, 1 / fmaxf(1, maxc(x.color)));
    } else if (tr > 0) say("note", "model %s: material %s transmits %.2f; the engine's glass is all or none: opaque",
                           M->base, name, tr);
    int sh = jget(J, ext, "KHR_materials_sheen");
    if (sh >= 0) {                                      // (the engine's sheen is tinted by the base: lift a dark base)
        V3 sc = jvec3(J, jget(J, sh, "sheenColorFactor"), 0);
        x.sheen = clampf(maxc(sc), 0, 1);
        x.color = v3(fmaxf(x.color.x, 0.3f * sc.x), fmaxf(x.color.y, 0.3f * sc.y), fmaxf(x.color.z, 0.3f * sc.z));
    }
    int cc = jget(J, ext, "KHR_materials_clearcoat");
    if (cc >= 0 && jf(J, cc, "clearcoatFactor", 0) >= 0.5f)       // (the coat's gloss over the base)
        x.rough = fminf(x.rough, mixf(x.rough, jf(J, cc, "clearcoatRoughness", 0), 0.8f));
    static const char *KNOWN[] = {"KHR_materials_pbrSpecularGlossiness", "KHR_materials_emissive_strength",
                                  "KHR_materials_transmission", "KHR_materials_ior", "KHR_materials_volume",
                                  "KHR_materials_sheen", "KHR_materials_clearcoat", "KHR_materials_variants", 0};
    for (int i = 0, k = ext + 1; ext >= 0 && i < J->t[ext].size; i++, k = J->t[J->t[k].next].next) {
        char e[64] = "";
        jstr(J, k, e, sizeof e);
        int known = 0;
        for (int j = 0; KNOWN[j]; j++) known |= !strcmp(e, KNOWN[j]);
        if (!known) left_out(M, strncmp(e, "KHR_materials_", 14) ? e : e + 14);
    }
    x.vcolor = vcol;
    G->mat[m * 2 + vcol] = model_mat_add(M, &x);
    return G->mat[m * 2 + vcol];
}

// a node's matrix (column-major, as glTF writes it) to an Xf
static Xf gltf_local(const Json *J, int node) {
    float m[16];
    int mt = jget(J, node, "matrix");
    if (mt >= 0) {
        for (int i = 0; i < 16; i++) m[i] = (float)jnum(J, jat(J, mt, i), i % 5 == 0);
    } else {
        int t = jget(J, node, "translation"), r = jget(J, node, "rotation"), s = jget(J, node, "scale");
        float T[3], Q[4], S[3];
        for (int i = 0; i < 3; i++) T[i] = (float)jnum(J, jat(J, t, i), 0);
        for (int i = 0; i < 3; i++) S[i] = (float)jnum(J, jat(J, s, i), 1);
        for (int i = 0; i < 4; i++) Q[i] = (float)jnum(J, jat(J, r, i), i == 3);
        float ql = sqrtf(Q[0] * Q[0] + Q[1] * Q[1] + Q[2] * Q[2] + Q[3] * Q[3]);
        if (ql > 0) for (int i = 0; i < 4; i++) Q[i] /= ql;
        float x = Q[0], y = Q[1], z = Q[2], w = Q[3];
        float R[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),     // columns
                      2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                      2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
        memset(m, 0, sizeof m);
        for (int c = 0; c < 3; c++) for (int r2 = 0; r2 < 3; r2++) m[c * 4 + r2] = R[c * 3 + r2] * S[c];
        m[12] = T[0]; m[13] = T[1]; m[14] = T[2]; m[15] = 1;
    }
    Xf x;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) x.m[i * 4 + j] = m[j * 4 + i];
    return x;
}

static void gltf_mesh(Gltf *G, int mesh, const Xf *X) {
    const Json *J = &G->J;
    Model *M = G->M;
    int prims = jget(J, jat(J, jget(J, 0, "meshes"), mesh), "primitives");
    V3 c0 = v3(X->m[0], X->m[4], X->m[8]), c1 = v3(X->m[1], X->m[5], X->m[9]), c2 = v3(X->m[2], X->m[6], X->m[10]);
    int mirror = dot(c0, cross(c1, c2)) < 0;          // a mirrored node: turn the windings back
    for (int p = 0; p < jsize(J, prims); p++) {
        int pr = jat(J, prims, p), attr = jget(J, pr, "attributes"), mode = jint(J, pr, "mode", 4);
        int pext = jget(J, pr, "extensions");
        if (jget(J, pext, "KHR_draco_mesh_compression") >= 0) { M->draco++; continue; }
        if (mode < 4 || mode > 6) { M->lines++; continue; }
        if (jget(J, pr, "targets") >= 0) M->morphs++;
        Acc P, N, T, I, C, TG;
        if (!gltf_acc(G, jint(J, attr, "POSITION", -1), &P) || P.comps != 3) {
            int bv = jat(J, jget(J, 0, "bufferViews"), jint(J, jat(J, jget(J, 0, "accessors"), jint(J, attr, "POSITION", -1)), "bufferView", -1));
            if (jget(J, jget(J, bv, "extensions"), "EXT_meshopt_compression") >= 0) M->meshopt++; else M->other++;
            continue;
        }
        int matid = jint(J, pr, "material", -1), mo = jat(J, jget(J, 0, "materials"), matid);
        char tcn[16];
        snprintf(tcn, sizeof tcn, "TEXCOORD_%d", mo >= 0 ? gltf_uvset(J, mo) : 0);
        int hn = gltf_acc(G, jint(J, attr, "NORMAL", -1), &N) && N.count == P.count && N.comps == 3;
        int ht = gltf_acc(G, jint(J, attr, tcn, -1), &T) && T.count == P.count && T.comps == 2;
        int hc = gltf_acc(G, jint(J, attr, "COLOR_0", -1), &C) && C.count == P.count && C.comps >= 3;
        int htg = hn && gltf_acc(G, jint(J, attr, "TANGENT", -1), &TG) && TG.count == P.count && TG.comps == 4;
        int hi = jget(J, pr, "indices") >= 0;
        if (hi && !gltf_acc(G, jint(J, pr, "indices", -1), &I)) { M->other++; continue; }
        long n = hi ? I.count : P.count, ntri = mode == 4 ? n / 3 : n - 2;
        int mat = gltf_material(G, matid, hc && M->over < 0);
        if (hc) M->colors = 1;
        // with normals, the vertices are shared as the file shares them; without, every triangle has its own
        // (flat normals, as glTF asks)
        int v0 = M->nv;
        for (long i = 0; hn && i < P.count; i++) {
            V3 q = xf_p(X, v3(acc_f(&P, i, 0), acc_f(&P, i, 1), acc_f(&P, i, 2)));
            V3 nf = v3(acc_f(&N, i, 0), acc_f(&N, i, 1), acc_f(&N, i, 2)), nn = xf_n(X, nf);
            if (mirror) nn = neg(nn);             // (xf_n's cofactors carry the determinant's sign)
            int vi = mv_add(M, q, nn, 1, ht ? acc_f(&T, i, 0) : 0, ht ? acc_f(&T, i, 1) : 0, -1);
            MV *w = &M->v[vi];                    // (after mv_add, which may move M->v)
            if (hc) { w->col = v3(acc_f(&C, i, 0), acc_f(&C, i, 1), acc_f(&C, i, 2)); w->hasc = 1; }
            if (htg) {                            // the bitangent as a direction: cross(n, t) w, in the file's frame
                V3 tf = v3(acc_f(&TG, i, 0), acc_f(&TG, i, 1), acc_f(&TG, i, 2));
                float s = acc_f(&TG, i, 3) < 0 ? -1 : 1;
                w->t = xf_v(X, tf); w->b = xf_v(X, scl(cross(nf, tf), s));
                w->hast = dot(w->t, w->t) > 1e-20f;
            }
        }
        for (long t = 0; t < ntri; t++) {
            long e[3];
            if (mode == 4) { e[0] = t * 3; e[1] = t * 3 + 1; e[2] = t * 3 + 2; }
            else if (mode == 5) { e[0] = t + (t & 1); e[1] = t + 1 - (t & 1); e[2] = t + 2; }
            else { e[0] = t + 1; e[1] = t + 2; e[2] = 0; }
            int c[3], ok = 1;
            for (int k = 0; k < 3; k++) {
                uint32_t vi = hi ? acc_index(&I, e[k]) : (uint32_t)e[k];
                if (vi >= (uint32_t)P.count) { ok = 0; break; }
                if (hn) c[k] = v0 + (int)vi;
                else {
                    V3 q = xf_p(X, v3(acc_f(&P, vi, 0), acc_f(&P, vi, 1), acc_f(&P, vi, 2)));
                    c[k] = mv_add(M, q, vs(0), 0, ht ? acc_f(&T, vi, 0) : 0, ht ? acc_f(&T, vi, 1) : 0, -1);
                    if (hc) { M->v[c[k]].col = v3(acc_f(&C, vi, 0), acc_f(&C, vi, 1), acc_f(&C, vi, 2)); M->v[c[k]].hasc = 1; }
                }
            }
            if (!ok) { M->other++; continue; }
            if (mode == 6) { int s = c[0]; c[0] = c[2]; c[2] = c[1]; c[1] = s; }   // (0, i+1, i+2)
            if (mirror) { int s = c[1]; c[1] = c[2]; c[2] = s; }
            mt_add(M, c[0], c[1], c[2], mat);
        }
    }
}

static void gltf_node(Gltf *G, int node, const Xf *parent, int depth) {
    const Json *J = &G->J;
    int o = jat(J, jget(J, 0, "nodes"), node);
    if (o < 0 || depth > 64) return;
    Xf l = gltf_local(J, o), m = xf_mul(*parent, l);
    int mesh = jint(J, o, "mesh", -1);
    if (mesh >= 0) gltf_mesh(G, mesh, &m);
    if (jget(J, o, "skin") >= 0) G->M->skins++;
    if (jget(J, jget(J, o, "extensions"), "KHR_lights_punctual") >= 0) G->M->lights++;
    int kids = jget(J, o, "children");
    for (int i = 0; i < jsize(J, kids); i++) gltf_node(G, (int)jnum(J, jat(J, kids, i), -1), &m, depth + 1);
}

static int import_gltf(Model *M, char *err, int errn) {
    long n;
    unsigned char *b = file_read(M->file, &n);
    if (!b) { snprintf(err, errn, "cannot open the model '%s'", M->file); return 0; }
    Gltf G;
    memset(&G, 0, sizeof G);
    G.M = M;
    const char *json = (const char *)b;
    long jn = n;
    unsigned char *bin = 0;
    long binlen = 0;
    if (n >= 20 && !memcmp(b, "glTF", 4)) {              // binary: a JSON chunk, then a BIN chunk
        uint32_t l0, l1;
        memcpy(&l0, b + 12, 4);
        json = (const char *)b + 20;
        jn = 20 + (long)l0 <= n && !memcmp(b + 16, "JSON", 4) ? (long)l0 : 0;
        if (jn && 20 + (long)l0 + 8 <= n) {
            memcpy(&l1, b + 20 + l0, 4);
            if (!memcmp(b + 24 + l0, "BIN\0", 4) && 28 + (long)l0 + (long)l1 <= n) {
                bin = b + 28 + l0;                       // (points into b, which outlives it)
                binlen = l1;
            }
        }
    }
    G.J.s = json;
    G.J.n = jn;
    if (jn <= 0 || json_value(&G.J) != 0 || G.J.t[0].type != J_OBJ) {
        snprintf(err, errn, "'%s' is not a glTF file that can be read", M->file);
        free(b); free(G.J.t);
        return 0;
    }
    const Json *J = &G.J;
    char ver[16] = "";
    jstr(J, jget(J, jget(J, 0, "asset"), "version"), ver, sizeof ver);
    if (ver[0] && ver[0] != '2') {
        snprintf(err, errn, "'%s' is glTF %s; only glTF 2.0 can be read", M->file, ver);
        free(b); free(G.J.t);
        return 0;
    }
    int req = jget(J, 0, "extensionsRequired");
    for (int i = 0; i < jsize(J, req); i++) {
        static const char *OK[] = {"KHR_materials_emissive_strength", "KHR_texture_transform", "KHR_materials_transmission",
                                   "KHR_materials_ior", "KHR_materials_volume", "KHR_mesh_quantization",
                                   "KHR_materials_pbrSpecularGlossiness", "KHR_materials_sheen", "KHR_materials_clearcoat", 0};
        char e[64] = "";
        jstr(J, jat(J, req, i), e, sizeof e);
        int ok = 0;
        for (int j = 0; OK[j]; j++) ok |= !strcmp(e, OK[j]);
        if (!ok) say("warning", "model %s: needs the extension %s, which this importer does not know", M->base, e);
    }
    int bufs = jget(J, 0, "buffers");
    G.nbuf = jsize(J, bufs);
    G.buf = calloc((size_t)G.nbuf + 1, sizeof *G.buf);
    G.blen = calloc((size_t)G.nbuf + 1, sizeof *G.blen);
    for (int i = 0; i < G.nbuf; i++) {
        int u = jget(J, jat(J, bufs, i), "uri");
        if (u >= 0) {
            G.buf[i] = gltf_uri(&G, u, &G.blen[i]);
            if (!G.buf[i]) say("warning", "model %s: cannot read its buffer %d", M->base, i);
        } else if (i == 0 && bin) {
            G.buf[0] = malloc((size_t)binlen + 1);
            memcpy(G.buf[0], bin, (size_t)binlen);
            G.blen[0] = binlen;
        }
    }
    int mats = jget(J, 0, "materials"), nm = jsize(J, mats);
    G.mat = malloc(sizeof(int) * (2 * nm + 2));
    for (int i = 0; i < 2 * nm + 2; i++) G.mat[i] = -1;
    Xf I = xf_identity();
    int scenes = jget(J, 0, "scenes"), sc = jat(J, scenes, jint(J, 0, "scene", 0)), roots = jget(J, sc, "nodes");
    if (sc >= 0) for (int i = 0; i < jsize(J, roots); i++) gltf_node(&G, (int)jnum(J, jat(J, roots, i), -1), &I, 0);
    else {
        // no scene: every root node (one that is no node's child), or failing nodes, every mesh
        int nodes = jget(J, 0, "nodes"), nn = jsize(J, nodes);
        if (nn) {
            char *child = calloc((size_t)nn, 1);
            for (int i = 0; i < nn; i++) {
                int kids = jget(J, jat(J, nodes, i), "children");
                for (int k = 0; k < jsize(J, kids); k++) {
                    int c = (int)jnum(J, jat(J, kids, k), -1);
                    if (c >= 0 && c < nn) child[c] = 1;
                }
            }
            for (int i = 0; i < nn; i++) if (!child[i]) gltf_node(&G, i, &I, 0);
            free(child);
        } else for (int i = 0, ms = jget(J, 0, "meshes"); i < jsize(J, ms); i++) gltf_mesh(&G, i, &I);
    }
    if (G.sparse) say("warning", "model %s: %d sparse accessor(s) left out", M->base, G.sparse);
    for (int i = 0; i < G.nbuf; i++) free(G.buf[i]);
    free(G.buf); free(G.blen); free(G.mat); free(G.J.t); free(b);
    return 1;
}

// ------------------------------------------------------------------------------------------------------ setting down
// ------------------------------------------------------------------------------------------------- read, emit, report
// read a model file into M, in the scene's hand (normals and tangents filled); 0, or -1 with err set (M freed)
static int model_read(Model *M_, const char *path, int mat_override, char *err, int errn) {
    if (!path || !*path) { snprintf(err, errn, "no model file named"); return -1; }
    Model M;
    memset(&M, 0, sizeof M);
    M.file = path;
    M.serial = ++SERIAL;
    M.over = mat_override >= 0 && mat_override < SC.nmat ? mat_override : -1;
    if (mat_override >= SC.nmat) say("warning", "model %s: material %d does not exist; its own used", path, mat_override);
    const char *slash = strrchr(path, '/'), *nm = slash ? slash + 1 : path, *ext = strrchr(nm, '.');
    int bl = ext ? (int)(ext - nm) : (int)strlen(nm);
    snprintf(M.base, sizeof M.base, "%.*s", bl < 47 ? bl : 47, nm);
    char e[8] = "";
    if (ext) for (int i = 0; i < 7 && ext[i + 1]; i++) e[i] = (char)(ext[i + 1] | 32);
    int ok;
    if (!strcmp(e, "obj")) ok = import_obj(&M, err, errn);
    else if (!strcmp(e, "gltf") || !strcmp(e, "glb")) ok = import_gltf(&M, err, errn);
    else {
        snprintf(err, errn, "'%s': a model is a .glb, .gltf or .obj file", path);
        return -1;
    }
    if (ok && M.nt == 0) {
        snprintf(err, errn, "the model '%s' has no triangles%s", path,
                 M.draco ? " that can be read (it is Draco-compressed, which this importer cannot read)" :
                 M.meshopt ? " that can be read (it is meshopt-compressed, which this importer cannot read)" : "");
        ok = 0;
    }
    if (!ok) { free(M.v); free(M.t); free(M.tm); return -1; }
    fill_normals(&M);
    fill_tangents(&M);
    for (int i = 0; i < M.nv; i++) {                        // into the scene's hand
        MV *w = &M.v[i];
        w->p.z = -w->p.z; w->n.z = -w->n.z; w->t.z = -w->t.z; w->b.z = -w->b.z;
    }
    for (int t = 0; t < M.nt; t++) { int s = M.t[t * 3 + 1]; M.t[t * 3 + 1] = M.t[t * 3 + 2]; M.t[t * 3 + 2] = s; }

    *M_ = M;
    return 0;
}

static void model_free(Model *M) { free(M->v); free(M->t); free(M->tm); M->v = 0; M->t = M->tm = 0; }

// one vertex of the model, placed by X, into the scene
static int emit_vert(const Model *M, const MV *w, const Xf *X) {
    int vi = mb_vert(w->p, w->n, w->u, w->v);
    if (M->colors && w->hasc) vert_color(vi, vclamp0(w->col));
    if (M->tangents && w->hast) {
        // the tangent as placed, and the side of the placed normal its bitangent is on
        V3 tw = xf_v(X, w->t), bw = xf_v(X, w->b), nw = SC.vert[vi].n;
        tw = sub(tw, scl(nw, dot(nw, tw)));
        if (dot(tw, tw) > 1e-24f) vert_tangent(vi, norm(tw), dot(cross(nw, tw), bw) >= 0 ? 1 : -1);
    }
    return vi;
}

static MV mv_mix(const MV *a, const MV *b, float t) {
    MV m = *a;
    m.p = lerp3(a->p, b->p, t); m.n = lerp3(a->n, b->n, t); m.t = lerp3(a->t, b->t, t); m.b = lerp3(a->b, b->b, t);
    m.col = lerp3(a->col, b->col, t); m.u = a->u + (b->u - a->u) * t; m.v = a->v + (b->v - a->v) * t;
    if (dot(m.n, m.n) > 1e-20f) m.n = norm(m.n);
    m.hast = a->hast && b->hast; m.hasc = a->hasc && b->hasc;
    return m;
}

// the model's triangles into the scene as one object placed by X; with zclip > 0, cut at the plane z = zclip (what
// is nearer is left out).  Returns the triangles added.
static int model_emit(const Model *M, Xf X, int oflags, float zclip) {
    char *used = calloc((size_t)M->nv, 1);
    for (int i = 0; i < M->nt * 3; i++) used[M->t[i]] = 1;
    mb_begin_object(M->base, oflags);
    Object *o = &SC.obj[SC.nobj - 1];
    o->pos = xf_p(&X, vs(0)); o->rot = 0; o->scale = 1;    // (object-space detail in metres)
    mb_set_xf(X);
    int *map = malloc(sizeof(int) * (M->nv + 1)), t0 = SC.nt;
    float *zw = zclip > 0 ? malloc(sizeof(float) * (M->nv + 1)) : 0;
    for (int i = 0; i < M->nv; i++) {
        map[i] = -1;
        if (zw) zw[i] = xf_p(&X, M->v[i].p).z;
        if (!used[i] || (zw && zw[i] < zclip)) continue;
        map[i] = emit_vert(M, &M->v[i], &X);
    }
    for (int t = 0; t < M->nt; t++) {
        int mt = M->over >= 0 ? M->over : M->tm[t];
        mb_material(mt);
        // a glowing image is mostly dark: it still casts shadows (a plain glow does not; render.c decides that)
        mb_flags(SC.mat[mt].tex_e >= 0 && SC.mat[mt].pat == PAT_IMAGE ? ST_F_SHADOW : 0);
        const int *q = M->t + t * 3;
        if (!zw || (zw[q[0]] >= zclip && zw[q[1]] >= zclip && zw[q[2]] >= zclip)) {
            if (map[q[0]] >= 0 && map[q[1]] >= 0 && map[q[2]] >= 0) mb_tri(map[q[0]], map[q[1]], map[q[2]]);
            continue;
        }
        if (zw[q[0]] < zclip && zw[q[1]] < zclip && zw[q[2]] < zclip) continue;
        // cut at the near plane: the kept polygon (3 or 4 corners), as a fan
        int poly[4], np = 0;
        for (int e = 0; e < 3; e++) {
            int i0 = q[e], i1 = q[(e + 1) % 3];
            float d0 = zw[i0] - zclip, d1 = zw[i1] - zclip;
            if (d0 >= 0) poly[np++] = map[i0];
            if ((d0 >= 0) != (d1 >= 0) && np < 4) {
                MV m = mv_mix(&M->v[i0], &M->v[i1], d0 / (d0 - d1));
                poly[np++] = emit_vert(M, &m, &X);
            }
        }
        for (int k = 1; k + 1 < np; k++) mb_tri(poly[0], poly[k], poly[k + 1]);
    }
    mb_flags(0);
    mb_end_object();
    free(used); free(map); free(zw);
    return SC.nt - t0;
}

static void model_report(const Model *M_) {
    const Model M = *M_;
    // what came in, and what was left out
    if (M.nimg || M.maps) {
        static const char *NAMES[] = {"colour", "normal", "metal-roughness", "emission", "occlusion", "cut-outs",
                                      "coverage", "vertex colours", "glass", "bump (as normal)"};
        char used_s[200] = "";
        for (int i = 0; i < 10; i++)
            if (M.maps >> i & 1) snprintf(used_s + strlen(used_s), sizeof used_s - strlen(used_s), "%s%s", *used_s ? ", " : "", NAMES[i]);
        say("note", "model %s: %d image(s)%s; uses %s", M.base, M.nimg, M.njpeg ? ", JPEG among them" : "",
            *used_s ? used_s : "plain colours");
    }
    if (M.badimg) say("warning", "model %s: %d image(s) that could not be read left out; a mid tone stands in", M.base, M.badimg);
    if (M.webp || M.ktx) say("warning", "model %s: %d WebP and %d KTX2 image(s) left out (no decoder); a mid tone stands in", M.base, M.webp, M.ktx);
    if (M.uvset) say("note", "model %s: %d image(s) on another set of texture coordinates than their material's left out", M.base, M.uvset);
    if (M.lines) say("note", "model %s: lines and points left out", M.base);
    if (M.draco) say("warning", "model %s: %d Draco-compressed part(s) left out", M.base, M.draco);
    if (M.meshopt) say("warning", "model %s: %d meshopt-compressed part(s) left out", M.base, M.meshopt);
    if (M.skins) say("note", "model %s: skinned: shown in its bind pose", M.base);
    if (M.morphs) say("note", "model %s: morph targets left out (its base shape is shown)", M.base);
    if (M.lights) say("note", "model %s: %d light(s) of its own (KHR_lights_punctual) left out", M.base, M.lights);
    if (M.extn[0]) say("note", "model %s: material features left out: %s", M.base, M.extn);
    if (M.other) say("warning", "model %s: %d part(s) or triangle(s) that could not be read left out", M.base, M.other);
}

int import_model(const char *path, V3 base, float size, float rot_y, int mat_override, char *err, int errn) {
    char dummy[8];
    if (!err || errn <= 0) { err = dummy; errn = sizeof dummy; }
    err[0] = 0;
    Model M;
    if (model_read(&M, path, mat_override, err, errn) < 0) return -1;
    // its bounds (of the vertices its triangles use), size and place
    V3 mn = vs(1e30f), mx = vs(-1e30f);
    for (int i = 0; i < M.nt * 3; i++) {
        V3 p = M.v[M.t[i]].p;
        mn = v3(fminf(mn.x, p.x), fminf(mn.y, p.y), fminf(mn.z, p.z));
        mx = v3(fmaxf(mx.x, p.x), fmaxf(mx.y, p.y), fmaxf(mx.z, p.z));
    }
    float big = fmaxf(mx.x - mn.x, fmaxf(mx.y - mn.y, mx.z - mn.z));
    if (!(big > 0) || !(big < 1e30f)) {
        snprintf(err, errn, "the model '%s' has no extent", path);
        model_free(&M);
        return -1;
    }
    float k = size > 0 ? size / big : 1;
    V3 c = v3(0.5f * (mn.x + mx.x), mn.y, 0.5f * (mn.z + mx.z));
    Xf X = xf_mul(xf_trs(base, rot_y, k), xf_trs(neg(c), 0, 1));
    int n = model_emit(&M, X, 0, -1);
    SC.obj[SC.nobj - 1].pos = base; SC.obj[SC.nobj - 1].rot = rot_y;
    model_report(&M);
    snprintf(err, errn, "%s: %d triangles, %.2f x %.2f x %.2f m (w x h x d, before the turn)", M.base, n,
             (mx.x - mn.x) * k, (mx.y - mn.y) * k, (mx.z - mn.z) * k);
    say("note", "model %s", err);
    model_free(&M);
    return n;
}

// the model's extent at each of n turns (radians): width, depth and height, in the file's units; -1 if unreadable
int model_measure(const char *path, int n, const float *turns, float *w, float *d, float *h) {
    char err[256];
    Model M;
    if (model_read(&M, path, -1, err, sizeof err) < 0) return -1;
    for (int k = 0; k < n; k++) {
        Xf X = xf_trs(vs(0), turns[k], 1);
        V3 mn = vs(1e30f), mx = vs(-1e30f);
        for (int i = 0; i < M.nt * 3; i += 1) {
            V3 p = xf_p(&X, M.v[M.t[i]].p);
            mn = v3(fminf(mn.x, p.x), fminf(mn.y, p.y), fminf(mn.z, p.z));
            mx = v3(fmaxf(mx.x, p.x), fmaxf(mx.y, p.y), fmaxf(mx.z, p.z));
        }
        w[k] = mx.x - mn.x; d[k] = mx.z - mn.z; h[k] = mx.y - mn.y;
    }
    model_free(&M);
    return 0;
}

// ------------------------------------------------------------------------------------------------- a whole world
// A scene file used whole (an interior, a city, a landscape): read once, looked at by the stager (world.c) to choose
// where the camera stands and how deep the picture must reach, then cut at the near plane and joined across the repeat.
static Model WM;
static int WM_open;
int world_read(const char *path, int mat_override, char *err, int errn) {
    if (WM_open) model_free(&WM);
    WM_open = 0;
    if (model_read(&WM, path, mat_override, err, errn) < 0) return -1;
    WM_open = 1;
    return WM.nt;
}
int world_ntri(void) { return WM_open ? WM.nt : 0; }
void world_tri(int t, V3 *a, V3 *b, V3 *c) { *a = WM.v[WM.t[t * 3]].p; *b = WM.v[WM.t[t * 3 + 1]].p; *c = WM.v[WM.t[t * 3 + 2]].p; }
int world_emit(Xf X, float zclip) {
    if (!WM_open) return 0;
    int n = model_emit(&WM, X, OBJ_JOIN, zclip);
    model_report(&WM);
    model_free(&WM);
    WM_open = 0;
    return n;
}
