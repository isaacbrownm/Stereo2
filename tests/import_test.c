// import_test.c - the model importer: an OBJ (a cube, a textured quad with a hole cut by its alpha, a smooth hexagonal
// column) and a glTF (triangles in a node hierarchy, from an embedded base64 buffer, one primitive indexed and one
// not) written here, plus Khronos sample models when a folder of them is given, set down on a meadow and rendered.
//
//   import_test [W H spp out workdir samplesdir]
#include "../src/assets.h"
#include <sys/stat.h>

static const char *WORK = "/tmp/claude-0/s/256646337790/scratchpad/import";

static void put(const char *dir, const char *name, const char *text) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "w");
    if (!f) { fprintf(stderr, "cannot write %s\n", p); exit(1); }
    fputs(text, f);
    fclose(f);
}

// a 64 x 64 texture: a yellow and blue checker, a red F in its top left (to see that it is neither mirrored nor upside
// down), and a round hole (alpha 0) in its bottom right
static void write_texture(const char *dir) {
    enum { S = 64 };
    unsigned char px[S * S * 4];
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            unsigned char *o = px + (y * S + x) * 4;
            int ch = ((x / 8) + (y / 8)) & 1;
            o[0] = ch ? 240 : 40; o[1] = ch ? 200 : 80; o[2] = ch ? 40 : 200; o[3] = 255;
            int fx = x - 6, fy = y - 4;               // the F: a stem and two bars
            int F = (fx >= 0 && fx < 5 && fy >= 0 && fy < 26) || (fx >= 0 && fx < 18 && fy >= 0 && fy < 5) ||
                    (fx >= 0 && fx < 13 && fy >= 11 && fy < 15);
            if (F) { o[0] = 220; o[1] = 20; o[2] = 20; }
            float dx = x - 46.5f, dy = y - 46.5f;
            if (dx * dx + dy * dy < 100) o[3] = 0;
        }
    char p[512];
    snprintf(p, sizeof p, "%s/import_tex.png", dir);
    if (!png_write(p, S, S, 4, px)) { fprintf(stderr, "cannot write %s\n", p); exit(1); }
}

static void write_obj(const char *dir) {
    put(dir, "import_test.mtl",
        "newmtl red\nKd 0.8 0.12 0.1\nKs 0.3 0.3 0.3\nNs 80\n\n"
        "newmtl checker\nKd 1 1 1\nKs 0 0 0\nmap_Kd import_tex.png\n\n"
        "newmtl green\nKd 0.15 0.55 0.2\nKs 0.1 0.1 0.1\nNs 20\n");
    char obj[8192];
    int n = snprintf(obj, sizeof obj, "# a cube, a textured quad and a hexagonal column\nmtllib import_test.mtl\n");
    // the cube: x -1.3..-0.3, y 0..1, z -0.5..0.5, with normals, faces as quads
    n += snprintf(obj + n, sizeof obj - n,
                  "o cube\nv -1.3 0 -0.5\nv -0.3 0 -0.5\nv -0.3 1 -0.5\nv -1.3 1 -0.5\n"
                  "v -1.3 0 0.5\nv -0.3 0 0.5\nv -0.3 1 0.5\nv -1.3 1 0.5\n"
                  "vn 0 0 -1\nvn 0 0 1\nvn -1 0 0\nvn 1 0 0\nvn 0 1 0\nvn 0 -1 0\n"
                  "usemtl red\ns off\n"
                  "f 1//1 4//1 3//1 2//1\nf 5//2 6//2 7//2 8//2\nf 1//3 5//3 8//3 4//3\n"
                  "f 2//4 3//4 7//4 6//4\nf 4//5 8//5 7//5 3//5\nf 1//6 2//6 6//6 5//6\n");
    // the quad: x -0.1..1.1, y 0..1.2, z 0, facing +z (the model's front), with texture coordinates; negative indices
    n += snprintf(obj + n, sizeof obj - n,
                  "o quad\nv -0.1 0 0\nv 1.1 0 0\nv 1.1 1.2 0\nv -0.1 1.2 0\n"
                  "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 1\nusemtl checker\n"
                  "f -4/-4/-1 -3/-3/-1 -2/-2/-1 -1/-1/-1\n");
    // the column: a hexagonal prism without normals, its sides smoothed (s 1), its caps flat hexagons (fans)
    n += snprintf(obj + n, sizeof obj - n, "o column\nusemtl green\ns 1\n");
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 6; i++)
            n += snprintf(obj + n, sizeof obj - n, "v %.4f %.1f %.4f\n", 1.6f + 0.25f * cosf(i * TAU / 6), k * 0.8f,
                          0.25f * sinf(i * TAU / 6));
    for (int i = 0; i < 6; i++) {
        int a = i, b = (i + 1) % 6;      // (indices from the end: the column's 12 vertices are the last)
        n += snprintf(obj + n, sizeof obj - n, "f %d %d %d %d\n", a - 12, a + 6 - 12, b + 6 - 12, b - 12);
    }
    n += snprintf(obj + n, sizeof obj - n, "s off\nf -1 -2 -3 -4 -5 -6\nf -12 -11 -10 -9 -8 -7\n");
    put(dir, "import_test.obj", obj);
}

static void b64(const unsigned char *b, int n, char *out) {
    static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int k = 0;
    for (int i = 0; i < n; i += 3) {
        unsigned v = b[i] << 16 | (i + 1 < n ? b[i + 1] << 8 : 0) | (i + 2 < n ? b[i + 2] : 0);
        out[k++] = A[v >> 18 & 63]; out[k++] = A[v >> 12 & 63];
        out[k++] = i + 1 < n ? A[v >> 6 & 63] : '=';
        out[k++] = i + 2 < n ? A[v & 63] : '=';
    }
    out[k] = 0;
}

// a glTF: a parent node (translated, scaled) with two children: an orange triangle (indexed) turned 15 degrees about
// z, and a blue one beside it (not indexed, the same positions); no normals (flat ones are made)
static void write_gltf(const char *dir) {
    float pos[9] = {0, 0, 0, 1, 0, 0, 0.5f, 1, 0};
    uint16_t idx[4] = {0, 1, 2, 0};
    unsigned char buf[44];
    memcpy(buf, pos, 36);
    memcpy(buf + 36, idx, 8);
    char enc[80];
    b64(buf, 44, enc);
    char g[4096];
    float a = 15 * PI / 180;
    snprintf(g, sizeof g,
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\n"
             "\"nodes\":[{\"children\":[1,2],\"translation\":[5,1,0],\"scale\":[2,2,2]},\n"
             "  {\"mesh\":0,\"rotation\":[0,0,%.6f,%.6f]},{\"mesh\":1,\"translation\":[1.3,0,0]}],\n"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":0}]},\n"
             "  {\"primitives\":[{\"attributes\":{\"POSITION\":0},\"material\":1}]}],\n"
             "\"materials\":[{\"name\":\"orange\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[1,0.35,0.05,1],"
             "\"metallicFactor\":0,\"roughnessFactor\":0.5}},\n"
             "  {\"name\":\"blue\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.1,0.25,0.9,1],"
             "\"metallicFactor\":0,\"roughnessFactor\":0.3}}],\n"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
             "\"min\":[0,0,0],\"max\":[1,1,0]},\n"
             "  {\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],\n"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}],\n"
             "\"buffers\":[{\"byteLength\":44,\"uri\":\"data:application/octet-stream;base64,%s\"}]}\n",
             sinf(a / 2), cosf(a / 2), enc);
    put(dir, "import_test.gltf", g);
}

// a glTF made only to check what its materials become: glass (KHR_materials_transmission, KHR_materials_ior) and a
// glow (emissiveFactor, KHR_materials_emissive_strength), on two triangles with normals, one under a mirrored node
static void write_gltf_mats(const char *dir) {
    float d[18] = {0, 0, 0, 1, 0, 0, 0.5f, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1};    // positions, then normals (+z)
    char enc[200];
    b64((const unsigned char *)d, 72, enc);
    char g[4096];
    snprintf(g, sizeof g,
             "{\"asset\":{\"version\":\"2.0\"},\"scenes\":[{\"nodes\":[0,1]}],\n"
             "\"nodes\":[{\"mesh\":0},{\"mesh\":1,\"scale\":[-1,1,1],\"translation\":[3,0,0]}],\n"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1},\"material\":0}]},\n"
             "  {\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1},\"material\":1}]}],\n"
             "\"materials\":[{\"name\":\"glass\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.9,1,0.95,1],"
             "\"metallicFactor\":0,\"roughnessFactor\":0},\"extensions\":{\"KHR_materials_transmission\":"
             "{\"transmissionFactor\":1},\"KHR_materials_ior\":{\"ior\":1.33}}},\n"
             "  {\"name\":\"glow\",\"emissiveFactor\":[1,0.5,0.25],\"extensions\":{\"KHR_materials_emissive_strength\":"
             "{\"emissiveStrength\":2}}}],\n"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":0,\"byteOffset\":36,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],\n"
             "\"bufferViews\":[{\"buffer\":0,\"byteLength\":72}],\n"
             "\"buffers\":[{\"byteLength\":72,\"uri\":\"data:application/octet-stream;base64,%s\"}]}\n", enc);
    put(dir, "import_mats.gltf", g);
}

// a glTF made to check the maps: a unit quad facing +z (u along +x, the image's top at the top) with a normal map
// (image 0) that leans every normal toward one side, as an embedded PNG; and a triangle with vertex colours
static void write_gltf_maps(const char *dir, const char *name, int nr, int ng, int nb) {
    unsigned char px[16];
    for (int i = 0; i < 4; i++) { px[i * 4] = (unsigned char)nr; px[i * 4 + 1] = (unsigned char)ng; px[i * 4 + 2] = (unsigned char)nb; px[i * 4 + 3] = 255; }
    char p[600];
    snprintf(p, sizeof p, "%s/import_nmap.png", dir);
    png_write(p, 2, 2, 4, px);
    FILE *f = fopen(p, "rb");
    unsigned char png[512];
    int np = f ? (int)fread(png, 1, sizeof png, f) : 0;
    if (f) fclose(f);
    char png64[800];
    b64(png, np, png64);
    // positions (4), normals (4), texcoords (4), indices (6); then a triangle's positions (3) and colours (3)
    float d[4 * 3 + 4 * 3 + 4 * 2] = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0,  0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1,
                                      0, 1, 1, 1, 1, 0, 0, 0};
    uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
    float tri[9] = {2, 0, 0, 3, 0, 0, 2.5f, 1, 0}, col[9] = {1, 0, 0, 1, 0, 0, 1, 0, 0};
    unsigned char buf[112 + 12 + 72];
    memcpy(buf, d, 112); memcpy(buf + 112, idx, 12); memcpy(buf + 124, tri, 36); memcpy(buf + 160, col, 36);
    char enc[400];
    b64(buf, sizeof buf, enc);
    char g[4096];
    snprintf(g, sizeof g,
             "{\"asset\":{\"version\":\"2.0\"},\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{\"mesh\":0},{\"mesh\":1}],\n"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2},\"indices\":3,"
             "\"material\":0}]},{\"primitives\":[{\"attributes\":{\"POSITION\":4,\"COLOR_0\":5},\"material\":1}]}],\n"
             "\"materials\":[{\"name\":\"bent\",\"normalTexture\":{\"index\":0},\"pbrMetallicRoughness\":{\"metallicFactor\":0}},"
             "{\"name\":\"white\",\"pbrMetallicRoughness\":{\"metallicFactor\":0}}],\n"
             "\"textures\":[{\"source\":0}],\"images\":[{\"uri\":\"data:image/png;base64,%s\"}],\n"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"},"
             "{\"bufferView\":0,\"byteOffset\":48,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"},"
             "{\"bufferView\":0,\"byteOffset\":96,\"componentType\":5126,\"count\":4,\"type\":\"VEC2\"},"
             "{\"bufferView\":1,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"},"
             "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":2,\"byteOffset\":36,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],\n"
             "\"bufferViews\":[{\"buffer\":0,\"byteLength\":112},{\"buffer\":0,\"byteOffset\":112,\"byteLength\":12},"
             "{\"buffer\":0,\"byteOffset\":124,\"byteLength\":72}],\n"
             "\"buffers\":[{\"byteLength\":%d,\"uri\":\"data:application/octet-stream;base64,%s\"}]}\n",
             png64, (int)sizeof buf, enc);
    put(dir, name, g);
}

// what the material gives at the middle of triangle t (as the renderer would ask)
static void shade_tri(int t, Bsdf *b) {
    const int *q = SC.tri + t * 3;
    const Vert *a = &SC.vert[q[0]], *v1 = &SC.vert[q[1]], *v2 = &SC.vert[q[2]];
    ShadeIn in;
    memset(&in, 0, sizeof in);
    in.tri = t; in.bu = in.bv = 1 / 3.0f;
    in.pc = in.pl = scl(add(add(a->p, v1->p), v2->p), 1 / 3.0f);
    in.nc = in.ngc = norm(add(add(a->n, v1->n), v2->n));
    in.u = (a->u + v1->u + v2->u) / 3; in.v = (a->v + v1->v + v2->v) / 3;
    in.obj = SC.tobj[t];
    mat_eval(&SC.mat[SC.tmat[t]], &in, b);
}

static int near(float a, float b) { return fabsf(a - b) < 1e-3f * fmaxf(1, fabsf(b)); }
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "CHECK FAILED line %d: %s\n", __LINE__, #c); fails++; } } while (0)

// what the importer promises, checked on the scene's arrays; the geometry is taken out again after
static int contract_checks(const char *dir) {
    int fails = 0, nt = SC.nt, nv = SC.nv, no = SC.nobj;
    char p[600], err[300];
    snprintf(p, sizeof p, "%s/import_test.obj", dir);
    // the file's own units: x -1.3..1.85, y 0..1.2, z -0.5..0.5; centred on x/z at the base, lowest point on it
    int n = import_model(p, v3(2, 0.5f, 20), 0, 0, -1, err, sizeof err);
    Object *o = &SC.obj[SC.nobj - 1];
    CHECK(n == 34);
    CHECK(near(o->bmax.x - o->bmin.x, 3.15f) && near(o->bmax.y - o->bmin.y, 1.2f) && near(o->bmax.z - o->bmin.z, 1));
    CHECK(near(o->bmin.y, 0.5f) && near((o->bmin.x + o->bmax.x) / 2, 2) && near((o->bmin.z + o->bmax.z) / 2, 20));
    CHECK(!strcmp(o->name, "import_test"));
    // sized: the largest side becomes size; a quarter turn puts the long side along z
    n = import_model(p, v3(0, 0, 20), 2, PI / 2, -1, err, sizeof err);
    o = &SC.obj[SC.nobj - 1];
    CHECK(near(o->bmax.z - o->bmin.z, 2) && near(o->bmax.x - o->bmin.x, 2 / 3.15f));
    // the front faces the viewer: the quad (+z in the file) has normals toward -z, and the cube (-x in the file) is
    // on the left
    int quad = 0, left = 0;
    n = import_model(p, v3(0, 0, 20), 0, 0, -1, err, sizeof err);
    o = &SC.obj[SC.nobj - 1];
    for (int t = o->t0; t < o->t1; t++) {
        const Material *m = &SC.mat[SC.tmat[t]];
        V3 nn = SC.vert[SC.tri[t * 3]].n, pp = SC.vert[SC.tri[t * 3]].p;
        if (m->pat == PAT_IMAGE) quad += nn.z < -0.99f;
        if (m->color.x > 0.5f && m->color.y < 0.2f && m->pat == PAT_PLAIN) left += pp.x < 0;
    }
    CHECK(quad == 2 && left == 12);
    // materials: glass and glow; the mirrored node's normals still face out (+z in the file: -z here)
    snprintf(p, sizeof p, "%s/import_mats.gltf", dir);
    n = import_model(p, v3(0, 0, 20), 1, 0, -1, err, sizeof err);
    o = &SC.obj[SC.nobj - 1];
    CHECK(n == 2);
    for (int t = o->t0; t < o->t1; t++) {
        const Material *m = &SC.mat[SC.tmat[t]];
        V3 nn = SC.vert[SC.tri[t * 3]].n;
        CHECK(nn.z < -0.99f);
        if (m->transmit > 0) CHECK(m->transmit == 1 && near(m->ior, 1.33f) && m->pat == PAT_GLASS);
        else CHECK(maxc(m->emit) > 0 && near(m->emit.x, 2 * m->emit.y));
    }
    // a material forced on all of it
    int gold = mat_find("gold");
    snprintf(p, sizeof p, "%s/import_test.gltf", dir);
    n = import_model(p, v3(0, 0, 20), 1, 0, gold, err, sizeof err);
    o = &SC.obj[SC.nobj - 1];
    for (int t = o->t0; t < o->t1; t++) CHECK(SC.tmat[t] == gold);
    // a JPEG (which png.c cannot decode): left out with a warning, half the diffuse colour standing in
    put(dir, "import_jpeg.jpg", "\xff\xd8\xff\xe0 not really a JPEG");
    put(dir, "import_jpeg.mtl", "newmtl photo\nKd 0.6 0.4 0.2\nmap_Kd -s 1 1 1 import_jpeg.jpg\n");
    put(dir, "import_jpeg.obj", "mtllib import_jpeg.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nusemtl photo\nf 1/1 2/1 3/1\n");
    snprintf(p, sizeof p, "%s/import_jpeg.obj", dir);
    n = import_model(p, v3(0, 0, 20), 1, 0, -1, err, sizeof err);
    o = &SC.obj[SC.nobj - 1];
    CHECK(n == 1 && SC.mat[SC.tmat[o->t0]].pat == PAT_PLAIN && near(SC.mat[SC.tmat[o->t0]].color.x, 0.3f));
    // a texture: bilinear between texels, wrapping
    unsigned char px[8] = {0, 0, 0, 255, 255, 255, 255, 0};
    int tx = tex_add(px, 2, 1);
    float a;
    V3 c = tex_sample(tx, 0.5f, 0.5f, &a);                 // halfway between the texel centres
    CHECK(near(c.x, 0.5f) && near(a, 0.5f));
    c = tex_sample(tx, 1.25f, 0, &a);                      // = 0.25: the first texel's centre
    CHECK(near(c.x, 0) && near(a, 1));
    // texture views: a transform (twice as many repeats), clamped and mirrored edges, data read without sRGB
    unsigned char g4[16] = {0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255};   // 4 x 1: 0 255 0 255
    int t4 = tex_add(g4, 4, 1);
    float twice[6] = {2, 0, 0, 0, 1, 0};
    c = tex_sample(tex_view(t4, twice, 0, 0, TEX_NEAREST), 0.3f, 0, 0);    // u 0.6: texel 2
    CHECK(near(c.x, 0));
    c = tex_sample(tex_view(t4, 0, 1, 1, TEX_NEAREST), 1.4f, 0, 0);        // clamped: the last texel
    CHECK(near(c.x, 1));
    c = tex_sample(tex_view(t4, 0, 2, 2, TEX_NEAREST), 1.1f, 0, 0);        // mirrored: 0.9, the last texel
    CHECK(near(c.x, 1));
    unsigned char mid[4] = {128, 128, 128, 255};
    c = tex_sample(tex_view(tex_add(mid, 1, 1), 0, 0, 0, TEX_LINEAR), 0, 0, 0);
    CHECK(near(c.x, 128 / 255.0f));
    // normal maps: a texel leaning +x leans the normal to the model's right (+x here too); one leaning +y (up the
    // image) leans it up; the model faces the eye (-z here)
    for (int k = 0; k < 2; k++) {
        write_gltf_maps(dir, k ? "import_maps_y.gltf" : "import_maps_x.gltf", k ? 128 : 255, k ? 255 : 128, 128);
        snprintf(p, sizeof p, "%s/import_maps_%c.gltf", dir, k ? 'y' : 'x');
        n = import_model(p, v3(0, 0, 20), 1, 0, -1, err, sizeof err);
        o = &SC.obj[SC.nobj - 1];
        CHECK(n == 3);
        Bsdf b;
        shade_tri(o->t0, &b);
        CHECK(SC.mat[SC.tmat[o->t0]].tex_n >= 0);
        if (k == 0) CHECK(b.n.x > 0.9f && fabsf(b.n.y) < 0.2f);
        else CHECK(b.n.y > 0.9f && fabsf(b.n.x) < 0.2f);
        CHECK(b.n.z < 0);
        // vertex colours: the white material tinted red
        shade_tri(o->t0 + 2, &b);
        CHECK(SC.mat[SC.tmat[o->t0 + 2]].vcolor && b.albedo.x > 0.3f && b.albedo.y < 0.1f * b.albedo.x);
    }
    SC.nt = nt; SC.nv = nv; SC.nobj = no;                  // (taken out again)
    fprintf(stderr, "%s  contract checks\n", fails ? "FAILED" : "ok    ");
    return fails;
}

static int place(const char *path, float x, float z, float size, float rot, int over) {
    char err[300];
    int n = import_model(path, v3(x, terrain_h(x, z), z), size, rot, over, err, sizeof err);
    if (n < 0) fprintf(stderr, "FAILED %s: %s\n", path, err);
    else fprintf(stderr, "ok     %s\n", err);
    return n;
}

int main(int argc, char **argv) {
    int W = argc > 1 ? atoi(argv[1]) : 640, H = argc > 2 ? atoi(argv[2]) : 360, spp = argc > 3 ? atoi(argv[3]) : 8;
    const char *dir = argc > 5 ? argv[5] : WORK, *samples = argc > 6 ? argv[6] : 0;
    char out[512];
    snprintf(out, sizeof out, "%s/%s", dir, argc > 4 ? argv[4] : "import_test");
    mkdir(dir, 0755);
    write_texture(dir);
    write_obj(dir);
    write_gltf(dir);
    write_gltf_mats(dir);

    scene_init();
    SC.st.W = W; SC.st.H = H;
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.4f);
    SC.sky.sun_dir = norm(v3(-0.35f, 0.45f, 1));
    sky_setup();
    asset_ground(3, 200, mat_find("meadow"), 0);
    int fails = contract_checks(dir);
    char p[600];
    snprintf(p, sizeof p, "%s/import_test.obj", dir);
    fails += place(p, 0, 7, 0.55f, 0, -1) < 0;
    snprintf(p, sizeof p, "%s/import_test.gltf", dir);
    fails += place(p, -0.15f * period_m(9.5f), 9.5f, 0.5f, 0, -1) < 0;
    if (samples) {
        // (the Khronos glTF-Sample-Assets models, if they are there)
        struct { const char *f; float xs, z, size, rot; int gold; } S[] = {
            {"Duck_glTF-Binary/Duck.glb", -0.05f, 11, 0.75f, 0.5f, 0},
            {"BoxTextured_glTF-Binary/BoxTextured.glb", 0.45f, 12.5f, 0.55f, 0.6f, 0},
            {"BoxTextured_glTF/BoxTextured.gltf", 0.5f, 8.2f, 0.3f, -0.4f, 0},
            {"Box_glTF-Binary/Box.glb", 0.3f, 14, 0.5f, 0.3f, 1},
        };
        for (int i = 0; i < 4; i++) {
            snprintf(p, sizeof p, "%s/%s", samples, S[i].f);
            FILE *f = fopen(p, "rb");
            if (!f) { fprintf(stderr, "skip   %s (not there)\n", p); continue; }
            fclose(f);
            fails += place(p, S[i].xs * period_m(S[i].z), S[i].z, S[i].size, S[i].rot, S[i].gold ? mat_find("gold") : -1) < 0;
        }
    }
    // failures that must be reported, not crash
    char err[300];
    if (import_model("/nonexistent/model.glb", v3(0, 0, 10), 1, 0, -1, err, sizeof err) != -1) fails++;
    fprintf(stderr, "ok     (expected failure) %s\n", err);
    if (import_model("model.fbx", v3(0, 0, 10), 1, 0, -1, err, sizeof err) != -1) fails++;
    fprintf(stderr, "ok     (expected failure) %s\n", err);

    scene_finish();
    fprintf(stderr, "%d triangles, %d objects, %d materials\n", SC.nt, SC.nobj, SC.nmat);
    size_t n = (size_t)W * H;
    Frame fr = {malloc(n * 12), malloc(n * 4), malloc(n * 12), malloc(n * 12), malloc(n * 12), malloc(n * 4)};
    render(&fr, spp, 1);
    post_twins(&fr);
    unsigned char *px = malloc(n * 3);
    post_finish(&fr, px);
    snprintf(p, sizeof p, "%s.png", out);
    png_write(p, W, H, 3, px);
    fprintf(stderr, "wrote %s\n", p);
    snprintf(p, sizeof p, "%s_depth.png", out);
    depth_png(p, &fr);
    return fails ? 1 : 0;
}
