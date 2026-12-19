// materials.c - procedural materials: every surface is a pattern of the canonical point, so each repeat and both eyes
// see the same texture, and every one carries detail for the eyes to fuse on.  A pattern gives a colour, a roughness
// and a relief (a height whose slope bends the shading normal).  Joined surfaces (the ground, walls that run across
// the repeat) use coordinates that are periodic in the copy coordinate, blended between two cell counts so that the
// texture keeps its size at every depth without a seam.
#include "sm.h"

static __thread float UV_PIX = -100;     // (image textures) log2 of a pixel's size in uv at the point being shaded

static inline V3 srgb(float r, float g, float b) { return v3(powf(r, 2.2f), powf(g, 2.2f), powf(b, 2.2f)); }
static inline V3 hexc(uint32_t h) { return srgb(((h >> 16) & 255) / 255.f, ((h >> 8) & 255) / 255.f, (h & 255) / 255.f); }

Material mat_default(void) {
    Material m;
    memset(&m, 0, sizeof m);
    snprintf(m.name, sizeof m.name, "default");
    m.pat = PAT_STONE;
    m.color = hexc(0x9a948a); m.color2 = hexc(0x6f6a62); m.color3 = hexc(0x4f6b3a);
    m.rough = 0.8f; m.ior = 1.5f; m.bump = 1; m.scale = 0.3f; m.detail = 1;
    m.tex = m.tex_n = m.tex_mr = m.tex_e = m.tex_ao = -1;
    m.nscale = 1; m.opacity = 1;
    return m;
}

int mat_add(const Material *m) {
    if (SC.nmat == SC.cmat) { SC.cmat = SC.cmat ? SC.cmat * 2 : 64; SC.mat = realloc(SC.mat, sizeof(Material) * SC.cmat); }
    SC.mat[SC.nmat] = *m;
    return SC.nmat++;
}

// ------------------------------------------------------------------------------------------------------ presets
typedef struct { const char *name; int pat; uint32_t c1, c2, c3; float rough, metal, bump, scale, transl, sheen, moss; } Preset;
static const Preset PRE[] = {
    {"stone", PAT_STONE, 0x8e897f, 0x6b665d, 0x55703a, 0.85f, 0, 1, 0.4f, 0, 0, 0.2f},
    {"rock", PAT_ROCK, 0x7d776d, 0x4f4a43, 0x5d7a3c, 0.9f, 0, 1.4f, 1.2f, 0, 0, 0.35f},
    {"granite", PAT_ROCK, 0x9b968f, 0x6a6560, 0x627d44, 0.8f, 0, 1, 0.8f, 0, 0, 0.15f},
    {"cobble", PAT_COBBLE, 0x8a8478, 0x5d5850, 0x4d6e2f, 0.85f, 0, 1.6f, 0.35f, 0, 0, 0.5f},
    {"mossy stone", PAT_COBBLE, 0x6f7368, 0x4a4d45, 0x4f7a2a, 0.85f, 0, 1.6f, 0.45f, 0, 0.3f, 0.9f},
    {"brick", PAT_BRICK, 0x8c4a32, 0xb8ad98, 0x4d6e2f, 0.85f, 0, 1, 0.22f, 0, 0, 0.1f},
    {"plaster", PAT_PLASTER, 0xd9cdb4, 0xa89a80, 0x6d7a4a, 0.9f, 0, 0.6f, 0.8f, 0, 0, 0.05f},
    {"wood", PAT_WOOD, 0x8a5a33, 0x5a3820, 0x4d6e2f, 0.7f, 0, 0.6f, 0.25f, 0, 0, 0},
    {"planks", PAT_PLANK, 0x8d6a45, 0x5c4129, 0x4d6e2f, 0.75f, 0, 1, 0.18f, 0, 0, 0.1f},
    {"bark", PAT_BARK, 0x5e4b3c, 0x2f241c, 0x55703a, 0.9f, 0, 2, 0.25f, 0, 0, 0.25f},
    {"birch bark", PAT_BARK, 0xd8d2c4, 0x2c2622, 0x7d8a5a, 0.8f, 0, 0.8f, 0.3f, 0, 0, 0.05f},
    {"leaves", PAT_LEAF, 0x4e7a2a, 0x2f5a1a, 0x8a9a2a, 0.55f, 0, 0.3f, 1, 0.45f, 0, 0},
    {"autumn leaves", PAT_LEAF, 0xc8671e, 0x9a2e12, 0xd9a326, 0.55f, 0, 0.3f, 1, 0.45f, 0, 0},
    {"needles", PAT_NEEDLE, 0x2f4f25, 0x1c3418, 0x4d6a2a, 0.6f, 0, 0.2f, 1, 0.3f, 0, 0},
    {"grass", PAT_GRASS, 0x5f8f2f, 0x2c4f17, 0xb0a34f, 0.6f, 0, 0.2f, 1, 0.35f, 0.2f, 0},
    {"dry grass", PAT_GRASS, 0xb59c55, 0x6b5a2a, 0xd8c88a, 0.6f, 0, 0.2f, 1, 0.3f, 0.2f, 0},
    {"meadow", PAT_GROUND, 0x55802c, 0x6b5636, 0x8c8a3a, 0.9f, 0, 1, 0.5f, 0, 0.3f, 0},
    {"ground", PAT_GROUND, 0x5a7230, 0x6b5636, 0x7d7044, 0.9f, 0, 1, 0.5f, 0, 0.3f, 0},
    {"dirt", PAT_GROUND, 0x6b5333, 0x4f3c26, 0x7a6a4a, 0.95f, 0, 1, 0.3f, 0, 0, 0},
    {"forest floor", PAT_GROUND, 0x4b4426, 0x3d2c1a, 0x55702c, 0.9f, 0, 1.2f, 0.4f, 0, 0.2f, 0},
    {"path", PAT_DIRTPATH, 0x9a8466, 0x6e5a40, 0x7d7a5a, 0.9f, 0, 1, 0.25f, 0, 0, 0},
    {"sand", PAT_SAND, 0xd6c29a, 0xb09a72, 0xe0d2b0, 0.9f, 0, 0.6f, 0.2f, 0, 0, 0},
    {"snow", PAT_SNOW, 0xf2f4f8, 0xc8d2e4, 0xffffff, 0.6f, 0, 0.6f, 0.6f, 0.1f, 0.2f, 0},
    {"ice", PAT_PLAIN, 0xbfe0f0, 0x8ab8d0, 0xffffff, 0.1f, 0, 0.3f, 0.5f, 0, 0, 0},
    {"moss", PAT_MOSS, 0x5a7d27, 0x324d16, 0x8a9a3a, 0.9f, 0, 1.4f, 0.12f, 0.1f, 0.6f, 0},
    {"roof tiles", PAT_ROOF, 0x8a3e2a, 0x5a2a1e, 0x4d6e2f, 0.7f, 0, 1.5f, 0.25f, 0, 0, 0.25f},
    {"blue roof", PAT_ROOF, 0x3d4f80, 0x283658, 0x4d6e2f, 0.6f, 0, 1.5f, 0.25f, 0, 0, 0.2f},
    {"slate", PAT_ROOF, 0x4a4f58, 0x33373e, 0x4d6e2f, 0.6f, 0, 1.3f, 0.22f, 0, 0, 0.25f},
    {"thatch", PAT_THATCH, 0xb08a4a, 0x6e5228, 0x6b7a3a, 0.9f, 0, 2, 0.3f, 0, 0.3f, 0.1f},
    {"window", PAT_WINDOW, 0x2a2018, 0xffb050, 0x1a1a1a, 0.2f, 0, 0.5f, 1, 0, 0, 0},
    {"dark window", PAT_WINDOW, 0x2a2018, 0x101820, 0x1a1a1a, 0.15f, 0, 0.5f, 1, 0, 0, 0},
    {"metal", PAT_METAL, 0xa8a8a8, 0x808080, 0x606060, 0.35f, 1, 0.3f, 0.3f, 0, 0, 0},
    {"iron", PAT_METAL, 0x3a3836, 0x2a2826, 0x6b4a30, 0.55f, 1, 0.5f, 0.2f, 0, 0, 0},
    {"gold", PAT_METAL, 0xffcf70, 0xd4a040, 0xffe0a0, 0.25f, 1, 0.2f, 0.3f, 0, 0, 0},
    {"copper", PAT_METAL, 0xf0a070, 0xc07050, 0x5a9a80, 0.3f, 1, 0.3f, 0.3f, 0, 0, 0},
    {"bronze", PAT_METAL, 0xc89a5a, 0x8a6a3a, 0x5a8a70, 0.35f, 1, 0.3f, 0.3f, 0, 0, 0},
    {"silver", PAT_METAL, 0xf4f4f4, 0xd0d0d0, 0xffffff, 0.15f, 1, 0.1f, 0.3f, 0, 0, 0},
    {"chrome", PAT_METAL, 0xffffff, 0xf0f0f0, 0xffffff, 0.04f, 1, 0, 0.3f, 0, 0, 0},
    {"glass", PAT_GLASS, 0xffffff, 0xffffff, 0xffffff, 0, 0, 0, 1, 0, 0, 0},
    {"crystal", PAT_GLASS, 0xdff0ff, 0xffffff, 0xffffff, 0, 0, 0, 1, 0, 0, 0},
    {"lily pad", PAT_WATERLILY, 0x4a7a2a, 0x2d5218, 0x8a6a3a, 0.4f, 0, 0.5f, 1, 0.1f, 0, 0},
    {"petals", PAT_PETAL, 0xf2f0ea, 0xf0d040, 0xe8c0d0, 0.6f, 0, 0.1f, 1, 0.4f, 0.2f, 0},
    {"pink petals", PAT_PETAL, 0xf0a0c0, 0xf0d040, 0xffd0e0, 0.6f, 0, 0.1f, 1, 0.4f, 0.2f, 0},
    {"yellow petals", PAT_PETAL, 0xf5cf3a, 0xc07a1a, 0xffe080, 0.6f, 0, 0.1f, 1, 0.4f, 0.2f, 0},
    {"red petals", PAT_PETAL, 0xc8202a, 0x2a1a10, 0xff6040, 0.6f, 0, 0.1f, 1, 0.4f, 0.2f, 0},
    {"blue petals", PAT_PETAL, 0x5a78d8, 0xf0e060, 0x90b0ff, 0.6f, 0, 0.1f, 1, 0.4f, 0.2f, 0},
    {"backdrop", PAT_ROCK, 0x8a857c, 0x4b5058, 0x4b5058, 0.95f, 0, 0.25f, 0.8f, 0, 0, 0},
    {"paper", PAT_PAPER, 0xf0e2c0, 0xd8c098, 0xffffff, 0.8f, 0, 0.2f, 0.2f, 0.6f, 0, 0},
    {"lantern", PAT_PAPER, 0xffd8a0, 0xff9a40, 0xffffff, 0.8f, 0, 0.1f, 0.2f, 0.6f, 0, 0},
    {"flame", PAT_FLAME, 0xffb050, 0xff7020, 0xffe0a0, 1, 0, 0, 1, 0, 0, 0},
    {"glow", PAT_FLAME, 0xffd8a0, 0xffb060, 0xffffff, 1, 0, 0, 1, 0, 0, 0},
    {"mountain", PAT_MOUNTAIN, 0x7a7670, 0x5a5550, 0xf4f6fa, 0.9f, 0, 1, 40, 0, 0, 0},
    {"cloth", PAT_PLAIN, 0x8a3a3a, 0x6a2a2a, 0xffffff, 0.9f, 0, 0.3f, 0.05f, 0.2f, 0.5f, 0},
    {"plastic", PAT_PLAIN, 0xd04040, 0xb03030, 0xffffff, 0.35f, 0, 0.1f, 0.2f, 0, 0, 0},
    {"ceramic", PAT_PLAIN, 0xf2eee4, 0xd8d0c0, 0xffffff, 0.15f, 0, 0.1f, 0.2f, 0, 0, 0},
    {"marble", PAT_STONE, 0xece8e0, 0xb0aaa0, 0x9a9a8a, 0.25f, 0, 0.2f, 0.3f, 0.05f, 0, 0},
    {"matte", PAT_PLAIN, 0xb0aca4, 0x8a8680, 0xffffff, 0.9f, 0, 0.3f, 0.2f, 0, 0, 0},
    {"fur", PAT_FUR, 0x8a6a4a, 0x4a3a2a, 0xd0c0a0, 0.9f, 0, 0.5f, 0.05f, 0.1f, 0.8f, 0},
    {"white fur", PAT_FUR, 0xe8e4dc, 0xb0aaa0, 0xffffff, 0.9f, 0, 0.5f, 0.05f, 0.2f, 0.8f, 0},
};
#define NPRE ((int)(sizeof PRE / sizeof PRE[0]))

static int ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a == '_' || *a == '-' ? ' ' : (*a | 32), y = *b == '_' || *b == '-' ? ' ' : (*b | 32);
        if (x != y) return 0;
    }
    return !*a && !*b;
}

static Material from_preset(const Preset *p) {
    Material m = mat_default();
    snprintf(m.name, sizeof m.name, "%s", p->name);
    m.pat = p->pat;
    m.color = hexc(p->c1); m.color2 = hexc(p->c2); m.color3 = hexc(p->c3);
    m.rough = p->rough; m.metal = p->metal; m.bump = p->bump; m.scale = p->scale;
    m.translucent = p->transl; m.sheen = p->sheen; m.moss = p->moss;
    if (p->pat == PAT_GLASS) { m.transmit = 1; m.ior = 1.5f; m.color = hexc(p->c1); }
    if (p->pat == PAT_LEAF || p->pat == PAT_NEEDLE || p->pat == PAT_PETAL) m.alpha = 0;   // set by the asset (cards)
    if (p->pat == PAT_FLAME) m.emit = scl(m.color, 30);
    m.detail = 1;
    return m;
}

int mat_find(const char *name) {
    for (int i = 0; i < SC.nmat; i++) if (ieq(SC.mat[i].name, name)) return i;
    for (int i = 0; i < NPRE; i++)
        if (ieq(PRE[i].name, name)) { Material m = from_preset(&PRE[i]); return mat_add(&m); }
    return -1;
}

static int edit(const char *a, const char *b) {
    int la = (int)strlen(a), lb = (int)strlen(b), d[40][40];
    if (la > 38 || lb > 38) return 99;
    for (int i = 0; i <= la; i++) d[i][0] = i;
    for (int j = 0; j <= lb; j++) d[0][j] = j;
    for (int i = 1; i <= la; i++)
        for (int j = 1; j <= lb; j++) {
            int c = (a[i - 1] | 32) != (b[j - 1] | 32);
            int v = d[i - 1][j] + 1;
            if (d[i][j - 1] + 1 < v) v = d[i][j - 1] + 1;
            if (d[i - 1][j - 1] + c < v) v = d[i - 1][j - 1] + c;
            d[i][j] = v;
        }
    return d[la][lb];
}
const char *mat_suggest(const char *name) {
    int best = 99;
    const char *b = 0;
    for (int i = 0; i < NPRE; i++) { int e = edit(name, PRE[i].name); if (e < best) { best = e; b = PRE[i].name; } }
    return best <= 3 ? b : 0;
}
const char *mat_preset_name(int i) { return i < NPRE ? PRE[i].name : 0; }

// ------------------------------------------------------------------------------------------------------ patterns
typedef struct { V3 col; float rough, h; } Pat;    // h: relief height (pattern units)

// Noise of p scaled by (sx, sy, sz).  On a periodic surface (px > 0) the x scale is rounded to a whole number and
// the period multiplied by it, so the pattern still joins its copies.
static inline V3 scale_p(V3 p, float sx, float sy, float sz, int px, int *po) {
    if (px > 0) { int k = (int)(sx + 0.5f); if (k < 1) k = 1; *po = px * k; return v3(p.x * k, p.y * sy, p.z * sz); }
    *po = 0;
    return v3(p.x * sx, p.y * sy, p.z * sz);
}
static inline float Nz(V3 p, float sx, float sy, float sz, int px) { int q; V3 a = scale_p(p, sx, sy, sz, px, &q); return noise3_px(a, q); }
static inline float Fz(V3 p, float sx, float sy, float sz, int o, int px) { int q; V3 a = scale_p(p, sx, sy, sz, px, &q); return fbm3_px(a, o, q); }
static inline float Rz(V3 p, float sx, float sy, float sz, int o, int px) { int q; V3 a = scale_p(p, sx, sy, sz, px, &q); return ridged3_px(a, o, q); }
static inline void Wz(V3 p, float sx, float sy, float sz, int px, float *f1, float *f2, uint32_t *id) { int q; V3 a = scale_p(p, sx, sy, sz, px, &q); worley3(a, q, f1, f2, id, 0); }
#define N1(p, s, px) Nz(p, s, s, s, px)
#define F1(p, s, o, px) Fz(p, s, s, s, o, px)

// the leaf silhouette on a card (u along the leaf, v across): 1 inside
static float leaf_shape(float u, float v) {
    // a cluster card holds several leaves; each leaf a pointed ellipse
    float best = 0;
    for (int i = 0; i < 5; i++) {
        float a = i * 1.2566f + 0.3f, cx = 0.5f + 0.27f * cosf(a), cy = 0.5f + 0.27f * sinf(a);
        float du = u - cx, dv = v - cy;
        float ca = cosf(a + 0.6f), sa = sinf(a + 0.6f);
        float lu = du * ca + dv * sa, lv = -du * sa + dv * ca;
        float t = lu / 0.2f;
        if (fabsf(t) > 1) continue;
        float w = 0.095f * (1 - t * t) * (1 + 0.3f * t);
        if (fabsf(lv) < w) best = 1;
    }
    float du = u - 0.5f, dv = v - 0.5f;
    if (du * du + dv * dv < 0.03f) best = 1;
    return best;
}

float mat_alpha(const Material *m, float u, float v, V3 pc) {
    (void)pc;
    if (m->alpha <= 0) return 1;
    if (m->pat == PAT_LEAF) return leaf_shape(u, v);
    if (m->pat == PAT_NEEDLE) {
        // needle fans: thin strokes from a stem along u
        float s = fabsf(fractf(u * 9 + v * 0.0f) - 0.5f);
        float side = fabsf(v - 0.5f);
        float stroke = fabsf(fractf((u * 9 + side * 6)) - 0.5f) < 0.16f;
        (void)s;
        return (side < 0.45f * (1 - u * 0.5f) && stroke) || side < 0.03f ? 1 : 0;
    }
    if (m->pat == PAT_PETAL) {
        float du = u - 0.5f, dv = v - 0.5f, r = sqrtf(du * du + dv * dv), a = atan2f(dv, du);
        float petals = 0.32f + 0.16f * fabsf(cosf(a * 3));
        return r < petals ? 1 : 0;
    }
    if (m->pat == PAT_IMAGE) {
        float a;
        tex_sample(m->tex, u, v, &a);
        a *= m->opacity;
        if (m->cutoff >= 0) return a >= (m->cutoff > 0 ? m->cutoff : 0.5f) ? 1 : 0;
        // coverage (a glTF BLEND): kept where a hash of the point falls below it, so that on average that share of
        // the light is stopped.  The hash is of the point's height, depth and texture place, which all its copies
        // share (pc.x is the copy's), and its cells (half a millimetre) are finer than a pixel, so samples average it.
        if (a > 0.97f) return 1;
        if (a < 0.03f) return 0;
        uint32_t h = hash3i((int)floorf(pc.y * 2000), (int)floorf(pc.z * 2000),
                            (int)floorf(u * 4096) * 7919 + (int)floorf(v * 4096));
        return h01(h) < a ? 1 : 0;
    }
    return 1;
}

static void pattern(const Material *m, V3 p, int px, const ShadeIn *in, Pat *o) {
    V3 c1 = m->color, c2 = m->color2, c3 = m->color3;
    o->rough = m->rough;
    o->h = 0;
    switch (m->pat) {
    default:
    case PAT_PLAIN: {
        float n = F1(p, 1, 3, px);
        o->col = lerp3(c1, c2, sat(0.5f + 0.5f * n) * 0.35f * m->detail);
        o->h = n * 0.3f;
        break;
    }
    case PAT_FUR: {
        float n = Fz(p, 8, 2, 8, 3, px);
        o->col = lerp3(c1, c2, sat(0.5f + n));
        o->h = n * 0.2f;
        break;
    }
    case PAT_STONE: {
        float n = F1(p, 1, 5, px), s = N1(p, 9.3f, px);
        float veins = 1 - fabsf(Fz(add(p, v3(0, n * 1.4f, n * 1.4f)), 1, 0.7f, 0.7f, 4, px));
        o->col = lerp3(c1, c2, sat(0.5f + 0.7f * n));
        o->col = lerp3(o->col, c2, sq(sq(veins)) * 0.5f);
        o->col = scl(o->col, 0.92f + 0.12f * s);
        o->h = n * 0.5f + s * 0.05f;
        o->rough = m->rough * (0.85f + 0.3f * s);
        break;
    }
    case PAT_ROCK: {
        float r = Rz(p, 1, 1, 1, 6, px), n = F1(p, 2.1f, 4, px);
        float strata = 0.5f + 0.5f * sinf(p.y * 7 + n * 3);
        o->col = lerp3(c2, c1, sat(r * 1.2f));
        o->col = scl(o->col, 0.85f + 0.25f * strata);
        float lich = sstep(0.55f, 0.7f, F1(p, 3.7f, 3, px));
        o->col = lerp3(o->col, mul(c1, v3(1.15f, 1.12f, 0.9f)), lich * 0.5f);
        o->h = r * 0.9f + n * 0.25f;
        break;
    }
    case PAT_COBBLE: {
        float f1, f2;
        uint32_t id;
        Wz(p, 1, 1.45f, 1, px, &f1, &f2, &id);
        float edge = f2 - f1;
        float stone = sstep(0.04f, 0.22f, edge);
        float var = h01(id), var2 = h01(hash32(id + 9));
        V3 sc = lerp3(c1, c2, var);
        sc = scl(sc, 0.8f + 0.35f * var2);
        float n = F1(p, 4, 4, px);
        sc = scl(sc, 0.85f + 0.25f * n);
        V3 mortar = lerp3(scl(c2, 0.45f), c3, 0.6f);
        o->col = lerp3(mortar, sc, stone);
        o->h = sqrtf(stone) * 0.6f + n * 0.06f * stone;
        o->rough = mixf(1, m->rough, stone);
        break;
    }
    case PAT_BRICK: {
        float row = floorf(p.y * 4.2f);
        float x = p.x * 2 + (fmodf(row, 2) != 0 ? 0.5f : 0) + p.z * 2;
        float fx = fractf(x), fy = fractf(p.y * 4.2f);
        float mx = fminf(fx, 1 - fx) * 4, my = fminf(fy, 1 - fy) * 2;
        float b = sstep(0.06f, 0.14f, fminf(mx, my));
        uint32_t id = hash3i((int)floorf(x), (int)row, 7);
        float n = F1(p, 6, 3, px);
        V3 bc = scl(c1, 0.75f + 0.45f * h01(id) + 0.12f * n);
        o->col = lerp3(c2, bc, b);
        o->h = b * 0.4f + n * 0.05f;
        break;
    }
    case PAT_PLASTER: {
        float n = F1(p, 1, 5, px), s = F1(p, 0.35f, 3, px);
        o->col = lerp3(c1, c2, sat(0.3f + 0.6f * n) * 0.5f + sstep(0.2f, 0.7f, s) * 0.35f);
        float drip = sstep(0.4f, 0.9f, Fz(p, 3, 0.4f, 3, 3, px)) * sstep(0.6f, 0, p.y);
        o->col = lerp3(o->col, scl(c2, 0.6f), drip * 0.4f);
        o->h = n * 0.25f;
        break;
    }
    case PAT_WOOD: case PAT_PLANK: {
        float n = Fz(p, 3, 0.4f, 3, 4, px);
        float plank = 0;
        if (m->pat == PAT_PLANK) {
            float fx = fractf(p.x * 1.3f + p.z * 1.3f);
            plank = sstep(0.03f, 0.0f, fminf(fx, 1 - fx));
        }
        float rings = 0.5f + 0.5f * sinf((sqrtf(p.x * p.x + p.z * p.z) * 18 + n * 4));
        float grain = Fz(p, 40, 2, 40, 2, px);
        o->col = lerp3(c1, c2, sat(rings * 0.45f + grain * 0.3f + 0.2f));
        o->col = lerp3(o->col, scl(c2, 0.4f), plank);
        o->h = -plank * 0.5f + grain * 0.05f;
        break;
    }
    case PAT_BARK: {
        // furrows run up the trunk: noise stretched along y (local up of a branch is its v)
        float r = Rz(p, 2.5f, 0.35f, 2.5f, 5, px);
        float n = F1(p, 3, 3, px);
        float birch = lum(c1) > 0.4f;
        if (birch) {
            float band = sstep(0.62f, 0.7f, Nz(p, 1.5f, 9, 1.5f, px));
            o->col = lerp3(c1, c2, band * 0.9f);
            o->col = scl(o->col, 0.9f + 0.15f * n);
            o->h = -band * 0.3f + n * 0.05f;
        } else {
            o->col = lerp3(c2, c1, sat(r * 1.3f));
            o->col = scl(o->col, 0.85f + 0.2f * n);
            o->h = r * 1.0f;
        }
        break;
    }
    case PAT_LEAF: case PAT_NEEDLE: {
        // per-leaf colour from the card's place; veins by uv
        V3 q = scl(in->pc, 0.7f);
        float n = noise3(q), m2 = noise3(scl(in->pc, 3.1f));
        float t = sat(0.5f + 0.8f * n);
        o->col = lerp3(c1, c2, t);
        o->col = lerp3(o->col, c3, sat(m2 * 0.8f) * 0.5f);
        float vein = sstep(0.025f, 0.0f, fabsf(fractf(in->u * 5) - 0.5f) * 0.2f);
        o->col = scl(o->col, 0.9f + 0.2f * vein);
        o->h = m2 * 0.1f;
        break;
    }
    case PAT_GRASS: {
        // along the blade (v: 0 root .. 1 tip): darker at the root, lighter, drier at the tip
        float v = in->v;
        float n = noise3(scl(in->pc, 1.3f)), m2 = noise3(scl(in->pc, 0.21f));
        V3 base = lerp3(c2, c1, sstep(0.0f, 0.6f, v));
        base = lerp3(base, c3, sstep(0.55f, 1.0f, v) * 0.5f + sat(m2) * 0.35f);
        o->col = scl(base, 0.8f + 0.35f * sat(0.5f + n));
        o->h = 0;
        break;
    }
    case PAT_GROUND: {
        float big = F1(p, 0.18f, 4, px);
        float n = F1(p, 1, 4, px), fine = N1(p, 7, px);
        float dirt = sstep(0.05f, 0.45f, big + n * 0.25f);
        V3 g = lerp3(c1, c3, sat(0.5f + n * 0.8f));
        o->col = lerp3(g, c2, dirt);
        o->col = scl(o->col, 0.82f + 0.3f * sat(0.5f + fine));
        // pebbles
        float f1, f2;
        Wz(p, 3, 3, 3, px, &f1, &f2, 0);
        float peb = sstep(0.3f, 0.15f, f1) * dirt;
        o->col = lerp3(o->col, scl(v3(0.32f, 0.3f, 0.27f), 1), peb * 0.6f);
        o->h = n * 0.3f + fine * 0.05f + peb * 0.15f;
        o->rough = 0.95f;
        break;
    }
    case PAT_DIRTPATH: {
        float n = F1(p, 1, 4, px), f1, f2;
        Wz(p, 2.2f, 2.2f, 2.2f, px, &f1, &f2, 0);
        float peb = sstep(0.35f, 0.15f, f1);
        o->col = lerp3(c1, c2, sat(0.5f + n));
        o->col = lerp3(o->col, c3, peb * 0.5f);
        o->h = n * 0.2f + peb * 0.2f;
        break;
    }
    case PAT_SAND: {
        float n = F1(p, 1, 3, px), r = sinf(p.z * 6 + n * 5);
        o->col = lerp3(c1, c2, sat(0.5f + n * 0.6f));
        o->h = r * 0.08f + N1(p, 20, px) * 0.02f;
        break;
    }
    case PAT_SNOW: {
        float n = F1(p, 1, 4, px);
        o->col = lerp3(c1, c2, sat(-n) * 0.4f);
        o->h = n * 0.3f;
        break;
    }
    case PAT_MOSS: {
        float n = F1(p, 1, 4, px), f = N1(p, 5, px);
        o->col = lerp3(c2, c1, sat(0.5f + n));
        o->col = lerp3(o->col, c3, sstep(0.3f, 0.7f, f) * 0.4f);
        o->h = n * 0.5f + f * 0.25f;
        break;
    }
    case PAT_ROOF: {
        // tiles: rows along the roof's slope (v), staggered columns (u)
        float u = in->u / m->scale, v = in->v / m->scale;
        float row = floorf(v * 1.6f);
        float x = u * 1.4f + (fmodf(row, 2) != 0 ? 0.5f : 0);
        float fy = fractf(v * 1.6f), fx = fractf(x);
        uint32_t id = hash3i((int)floorf(x), (int)row, 3);
        float edge = sstep(0.0f, 0.12f, fminf(fx, 1 - fx));
        float lip = fy;                  // each tile rises toward its lower edge
        V3 tc = lerp3(c1, c2, h01(id) * 0.8f);
        tc = scl(tc, 0.8f + 0.3f * h01(hash32(id + 5)));
        float n = fbm3(scl(p, 5), 3);
        o->col = scl(tc, (0.75f + 0.25f * edge) * (0.9f + 0.15f * n));
        o->h = lip * 0.35f * edge;
        o->rough = m->rough + 0.1f * n;
        break;
    }
    case PAT_THATCH: {
        V3 q = v3(in->u * 30, in->v * 2, 0);
        float s = noise3(v3(q.x * 2, q.y * 0.3f, 0.5f)), n = fbm3(scl(p, 2), 3);
        o->col = lerp3(c2, c1, sat(0.5f + s * 0.8f));
        o->col = lerp3(o->col, c3, sat(n) * 0.4f);
        o->h = s * 0.5f;
        break;
    }
    case PAT_METAL: {
        float n = F1(p, 2, 4, px);
        o->col = lerp3(c1, c2, sat(0.5f + n) * 0.4f);
        float rust = sstep(0.35f, 0.65f, F1(p, 0.8f, 3, px)) * (lum(c3) < 0.2f ? 1 : 0.3f);
        o->col = lerp3(o->col, c3, rust * 0.7f);
        o->rough = m->rough * (0.8f + 0.4f * n) + rust * 0.4f;
        o->h = n * 0.05f;
        break;
    }
    case PAT_GLASS: o->col = c1; break;
    case PAT_WATERLILY: {
        float du = in->u - 0.5f, dv = in->v - 0.5f, r = sqrtf(du * du + dv * dv), a = atan2f(dv, du);
        float veins = sstep(0.06f, 0.0f, fabsf(fractf(a * 14 / TAU) - 0.5f) * r * 3);
        float n = noise3(scl(in->pc, 9));
        o->col = lerp3(c1, c2, sat(r * 1.6f) * 0.5f + n * 0.2f);
        o->col = lerp3(o->col, scl(c1, 1.3f), veins * 0.4f);
        o->col = lerp3(o->col, c3, sstep(0.44f, 0.5f, r) * 0.8f);
        o->h = veins * 0.05f;
        break;
    }
    case PAT_PETAL: {
        float du = in->u - 0.5f, dv = in->v - 0.5f, r = sqrtf(du * du + dv * dv);
        o->col = lerp3(c2, c1, sstep(0.08f, 0.12f, r));
        o->col = lerp3(o->col, c3, sstep(0.15f, 0.35f, r) * 0.3f);
        break;
    }
    case PAT_PAPER: {
        float ribs = sstep(0.05f, 0.0f, fabsf(fractf(in->v * 8) - 0.5f) - 0.44f);
        float n = fbm3(scl(in->pc, 40), 2);
        o->col = lerp3(c1, scl(c2, 0.5f), ribs * 0.6f);
        o->col = scl(o->col, 0.95f + 0.08f * n);
        o->h = ribs * 0.2f;
        break;
    }
    case PAT_WINDOW: o->col = c1; break;
    case PAT_FLAME: o->col = c1; break;
    case PAT_IMAGE: {
        // the image, with a faint relief of noise so that its even areas still carry detail for the eyes
        float a, n = F1(p, 1, 3, px);
        o->col = scl(mul(c1, tex_sample(m->tex, in->u, in->v, &a)), 1 + 0.1f * n * m->detail);
        o->h = n * 0.3f;
        break;
    }
    case PAT_MOUNTAIN: {
        float r = Rz(p, 1, 1, 1, 7, px), n = F1(p, 3, 4, px);
        o->col = lerp3(c2, c1, sat(r * 1.3f));
        o->col = scl(o->col, 0.85f + 0.25f * n);
        o->h = r + n * 0.2f;
        break;
    }
    }
}

// The pattern's coordinates: the object's own frame for things; for joined surfaces, the copy coordinate times a whole
// number of cells per repeat (periodic), blended between two powers of two.
static void eval_at(const Material *m, const ShadeIn *in, V3 nrm, int px, float cells, Pat *o, V3 *grad) {
    float sc = m->scale > 1e-4f ? m->scale : 1;
    V3 p;
    if (px > 0) p = v3(in->c * cells, in->pc.y / sc, in->pc.z / sc);
    else p = scl(in->pl, 1 / sc);
    pattern(m, p, px, in, o);
    *grad = vs(0);
    if (m->bump > 0 && m->pat != PAT_GLASS && m->pat != PAT_WINDOW && m->pat != PAT_FLAME) {
        // the slope of the relief, by forward differences along the surface (in pattern units)
        V3 t, b;
        basis(nrm, &t, &b);
        float e = 0.02f;
        Pat pt, pb;
        V3 dt = scl(t, e), db = scl(b, e);
        if (px > 0) {
            // across: x of the pattern runs along the copy coordinate; turn the world step into it
            float per = SC.st.k * fmaxf(in->pc.z - SC.st.z0, 1e-3f);
            V3 st_ = v3(t.x * sc * cells / per, t.y, t.z), sb = v3(b.x * sc * cells / per, b.y, b.z);
            dt = scl(st_, e); db = scl(sb, e);
        }
        pattern(m, add(p, dt), px, in, &pt);
        pattern(m, add(p, db), px, in, &pb);
        *grad = add(scl(t, (pt.h - o->h) / e), scl(b, (pb.h - o->h) / e));
    }
}

static void image_maps(const Material *m, const ShadeIn *in, V3 *n, V3 *col, float *rough, float *metal, V3 *emit);

static float uv_footprint(const ShadeIn *in);

void mat_eval(const Material *m, const ShadeIn *in, Bsdf *b) {
    memset(b, 0, sizeof *b);
    if (m->pat == PAT_IMAGE) UV_PIX = uv_footprint(in);
    Pat P;
    V3 grad;
    V3 n = in->nc;
    if (in->join) {
        float sc = m->scale > 1e-4f ? m->scale : 1;
        float per = SC.st.k * fmaxf(in->pc.z - SC.st.z0, 1e-3f);
        float want = per / sc;                         // cells per repeat for cells of the material's size
        float l = log2f(fmaxf(want, 1)), fl = floorf(l), t = l - fl;
        int c0 = 1 << (int)fl, c1 = c0 * 2;
        Pat A, B;
        V3 ga, gb;
        eval_at(m, in, n, c0, (float)c0, &A, &ga);
        if (t > 0.02f) {
            eval_at(m, in, n, c1, (float)c1, &B, &gb);
            float w = sstep(0, 1, t);
            P.col = lerp3(A.col, B.col, w); P.rough = mixf(A.rough, B.rough, w); P.h = mixf(A.h, B.h, w);
            grad = lerp3(ga, gb, w);
        } else { P = A; grad = ga; }
    } else eval_at(m, in, n, 0, 0, &P, &grad);

    V3 col = P.col, emit = m->emit;
    float rough = P.rough, metal = m->metal;
    if (m->pat == PAT_IMAGE) { image_maps(m, in, &n, &col, &rough, &metal, &emit); UV_PIX = -100; }
    // moss on what faces up, in patches
    if (m->moss > 0) {
        float up = in->nc.y;
        float mn = fbm3(scl(in->pc, 2.3f), 4);
        float mw = sat((up - 0.2f) * 2.5f + mn * 1.4f - (1 - m->moss) * 1.4f);
        if (mw > 0) {
            V3 mc = lerp3(m->color3, scl(m->color3, 0.55f), sat(0.5f + fbm3(scl(in->pc, 11), 2)));
            col = lerp3(col, mc, mw);
            rough = mixf(rough, 0.95f, mw);
            grad = add(grad, scl(v3(noise3(scl(in->pc, 30)), 0, noise3(scl(in->pc, 31))), mw * 0.4f));
        }
    }
    // wet and dark just above the water
    if (SC.water.on) {
        float dh = in->pc.y - SC.water.level;
        if (dh > -0.5f && dh < 0.25f) {
            float w = sstep(0.25f, 0.0f, dh);
            col = scl(col, 1 - 0.45f * w);
            rough = mixf(rough, 0.25f, w);
        }
    }
    float bump = m->bump;
    n = norm(sub(n, scl(sub(grad, scl(n, dot(grad, n))), bump * 0.35f)));
    b->n = n;
    b->albedo = vclamp0(col);
    b->rough = clampf(rough, 0.02f, 1);
    b->metal = clampf(metal, 0, 1);
    b->ior = m->ior > 1 ? m->ior : 1.5f;
    b->transmit = m->transmit;
    b->translucent = m->translucent;
    b->sheen = m->sheen;
    b->emit = emit;
    if (m->pat == PAT_WINDOW) {
        // panes with glazing bars; the light inside flickers from pane to pane
        float u = in->u, v = in->v;
        float bars = fminf(fabsf(fractf(u * 2) - 0.5f), fabsf(fractf(v * 2) - 0.5f));
        float pane = sstep(0.43f, 0.4f, 0.5f - bars);
        float edge = fminf(fminf(u, 1 - u), fminf(v, 1 - v));
        pane *= sstep(0.04f, 0.07f, edge);
        uint32_t id = hash3i((int)floorf(u * 2), (int)floorf(v * 2), in->obj);
        float glow = 0.6f + 0.6f * h01(id);
        b->albedo = lerp3(m->color, scl(m->color2, 0.05f), pane);
        b->emit = scl(m->color2, pane * glow * (lum(m->color2) > 0.2f ? 0.7f : 0));
        b->rough = mixf(0.6f, 0.05f, pane);
    }
}

// ------------------------------------------------------------------------------------------------- image textures
// Images (models' textures), kept as RGBA8 rows from the top, with their mip levels (each a 2 x 2 box of the one
// before).  u runs right and v down the image (glTF's convention: an importer turns OBJ's upward v).  A texture made
// by tex_add is a colour (decoded from sRGB) that wraps; a view of it shares its pixels and may read them as data
// (linear), clamp or mirror at the edges, pick the nearest texel, and move its coordinates first (glTF's samplers and
// KHR_texture_transform).
// Sampling is trilinear at the level whose texels are the size of a pixel where the surface is (mat_eval sets
// UV_PIX for the point it shades): a model far away, or a large image on a small model, is seen filtered, not as
// texels picked at random that flicker from sample to sample, copy to copy and eye to eye.
enum { MIPS = 16 };
typedef struct { unsigned char *px, *mip[MIPS]; int w, h, mw[MIPS], mh[MIPS], nmip, wu, wv, flags, xf; float m[6]; } Tex;
static Tex *TEX;
static int NTEX, CTEX;
static float SRGB_LIN[256], LIN[256];

static int tex_new(void) {
    if (NTEX == CTEX) { CTEX = CTEX ? CTEX * 2 : 16; TEX = realloc(TEX, sizeof(Tex) * CTEX); }
    memset(&TEX[NTEX], 0, sizeof(Tex));
    return NTEX++;
}

int tex_add(const unsigned char *rgba8, int w, int h) {
    if (!rgba8 || w <= 0 || h <= 0) return -1;
    if (SRGB_LIN[255] == 0)
        for (int i = 0; i < 256; i++) {
            float c = i / 255.0f;
            SRGB_LIN[i] = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
            LIN[i] = c;
        }
    int k = tex_new();
    Tex *t = &TEX[k];
    t->px = malloc((size_t)w * h * 4);
    memcpy(t->px, rgba8, (size_t)w * h * 4);
    t->w = w; t->h = h;
    t->mip[0] = t->px; t->mw[0] = w; t->mh[0] = h; t->nmip = 1;
    while (t->nmip < MIPS && (t->mw[t->nmip - 1] > 1 || t->mh[t->nmip - 1] > 1)) {
        int l = t->nmip, pw = t->mw[l - 1], ph = t->mh[l - 1], nw = pw > 1 ? pw / 2 : 1, nh = ph > 1 ? ph / 2 : 1;
        const unsigned char *s = t->mip[l - 1];
        unsigned char *o = malloc((size_t)nw * nh * 4);
        for (int y = 0; y < nh; y++)
            for (int x = 0; x < nw; x++) {
                int x0 = x * 2, y0 = y * 2, x1 = x0 + 1 < pw ? x0 + 1 : x0, y1 = y0 + 1 < ph ? y0 + 1 : y0;
                for (int c = 0; c < 4; c++)
                    o[((size_t)y * nw + x) * 4 + c] = (unsigned char)((s[((size_t)y0 * pw + x0) * 4 + c] + s[((size_t)y0 * pw + x1) * 4 + c] +
                                                                       s[((size_t)y1 * pw + x0) * 4 + c] + s[((size_t)y1 * pw + x1) * 4 + c] + 2) >> 2);
            }
        t->mip[l] = o; t->mw[l] = nw; t->mh[l] = nh; t->nmip++;
    }
    return k;
}

int tex_view(int t, const float *uvm, int wrap_u, int wrap_v, int flags) {
    if (t < 0 || t >= NTEX) return -1;
    if (!uvm && !wrap_u && !wrap_v && !flags) return t;
    for (int i = 0; i < NTEX; i++) {            // (the same view again)
        const Tex *o = &TEX[i];
        if (o->px == TEX[t].px && o->wu == wrap_u && o->wv == wrap_v && o->flags == flags && o->xf == !!uvm &&
            (!uvm || !memcmp(o->m, uvm, sizeof o->m)))
            return i;
    }
    int k = tex_new();
    Tex *v = &TEX[k];
    *v = TEX[t];
    v->wu = wrap_u; v->wv = wrap_v; v->flags = flags; v->xf = !!uvm;
    if (uvm) memcpy(v->m, uvm, sizeof v->m);
    return k;
}

// a coordinate into 0..1 (repeat) or 0..2 (mirror) or onto the edge (clamp), and a texel index likewise
static inline float wrap_f(float u, int mode) {
    if (mode == 1) return clampf(u, 0, 1);
    if (mode == 2) return u - 2 * floorf(u * 0.5f);
    return u - floorf(u);
}
static inline int wrap_i(int i, int n, int mode) {
    if (mode == 1) return i < 0 ? 0 : i >= n ? n - 1 : i;
    if (mode == 2) { int p = 2 * n; i %= p; if (i < 0) i += p; return i < n ? i : p - 1 - i; }
    i %= n;
    return i < 0 ? i + n : i;
}

// bilinear at level l (u, v already moved and wrapped)
static V3 tex_level(const Tex *T, int l, float u, float v, const float *L, float *alpha) {
    int w = T->mw[l], h = T->mh[l];
    const unsigned char *px = T->mip[l];
    float x = u * w - 0.5f, y = v * h - 0.5f, fx0 = floorf(x), fy0 = floorf(y), fx = x - fx0, fy = y - fy0;
    int x0 = wrap_i((int)fx0, w, T->wu), y0 = wrap_i((int)fy0, h, T->wv);
    int x1 = wrap_i((int)fx0 + 1, w, T->wu), y1 = wrap_i((int)fy0 + 1, h, T->wv);
    const unsigned char *p00 = px + ((size_t)y0 * w + x0) * 4, *p10 = px + ((size_t)y0 * w + x1) * 4;
    const unsigned char *p01 = px + ((size_t)y1 * w + x0) * 4, *p11 = px + ((size_t)y1 * w + x1) * 4;
    float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
    V3 c;
    c.x = w00 * L[p00[0]] + w10 * L[p10[0]] + w01 * L[p01[0]] + w11 * L[p11[0]];
    c.y = w00 * L[p00[1]] + w10 * L[p10[1]] + w01 * L[p01[1]] + w11 * L[p11[1]];
    c.z = w00 * L[p00[2]] + w10 * L[p10[2]] + w01 * L[p01[2]] + w11 * L[p11[2]];
    if (alpha) *alpha = (w00 * p00[3] + w10 * p10[3] + w01 * p01[3] + w11 * p11[3]) * (1 / 255.0f);
    return c;
}

V3 tex_sample(int t, float u, float v, float *alpha) {
    if (t < 0 || t >= NTEX) { if (alpha) *alpha = 1; return vs(1); }
    const Tex *T = &TEX[t];
    if (T->xf) { float a = T->m[0] * u + T->m[1] * v + T->m[2]; v = T->m[3] * u + T->m[4] * v + T->m[5]; u = a; }
    if (!(fabsf(u) < 1e6f)) u = 0;                  // (also NaN)
    if (!(fabsf(v) < 1e6f)) v = 0;
    u = wrap_f(u, T->wu); v = wrap_f(v, T->wv);
    const float *L = T->flags & TEX_LINEAR ? LIN : SRGB_LIN;
    float lod = UV_PIX + 0.5f * log2f((float)T->w * T->h);
    if (lod <= 0 && (T->flags & TEX_NEAREST)) {
        const unsigned char *p = T->px + ((size_t)wrap_i((int)floorf(v * T->h), T->h, T->wv) * T->w +
                                          wrap_i((int)floorf(u * T->w), T->w, T->wu)) * 4;
        if (alpha) *alpha = p[3] * (1 / 255.0f);
        return v3(L[p[0]], L[p[1]], L[p[2]]);
    }
    if (lod <= 0 || T->nmip < 2) return tex_level(T, 0, u, v, L, alpha);
    int l = (int)lod;
    if (l >= T->nmip - 1) return tex_level(T, T->nmip - 1, u, v, L, alpha);
    float f = lod - l, a0, a1;
    V3 c0 = tex_level(T, l, u, v, L, &a0), c1 = tex_level(T, l + 1, u, v, L, &a1);
    if (alpha) *alpha = mixf(a0, a1, f);
    return lerp3(c0, c1, f);
}

// ------------------------------------------------------------------------------------------- per-vertex data
// Kept beside the scene's vertices (only meshes that need them pay): 4 floats of tangent and sign, 3 of colour.
// A vertex never given a tangent has sign 0; one never given a colour is white.
static float *VTAN, *VCOL;
static int NVT, NVC;

static void vx_grow(float **a, int *n, int vi, int per, float fill) {
    if (vi < *n) return;
    int m = *n ? *n : 4096;
    while (m <= vi) m *= 2;
    *a = realloc(*a, sizeof(float) * per * (size_t)m);
    for (size_t i = (size_t)*n * per; i < (size_t)m * per; i++) (*a)[i] = fill;
    *n = m;
}
void vert_tangent(int vi, V3 t, float sign) {
    if (vi < 0) return;
    vx_grow(&VTAN, &NVT, vi, 4, 0);
    float *o = VTAN + (size_t)vi * 4;
    o[0] = t.x; o[1] = t.y; o[2] = t.z; o[3] = sign < 0 ? -1 : 1;
}
void vert_color(int vi, V3 c) {
    if (vi < 0) return;
    vx_grow(&VCOL, &NVC, vi, 3, 1);
    float *o = VCOL + (size_t)vi * 3;
    o[0] = c.x; o[1] = c.y; o[2] = c.z;
}

// log2 of the size of a pixel, where the point is, in texture coordinates: a pixel there is depth / f metres across
// (more along a slanted surface: half of that counted), and the triangle maps its area in metres to its area in uv
static float uv_footprint(const ShadeIn *in) {
    if (in->tri < 0 || in->tri >= SC.nt || SC.st.f <= 0) return -100;
    const int *q = SC.tri + (size_t)in->tri * 3;
    const Vert *a = &SC.vert[q[0]], *b = &SC.vert[q[1]], *c = &SC.vert[q[2]];
    float area = len(cross(sub(b->p, a->p), sub(c->p, a->p)));
    float auv = fabsf((b->u - a->u) * (c->v - a->v) - (c->u - a->u) * (b->v - a->v));
    if (!(area > 1e-20f) || !(auv > 1e-20f)) return -100;
    V3 view = norm(sub(in->pc, v3(0, SC.st.cam_h, 0)));
    float slant = 1 / sqrtf(fmaxf(fabsf(dot(view, in->nc)), 0.1f));
    float pix = fmaxf(in->pc.z, 0.01f) / SC.st.f * slant;
    return log2f(pix * sqrtf(auv / area)) - 0.5f;   // (a half level sharp: the samples spread over the pixel too)
}

// The tangent frame at a point (t along +u, b up the image), orthogonal to the shading normal n: the vertices'
// tangents interpolated, or where they have none the triangle's own, from how its uv runs.  0: there is none.
static int tangent_at(const ShadeIn *in, V3 n, V3 *t, V3 *b) {
    if (in->tri < 0 || in->tri >= SC.nt) return 0;
    const int *q = SC.tri + (size_t)in->tri * 3;
    float w[3] = {1 - in->bu - in->bv, in->bu, in->bv}, s = 0;
    V3 T = vs(0);
    int have = 1;
    for (int k = 0; k < 3 && have; k++) {
        const float *o = q[k] < NVT ? VTAN + (size_t)q[k] * 4 : 0;
        if (!o || o[3] == 0) have = 0;
        else { T = mad(T, v3(o[0], o[1], o[2]), w[k]); s += o[3] * w[k]; }
    }
    if (!have) {
        const Vert *a = &SC.vert[q[0]], *bb = &SC.vert[q[1]], *c = &SC.vert[q[2]];
        V3 e1 = sub(bb->p, a->p), e2 = sub(c->p, a->p);
        float du1 = bb->u - a->u, dv1 = bb->v - a->v, du2 = c->u - a->u, dv2 = c->v - a->v, det = du1 * dv2 - du2 * dv1;
        if (!(fabsf(det) > 1e-20f)) return 0;
        T = scl(sub(scl(e1, dv2), scl(e2, dv1)), 1 / det);                  // dp/du
        V3 dv = scl(sub(scl(e2, du1), scl(e1, du2)), 1 / det);              // dp/dv: down the image
        s = dot(cross(n, T), dv) <= 0 ? 1 : -1;
    }
    T = sub(T, scl(n, dot(n, T)));
    if (!(dot(T, T) > 1e-24f)) return 0;
    *t = norm(T);
    *b = scl(cross(n, *t), s < 0 ? -1 : 1);
    return 1;
}

// An imported material's other images: the normal map bends n (in the tangent frame, +y up the image as glTF has
// it), the metal-roughness image scales roughness (G) and metalness (B), the emission image the glow, the occlusion
// image darkens crevices (only in part: the path tracer finds the large-scale shadowing itself), and the vertex
// colours tint it.
static void image_maps(const Material *m, const ShadeIn *in, V3 *n, V3 *col, float *rough, float *metal, V3 *emit) {
    if (m->tex_n >= 0) {
        V3 t, b;
        if (tangent_at(in, *n, &t, &b)) {
            V3 c = tex_sample(m->tex_n, in->u, in->v, 0);
            float x = (2 * c.x - 1) * m->nscale, y = (2 * c.y - 1) * m->nscale, z = 2 * c.z - 1;
            V3 nn = add(add(scl(t, x), scl(b, y)), scl(*n, fmaxf(z, 0.05f)));
            if (dot(nn, nn) > 1e-12f) *n = norm(nn);
        }
    }
    if (m->tex_mr >= 0) {
        V3 c = tex_sample(m->tex_mr, in->u, in->v, 0);
        *rough *= c.y;
        *metal *= c.z;
    }
    if (m->tex_e >= 0) *emit = mul(*emit, tex_sample(m->tex_e, in->u, in->v, 0));
    if (m->tex_ao >= 0 && m->ao > 0) *col = scl(*col, mixf(1, tex_sample(m->tex_ao, in->u, in->v, 0).x, m->ao));
    if (m->vcolor && in->tri >= 0 && in->tri < SC.nt && VCOL) {
        const int *q = SC.tri + (size_t)in->tri * 3;
        float w[3] = {1 - in->bu - in->bv, in->bu, in->bv};
        V3 vc = vs(0);
        for (int k = 0; k < 3; k++) vc = mad(vc, q[k] < NVC ? v3(VCOL[q[k] * 3], VCOL[q[k] * 3 + 1], VCOL[q[k] * 3 + 2]) : vs(1), w[k]);
        *col = mul(*col, vclamp0(vc));
    }
}
