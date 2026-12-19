// assets_nature.c - the land and what grows on it: terrain, mountains, trees, bushes, grass, flowers, ferns, reeds,
// rocks, lily pads, mushrooms, ivy, and the scatter that spreads them over one repeat of the ground.
#include "assets.h"

Terrain TERRAIN = {.hills = 0.0f, .scale = 40, .rough = 0.05f, .flat_near = 1, .seed = 1};

// ------------------------------------------------------------------------------------------------------ helpers
static void obj_place(V3 base, float rot) {
    Object *o = &SC.obj[SC.nobj - 1];
    o->pos = base; o->rot = rot; o->scale = 1;
}
// a material variant: the preset `base` with a change, made once per name
static int variant(const char *base, const char *name, void (*tweak)(Material *, void *), void *u) {
    int i = mat_find(name);
    if (i >= 0) return i;
    int b = mat_find(base);
    Material m = SC.mat[b >= 0 ? b : 0];
    snprintf(m.name, sizeof m.name, "%s", name);
    if (tweak) tweak(&m, u);
    return mat_add(&m);
}
static void tw_alpha(Material *m, void *u) { (void)u; m->alpha = 1; }
// the cut-out card version of a foliage material
static int card_mat(int leafmat) {
    if (leafmat < 0) leafmat = mat_find("leaves");
    if (SC.mat[leafmat].alpha > 0) return leafmat;
    char nm[40];
    snprintf(nm, sizeof nm, "%.24s card", SC.mat[leafmat].name);
    int i = mat_find(nm);
    if (i >= 0) return i;
    Material m = SC.mat[leafmat];
    snprintf(m.name, sizeof m.name, "%.31s", nm);
    m.alpha = 1;
    return mat_add(&m);
}
static inline V3 rand_unit(Rng *r) {
    float z = rng_f(r) * 2 - 1, a = TAU * rng_f(r), s = sqrtf(fmaxf(0, 1 - z * z));
    return v3(s * cosf(a), z, s * sinf(a));
}
// rotate v about unit axis a by angle t (Rodrigues)
static V3 rot_axis(V3 v, V3 a, float t) {
    float c = cosf(t), s = sinf(t);
    return add(add(scl(v, c), scl(cross(a, v), s)), scl(a, dot(a, v) * (1 - c)));
}
// a double-sided card (quad) centred at p, spanning u along du and v along dv (half sizes)
static void card(V3 p, V3 du, V3 dv) {
    V3 n = norm(cross(du, dv));
    int a = mb_vert(sub(sub(p, du), dv), n, 0, 0), b = mb_vert(sub(add(p, du), dv), n, 1, 0);
    int c = mb_vert(add(add(p, du), dv), n, 1, 1), d = mb_vert(add(sub(p, du), dv), n, 0, 1);
    mb_quad(a, b, c, d);
}

// -------------------------------------------------------------------------------------------------------- terrain
// Heights are periodic across the repeat (a function of the copy coordinate), so the land joins its copies.
float terrain_h(float x, float z) {
    const Terrain *T = &TERRAIN;
    float zz = fmaxf(z - SC.st.z0, 0.05f);
    float c = x / (SC.st.k * zz);
    float h = 0;
    if (T->hills > 0) {
        float near = SC.st.zmin_fit > 0 ? SC.st.zmin_fit : 5;
        float fade = T->flat_near > 0 ? sstep(near, near + 25 * T->flat_near, z) : 1;
        h += T->hills * fade * (0.5f + 0.5f * fbm3_px(v3(c * 2, z / T->scale, T->seed * 1.37f), 4, 2));
    }
    if (T->rough > 0) h += T->rough * fbm3_px(v3(c * 16, z * 1.7f, T->seed * 0.71f + 3), 3, 16);
    if (T->terrace_h != 0) h += T->terrace_h * sstep(T->terrace_z - 0.25f, T->terrace_z + 0.35f, z);
    if (SC.water.on && z > SC.water.from - 3) {
        // the land slopes into the lake
        float s = sstep(SC.water.from - 5, SC.water.from + 2.5f, z);
        if (SC.water.to > SC.water.from) s *= 1 - sstep(SC.water.to - 2, SC.water.to + 0.12f * (SC.water.to - SC.water.from), z);
        h = mixf(h, SC.water.level - 0.6f, s);
    }
    return h;
}
V3 terrain_n(float x, float z) {
    float e = 0.05f + z * 0.002f;
    float h = terrain_h(x, z), hx = terrain_h(x + e, z), hz = terrain_h(x, z + e);
    return norm(v3(h - hx, e, h - hz));
}

void asset_ground(float z1, float z2, int mat, float water_from) {
    (void)water_from;
    if (SC.water.on && SC.water.to <= SC.water.from) z2 = fminf(z2, SC.water.from + 3);
    mb_begin_object("ground", OBJ_JOIN | OBJ_GROUND);
    mb_material(mat);
    // rows spaced so that each is a few pixels high in the picture; columns across 1.2 repeats
    float zz1 = fmaxf(z1, SC.st.z0 + 0.2f);
    int nz = 0;
    float zs[4096];
    for (float z = zz1; z < z2 && nz < 4095;) {
        zs[nz++] = z;
        // row height in pixels: dy = f * h_cam * dz / z^2, keep about 3 pixels
        float dz = 3 * z * z / (SC.st.f * fmaxf(SC.st.cam_h, 0.3f));
        z += fmaxf(dz, 0.01f);
    }
    zs[nz++] = z2;
    int nc = 40, base = mb_vmark();
    for (int j = 0; j < nz; j++)
        for (int i = 0; i <= nc; i++) {
            float c = -0.6f + 1.2f * i / nc;
            V3 p = wedge(v3(c, 0, zs[j]));
            p.y = terrain_h(p.x, p.z);
            mb_vert(p, v3(0, 1, 0), c, zs[j]);
        }
    for (int j = 0; j < nz - 1; j++)
        for (int i = 0; i < nc; i++) {
            int a = base + j * (nc + 1) + i;
            mb_quad(a, a + nc + 1, a + nc + 2, a + 1);
        }
    mb_smooth_normals(base);
    mb_end_object();
}

// A range on the horizon: ridged peaks, a whole number per repeat, rising from the land behind the lake.
void asset_mountains(float dist, float height, float snow, int mat, int seed) {
    mb_begin_object("mountains", OBJ_JOIN | OBJ_GROUND);
    if (mat < 0) {
        int m0 = mat_find("mountain");
        char nm[40];
        snprintf(nm, sizeof nm, "mountain snow %.2f", snow);
        mat = mat_find(nm);
        if (mat < 0) { Material m = SC.mat[m0]; snprintf(m.name, sizeof m.name, "%.31s", nm); m.moss = snow; m.color3 = v3(0.9f, 0.92f, 0.96f); mat = mat_add(&m); }
    }
    mb_material(mat);
    int nz = 40, nc = 160, base = mb_vmark();
    float d0 = dist, d1 = dist * 1.8f;
    for (int j = 0; j <= nz; j++) {
        float t = (float)j / nz, z = d0 + (d1 - d0) * t;
        for (int i = 0; i <= nc; i++) {
            float c = -0.6f + 1.2f * i / nc;
            V3 p = wedge(v3(c, 0, z));
            float r = ridged3_px(v3(c * 3, t * 2.5f, seed * 3.1f), 6, 3);
            float big = 0.5f + 0.5f * fbm3_px(v3(c * 1, t * 1.2f, seed * 1.7f + 4), 3, 1);
            // rises from the near foot to the crest, then falls away behind
            float prof = sstep(0, 0.45f, t) * (1 - 0.6f * sstep(0.6f, 1, t));
            p.y = height * prof * (0.25f + 0.75f * r) * (0.55f + 0.45f * big) + (SC.water.on ? SC.water.level - 2 : -2);
            mb_vert(p, v3(0, 1, 0), c, z);
        }
    }
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nc; i++) {
            int a = base + j * (nc + 1) + i;
            mb_quad(a, a + nc + 1, a + nc + 2, a + 1);
        }
    mb_smooth_normals(base);
    mb_end_object();
}

// ---------------------------------------------------------------------------------------------------------- trees
typedef struct {
    const char *name;
    float crown_base;       // share of the height that is bare trunk
    float trunk_r;          // trunk radius / height
    int levels;
    int nb[4];              // children per branch, per level
    float lr[4];            // child length / parent length
    float down[4];          // angle of children from their parent (rad)
    float tropism;          // >0 bends up, <0 droops
    float curve;            // wander of a branch
    float leaf;             // card half size (m, at a 10 m tree)
    int leaves;             // cards per terminal twig
    int kind;               // 0 broadleaf, 1 conifer, 2 columnar, 3 pads (tall pine), 4 bare
    const char *leafmat, *barkmat;
} Species;

static const Species SPECIES[TREE_COUNT] = {
    [TREE_OAK] = {"oak", 0.3f, 0.035f, 3, {7, 5, 5}, {0.62f, 0.55f, 0.5f}, {0.95f, 0.8f, 0.7f}, 0.25f, 0.35f, 0.22f, 10, 0, "leaves", "bark"},
    [TREE_PINE] = {"pine", 0.15f, 0.025f, 2, {0, 4, 0}, {0.3f, 0.5f, 0}, {1.5f, 0.6f, 0}, -0.15f, 0.15f, 0.2f, 8, 1, "needles", "bark"},
    [TREE_BIRCH] = {"birch", 0.35f, 0.018f, 3, {6, 4, 4}, {0.5f, 0.55f, 0.5f}, {0.6f, 0.7f, 0.8f}, -0.1f, 0.3f, 0.16f, 9, 0, "leaves", "birch bark"},
    [TREE_CYPRESS] = {"cypress", 0.05f, 0.02f, 0, {0}, {0}, {0}, 0, 0, 0.18f, 0, 2, "needles", "bark"},
    [TREE_WILLOW] = {"willow", 0.3f, 0.04f, 3, {6, 5, 6}, {0.6f, 0.6f, 0.7f}, {0.9f, 0.6f, 0.4f}, -0.55f, 0.25f, 0.14f, 12, 0, "leaves", "bark"},
    [TREE_TALLPINE] = {"tall pine", 0.72f, 0.011f, 2, {0, 6, 0}, {0.16f, 0.4f, 0}, {1.35f, 0.5f, 0}, 0.1f, 0.1f, 0.3f, 14, 3, "leaves", "bark"},
    [TREE_DEAD] = {"dead", 0.25f, 0.03f, 3, {5, 4, 3}, {0.6f, 0.55f, 0.5f}, {0.8f, 0.8f, 0.8f}, 0.2f, 0.5f, 0, 0, 4, "leaves", "bark"},
    [TREE_FRUIT] = {"blossom", 0.3f, 0.04f, 3, {6, 5, 4}, {0.65f, 0.55f, 0.5f}, {1.0f, 0.85f, 0.7f}, 0.2f, 0.45f, 0.18f, 10, 0, "pink petals", "bark"},
};

int tree_species(const char *name) {
    for (int i = 0; i < TREE_COUNT; i++) {
        const char *a = SPECIES[i].name, *b = name;
        int ok = 1;
        for (; *a || *b; a++, b++) {
            char x = *a == '_' || *a == '-' ? ' ' : (*a | 32), y = *b == '_' || *b == '-' ? ' ' : (*b | 32);
            if (x != y) { ok = 0; break; }
        }
        if (ok) return i;
    }
    if (!strcmp(name, "tallpine") || !strcmp(name, "tall_pine")) return TREE_TALLPINE;
    if (!strcmp(name, "fir") || !strcmp(name, "spruce") || !strcmp(name, "conifer")) return TREE_PINE;
    if (!strcmp(name, "maple") || !strcmp(name, "beech") || !strcmp(name, "elm")) return TREE_OAK;
    if (!strcmp(name, "cherry") || !strcmp(name, "fruit")) return TREE_FRUIT;
    return -1;
}

typedef struct {
    const Species *S;
    Rng r;
    float H;                // tree height
    V3 base;
    int leafmat, barkmat;
    V3 *leafp; V3 *leafn; int nleaf, cleaf;   // where leaf cards go (built after the wood)
} TreeCtx;

static void leaf_at(TreeCtx *t, V3 p, V3 dir) {
    if (t->nleaf == t->cleaf) {
        t->cleaf = t->cleaf ? t->cleaf * 2 : 1024;
        t->leafp = realloc(t->leafp, sizeof(V3) * t->cleaf);
        t->leafn = realloc(t->leafn, sizeof(V3) * t->cleaf);
    }
    t->leafp[t->nleaf] = p; t->leafn[t->nleaf] = dir; t->nleaf++;
}

// one branch: a bent tube, then its children; terminal twigs carry leaves
static void branch(TreeCtx *t, V3 o, V3 dir, float length, float r0, int level) {
    const Species *S = t->S;
    int nseg = level == 0 ? 12 : level == 1 ? 8 : 5;
    V3 pts[16];
    float rad[16];
    V3 d = dir;
    pts[0] = o;
    rad[0] = r0;
    float rtip = level == S->levels ? r0 * 0.25f : r0 * 0.45f;
    for (int i = 1; i <= nseg; i++) {
        float s = (float)i / nseg;
        // wander, and bend toward the light (or droop)
        V3 w = rand_unit(&t->r);
        d = norm(add(d, scl(w, S->curve * 0.35f)));
        if (level > 0) d = norm(add(d, v3(0, S->tropism * 0.25f, 0)));
        else d = norm(add(d, v3(0, 0.35f, 0)));
        pts[i] = mad(pts[i - 1], d, length / nseg);
        rad[i] = mixf(r0, rtip, powf(s, 0.8f));
    }
    int seg = level == 0 ? 12 : level == 1 ? 8 : 5;
    if (r0 * t->H > 0 && r0 > 0.004f) {
        mb_material(t->barkmat);
        mb_tube(pts, rad, nseg + 1, seg, 1);
    }
    if (level == 0) {
        // root flare: a short wider sleeve into the ground
        V3 fp[3] = {mad(o, v3(0, -1, 0), 0.3f), o, mad(o, dir, r0 * 3)};
        float fr[3] = {r0 * 1.9f, r0 * 1.45f, r0 * 1.02f};
        mb_tube(fp, fr, 3, seg, 1);
    }
    if (level >= S->levels) {
        // a twig: leaves along its outer part
        int nl = S->leaves;
        for (int i = 0; i < nl; i++) {
            float s = 0.35f + 0.65f * rng_f(&t->r);
            int k = (int)(s * nseg);
            if (k >= nseg) k = nseg - 1;
            V3 p = lerp3(pts[k], pts[k + 1], s * nseg - k);
            leaf_at(t, add(p, scl(rand_unit(&t->r), length * 0.12f)), d);
        }
        return;
    }
    int n = S->nb[level];
    float golden = 2.39996f;
    float phase = rng_f(&t->r) * TAU;
    for (int i = 0; i < n; i++) {
        float s = level == 0 ? mixf(S->crown_base, 0.95f, (i + rng_f(&t->r) * 0.7f) / n) : mixf(0.25f, 0.95f, (i + rng_f(&t->r)) / n);
        int k = (int)(s * nseg);
        if (k >= nseg) k = nseg - 1;
        float f = s * nseg - k;
        V3 p = lerp3(pts[k], pts[k + 1], f);
        V3 pd = norm(sub(pts[k + 1], pts[k]));
        float pr = mixf(rad[k], rad[k + 1], f);
        // a child: turned off the parent by `down`, around it by the golden angle
        V3 side, b2;
        basis(pd, &side, &b2);
        V3 axis = rot_axis(side, pd, phase + i * golden);
        float ang = S->down[level] * (0.8f + 0.4f * rng_f(&t->r));
        V3 cd = norm(rot_axis(pd, axis, ang));
        float cl = length * S->lr[level] * (0.75f + 0.5f * rng_f(&t->r));
        if (level == 0) cl *= 0.6f + 0.6f * sinf(PI * fminf(1, (1 - s) / (1 - S->crown_base + 0.01f)) * 0.9f + 0.2f);
        branch(t, p, cd, cl, fmaxf(pr * 0.62f, 0.002f), level + 1);
    }
}

static void leaves_out(TreeCtx *t, float size, V3 centre) {
    mb_material(card_mat(t->leafmat));
    for (int i = 0; i < t->nleaf; i++) {
        V3 p = t->leafp[i];
        // the card faces outward from the crown, with a tilt toward the sky
        V3 out = norm(add(sub(p, centre), v3(0, 0.6f, 0)));
        V3 n = norm(add(out, scl(rand_unit(&t->r), 0.8f)));
        V3 u, v;
        basis(n, &u, &v);
        float a = rng_f(&t->r) * TAU;
        V3 du = add(scl(u, cosf(a)), scl(v, sinf(a))), dv = cross(n, du);
        float s = size * (0.75f + 0.5f * rng_f(&t->r));
        card(p, scl(du, s), scl(dv, s));
    }
}

static void conifer(TreeCtx *t) {
    const Species *S = t->S;
    float H = t->H, r0 = S->trunk_r * H;
    V3 pts[2] = {t->base, mad(t->base, v3(0, 1, 0), H)};
    float rad[2] = {r0, r0 * 0.08f};
    mb_material(t->barkmat);
    mb_tube(pts, rad, 2, 10, 1);
    V3 fp[3] = {mad(t->base, v3(0, -1, 0), 0.3f), t->base, mad(t->base, v3(0, 1, 0), r0 * 3)};
    float fr[3] = {r0 * 1.8f, r0 * 1.4f, r0};
    mb_tube(fp, fr, 3, 10, 1);
    // whorls from the crown base to the top, shorter upward (a cone), drooping
    float y = S->crown_base * H;
    int whorl = 0;
    while (y < H * 0.97f) {
        float rel = (y - S->crown_base * H) / (H * (1 - S->crown_base));
        float L = H * 0.33f * (1 - rel) * (0.85f + 0.3f * rng_f(&t->r)) + 0.15f;
        int n = 5 + (int)(rng_f(&t->r) * 3);
        float ph = rng_f(&t->r) * TAU;
        for (int i = 0; i < n; i++) {
            float a = ph + TAU * i / n + rng_f(&t->r) * 0.4f;
            V3 dir = norm(v3(cosf(a), -0.25f - 0.3f * (1 - rel) + 0.25f * rng_f(&t->r), sinf(a)));
            V3 o = mad(t->base, v3(0, 1, 0), y);
            // the branch: a drooping tube
            V3 bp[6];
            float br[6];
            V3 d = dir;
            bp[0] = o;
            for (int k = 0; k < 6; k++) {
                if (k) { d = norm(add(d, v3(0, -0.08f, 0))); bp[k] = mad(bp[k - 1], d, L / 5); }
                br[k] = r0 * 0.35f * (1 - rel * 0.6f) * (1 - k / 6.0f) + 0.004f;
            }
            mb_material(t->barkmat);
            mb_tube(bp, br, 6, 4, 1);
            // needle sprays along it, bigger near the middle
            int ns = 3 + (int)(L * 3);
            for (int k = 0; k < ns; k++) {
                float s = 0.15f + 0.85f * (k + rng_f(&t->r)) / ns;
                int kk = (int)(s * 5);
                if (kk > 4) kk = 4;
                V3 p = lerp3(bp[kk], bp[kk + 1], s * 5 - kk);
                leaf_at(t, add(p, scl(rand_unit(&t->r), 0.08f)), d);
            }
        }
        whorl++;
        y += H * 0.045f * (0.8f + 0.4f * rng_f(&t->r)) + 0.12f;
    }
    // needle cards: flat-ish sprays, facing up and out
    mb_material(card_mat(t->leafmat));
    float s0 = S->leaf * fmaxf(H / 10, 0.4f);
    for (int i = 0; i < t->nleaf; i++) {
        V3 p = t->leafp[i], dir = t->leafn[i];
        V3 up = norm(add(v3(0, 1, 0), scl(rand_unit(&t->r), 0.5f)));
        V3 du = norm(sub(dir, scl(up, dot(dir, up))));
        V3 dv = cross(up, du);
        float s = s0 * (0.8f + 0.5f * rng_f(&t->r));
        card(p, scl(du, s), scl(dv, s * 0.7f));
        // a second, steeper card through the same spray (volume from every side)
        V3 n2 = norm(add(dv, v3(0, 0.7f, 0)));
        card(p, scl(du, s * 0.9f), scl(cross(n2, du), s * 0.6f));
    }
}

typedef struct { float w, h, seed; } Spindle;
static V3 spindle_disp(V3 u, void *user) {
    Spindle *s = user;
    float y = u.y * 0.5f + 0.5f;                     // 0 bottom .. 1 top
    float prof = powf(sinf(PI * powf(y, 0.75f)), 0.8f) * (1 - 0.2f * y);
    float n = fbm3(v3(u.x * 3 + s->seed, u.y * 6, u.z * 3), 4);
    float r = s->w * prof * (1 + 0.25f * n);
    return v3(u.x * r, y * s->h, u.z * r);
}
static void cypress(TreeCtx *t) {
    float H = t->H, W = H * 0.08f;   // an Italian cypress: about a sixth as wide as it is tall
    float r0 = t->S->trunk_r * H;
    V3 pts[2] = {mad(t->base, v3(0, -1, 0), 0.2f), mad(t->base, v3(0, 1, 0), H * 0.3f)};
    float rad[2] = {r0 * 1.3f, r0};
    mb_material(t->barkmat);
    mb_tube(pts, rad, 2, 8, 1);
    // the dense core
    Spindle s = {W, H, rng_f(&t->r) * 10};
    Xf keep = mb_get_xf();
    mb_set_xf(xf_mul(keep, xf_trs(t->base, 0, 1)));
    mb_material(t->leafmat);
    mb_blob(4, spindle_disp, &s);
    mb_set_xf(keep);
    // tufts on its surface, sticking out: the flame-like outline
    mb_material(card_mat(t->leafmat));
    int n = (int)(H * H * 9);
    for (int i = 0; i < n; i++) {
        V3 u = rand_unit(&t->r);
        V3 p = add(t->base, spindle_disp(u, &s));
        V3 out = norm(v3(u.x, 0.4f, u.z));
        V3 du = norm(add(v3(0, 1, 0), scl(rand_unit(&t->r), 0.6f)));
        V3 dv = norm(cross(out, du));
        float sz = t->S->leaf * H / 10 * (0.6f + 0.6f * rng_f(&t->r));
        card(mad(p, out, sz * 0.3f), scl(du, sz * 1.4f), scl(dv, sz * 0.8f));
    }
}

// tall pine of a swamp forest: a long bare trunk, a few limbs near the top carrying flat pads of foliage
static void tallpine(TreeCtx *t) {
    const Species *S = t->S;
    float H = t->H, r0 = S->trunk_r * H;
    V3 pts[10];
    float rad[10];
    V3 d = v3(0, 1, 0);
    pts[0] = t->base;
    rad[0] = r0;
    for (int i = 1; i < 10; i++) {
        d = norm(add(d, scl(v3(rng_f(&t->r) - 0.5f, 0, rng_f(&t->r) - 0.5f), 0.04f)));
        d = norm(add(d, v3(0, 0.1f, 0)));
        pts[i] = mad(pts[i - 1], d, H / 9);
        rad[i] = r0 * (1 - 0.75f * i / 9.0f);
    }
    mb_material(t->barkmat);
    mb_tube(pts, rad, 10, 14, 1);
    V3 fp[3] = {mad(t->base, v3(0, -1, 0), 0.4f), t->base, mad(t->base, v3(0, 1, 0), r0 * 4)};
    float fr[3] = {r0 * 2.2f, r0 * 1.6f, r0};
    mb_tube(fp, fr, 3, 14, 1);
    // a couple of dead stubs lower down
    for (int i = 0; i < 3; i++) {
        float s = 0.3f + 0.35f * rng_f(&t->r);
        V3 o = mad(t->base, v3(0, 1, 0), s * H);
        float a = rng_f(&t->r) * TAU;
        V3 dd = norm(v3(cosf(a), 0.2f, sinf(a)));
        V3 sp[2] = {o, mad(o, dd, H * 0.05f * (0.5f + rng_f(&t->r)))};
        float sr[2] = {r0 * 0.25f, r0 * 0.04f};
        mb_tube(sp, sr, 2, 5, 1);
    }
    // limbs with pads
    int n = 5 + (int)(rng_f(&t->r) * 4);
    for (int i = 0; i < n; i++) {
        float s = mixf(S->crown_base, 0.98f, (i + rng_f(&t->r)) / n);
        V3 o = mad(t->base, v3(0, 1, 0), s * H);
        float a = rng_f(&t->r) * TAU;
        float L = H * 0.16f * (1.2f - s) * (0.7f + 0.6f * rng_f(&t->r)) + 0.4f;
        V3 dd = norm(v3(cosf(a), 0.25f + 0.2f * rng_f(&t->r), sinf(a)));
        V3 bp[4] = {o, mad(o, dd, L * 0.4f), mad(mad(o, dd, L * 0.75f), v3(0, 1, 0), L * 0.08f), mad(mad(o, dd, L), v3(0, 1, 0), L * 0.1f)};
        float br[4] = {r0 * 0.3f, r0 * 0.22f, r0 * 0.14f, r0 * 0.06f};
        mb_material(t->barkmat);
        mb_tube(bp, br, 4, 6, 1);
        // a pad: a flattened cloud of cards around the limb's end
        V3 pc = bp[3];
        float pr = L * 0.55f + 0.3f;
        int nc = (int)(pr * pr * 40) + 12;
        for (int k = 0; k < nc; k++) {
            float rr = pr * sqrtf(rng_f(&t->r)), aa = rng_f(&t->r) * TAU;
            V3 p = add(pc, v3(rr * cosf(aa), (rng_f(&t->r) - 0.3f) * pr * 0.35f * (1 - rr / pr), rr * sinf(aa)));
            leaf_at(t, p, v3(0, 1, 0));
        }
    }
    mb_material(card_mat(t->leafmat));
    for (int i = 0; i < t->nleaf; i++) {
        V3 p = t->leafp[i];
        V3 nn = norm(add(v3(0, 1, 0), scl(rand_unit(&t->r), 0.7f)));
        V3 u, v;
        basis(nn, &u, &v);
        float s = S->leaf * (0.7f + 0.6f * rng_f(&t->r)) * fmaxf(H / 20, 0.5f);
        card(p, scl(u, s), scl(v, s));
    }
}

void asset_tree(int sp, V3 base, float height, float rot, int seed, int leafmat, int barkmat) {
    if (sp < 0 || sp >= TREE_COUNT) sp = TREE_OAK;
    const Species *S = &SPECIES[sp];
    TreeCtx t = {S, rng_seed(seed, 101), height, base, leafmat >= 0 ? leafmat : mat_find(S->leafmat),
                 barkmat >= 0 ? barkmat : mat_find(S->barkmat), 0, 0, 0, 0};
    char nm[48];
    snprintf(nm, sizeof nm, "%s tree", S->name);
    mb_begin_object(nm, 0);
    obj_place(base, rot);
    mb_set_xf(xf_identity());
    if (S->kind == 1) conifer(&t);
    else if (S->kind == 2) cypress(&t);
    else if (S->kind == 3) tallpine(&t);
    else {
        float r0 = S->trunk_r * height;
        float a = rng_f(&t.r) * 0.15f;
        V3 dir = norm(v3(sinf(a) * cosf(rot), 1, sinf(a) * sinf(rot)));
        branch(&t, base, dir, height * (S->kind == 4 ? 0.75f : 0.62f), r0, 0);
        if (S->kind != 4 && t.nleaf) {
            V3 c = vs(0);
            for (int i = 0; i < t.nleaf; i++) c = add(c, t.leafp[i]);
            c = scl(c, 1.0f / t.nleaf);
            leaves_out(&t, S->leaf * height / 10, c);
        }
    }
    free(t.leafp); free(t.leafn);
    mb_end_object();
}

// --------------------------------------------------------------------------------------------- small plants
typedef struct { float sx, sy, sz, rough, seed; } Lump;
static V3 lump_disp(V3 u, void *user) {
    Lump *l = user;
    float n = fbm3(v3(u.x * 2.2f + l->seed, u.y * 2.2f, u.z * 2.2f), 4);
    float r = 1 + l->rough * n;
    V3 p = v3(u.x * l->sx * r, u.y * l->sy * r, u.z * l->sz * r);
    if (p.y < -l->sy * 0.25f) p.y = -l->sy * 0.25f + (p.y + l->sy * 0.25f) * 0.15f;   // a flat-ish underside
    return p;
}

void asset_bush(V3 base, float size, int seed, int leafmat) {
    Rng r = rng_seed(seed, 202);
    if (leafmat < 0) leafmat = mat_find("leaves");
    mb_begin_object("bush", 0);
    obj_place(base, 0);
    // a dark inner mass (so the bush is never see-through) under a deep shell of leaf clusters that break its outline
    Lump L = {size * 0.5f, size * 0.38f, size * 0.5f, 0.35f, rng_f(&r) * 9};
    Lump Li = {size * 0.36f, size * 0.27f, size * 0.36f, 0.3f, L.seed};
    mb_set_xf(xf_trs(add(base, v3(0, size * 0.3f, 0)), rng_f(&r) * TAU, 1));
    mb_material(leafmat);
    mb_blob(3, lump_disp, &Li);
    mb_set_xf(xf_identity());
    mb_material(card_mat(leafmat));
    int n = (int)(size * size * 170) + 50;
    for (int i = 0; i < n; i++) {
        V3 u = rand_unit(&r);
        if (u.y < -0.3f) u.y = -u.y * 0.3f;
        float depth = 0.55f + 0.5f * sqrtf(rng_f(&r));          // from inside the mass out past the outline
        V3 p = add(add(base, v3(0, size * 0.3f, 0)), scl(lump_disp(u, &L), depth));
        V3 nn = norm(add(u, scl(rand_unit(&r), 0.8f)));
        V3 a, b;
        basis(nn, &a, &b);
        float s = size * 0.2f * (0.7f + 0.6f * rng_f(&r));
        card(p, scl(a, s), scl(b, s));
    }
    mb_end_object();
}

// a clump of grass blades: curved, tapering ribbons that lean out from the root
static void blade(Rng *r, V3 root, float h, float w, float lean, float az) {
    V3 out = v3(cosf(az), 0, sinf(az));
    V3 side = v3(-out.z, 0, out.x);
    // a little twist so not every blade is flat to the eye
    side = norm(add(side, scl(out, (rng_f(r) - 0.5f) * 1.2f)));
    const int N = 5;
    int prev_l = -1, prev_r = -1;
    for (int i = 0; i <= N; i++) {
        float s = (float)i / N;
        float bend = lean * s * s;
        V3 c = add(root, add(scl(out, bend * h), v3(0, h * s * (1 - 0.35f * lean * s), 0)));
        float ww = w * (1 - s * 0.92f);
        V3 tang = norm(add(scl(out, 2 * lean * s * h), v3(0, h, 0)));
        V3 n = norm(cross(side, tang));
        int a = mb_vert(sub(c, scl(side, ww * 0.5f)), n, 0, s), b = mb_vert(add(c, scl(side, ww * 0.5f)), n, 1, s);
        if (prev_l >= 0) mb_quad(prev_l, prev_r, b, a);
        prev_l = a; prev_r = b;
    }
}
void asset_grass_clump(V3 base, float height, int blades, int seed, int mat) {
    Rng r = rng_seed(seed, 303);
    mb_material(mat >= 0 ? mat : mat_find("grass"));
    for (int i = 0; i < blades; i++) {
        float az = rng_f(&r) * TAU;
        V3 root = add(base, v3((rng_f(&r) - 0.5f) * height * 0.25f, -0.01f, (rng_f(&r) - 0.5f) * height * 0.25f));
        float h = height * (0.55f + 0.6f * rng_f(&r));
        blade(&r, root, h, height * 0.035f * (0.7f + 0.6f * rng_f(&r)), 0.15f + 0.6f * rng_f(&r), az);
    }
}

void asset_flower(V3 base, float height, int seed, int petalmat) {
    Rng r = rng_seed(seed, 404);
    float h = height * (0.7f + 0.5f * rng_f(&r));
    float lean = (rng_f(&r) - 0.5f) * 0.3f, az = rng_f(&r) * TAU;
    V3 top = add(base, v3(cosf(az) * lean * h, h, sinf(az) * lean * h));
    V3 mid = add(base, v3(cosf(az) * lean * h * 0.3f, h * 0.55f, sinf(az) * lean * h * 0.3f));
    V3 pts[3] = {base, mid, top};
    float rad[3] = {height * 0.02f + 0.002f, height * 0.016f + 0.0015f, height * 0.012f + 0.001f};
    mb_material(mat_find("grass"));
    mb_tube(pts, rad, 3, 4, 1);
    // two leaves on the stem
    for (int k = 0; k < 2; k++) blade(&r, lerp3(base, mid, 0.3f + 0.3f * k), h * 0.35f, h * 0.08f, 0.8f, az + PI * k + 0.5f);
    // the head: a petal card facing up and toward the viewer, and a centre
    mb_material(card_mat(petalmat >= 0 ? petalmat : mat_find("petals")));
    V3 n = norm(v3((rng_f(&r) - 0.5f) * 0.6f, 1, -0.6f - 0.4f * rng_f(&r)));
    V3 a, b;
    basis(n, &a, &b);
    float s = height * 0.16f * (0.8f + 0.4f * rng_f(&r));
    card(top, scl(a, s), scl(b, s));
}

void asset_fern(V3 base, float size, int seed, int mat) {
    Rng r = rng_seed(seed, 505);
    if (mat < 0) {
        mat = mat_find("fern");
        if (mat < 0) { Material m = SC.mat[mat_find("leaves")]; snprintf(m.name, sizeof m.name, "fern"); m.color = v3(0.12f, 0.3f, 0.06f); m.color2 = v3(0.05f, 0.16f, 0.03f); m.translucent = 0.4f; mat = mat_add(&m); }
    }
    mb_material(mat);
    int fronds = 7 + (int)(rng_f(&r) * 5);
    for (int f = 0; f < fronds; f++) {
        float az = TAU * f / fronds + rng_f(&r) * 0.5f;
        float L = size * (0.7f + 0.5f * rng_f(&r));
        V3 out = v3(cosf(az), 0, sinf(az)), side = v3(-out.z, 0, out.x);
        float rise = 0.9f + 0.4f * rng_f(&r);
        // the rachis: up and out, arching over
        const int N = 14;
        V3 prev = base;
        for (int i = 1; i <= N; i++) {
            float s = (float)i / N;
            V3 p = add(base, add(scl(out, L * s * 0.85f), v3(0, L * (rise * s - (rise + 0.2f) * s * s * 0.9f), 0)));
            V3 tg = norm(sub(p, prev));
            float pl = L * 0.22f * sinf(PI * fminf(1, s * 1.15f)) * (1 - s * 0.3f);
            if (pl > 0.004f) {
                V3 nn = norm(cross(tg, side));
                for (int sd = -1; sd <= 1; sd += 2) {
                    // a leaflet: a narrow triangle pair, swept toward the tip and drooping
                    V3 dir = norm(add(scl(side, (float)sd), add(scl(tg, 0.45f), v3(0, -0.25f, 0))));
                    V3 tip = mad(p, dir, pl);
                    V3 wv = scl(tg, pl * 0.18f);
                    int a = mb_vert(sub(p, wv), nn, 0, 0), b = mb_vert(add(p, wv), nn, 1, 0);
                    int c = mb_vert(tip, nn, 0.5f, 1), m = mb_vert(add(mad(p, dir, pl * 0.5f), scl(wv, 0.6f)), nn, 1, 0.5f);
                    int m2 = mb_vert(sub(mad(p, dir, pl * 0.5f), scl(wv, 0.6f)), nn, 0, 0.5f);
                    mb_quad(a, b, m, m2);
                    mb_tri(m2, m, c);
                }
            }
            prev = p;
        }
    }
}

void asset_reeds(V3 base, float height, int seed) {
    Rng r = rng_seed(seed, 606);
    // stems rising from the lake bed stand as tall above the water as those on the bank
    if (SC.water.on && base.y < SC.water.level) height += SC.water.level - base.y;
    int n = 14 + (int)(rng_f(&r) * 14);
    int gm = mat_find("grass"), dm = mat_find("dry grass");
    for (int i = 0; i < n; i++) {
        V3 root = add(base, v3((rng_f(&r) - 0.5f) * 0.45f, 0, (rng_f(&r) - 0.5f) * 0.45f));
        mb_material(rng_f(&r) < 0.65f ? gm : dm);
        blade(&r, root, height * (0.75f + 0.45f * rng_f(&r)), 0.012f + 0.008f * rng_f(&r), 0.05f + 0.2f * rng_f(&r), rng_f(&r) * TAU);
        if (rng_f(&r) < 0.18f) {     // a bulrush: a thin stalk and a slim dark head near its top
            float h = height * (0.9f + 0.25f * rng_f(&r));
            V3 top = add(root, v3((rng_f(&r) - 0.5f) * 0.06f, h, (rng_f(&r) - 0.5f) * 0.06f));
            V3 pts[2] = {root, top};
            float rad[2] = {0.004f, 0.0025f};
            mb_material(gm);
            mb_tube(pts, rad, 2, 4, 1);
            mb_material(mat_find("bark"));
            V3 h0 = lerp3(root, top, 0.8f), h1 = lerp3(root, top, 0.93f);
            mb_cylinder(h0, h1, 0.011f, 0.011f, 8, 3);
        }
    }
}

typedef struct { float sx, sy, sz, seed, ridge; } RockP;
static V3 rock_disp(V3 u, void *user) {
    RockP *p = user;
    float r = ridged3(v3(u.x * 1.8f + p->seed, u.y * 1.8f, u.z * 1.8f), 5);
    float n = fbm3(v3(u.x * 3 + p->seed, u.y * 3, u.z * 3), 4);
    // facets: pull toward a few random planes
    float k = 1 + p->ridge * (r - 0.5f) * 0.5f + 0.12f * n;
    V3 q = v3(u.x * p->sx * k, u.y * p->sy * k, u.z * p->sz * k);
    if (q.y < -p->sy * 0.3f) q.y = -p->sy * 0.3f;
    return q;
}
void asset_rock(V3 base, float size, float rot, int seed, int mat) {
    Rng r = rng_seed(seed, 707);
    mb_begin_object("rock", 0);
    obj_place(base, rot);
    RockP p = {size * (0.45f + 0.15f * rng_f(&r)), size * (0.28f + 0.15f * rng_f(&r)), size * (0.4f + 0.15f * rng_f(&r)), rng_f(&r) * 20, 0.6f + 0.6f * rng_f(&r)};
    mb_set_xf(xf_trs(add(base, v3(0, p.sy * 0.15f, 0)), rot, 1));
    mb_material(mat >= 0 ? mat : mat_find("rock"));
    mb_blob(size > 0.6f ? 4 : 3, rock_disp, &p);
    mb_end_object();
}

void asset_lilypad(V3 c, float r, int seed, int mat) {
    Rng rg = rng_seed(seed, 808);
    mb_material(mat >= 0 ? mat : mat_find("lily pad"));
    float notch = rng_f(&rg) * TAU, nw = 0.35f;
    int seg = 20;
    int ci = mb_vert(add(c, v3(0, 0.012f, 0)), v3(0, 1, 0), 0.5f, 0.5f);
    int prev = -1, first = -1;
    for (int i = 0; i <= seg; i++) {
        float a = notch + nw * 0.5f + (TAU - nw) * i / seg;
        float rr = r * (0.97f + 0.06f * rng_f(&rg));
        V3 p = add(c, v3(cosf(a) * rr, 0.006f + 0.006f * sinf(a * 3), sinf(a) * rr));
        int v = mb_vert(p, v3(0, 1, 0), 0.5f + 0.5f * cosf(a), 0.5f + 0.5f * sinf(a));
        if (prev >= 0) mb_tri(ci, v, prev);
        else first = v;
        prev = v;
    }
    (void)first;
    if (rng_f(&rg) < 0.25f) {        // a water lily
        int pm = mat_find("petals");
        mb_material(card_mat(pm));
        for (int k = 0; k < 2; k++) {
            V3 n = norm(v3(0.2f * (k ? 1 : -1), 1, -0.3f));
            V3 a, b;
            basis(n, &a, &b);
            card(add(c, v3(0, 0.04f + 0.02f * k, 0)), scl(a, r * 0.45f), scl(b, r * 0.45f));
        }
    }
}

void asset_mushroom(V3 base, float size, int seed) {
    Rng r = rng_seed(seed, 909);
    float h = size * (0.7f + 0.6f * rng_f(&r));
    V3 top = add(base, v3((rng_f(&r) - 0.5f) * 0.2f * h, h, 0));
    V3 pts[3] = {base, lerp3(base, top, 0.5f), top};
    float rad[3] = {size * 0.13f, size * 0.1f, size * 0.09f};
    mb_material(mat_find("ceramic"));
    mb_tube(pts, rad, 3, 8, 1);
    int cap = mat_find("mushroom cap");
    if (cap < 0) { Material m = SC.mat[mat_find("plastic")]; snprintf(m.name, sizeof m.name, "mushroom cap"); m.color = v3(0.55f, 0.08f, 0.04f); m.color2 = v3(0.9f, 0.85f, 0.75f); m.rough = 0.45f; cap = mat_add(&m); }
    mb_material(cap);
    Lump L = {size * 0.4f, size * 0.22f, size * 0.4f, 0.05f, rng_f(&r) * 5};
    Xf keep = mb_get_xf();
    mb_set_xf(xf_mul(keep, xf_trs(top, 0, 1)));
    mb_blob(2, lump_disp, &L);
    mb_set_xf(keep);
}

// ivy over a wall face: o its lower-left corner, up and across unit vectors, the size of the sheet
void asset_ivy(V3 o, V3 up, V3 across, float height, float width, int seed) {
    Rng r = rng_seed(seed, 1010);
    V3 out = norm(cross(across, up));
    int lm = mat_find("ivy");
    if (lm < 0) { Material m = SC.mat[mat_find("leaves")]; snprintf(m.name, sizeof m.name, "ivy"); m.color = v3(0.06f, 0.18f, 0.04f); m.color2 = v3(0.03f, 0.1f, 0.025f); m.rough = 0.4f; lm = mat_add(&m); }
    int n = (int)(height * width * 70);
    mb_material(card_mat(lm));
    for (int i = 0; i < n; i++) {
        float a = rng_f(&r), b = powf(rng_f(&r), 0.7f);   // denser low down
        V3 p = add(o, add(scl(across, a * width), scl(up, b * height)));
        p = mad(p, out, 0.02f + 0.05f * rng_f(&r));
        V3 nn = norm(add(out, scl(rand_unit(&r), 0.5f)));
        V3 u, v;
        basis(nn, &u, &v);
        float s = 0.07f + 0.05f * rng_f(&r);
        card(p, scl(u, s), scl(v, s));
    }
}

// ---------------------------------------------------------------------------------------------------- scatter
int scatter(float z1, float z2, float per_m2, float lo, float hi, int seed, int on_water, scatter_fn fn, void *user) {
    float z0 = SC.st.z0, k = SC.st.k;
    z1 = fmaxf(z1, z0 + 0.3f);
    if (z2 <= z1) return 0;
    float a1 = sq(z1 - z0), a2 = sq(z2 - z0);
    float area = k * (a2 - a1) * 0.5f;
    long n = (long)(area * per_m2 + 0.5f);
    if (n > 400000) n = 400000;
    Rng r = rng_seed(seed, 1111);
    int placed = 0;
    for (long i = 0; i < n; i++) {
        // depth with density in proportion to the repeat's width there; a stratified copy coordinate
        float z = z0 + sqrtf(a1 + (a2 - a1) * rng_f(&r));
        float c = fractf((float)i * 0.6180339887f + 0.31f * seed) - 0.5f;
        c += (rng_f(&r) - 0.5f) * 0.02f;
        float x = c * k * (z - z0);
        float th = terrain_h(x, z);
        int water = SC.water.on && z > SC.water.from + 0.5f && th < SC.water.level - 0.15f;
        if (on_water >= 0 && on_water != water) continue;        // -1: on land or in the shallows alike (reeds)
        if (on_water < 0 && water && th < SC.water.level - 0.8f) continue;
        float y = water && on_water >= 0 ? SC.water.level : th;
        if (on_water >= 0 && !water && SC.water.on && y < SC.water.level + 0.02f) continue;
        fn(v3(x, y, z), mixf(lo, hi, rng_f(&r)), rng_f(&r) * TAU, (int)rng_u(&r), user);
        placed++;
    }
    return placed;
}
