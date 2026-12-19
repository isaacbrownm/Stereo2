// import.c - models from files: glTF 2.0 (.gltf with embedded or external buffers, .glb) and Wavefront OBJ (with its
// .mtl), each set down as one whole object standing on a base point.
//
// A model is read into its own frame first (all its nodes' transforms applied, y up, the file's units), then sized
// (its largest side becomes `size` metres), centred on x/z with its lowest point on the base, and turned.  Both
// formats are right-handed (x right, y up, +z toward the viewer of the model's front); the scene's frame (x right, y
// up, z away from the eye) is left-handed, so z is mirrored on the way in: the model's front faces the eyes, its right
// stays on the right, and writing on it reads the right way round.
// Its materials keep a little fine detail (PAT_PLAIN, or PAT_IMAGE with its colour image) so even a model of plain
// colour gives the eyes something to fuse.  What the engine cannot use (JPEG images, lines and points, Draco, vertex
// colours) is left out and said in the report.
#include "sm.h"
#include <unistd.h>

#define EMIT_GAIN 5.0f        // emitted radiance of an emissive factor of 1: about a white surface in full sun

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

// ------------------------------------------------------------------------------------------------------------ images
// png.c decodes files only (png_decode is its own), so image bytes held in memory pass through a temporary file.
static unsigned char *png_mem(const unsigned char *b, long n, int *w, int *h) {
    const char *dir = getenv("TMPDIR");
    char path[512];
    snprintf(path, sizeof path, "%s/smimgXXXXXX", dir && *dir ? dir : "/tmp");
    int fd = mkstemp(path);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "wb");
    int ok = f && fwrite(b, 1, (size_t)n, f) == (size_t)n;
    if (f) fclose(f); else close(fd);
    unsigned char *px = ok ? png_read(path, w, h) : 0;
    unlink(path);
    return px;
}
static int is_png(const unsigned char *b, long n) { return n > 8 && b[0] == 137 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G'; }
static int is_jpeg(const unsigned char *b, long n) { return n > 3 && b[0] == 0xFF && b[1] == 0xD8; }

// The textures already made, by their source (a file, or a model's image), so a model read twice shares them.
typedef struct { char key[600]; int tex, alpha_cut; V3 mean; } TexCache;
static TexCache *TC;
static int NTC;

// A texture from image bytes (PNG): its index, -1 if it cannot be decoded.  *mean: the mean colour (linear),
// *cut: whether any of it is transparent enough to be cut out.
static int texture_from(const char *key, const unsigned char *b, long n, V3 *mean, int *cut) {
    for (int i = 0; i < NTC; i++)
        if (!strcmp(TC[i].key, key)) { if (mean) *mean = TC[i].mean; if (cut) *cut = TC[i].alpha_cut; return TC[i].tex; }
    int w, h;
    unsigned char *px = b && is_png(b, n) ? png_mem(b, n, &w, &h) : 0;
    if (!px) return -1;
    int t = tex_add(px, w, h), cut_ = 0;
    double s[3] = {0, 0, 0};
    for (long i = 0; i < (long)w * h; i++) {
        for (int c = 0; c < 3; c++) s[c] += powf(px[i * 4 + c] / 255.0f, 2.2f);
        if (px[i * 4 + 3] < 128) cut_ = 1;
    }
    free(px);
    V3 m = v3((float)(s[0] / ((double)w * h)), (float)(s[1] / ((double)w * h)), (float)(s[2] / ((double)w * h)));
    TC = realloc(TC, sizeof(TexCache) * (NTC + 1));
    snprintf(TC[NTC].key, sizeof TC[NTC].key, "%s", key);
    TC[NTC].tex = t; TC[NTC].mean = m; TC[NTC].alpha_cut = cut_;
    NTC++;
    if (mean) *mean = m;
    if (cut) *cut = cut_;
    return t;
}

// ------------------------------------------------------------------------------------------------- a model being read
typedef struct { V3 p, n; float u, v; int hasn, grp; } MV;   // grp >= 0: shares its computed normal with that group
typedef struct {
    const char *file;
    char base[48];                 // the file's name without folder or extension
    MV *v; int nv, cv;
    int *t, *tm; int nt, ct;       // triangles (3 vertices each) and their materials
    int ngrp;                      // normal groups (OBJ positions that smooth together)
    int over;                      // material for all of it (-1: its own)
    int jpeg, lines, nocolor, draco, other;   // what was left out
} Model;

static int mv_add(Model *M, V3 p, V3 n, int hasn, float u, float v, int grp) {
    if (M->nv == M->cv) { M->cv = M->cv ? M->cv * 2 : 1024; M->v = realloc(M->v, sizeof(MV) * M->cv); }
    MV *w = &M->v[M->nv];
    w->p = p; w->n = n; w->u = u; w->v = v; w->grp = grp;
    w->hasn = hasn && dot(n, n) > 1e-12f && dot(n, n) < 1e30f;   // (also NaN)
    if (w->hasn) w->n = norm(n);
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

// a material of the model, as the file describes it
static int model_material(const Model *M, const char *name, V3 col, int tex, float rough, float metal, V3 emit,
                          float transmit, float ior, int cut) {
    Material m = mat_default();
    snprintf(m.name, sizeof m.name, "%.15s:%.15s", M->base, name && *name ? name : "material");
    m.pat = tex >= 0 ? PAT_IMAGE : transmit >= 0.5f ? PAT_GLASS : PAT_PLAIN;
    m.tex = tex;
    m.color = vclamp0(col); m.color2 = scl(m.color, 0.75f); m.color3 = m.color;
    m.rough = clampf(rough, 0.03f, 1);
    m.metal = clampf(metal, 0, 1);
    m.ior = ior > 1 ? ior : 1.5f;
    m.bump = m.pat == PAT_GLASS ? 0 : 0.25f;
    m.scale = 0.08f;
    m.detail = tex >= 0 ? 0.6f : 1;
    m.emit = vclamp0(scl(emit, EMIT_GAIN));
    m.transmit = clampf(transmit, 0, 1);
    m.alpha = tex >= 0 && cut ? 1 : 0;
    for (int i = 0; i < SC.nmat; i++) if (!memcmp(&SC.mat[i], &m, sizeof m)) return i;   // (read before: the same)
    return mat_add(&m);
}
static int default_material(const Model *M) {
    return M->over >= 0 ? M->over : model_material(M, "default", vs(0.7f), -1, 0.6f, 0, vs(0), 0, 1.5f, 0);
}

// ---------------------------------------------------------------------------------------------------------------- OBJ
static int obj_index(const char *s, int n, int *out) {
    if (!*s || *s == '/') return 0;
    int i = atoi(s);
    *out = i > 0 ? i - 1 : n + i;
    return i != 0 && *out >= 0 && *out < n;
}

typedef struct { char name[64]; V3 kd, ks, ke; float ns, d; char map[1024]; int scene; } ObjMat;

// the last word of a line (map_Kd may carry options before its file)
static void last_word(char *s, char *out, size_t n) {
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    char *b = e;
    while (b > s && b[-1] != ' ' && b[-1] != '\t') b--;
    snprintf(out, n, "%.*s", (int)(e - b), b);
}

static void obj_mtl(const char *path, ObjMat **mats, int *nm) {
    long n;
    char *t = (char *)file_read(path, &n);
    if (!t) { say("warning", "model: cannot open the material library '%s'; plain grey used", path); return; }
    ObjMat *m = 0;
    char *save = 0;
    for (char *s = strtok_r(t, "\n", &save); s; s = strtok_r(0, "\n", &save)) {
        while (*s == ' ' || *s == '\t') s++;
        char a[1024] = "";
        if (!strncmp(s, "newmtl", 6) && sscanf(s + 6, "%63s", a) == 1) {
            *mats = realloc(*mats, sizeof(ObjMat) * (*nm + 1));
            m = &(*mats)[(*nm)++];
            memset(m, 0, sizeof *m);
            snprintf(m->name, sizeof m->name, "%.63s", a);
            m->kd = vs(0.8f); m->ks = vs(0); m->ns = 10; m->d = 1;
            m->scene = -1;
        } else if (!m) continue;
        else if (!strncmp(s, "Kd ", 3)) sscanf(s + 2, "%f %f %f", &m->kd.x, &m->kd.y, &m->kd.z);
        else if (!strncmp(s, "Ks ", 3)) sscanf(s + 2, "%f %f %f", &m->ks.x, &m->ks.y, &m->ks.z);
        else if (!strncmp(s, "Ke ", 3)) sscanf(s + 2, "%f %f %f", &m->ke.x, &m->ke.y, &m->ke.z);
        else if (!strncmp(s, "Ns ", 3)) sscanf(s + 2, "%f", &m->ns);
        else if (!strncmp(s, "d ", 2)) sscanf(s + 1, "%f", &m->d);
        else if (!strncmp(s, "Tr ", 3) && sscanf(s + 2, "%f", &m->d) == 1) m->d = 1 - m->d;
        else if (!strncmp(s, "map_Kd", 6)) {
            last_word(s + 6, a, sizeof a);
            for (char *c = a; *c; c++) if (*c == '\\') *c = '/';
            if (*a) path_beside(path, a, m->map, sizeof m->map);
        }
    }
    free(t);
}

// the scene's material for an OBJ material (made on first use)
static int obj_material(Model *M, ObjMat *om) {
    if (M->over >= 0) return M->over;
    if (om->scene >= 0) return om->scene;
    int tex = -1, cut = 0;
    V3 kd = om->kd;
    if (om->map[0]) {
        long n = 0;
        unsigned char *b = file_read(om->map, &n);
        V3 mean;
        tex = b ? texture_from(om->map, b, n, &mean, &cut) : -1;
        if (tex < 0) {
            if (b && is_jpeg(b, n)) M->jpeg++;
            else say("warning", "model %s: cannot read the image '%s' (PNG only); plain colour used", M->base, om->map);
            kd = scl(kd, 0.5f);         // a mid tone stands in for the picture
        }
        free(b);
    }
    // Phong to the engine's: roughness from the shininess; no specular at all reads as matte; a bright specular over
    // a dark diffuse is a metal of the specular's colour; dissolve below a half is glass
    float rough = sqrtf(2 / (fmaxf(om->ns, 0) + 2)), metal = 0;
    if (maxc(om->ks) < 0.02f) rough = fmaxf(rough, 0.85f);
    if (lum(om->ks) > 0.4f && lum(kd) < 0.1f && tex < 0) { metal = 1; kd = om->ks; }
    float transmit = om->d < 0.5f ? 1 : 0;
    om->scene = model_material(M, om->name, kd, tex, rough, metal, om->ke, transmit, 1.5f, cut);
    return om->scene;
}

// (position, texcoord, normal) -> model vertex, so that corners that are the same share a vertex
typedef struct { int vi, ti, ni, mv; } ObjKey;
typedef struct { ObjKey *k; int cap, n; } ObjHash;
static int obj_vertex(Model *M, ObjHash *H, int vi, int ti, int ni, const float *v, const float *vt, const float *vn,
                      int smooth) {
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
    int nv = 0, nt = 0, nn = 0, cv = 1024, ct = 1024, cn = 1024, smooth = 0, mat = -1;
    float *v = malloc(sizeof(float) * 3 * cv), *vt = malloc(sizeof(float) * 2 * ct), *vn = malloc(sizeof(float) * 3 * cn);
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
            if (nv == cv) v = realloc(v, sizeof(float) * 3 * (cv *= 2));
            if (sscanf(s + 2, "%f %f %f", v + nv * 3, v + nv * 3 + 1, v + nv * 3 + 2) == 3) nv++;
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
            if (mat < 0) mat = default_material(M);
            int c[MAXP];
            for (int e = 0; e < k; e++)
                c[e] = obj_vertex(M, &H, vi[e], okt ? ti[e] : -1, okn ? ni[e] : -1, v, vt, vn, smooth);
            for (int j = 1; j + 1 < k; j++) mt_add(M, c[0], c[j], c[j + 1], mat);   // a fan of the polygon
        } else if ((s[0] == 'l' || s[0] == 'p') && (s[1] == ' ' || s[1] == '\t')) M->lines++;
    }
    M->ngrp = nv;
    if (bad) say("warning", "model %s: %d face(s) with indices out of range or too many corners left out", M->base, bad);
    free(t); free(v); free(vt); free(vn); free(mats); free(H.k);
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
static int jstr(const Json *J, int t, char *out, int n) {
    if (t < 0 || J->t[t].type != J_STR) return 0;
    snprintf(out, n, "%.*s", J->t[t].end - J->t[t].start, J->s + J->t[t].start);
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
    int *mat;                      // per glTF material, the scene's (-1: not yet)
    int texcoord1, transform, sparse;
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
    snprintf(uri, sizeof uri, "%.*s", (int)len, s);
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
    A->comps = 0;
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

// the bytes of the image that texture tex shows (a buffer view or a uri), or 0
static unsigned char *gltf_image(Gltf *G, int tex, long *n, int *img_out) {
    const Json *J = &G->J;
    int t = jat(J, jget(J, 0, "textures"), tex), src = jint(J, t, "source", -1);
    int img = jat(J, jget(J, 0, "images"), src);
    *n = 0;
    *img_out = src;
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
// a texture of the model (textureInfo object ti): its index, -1 if it cannot be read (*jpeg: it was a JPEG)
static int gltf_texture(Gltf *G, int ti, V3 *mean, int *cut) {
    const Json *J = &G->J;
    int tex = jint(J, ti, "index", -1);
    if (tex < 0) return -1;
    if (jint(J, ti, "texCoord", 0) != 0) G->texcoord1++;
    if (jget(J, jget(J, ti, "extensions"), "KHR_texture_transform") >= 0) G->transform++;
    long n;
    int img;
    unsigned char *b = gltf_image(G, tex, &n, &img);
    char key[600];
    snprintf(key, sizeof key, "%s#image%d", G->M->file, img);
    int t = texture_from(key, b, n, mean, cut);
    if (t < 0) {
        if (b && is_jpeg(b, n)) G->M->jpeg++;
        else G->M->other++;
    }
    free(b);
    return t;
}

// The scene's material for glTF material m.  The base colour image is used as it is; the metal-roughness and
// emissive images through their mean colours.  An image that cannot be read (a JPEG) leaves a mid tone in its place.
static int gltf_material(Gltf *G, int m) {
    const Json *J = &G->J;
    if (G->M->over >= 0) return G->M->over;
    int mats = jget(J, 0, "materials");
    if (m < 0 || m >= jsize(J, mats)) return default_material(G->M);
    if (G->mat[m] >= 0) return G->mat[m];
    int o = jat(J, mats, m), pbr = jget(J, o, "pbrMetallicRoughness"), ext = jget(J, o, "extensions");
    int bcf = jget(J, pbr, "baseColorFactor");
    V3 col = bcf >= 0 ? jvec3(J, bcf, 1) : vs(1), mean;
    V3 em = jvec3(J, jget(J, o, "emissiveFactor"), 0);
    float rough = jf(J, pbr, "roughnessFactor", 1), metal = jf(J, pbr, "metallicFactor", 1);
    float tr = jf(J, jget(J, ext, "KHR_materials_transmission"), "transmissionFactor", 0);
    float ior = jf(J, jget(J, ext, "KHR_materials_ior"), "ior", 1.5f);
    em = scl(em, jf(J, jget(J, ext, "KHR_materials_emissive_strength"), "emissiveStrength", 1));
    char mode[16] = "OPAQUE", name[64] = "";
    jstr(J, jget(J, o, "alphaMode"), mode, sizeof mode);
    jstr(J, jget(J, o, "name"), name, sizeof name);
    if (!*name) snprintf(name, sizeof name, "%d", m);
    int cut = 0, cut_img = 0;
    int tex = -1, bt = jget(J, pbr, "baseColorTexture");
    if (bt >= 0) {
        tex = gltf_texture(G, bt, &mean, &cut_img);
        if (tex < 0) col = scl(col, 0.5f);
    }
    if (strcmp(mode, "OPAQUE") && tex >= 0) cut = cut_img;     // MASK (and BLEND, as a mask at a half)
    int mrt = jget(J, pbr, "metallicRoughnessTexture");
    if (mrt >= 0) {
        if (gltf_texture(G, mrt, &mean, 0) >= 0) {
            // (the mean was taken of sRGB-decoded values; these are linear: undo that)
            rough *= powf(mean.y, 1 / 2.2f);
            metal *= powf(mean.z, 1 / 2.2f);
        } else metal = 0;
    }
    int et = jget(J, o, "emissiveTexture");
    if (et >= 0) {
        if (gltf_texture(G, et, &mean, 0) >= 0) em = mul(em, mean);
        else em = vs(0);
    }
    if (tr > 0 && tr < 0.5f) say("note", "model %s: material %s transmits %.2f; the engine's glass is all or none: opaque",
                                 G->M->base, name, tr);
    G->mat[m] = model_material(G->M, name, col, tex, rough, metal, em, tr, ior, cut);
    return G->mat[m];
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
        if (jget(J, jget(J, pr, "extensions"), "KHR_draco_mesh_compression") >= 0) { M->draco++; continue; }
        if (mode < 4 || mode > 6) { M->lines++; continue; }
        Acc P, N, T, I;
        if (!gltf_acc(G, jint(J, attr, "POSITION", -1), &P) || P.comps != 3) { M->other++; continue; }
        int hn = gltf_acc(G, jint(J, attr, "NORMAL", -1), &N) && N.count == P.count && N.comps == 3;
        int ht = gltf_acc(G, jint(J, attr, "TEXCOORD_0", -1), &T) && T.count == P.count && T.comps == 2;
        if (jget(J, attr, "COLOR_0") >= 0) M->nocolor++;
        int hi = jget(J, pr, "indices") >= 0;
        if (hi && !gltf_acc(G, jint(J, pr, "indices", -1), &I)) { M->other++; continue; }
        long n = hi ? I.count : P.count, ntri = mode == 4 ? n / 3 : n - 2;
        int mat = gltf_material(G, jint(J, pr, "material", -1));
        // with normals, the vertices are shared as the file shares them; without, every triangle has its own
        // (flat normals, as glTF asks)
        int v0 = M->nv;
        if (hn)
            for (long i = 0; i < P.count; i++) {
                V3 q = xf_p(X, v3(acc_f(&P, i, 0), acc_f(&P, i, 1), acc_f(&P, i, 2)));
                V3 nn = xf_n(X, v3(acc_f(&N, i, 0), acc_f(&N, i, 1), acc_f(&N, i, 2)));
                if (mirror) nn = neg(nn);             // (xf_n's cofactors carry the determinant's sign)
                mv_add(M, q, nn, 1, ht ? acc_f(&T, i, 0) : 0, ht ? acc_f(&T, i, 1) : 0, -1);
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
                bin = malloc(l1 ? l1 : 1);
                memcpy(bin, b + 28 + l0, l1);
                binlen = l1;
            }
        }
    }
    G.J.s = json;
    G.J.n = jn;
    if (jn <= 0 || json_value(&G.J) != 0 || G.J.t[0].type != J_OBJ) {
        snprintf(err, errn, "'%s' is not a glTF file that can be read", M->file);
        free(b); free(G.J.t); free(bin);
        return 0;
    }
    const Json *J = &G.J;
    char ver[16] = "";
    jstr(J, jget(J, jget(J, 0, "asset"), "version"), ver, sizeof ver);
    if (ver[0] && ver[0] != '2') {
        snprintf(err, errn, "'%s' is glTF %s; only glTF 2.0 can be read", M->file, ver);
        free(b); free(G.J.t); free(bin);
        return 0;
    }
    int req = jget(J, 0, "extensionsRequired");
    for (int i = 0; i < jsize(J, req); i++) {
        char e[64] = "";
        jstr(J, jat(J, req, i), e, sizeof e);
        if (strcmp(e, "KHR_materials_emissive_strength") && strcmp(e, "KHR_texture_transform") &&
            strcmp(e, "KHR_materials_transmission") && strcmp(e, "KHR_materials_ior"))
            say("warning", "model %s: needs the extension %s, which this importer does not know", M->base, e);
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
        } else if (i == 0 && bin) { G.buf[0] = bin; G.blen[0] = binlen; bin = 0; }
    }
    int mats = jget(J, 0, "materials"), nm = jsize(J, mats);
    G.mat = malloc(sizeof(int) * (nm + 1));
    for (int i = 0; i < nm; i++) G.mat[i] = -1;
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
    if (G.texcoord1) say("warning", "model %s: textures on a second set of texture coordinates use the first", M->base);
    if (G.transform) say("warning", "model %s: texture transforms (KHR_texture_transform) left out", M->base);
    for (int i = 0; i < G.nbuf; i++) free(G.buf[i]);
    free(G.buf); free(G.blen); free(G.mat); free(G.J.t); free(bin); free(b);
    return 1;
}

// ------------------------------------------------------------------------------------------------------ setting down
int import_model(const char *path, V3 base, float size, float rot_y, int mat_override, char *err, int errn) {
    char dummy[8];
    if (!err || errn <= 0) { err = dummy; errn = sizeof dummy; }
    err[0] = 0;
    if (!path || !*path) { snprintf(err, errn, "no model file named"); return -1; }
    Model M;
    memset(&M, 0, sizeof M);
    M.file = path;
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
                 M.draco ? " that can be read (it is Draco-compressed, which this importer cannot read)" : "");
        ok = 0;
    }
    if (!ok) { free(M.v); free(M.t); free(M.tm); return -1; }
    fill_normals(&M);
    for (int i = 0; i < M.nv; i++) { M.v[i].p.z = -M.v[i].p.z; M.v[i].n.z = -M.v[i].n.z; }   // into the scene's hand
    for (int t = 0; t < M.nt; t++) { int s = M.t[t * 3 + 1]; M.t[t * 3 + 1] = M.t[t * 3 + 2]; M.t[t * 3 + 2] = s; }

    // its bounds (of the vertices its triangles use), size and place
    V3 mn = vs(1e30f), mx = vs(-1e30f);
    char *used = calloc((size_t)M.nv, 1);
    for (int i = 0; i < M.nt * 3; i++) {
        used[M.t[i]] = 1;
        V3 p = M.v[M.t[i]].p;
        mn = v3(fminf(mn.x, p.x), fminf(mn.y, p.y), fminf(mn.z, p.z));
        mx = v3(fmaxf(mx.x, p.x), fmaxf(mx.y, p.y), fmaxf(mx.z, p.z));
    }
    float big = fmaxf(mx.x - mn.x, fmaxf(mx.y - mn.y, mx.z - mn.z));
    if (!(big > 0) || !(big < 1e30f)) {
        snprintf(err, errn, "the model '%s' has no extent", path);
        free(used); free(M.v); free(M.t); free(M.tm);
        return -1;
    }
    float k = size > 0 ? size / big : 1;
    V3 c = v3(0.5f * (mn.x + mx.x), mn.y, 0.5f * (mn.z + mx.z));
    float turn = rot_y;
    Xf X = xf_mul(xf_trs(base, turn, k), xf_trs(neg(c), 0, 1));

    mb_begin_object(M.base, 0);
    Object *o = &SC.obj[SC.nobj - 1];
    o->pos = base; o->rot = turn; o->scale = 1;           // (object-space detail in metres)
    mb_set_xf(X);
    int *map = malloc(sizeof(int) * (M.nv + 1)), t0 = SC.nt;
    for (int i = 0; i < M.nv; i++) map[i] = used[i] ? mb_vert(M.v[i].p, M.v[i].n, M.v[i].u, M.v[i].v) : -1;
    for (int t = 0; t < M.nt; t++) {
        mb_material(M.over >= 0 ? M.over : M.tm[t]);
        mb_tri(map[M.t[t * 3]], map[M.t[t * 3 + 1]], map[M.t[t * 3 + 2]]);
    }
    mb_end_object();
    int n = SC.nt - t0;

    if (M.jpeg) say("warning", "model %s: %d JPEG image(s) left out (PNG only); a mid tone stands in", M.base, M.jpeg);
    if (M.lines) say("note", "model %s: lines and points left out", M.base);
    if (M.nocolor) say("note", "model %s: vertex colours left out", M.base);
    if (M.draco) say("warning", "model %s: %d Draco-compressed part(s) left out", M.base, M.draco);
    if (M.other) say("warning", "model %s: %d part(s) or triangle(s) that could not be read left out", M.base, M.other);
    snprintf(err, errn, "%s: %d triangles, %.2f x %.2f x %.2f m (w x h x d, before the turn)", M.base, n,
             (mx.x - mn.x) * k, (mx.y - mn.y) * k, (mx.z - mn.z) * k);
    say("note", "model %s", err);
    free(used); free(map); free(M.v); free(M.t); free(M.tm);
    return n;
}
