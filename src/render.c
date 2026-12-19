// render.c - the renderer: the tracer over every copy, surfaces in the frame, the path tracer, lights, water, fog.
//
// Each pixel: an eye ray into the sheared world.  What it meets is shaded in the frame of its canonical point (sm.h),
// so every repeat of a point gets the same light.  The water is a horizontal mirror, and a horizontal mirror commutes
// with the shear: what it reflects is followed in the world itself, so a reflection lies at the depth of its virtual
// image (under the water, as deep as the reflected thing is far) and still repeats exactly.
#include "sm.h"
#include <omp.h>
#define SHEARTRACE_IMPLEMENTATION
#include "sheartrace.h"

static st_scene *BVH;
static st_scene *BVH_EYE;               // the director's warped scene, for eye rays (0: none)
static float *TV;                       // v0, e1, e2 per triangle (engine coordinates: z - z0)
static unsigned char *FL;
static Material *MATS;

#define ZE(z) ((z) - SC.st.z0)

void scene_init(void) {
    memset(&SC, 0, sizeof SC);
    SC.st.W = 1920; SC.st.H = 1080; SC.st.cam_h = 1.6f;
    SC.water.deep = v3(0.01f, 0.03f, 0.04f);
    SC.water.shallow = v3(0.03f, 0.07f, 0.06f);
    SC.water.ripple = 1;
    SC.fog.density = 0.0012f; SC.fog.height = 60; SC.fog.mist = 0; SC.fog.mist_h = 2;
    SC.fog.color = v3(1, 1, 1); SC.fog.anisotropy = 0.6f; SC.fog.shafts = 1;
    SC.look.exposure = 0; SC.look.contrast = 1; SC.look.saturation = 1; SC.look.punch = 0.8f; SC.look.lamps = 1; SC.look.bloom = 0.04f;
    SC.look.lift = vs(0); SC.look.gain = vs(1);
    SC.look.spp = 64; SC.look.bounces = 3; SC.look.clamp_ind = 8;
    SC.sky.sun_size = 0.0093f; SC.sky.turbidity = 2.5f; SC.sky.sky_gain = 1; SC.sky.tint = vs(1);
    SC.sky.sun_dir = norm(v3(-0.3f, 0.25f, 1));
    Material m = mat_default();
    mat_add(&m);                        // material 0: the default
    noise_init(1);
}

// ---------------------------------------------------------------------------------------------- the hit filter
// Joined things are clipped to their own repeat (so their copies tile exactly); leaf cards cut out by their alpha.
static int hit_filter(void *user, int prim, float t, float u, float v, const float o[3], const float d[3]) {
    (void)user;
    if (prim >= SC.nt) return 0;
    unsigned char f = FL[prim];
    if (f & ST_F_CLIP) {
        float x = o[0] + d[0] * t, z = o[2] + d[2] * t;
        float c = x / (SC.st.k * fmaxf(z, 1e-5f));
        if (c < -0.5f || c >= 0.5f) return 1;
    }
    if (f & ST_F_ALPHA) {
        const int *q = SC.tri + prim * 3;
        const Vert *a = &SC.vert[q[0]], *b = &SC.vert[q[1]], *c = &SC.vert[q[2]];
        float w = 1 - u - v;
        float tu = w * a->u + u * b->u + v * c->u, tv = w * a->v + u * b->v + v * c->v;
        V3 pc = v3(o[0] + d[0] * t, o[1] + d[1] * t, o[2] + d[2] * t + SC.st.z0);
        if (user) { int ob = SC.tobj[prim]; pc = dir_unwarp(ob >= 0 ? SC.obj[ob].group : -1, pc); }
        if (mat_alpha(&MATS[SC.tmat[prim]], tu, tv, pc) < 0.5f) return 1;
    }
    return 0;
}

void scene_finish(void) {
    MATS = SC.mat;
    int nt = SC.nt, ns = 0;
    // made lights at the scene's lamp strength (once)
    static int lamps_done = 0;
    if (!lamps_done) { for (int i = 0; i < SC.nlight; i++) SC.light[i].color = scl(SC.light[i].color, SC.look.lamps); lamps_done = 1; }
    // a glowing ball smaller than a few pixels is not traced (it would be missed or come out as a ragged ring):
    // post_glows draws it, round, after the render
    for (int i = 0; i < SC.nlight; i++) {
        Light *L = &SC.light[i];
        if (L->visible && L->r * SC.st.f / fmaxf(L->p.z, 0.1f) < 2.5f) L->visible = 2;
    }
    for (int i = 0; i < SC.nlight; i++) if (SC.light[i].visible == 1) ns++;
    TV = malloc(sizeof(float) * 9 * (nt + 1));
    FL = malloc(nt + ns + 1);
    float *sph = malloc(sizeof(float) * 4 * (ns + 1));
    float ymin = 1e30f, ymax = -1e30f, zmax = 0, zmin = 1e30f;
    for (int t = 0; t < nt; t++) {
        const int *q = SC.tri + t * 3;
        V3 a = SC.vert[q[0]].p, b = SC.vert[q[1]].p, c = SC.vert[q[2]].p;
        float *o = TV + t * 9;
        o[0] = a.x; o[1] = a.y; o[2] = ZE(a.z);
        o[3] = b.x - a.x; o[4] = b.y - a.y; o[5] = b.z - a.z;
        o[6] = c.x - a.x; o[7] = c.y - a.y; o[8] = c.z - a.z;
        ymin = fminf(ymin, fminf(a.y, fminf(b.y, c.y)));
        ymax = fmaxf(ymax, fmaxf(a.y, fmaxf(b.y, c.y)));
        zmax = fmaxf(zmax, fmaxf(a.z, fmaxf(b.z, c.z)));
        zmin = fminf(zmin, fminf(a.z, fminf(b.z, c.z)));
        const Material *m = &SC.mat[SC.tmat[t]];
        int of = SC.tobj[t] >= 0 ? SC.obj[SC.tobj[t]].flags : 0;
        unsigned char f = 0;
        if (!(of & (OBJ_NOSHADOW | OBJ_GROUND)) && m->transmit < 0.5f && maxc(m->emit) <= 0) f |= ST_F_SHADOW;
        if (m->transmit >= 0.5f) f |= ST_F_GLASS;
        if (m->alpha > 0) f |= ST_F_ALPHA;
        if (of & OBJ_JOIN) f |= ST_F_CLIP;
        FL[t] = f | SC.tflag[t];
    }
    int si = 0;
    for (int i = 0; i < SC.nlight; i++) {
        const Light *L = &SC.light[i];
        if (L->visible != 1) continue;
        sph[si * 4] = L->p.x; sph[si * 4 + 1] = L->p.y; sph[si * 4 + 2] = ZE(L->p.z); sph[si * 4 + 3] = L->r;
        FL[nt + si] = 0;                // a glowing ball casts no shadow: its light comes from it
        ymin = fminf(ymin, L->p.y - L->r); ymax = fmaxf(ymax, L->p.y + L->r); zmax = fmaxf(zmax, L->p.z + L->r); zmin = fminf(zmin, L->p.z - L->r);
        si++;
    }
    if (nt == 0 && ns == 0) {           // an empty scene still needs a tree
        float tri[9] = {0, -1000, 1e6f, 1e-3f, 0, 0, 0, 1e-3f, 0};
        memcpy(TV, tri, sizeof tri);
        FL[0] = 0; nt = 1; ymin = -1001; ymax = -999; zmax = 1e6f; zmin = 1e5f;
    }
    BVH = st_build(nt, TV, ns, sph, FL);
    st_set_filter(BVH, hit_filter, 0);
    if (ZE(zmin) < 0.02f) say("warning", "something reaches nearer than the picture plane (%.2f m): it cannot be shown in depth", SC.st.z0);
    float bmn[3] = {-1, ymin - 0.01f, fmaxf(ZE(zmin) - 0.01f, 0.02f)}, bmx[3] = {1, ymax + 0.01f, ZE(zmax) + 1};
    st_set_world(BVH, SC.st.k, bmn, bmx);
    SC.bvh = BVH;
    SC.ymin = ymin; SC.ymax = ymax; SC.zmax = zmax;
    // the director: plan from a look at the scene as built, then a warped copy of it for eye rays
    director_plan();
    if (SC.dir.on) {
        float *TW = malloc(sizeof(float) * 9 * (nt + 1)), *sw = malloc(sizeof(float) * 4 * (ns + 1));
        float wy0 = 1e30f, wy1 = -1e30f, wz0 = 1e30f, wz1 = 0;
        for (int t = 0; t < nt && t < SC.nt; t++) {
            const int *q = SC.tri + t * 3;
            int g = SC.tobj[t] >= 0 ? SC.obj[SC.tobj[t]].group : -1;
            V3 a = dir_warp(g, SC.vert[q[0]].p), b = dir_warp(g, SC.vert[q[1]].p), c = dir_warp(g, SC.vert[q[2]].p);
            float *o = TW + t * 9;
            o[0] = a.x; o[1] = a.y; o[2] = ZE(a.z);
            o[3] = b.x - a.x; o[4] = b.y - a.y; o[5] = b.z - a.z;
            o[6] = c.x - a.x; o[7] = c.y - a.y; o[8] = c.z - a.z;
            wy0 = fminf(wy0, fminf(a.y, fminf(b.y, c.y))); wy1 = fmaxf(wy1, fmaxf(a.y, fmaxf(b.y, c.y)));
            wz0 = fminf(wz0, fminf(a.z, fminf(b.z, c.z))); wz1 = fmaxf(wz1, fmaxf(a.z, fmaxf(b.z, c.z)));
        }
        if (SC.nt == 0) memcpy(TW, TV, sizeof(float) * 9);
        for (int i = 0, j = 0; i < SC.nlight; i++) {
            const Light *L = &SC.light[i];
            if (L->visible != 1) continue;
            V3 p = dir_warp(L->group, L->p);
            float r = L->r * p.z / fmaxf(L->p.z, 1e-3f);
            sw[j * 4] = p.x; sw[j * 4 + 1] = p.y; sw[j * 4 + 2] = ZE(p.z); sw[j * 4 + 3] = r;
            wy0 = fminf(wy0, p.y - r); wy1 = fmaxf(wy1, p.y + r); wz0 = fminf(wz0, p.z - r); wz1 = fmaxf(wz1, p.z + r);
            j++;
        }
        BVH_EYE = st_build(nt, TW, ns, sw, FL);
        st_set_filter(BVH_EYE, hit_filter, (void *)1);
        float wmn[3] = {-1, wy0 - 0.01f, fmaxf(ZE(wz0) - 0.01f, 0.02f)}, wmx[3] = {1, wy1 + 0.01f, ZE(wz1) + 1};
        st_set_world(BVH_EYE, SC.st.k, wmn, wmx);
        free(TW); free(sw);
    }
}

// ------------------------------------------------------------------------------------------------------ tracing
typedef struct {
    int kind;           // 0 nothing, 1 triangle, 2 light ball, 3 water
    float t;
    int prim, copy;
    float u, v;
} Hit;

// How many copies a ray may cross: eye rays all of them; bounce light and shadows a few rows to the side, beyond
// which a sideways ray would meet the same row again and again (a cap on cost that the picture does not see).
static __thread int LIMIT_BOUNCE = 1 << 30;
static int trace(V3 o, V3 d, float tmin, float tmax, int mode, Hit *h) {
    ST_COPY_LIMIT = LIMIT_BOUNCE;
    float oo[3] = {o.x, o.y, ZE(o.z)}, dd[3] = {d.x, d.y, d.z};
    st_hit g;
    h->kind = 0;
    h->t = tmax;
    if (st_world(BVH, oo, dd, tmin, tmax, mode, &g)) {
        h->t = g.t; h->prim = g.prim; h->copy = g.copy; h->u = g.u; h->v = g.v;
        h->kind = g.prim < SC.nt ? 1 : 2;
    }
    if (mode == ST_CLOSEST && SC.water.on && fabsf(d.y) > 1e-7f) {
        float tw = (SC.water.level - o.y) / d.y;
        if (tw > tmin && tw < h->t) {
            float z = o.z + d.z * tw;
            if (z > SC.water.from) { h->kind = 3; h->t = tw; }
        }
    }
    return h->kind;
}
static int occluded(V3 o, V3 d, float tmax) {
    ST_COPY_LIMIT = 24;
    float oo[3] = {o.x, o.y, ZE(o.z)}, dd[3] = {d.x, d.y, d.z};
    st_hit g;
    return st_world(BVH, oo, dd, 1e-4f, tmax, ST_SHADOW, &g);
}

// what an eye ray through picture point (sx, sy) meets in the scene as built: its depth and object (the director's look)
int render_probe(float sx, float sy, float *z, int *obj) {
    const Stereo *st = &SC.st;
    V3 eye = v3(0, st->cam_h, 0), d = norm(v3(sx - st->W * 0.5f, st->hrow - sy, st->f));
    Hit h;
    if (!trace(eye, d, 1e-4f, 1e7f, ST_CLOSEST, &h)) return 0;
    *z = eye.z + d.z * h.t;
    *obj = h.kind == 1 ? SC.tobj[h.prim] : h.kind == 3 ? -1000 : -1;
    return 1;
}
// an eye ray in the director's warped scene: the water is found where the ray meets it in the scene as built (the
// warp keeps every picture row, so the ray crosses its level at the same depth), then moved to its warped depth
static int trace_eye(V3 o, V3 d, Hit *h) {
    ST_COPY_LIMIT = 1 << 30;
    float oo[3] = {o.x, o.y, ZE(o.z)}, dd[3] = {d.x, d.y, d.z};
    st_hit g;
    h->kind = 0;
    h->t = 1e7f;
    if (st_world(BVH_EYE, oo, dd, 1e-4f, 1e7f, ST_CLOSEST, &g)) {
        h->t = g.t; h->prim = g.prim; h->copy = g.copy; h->u = g.u; h->v = g.v;
        h->kind = g.prim < SC.nt ? 1 : 2;
    }
    if (SC.water.on && d.y < -1e-7f) {
        float zw = o.z + d.z * (SC.water.level - o.y) / d.y;
        if (zw > SC.water.from) {
            float tw = (dir_zw(-1, zw, SC.water.level) - o.z) / d.z;
            if (tw > 1e-4f && tw < h->t) { h->kind = 3; h->t = tw; }
        }
    }
    return h->kind;
}

// ------------------------------------------------------------------------------------------------------- frame
// A frame: the world sheared by -c (sm.h).  Directions and normals go between the frame and the world.
static inline V3 to_world_dir(float c, V3 d) { return v3(d.x + c * SC.st.k * d.z, d.y, d.z); }
static inline V3 to_frame_dir(float c, V3 d) { return v3(d.x - c * SC.st.k * d.z, d.y, d.z); }
static inline V3 to_frame_pt(float c, V3 p) { return v3(p.x - c * SC.st.k * (p.z - SC.st.z0), p.y, p.z); }
// a canonical normal, of the copy m, seen in frame c
static inline V3 normal_frame(float c, int m, V3 n) { return norm(v3(n.x, n.y, n.z + (c - m) * SC.st.k * n.x)); }
static inline V3 copy_of(V3 p, int m) { return v3(p.x + m * SC.st.k * (p.z - SC.st.z0), p.y, p.z); }

typedef struct {
    V3 pw;              // the world point
    V3 pc;              // its canonical point
    V3 pf;              // its point in the path's frame
    int copy, mat, obj, kind, prim;
    ShadeIn in;
} Surf;

static void surface(const Hit *h, V3 o, V3 d, Surf *s) {
    s->kind = h->kind;
    s->copy = h->copy;
    s->pw = mad(o, d, h->t);
    s->prim = h->prim;
    s->in.tri = -1;                       // (import: per-vertex tangents and colours are read by the material)
    if (h->kind == 1) {
        const int *q = SC.tri + h->prim * 3;
        const Vert *a = &SC.vert[q[0]], *b = &SC.vert[q[1]], *c = &SC.vert[q[2]];
        float u = h->u, v = h->v, w = 1 - u - v;
        s->pc = add(add(scl(a->p, w), scl(b->p, u)), scl(c->p, v));
        V3 ng = norm(cross(sub(b->p, a->p), sub(c->p, a->p)));
        V3 ns = norm(add(add(scl(a->n, w), scl(b->n, u)), scl(c->n, v)));
        if (dot(ng, ns) < 0) ng = neg(ng);
        s->mat = SC.tmat[h->prim];
        s->obj = SC.tobj[h->prim];
        s->in.u = w * a->u + u * b->u + v * c->u;
        s->in.v = w * a->v + u * b->v + v * c->v;
        s->in.nc = ns; s->in.ngc = ng;
        s->in.tri = h->prim; s->in.bu = u; s->in.bv = v;
    } else if (h->kind == 2) {
        int li = h->prim - SC.nt, k = -1;
        for (int i = 0; i < SC.nlight; i++) if (SC.light[i].visible == 1 && ++k == li) { li = i; break; }
        s->obj = -1 - li;                 // a light ball: -1 - its light
        s->mat = 0;
        s->pc = sub(s->pw, v3(h->copy * SC.st.k * (s->pw.z - SC.st.z0), 0, 0));
        s->in.nc = s->in.ngc = norm(sub(s->pc, SC.light[li].p));
        s->in.u = s->in.v = 0;
    } else {                              // water
        s->copy = (int)floorf(copy_coord(s->pw) + 0.5f);
        s->pc = copy_of(s->pw, -s->copy);
        s->obj = -1000;
        s->mat = 0;
        s->in.nc = s->in.ngc = v3(0, 1, 0);
        s->in.u = s->in.v = 0;
    }
    s->in.pc = s->pc;
    s->in.c = copy_coord(s->pc);
    s->in.obj = s->obj;
    s->in.join = s->obj >= 0 && (SC.obj[s->obj].flags & OBJ_JOIN);
    if (s->obj >= 0) {
        const Object *ob = &SC.obj[s->obj];
        s->in.pl = roty(sub(s->pc, ob->pos), -ob->rot);
        s->in.pl = scl(s->in.pl, 1 / ob->scale);
    } else s->in.pl = s->pc;
}

// What an eye ray met, as built: with the director on, the hit in the warped scene is carried back to the scene as
// built, onto its own triangle along the eye's line, so it is shaded like any other point; *zsep: the depth its
// separation follows (the warped one).
static void surface_eye(const Hit *h, V3 o, V3 d, Surf *s, float *zsep) {
    if (!BVH_EYE) { surface(h, o, d, s); *zsep = s->pw.z; return; }
    V3 pw = mad(o, d, h->t);
    *zsep = pw.z;
    if (h->kind == 1) {
        int ob = SC.tobj[h->prim], g = ob >= 0 ? SC.obj[ob].group : -1;
        V3 q = dir_unwarp(g, copy_of(pw, -h->copy));
        const int *t = SC.tri + h->prim * 3;
        V3 a = SC.vert[t[0]].p, e1 = sub(SC.vert[t[1]].p, a), e2 = sub(SC.vert[t[2]].p, a), n = cross(e1, e2);
        V3 E = v3(0, SC.st.cam_h, 0), l = sub(q, E);
        float dn = dot(n, l);
        if (fabsf(dn) > 1e-20f) { float m = dot(n, sub(a, E)) / dn; if (m > 0.8f && m < 1.25f) q = mad(E, l, m); }
        V3 vq = sub(q, a);
        float d00 = dot(e1, e1), d01 = dot(e1, e2), d11 = dot(e2, e2), d20 = dot(vq, e1), d21 = dot(vq, e2), den = d00 * d11 - d01 * d01;
        Hit h2 = *h;
        if (fabsf(den) > 1e-30f) { h2.u = (d11 * d20 - d01 * d21) / den; h2.v = (d00 * d21 - d01 * d20) / den; }
        surface(&h2, o, d, s);
        s->pw = copy_of(s->pc, h->copy);
    } else if (h->kind == 2) {
        surface(h, o, d, s);
        const Light *L = &SC.light[-1 - s->obj];
        V3 n = norm(sub(copy_of(pw, -h->copy), dir_warp(L->group, L->p)));
        s->pc = s->in.pc = s->in.pl = mad(L->p, n, L->r);
        s->in.nc = s->in.ngc = n;
        s->in.c = copy_coord(s->pc);
        s->pw = copy_of(s->pc, h->copy);
    } else {
        float z = dir_zinv(-1, pw.z, (pw.y - SC.st.cam_h) / pw.z), c = copy_coord(pw);
        V3 pu = v3(c * SC.st.k * (z - SC.st.z0), SC.water.level, z);
        surface(h, pu, vs(0), s);            // the water's point is all surface() takes from the ray
    }
}

// ------------------------------------------------------------------------------------------------------- BSDF
static inline float ggx_D(float nh, float a2) { float d = nh * nh * (a2 - 1) + 1; return a2 / (PI * d * d + 1e-12f); }
static inline float smith_G1(float nv, float a2) { return 2 * nv / (nv + sqrtf(a2 + (1 - a2) * nv * nv) + 1e-12f); }
static inline V3 schlick(V3 f0, float c) { float m = powf(1 - sat(c), 5); return add(f0, scl(sub(vs(1), f0), m)); }
static inline float fresnel_diel(float ci, float eta) {
    float s2 = (1 - ci * ci) / (eta * eta);   // eta = n_t / n_i
    if (s2 >= 1) return 1;
    float ct = sqrtf(1 - s2);
    float rs = (ci - eta * ct) / (ci + eta * ct), rp = (eta * ci - ct) / (eta * ci + ct);
    return 0.5f * (rs * rs + rp * rp);
}

typedef struct { Bsdf b; V3 n; V3 f0; float a2, pspec, ptrans; } BsdfX;

static void bsdf_prep(BsdfX *x, V3 wo) {
    const Bsdf *b = &x->b;
    x->n = b->n;
    float ro = fmaxf(b->rough, 0.03f);
    x->a2 = ro * ro * ro * ro;
    x->f0 = lerp3(vs(0.04f), b->albedo, b->metal);
    float no = fmaxf(dot(x->n, wo), 1e-4f);
    float fs = lum(schlick(x->f0, no));
    x->pspec = b->metal > 0.5f ? 1 : clampf(fs * 2.5f + (1 - b->rough) * 0.1f, 0.06f, 0.9f);
    x->ptrans = b->translucent > 0 ? (1 - x->pspec) * clampf(b->translucent, 0, 0.5f) : 0;
}

// f * |cos| for light arriving from wi, seen from wo
static V3 bsdf_eval(const BsdfX *x, V3 wo, V3 wi, float *pdf) {
    const Bsdf *b = &x->b;
    V3 n = x->n;
    float ni = dot(n, wi), no = fmaxf(dot(n, wo), 1e-4f);
    V3 f = vs(0);
    float p = 0;
    if (ni > 0) {
        V3 h = norm(add(wi, wo));
        float nh = fmaxf(dot(n, h), 0), vh = fmaxf(dot(wo, h), 1e-4f);
        float D = ggx_D(nh, x->a2), G = smith_G1(ni, x->a2) * smith_G1(no, x->a2);
        V3 F = schlick(x->f0, vh);
        V3 spec = scl(F, D * G / (4 * no) );            // times ni / ni
        float kd = (1 - b->metal) * (1 - b->translucent * 0.8f);
        float fd = (1 - lum(schlick(x->f0, no)) * 0.9f);
        V3 diff = scl(b->albedo, kd * fd * ni / PI);
        if (b->sheen > 0) diff = add(diff, scl(b->albedo, b->sheen * powf(1 - no, 4) * ni / PI));
        f = add(spec, diff);
        float pd = (1 - x->pspec - x->ptrans) * ni / PI;
        float ps = x->pspec * D * smith_G1(no, x->a2) / (4 * no);   // VNDF pdf of wi
        p = pd + ps;
    } else if (b->translucent > 0) {
        float c = -ni;
        f = scl(b->albedo, b->translucent * (1 - b->metal) * c / PI);
        p = x->ptrans * c / PI;
    }
    if (pdf) *pdf = p;
    return f;
}

// Heitz 2018: a visible normal of an isotropic GGX surface
static V3 sample_vndf(V3 wo_l, float a, float u1, float u2) {
    V3 vh = norm(v3(a * wo_l.x, a * wo_l.y, wo_l.z));
    float l2 = vh.x * vh.x + vh.y * vh.y;
    V3 t1 = l2 > 0 ? scl(v3(-vh.y, vh.x, 0), 1 / sqrtf(l2)) : v3(1, 0, 0), t2 = cross(vh, t1);
    float r = sqrtf(u1), phi = TAU * u2, p1 = r * cosf(phi), p2 = r * sinf(phi), s = 0.5f * (1 + vh.z);
    p2 = (1 - s) * sqrtf(fmaxf(0, 1 - p1 * p1)) + s * p2;
    V3 nh = add(add(scl(t1, p1), scl(t2, p2)), scl(vh, sqrtf(fmaxf(0, 1 - p1 * p1 - p2 * p2))));
    return norm(v3(a * nh.x, a * nh.y, fmaxf(nh.z, 0)));
}

static inline V3 cos_dir(V3 n, float u1, float u2) {
    V3 t, b;
    basis(n, &t, &b);
    float r = sqrtf(u1), ph = TAU * u2;
    return norm(add(add(scl(t, r * cosf(ph)), scl(b, r * sinf(ph))), scl(n, sqrtf(fmaxf(0, 1 - u1)))));
}

// Sample a direction; returns the weight f cos / pdf, and *spec = 1 for a delta lobe.
static int bsdf_sample(const BsdfX *x, V3 wo, Rng *r, V3 *wi, V3 *w, int *spec, float *pdf_out) {
    const Bsdf *b = &x->b;
    *spec = 0;
    if (b->transmit >= 0.5f) {                         // smooth glass
        V3 n = x->n;
        float ci = dot(n, wo), eta = b->ior > 1 ? b->ior : 1.5f;
        if (ci < 0) { n = neg(n); ci = -ci; eta = 1 / eta; }
        float F = fresnel_diel(ci, eta);
        *spec = 1;
        if (rng_f(r) < F) { *wi = reflect(neg(wo), n); *w = vs(1); }
        else {
            float e = 1 / eta, k = 1 - e * e * (1 - ci * ci);
            *wi = norm(add(scl(neg(wo), e), scl(n, e * ci - sqrtf(fmaxf(k, 0)))));
            *w = b->albedo;
        }
        if (pdf_out) *pdf_out = 0;
        return 1;
    }
    float u = rng_f(r);
    V3 n = x->n;
    if (u < x->pspec) {
        V3 t, bb;
        basis(n, &t, &bb);
        V3 wol = v3(dot(wo, t), dot(wo, bb), dot(wo, n));
        float a = sqrtf(sqrtf(x->a2));
        V3 hl = sample_vndf(wol, a, rng_f(r), rng_f(r));
        V3 h = add(add(scl(t, hl.x), scl(bb, hl.y)), scl(n, hl.z));
        *wi = reflect(neg(wo), h);
    } else if (u < x->pspec + x->ptrans) {
        *wi = cos_dir(neg(n), rng_f(r), rng_f(r));
    } else {
        *wi = cos_dir(n, rng_f(r), rng_f(r));
    }
    float pdf;
    V3 f = bsdf_eval(x, wo, *wi, &pdf);
    if (pdf <= 1e-8f) return 0;
    *w = scl(f, 1 / pdf);
    if (pdf_out) *pdf_out = pdf;
    return 1;
}

// ------------------------------------------------------------------------------------------------------ lights
// The sun: a disc of angular radius sun_size around sun_dir (frame directions).
static inline V3 sun_sample(Rng *r) {
    V3 t, b, s = SC.sky.sun_dir;
    basis(s, &t, &b);
    float a = SC.sky.sun_size * sqrtf(rng_f(r)), ph = TAU * rng_f(r);
    return norm(add(s, add(scl(t, a * cosf(ph)), scl(b, a * sinf(ph)))));
}

// Light from the sphere lights' copies near a frame point (pf, world pw): one chosen in proportion to what it could
// bring, its shadow tested.
static V3 lights_nee(const BsdfX *x, V3 wo, V3 pf, V3 pw, V3 pback, V3 ngf, float c, Rng *r) {
    if (!SC.nlight) return vs(0);
    enum { MAXC = 48 };
    V3 cand_p[MAXC]; float cand_w[MAXC]; int cand_l[MAXC];
    int n = 0;
    float tot = 0;
    for (int i = 0; i < SC.nlight && n < MAXC; i++) {
        const Light *L = &SC.light[i];
        float dy = L->p.y - pf.y, dz = L->p.z - pf.z;
        if (fabsf(dy) > L->range || fabsf(dz) > L->range) continue;
        float per = SC.st.k * (L->p.z - SC.st.z0);
        // frame x of copy m: L->p.x + (m - c) per
        float base = L->p.x - c * per;
        int m0 = (int)ceilf((pf.x - L->range - base) / per), m1 = (int)floorf((pf.x + L->range - base) / per);
        for (int m = m0; m <= m1 && n < MAXC; m++) {
            V3 lp = v3(base + m * per, L->p.y, L->p.z);
            V3 dv = sub(lp, pf);
            float d2 = dot(dv, dv);
            if (d2 > L->range * L->range) continue;
            float w = lum(L->color) / fmaxf(d2, L->r * L->r) * (1 - sstep(0.5f, 1, sqrtf(d2) / L->range));
            if (w <= 0) continue;
            cand_p[n] = lp; cand_w[n] = w; cand_l[n] = i; n++;
            tot += w;
        }
    }
    if (!n || tot <= 0) return vs(0);
    float u = rng_f(r) * tot, acc = 0;
    int k = 0;
    for (; k < n - 1; k++) { acc += cand_w[k]; if (u < acc) break; }
    const Light *L = &SC.light[cand_l[k]];
    float pk = cand_w[k] / tot;
    // a point on the ball (uniform in its disc seen from pf) for soft shadows
    V3 lp = cand_p[k], dv = sub(lp, pf);
    float dist = len(dv);
    V3 dir = scl(dv, 1 / dist), t, b;
    basis(dir, &t, &b);
    float rr = L->r * sqrtf(rng_f(r)), ph = TAU * rng_f(r);
    V3 target = add(lp, add(scl(t, rr * cosf(ph)), scl(b, rr * sinf(ph))));
    dv = sub(target, pf);
    dist = len(dv);
    dir = scl(dv, 1 / dist);
    float pdf;
    V3 f = bsdf_eval(x, wo, dir, &pdf);
    if (maxc(f) <= 0) return vs(0);
    float d2 = fmaxf(dist * dist, L->r * L->r * 4);
    float fade = 1 - sstep(0.5f, 1, dist / L->range);
    V3 E = scl(L->color, fade / d2);
    // shadow: to just short of the ball
    float tl = dist - L->r * 1.05f;
    if (tl > 1e-3f && occluded(dot(dir, ngf) >= 0 ? pw : pback, to_world_dir(c, dir), tl)) return vs(0);
    return scl(mul(f, E), 1 / pk);
}

static V3 sun_nee(const BsdfX *x, V3 wo, V3 pfront, V3 pback, V3 ngf, float c, Rng *r) {
    if (SC.sky.sun_dir.y < -0.05f || maxc(SC.sky.sun_rad) <= 0) return vs(0);
    V3 L = sun_sample(r);
    float pdf;
    V3 f = bsdf_eval(x, wo, L, &pdf);
    if (maxc(f) <= 0) return vs(0);
    if (occluded(dot(L, ngf) >= 0 ? pfront : pback, to_world_dir(c, L), 1e5f)) return vs(0);
    return mul(f, SC.sky.sun_rad);
}

// ------------------------------------------------------------------------------------------------- the water
// The ripple normal at a canonical water point: a pattern laid out in the repeat's own frame (periodic in the copy
// coordinate), of a size that stays even in the picture.
static V3 water_normal(V3 pc) {
    float c = copy_coord(pc), z = pc.z;
    float a = SC.water.ripple;
    if (a <= 0) return v3(0, 1, 0);
    // copy coordinate across (12 cells per repeat), log depth along: both even in the picture
    float lz = logf(fmaxf(z - SC.st.z0, 0.1f)) * 18;
    float e = 0.02f;
    float h0 = fbm3_px(v3(c * 12, lz, 3.3f), 3, 12);
    float hx = fbm3_px(v3((c + e) * 12, lz, 3.3f), 3, 12);
    float hz = fbm3_px(v3(c * 12, lz + e * 12, 3.3f), 3, 12);
    float sx = (hx - h0) / e, sz = (hz - h0) / (e * 12);
    // slopes in frame directions (x along the repeat, z along the depth), small
    return norm(v3(-sx * 0.0035f * a, 1, -sz * 0.05f * a));
}

static void water_bsdf(Bsdf *b) {
    memset(b, 0, sizeof *b);
    b->albedo = SC.water.deep;
    b->rough = 0.08f;
    b->n = v3(0, 1, 0);
}

// ------------------------------------------------------------------------------------------- the path tracer
static void eval_material(Surf *s, Bsdf *b) {
    if (s->kind == 2) {
        memset(b, 0, sizeof *b);
        const Light *L = &SC.light[-1 - s->obj];
        b->emit = scl(L->color, 1 / (PI * L->r * L->r));
        b->n = s->in.nc;
        return;
    }
    if (s->kind == 3) { water_bsdf(b); return; }
    mat_eval(&SC.mat[s->mat], &s->in, b);
    b->emit = scl(b->emit, SC.look.lamps);
}

// Radiance leaving surface s toward wo (frame c).  depth: bounces so far.  The first emitted light is counted when
// first_emit (an eye ray or a mirror path); sphere-light balls met by bounce rays are not (their light came by NEE).
// The clamp on light that arrives by bounces (a path that finds a tiny bright lamp by chance is a firefly): a
// multiple of the picture's own mean brightness, measured before the render (render()).
static float CLAMP = 1e30f;
static inline V3 clampv(V3 v, float m) { float x = maxc(v); return x > m ? scl(v, m / x) : v; }
static V3 radiance(Surf *s, V3 wo, float c, Rng *r, int maxb, int count_balls, V3 *alb_out, V3 *n_out) {
    V3 L = vs(0), T = vs(1);
    for (int depth = 0;; depth++) {
        Bsdf b;
        eval_material(s, &b);
        // the canonical normal, carried to the frame
        V3 nf = normal_frame(c, s->copy, b.n);
        V3 ngf = normal_frame(c, s->copy, s->in.ngc);
        int thin = b.translucent > 0 || (SC.mat[s->mat].alpha > 0 && s->kind == 1);
        // seen from behind: a thin sheet (a leaf) is lit on that side; a solid surface only if clearly so (a mesh
        // turned inside out) - a grazing hit on the far side of coarse terrain keeps its normal, or it would go black
        float gw = dot(ngf, wo);
        if (gw < 0 && (thin || (b.transmit < 0.5f && gw < -0.15f))) { ngf = neg(ngf); nf = neg(nf); }
        if (b.transmit < 0.5f && dot(nf, wo) < 0.02f) nf = norm(mad(nf, ngf, 0.05f - dot(nf, wo)));
        if (depth == 0) { if (alb_out) *alb_out = b.albedo; if (n_out) *n_out = nf; }
        if (s->kind == 2) { if (count_balls) L = add(L, depth > 0 ? clampv(mul(T, b.emit), CLAMP) : mul(T, b.emit)); break; }
        // glowing surfaces (window panes, lantern paper, flames) are seen, and light their surroundings through the
        // lamps placed with them; met by a bounce they would only make fireflies
        if (depth == 0 || count_balls == 2) L = add(L, mul(T, b.emit));
        b.n = nf;
        BsdfX x = {b};
        bsdf_prep(&x, wo);
        // origin nudged off the surface, along the geometric normal, on the side the light goes
        V3 pw = s->pw;
        float eps = 1e-4f * (1 + s->pw.z * 0.02f);
        V3 ngw = to_world_dir(c, ngf);  // close enough for a nudge
        if (b.transmit < 0.5f) {
            V3 po = mad(pw, ngw, eps), pb = mad(pw, ngw, -eps);
            V3 pf = to_frame_pt(c, po);
            V3 direct = add(sun_nee(&x, wo, po, pb, ngf, c, r), lights_nee(&x, wo, pf, po, pb, ngf, c, r));
            if (depth > 0) {
                direct = clampv(direct, SC.look.clamp_ind);
                L = add(L, clampv(mul(T, direct), CLAMP));
            } else L = add(L, mul(T, direct));
        }
        if (depth >= maxb) break;
        V3 wi, w;
        int spec;
        if (!bsdf_sample(&x, wo, r, &wi, &w, &spec, 0)) break;
        T = mul(T, w);
        if (depth >= 1) {               // russian roulette
            float q = fminf(0.95f, maxc(T));
            if (rng_f(r) >= q) break;
            T = scl(T, 1 / q);
        }
        float side = dot(wi, ngf) >= 0 ? 1.0f : -1.0f;
        V3 o = mad(pw, ngw, eps * side);
        V3 dw = to_world_dir(c, wi);
        Hit h;
        LIMIT_BOUNCE = 10;
        int got = trace(o, dw, 1e-5f, 1e7f, ST_CLOSEST, &h);
        LIMIT_BOUNCE = 1 << 30;
        if (!got) {
            V3 sky = sky_radiance(wi);
            if (!spec) sky = clampv(sky, SC.look.clamp_ind * 4);
            L = add(L, clampv(mul(T, sky), CLAMP * 4));
            break;
        }
        Surf ns;
        surface(&h, o, dw, &ns);
        if (ns.kind == 2 && !spec) break;   // light balls already counted by NEE
        *s = ns;
        wo = neg(wi);
        count_balls = 1;
    }
    return L;
}

// ------------------------------------------------------------------------------------------------- fog (frame)
// Extinction along a segment from height y0 to y1 of length l: exponential haze + low mist.
static float optical_depth(float y0, float y1, float l) {
    const Fog *f = &SC.fog;
    float od = 0;
    if (f->density > 0) {
        float H = f->height, a = expf(-fmaxf(y0, 0) / H), b = expf(-fmaxf(y1, 0) / H);
        od += f->density * l * (fabsf(y1 - y0) > 1e-3f ? H * (a - b) / (y1 - y0) : a);
    }
    if (f->mist > 0) {
        float H = f->mist_h, y0c = y0 - SC.water.level * SC.water.on, y1c = y1 - SC.water.level * SC.water.on;
        float a = expf(-fmaxf(y0c, 0) / H), b = expf(-fmaxf(y1c, 0) / H);
        od += f->mist * l * (fabsf(y1c - y0c) > 1e-3f ? H * (a - b) / (y1c - y0c) : a);
    }
    return od;
}
static inline float hg(float mu, float g) { float d = 1 + g * g - 2 * g * mu; return (1 - g * g) / (4 * PI * d * sqrtf(d)); }

// The fog between the eye and a frame point at distance l along frame direction d (unit).  Returns transmittance;
// adds in-scattered light to *Ls.  With shafts on, the sun is shadow-tested along the way (god rays).
static float fog_segment(V3 d, float l, float c, int shafts, Rng *r, V3 *Ls) {
    const Fog *f = &SC.fog;
    if (f->density <= 0 && f->mist <= 0) return 1;
    V3 eye = v3(0, SC.st.cam_h, 0);
    float y1 = eye.y + d.y * l;
    float od = optical_depth(eye.y, y1, l);
    float T = expf(-od);
    float mu = dot(d, SC.sky.sun_dir);
    float ph = mixf(hg(mu, f->anisotropy), hg(mu, -0.2f), 0.3f) * 4 * PI;   // relative to isotropic
    float vis = 1;
    if (shafts && f->shafts > 0 && SC.sky.sun_dir.y > -0.05f) {
        // where along the segment the in-scattering happens, weighted by the fog: sample a few points
        const int N = 6;
        float hit = 0, u0 = rng_f(r);
        float lm = fminf(l, 400);
        for (int i = 0; i < N; i++) {
            // more samples near the eye where the fog is densest per pixel
            float t = lm * sq((i + u0) / N);
            V3 pf = mad(eye, d, t);
            V3 pw = v3(pf.x + c * SC.st.k * (pf.z - SC.st.z0), pf.y, pf.z);
            V3 L = sun_sample(r);
            if (!occluded(pw, to_world_dir(c, L), 1e5f)) hit += 1;
        }
        vis = mixf(1, hit / N, f->shafts);
    }
    V3 sun = scl(SC.sky.sun_rad, ph * vis / (4 * PI));
    V3 amb = SC.sky.ambient;
    *Ls = scl(mul(add(sun, amb), f->color), 1 - T);
    return T;
}

// ----------------------------------------------------------------------------------------------------- pixels
typedef struct { V3 L, alb, n, can; float sep; int id; } Sample;

static void eye_sample(float sx, float sy, Rng *r, Sample *out) {
    const Stereo *st = &SC.st;
    V3 eye = v3(0, st->cam_h, 0);
    V3 d = norm(v3(sx - st->W * 0.5f, st->hrow - sy, st->f));
    out->id = ID_SKY;
    out->alb = vs(0.5f);
    out->n = v3(0, 0, -1);
    Hit h;
    int maxb = SC.look.bounces;
    if (!(BVH_EYE ? trace_eye(eye, d, &h) : trace(eye, d, 1e-4f, 1e7f, ST_CLOSEST, &h))) {
        float cd = d.x / (st->k * d.z);
        float u = cd - floorf(cd);
        V3 df = norm(to_frame_dir(cd, d));
        V3 sky = sky_picture(df, u);
        V3 Ls = vs(0);
        float T = fog_segment(df, 500, cd, 0, r, &Ls);
        out->L = add(scl(sky, T), Ls);
        out->sep = st->period_px;
        out->can = v3(u, df.y, 1e6f);
        out->alb = sky;
        return;
    }
    Surf s;
    float sepz;
    surface_eye(&h, eye, d, &s, &sepz);
    if (BVH_EYE) d = norm(sub(s.pw, eye));  // the ray to the point as built (the water's reflection follows it)
    float c = s.in.c;
    V3 pf = to_frame_pt(c, s.pc);
    V3 vd = sub(pf, eye);
    float dist = len(vd);
    vd = scl(vd, 1 / dist);
    V3 L;
    // a reflection's twins are the twins of what it reflects (the water's own ripples repeat at another separation):
    // the water pixel is known by the reflected point, so its copies are averaged alike and fuse
    V3 rcan = s.pc;
    if (s.kind == 3) {
        // the water: a mirror (in the world) over a dark body (in the frame)
        V3 nf = water_normal(s.pc);
        V3 wo = neg(vd);
        float cosi = fmaxf(dot(nf, wo), 0.02f);
        float F = fresnel_diel(cosi, 1.333f);
        V3 dr;
        // reflected in the frame (so every copy's ripple tilts alike), carried back to the world
        V3 drf = reflect(norm(to_frame_dir(c, d)), nf);
        if (drf.y < 0.002f) drf.y = 0.002f;
        dr = norm(to_world_dir(c, drf));
        V3 refl;
        Hit h2;
        V3 o2 = mad(s.pw, v3(0, 1, 0), 1e-4f);
        if (!trace(o2, dr, 1e-4f, 1e7f, ST_CLOSEST, &h2) || h2.kind == 3) {
            float cd = dr.x / (st->k * dr.z);
            V3 df = norm(to_frame_dir(cd, dr));
            refl = sky_picture(df, cd - floorf(cd));
            sepz = 1e7f;
            rcan = v3(cd - floorf(cd), df.y, 1e6f);
        } else {
            Surf s2;
            surface(&h2, o2, dr, &s2);
            float c2 = s2.in.c;
            V3 wo2 = norm(to_frame_dir(c2, neg(dr)));
            refl = radiance(&s2, wo2, c2, r, maxb > 2 ? 2 : maxb, 1, 0, 0);
            V3 Ls2 = vs(0);
            float T2 = fog_segment(neg(wo2), h2.t, c2, 0, r, &Ls2);
            refl = add(scl(refl, T2), Ls2);
            // a reflection lies as deep as what it reflects, moved as the director moved that
            sepz = dir_zw(s2.obj >= 0 ? SC.obj[s2.obj].group : -1, s2.pw.z, s2.pc.y);
            rcan = s2.pc;
        }
        // the body: light into the water, scattered back
        Bsdf wb;
        water_bsdf(&wb);
        V3 body = mul(wb.albedo, add(scl(SC.sky.sun_rad, fmaxf(SC.sky.sun_dir.y, 0) / PI), SC.sky.ambient));
        L = add(scl(refl, F), scl(body, 1 - F));
        out->alb = add(scl(refl, F), body);
        out->n = v3(0, 1, 0);
        out->id = ID_WATER;
    } else {
        out->id = s.obj;
        Surf first = s;                  // radiance() walks the path through its argument
        L = radiance(&first, neg(vd), c, r, maxb, 1, &out->alb, &out->n);
    }
    V3 Ls = vs(0);
    float T = fog_segment(vd, dist, c, 1, r, &Ls);
    out->L = add(scl(L, T), Ls);
    out->sep = sepz >= 1e6f ? st->period_px : sep_at(sepz);
    out->can = s.kind == 3 ? rcan : s.pc;
}

void render(Frame *fr, int spp, int verbose) {
    const int W = SC.st.W, H = SC.st.H;
    sky_bake();
    // the picture's mean brightness, from a sparse first look, sets the clamp on bounced light
    {
        CLAMP = 1e30f;
        double ls = 0;
        int cnt = 0;
#pragma omp parallel for reduction(+ : ls, cnt) schedule(dynamic, 1)
        for (int y = 4; y < H; y += 9)
            for (int x = 4; x < W; x += 9) {
                Rng r = rng_seed((uint64_t)y * 7919 + x, 99);
                Sample sm;
                eye_sample(x + 0.5f, y + 0.5f, &r, &sm);
                float l = lum(sm.L);
                if (l > 0 && l == l && l < 1e6f) { ls += log(l + 1e-6); cnt++; }
            }
        float avg = cnt ? (float)exp(ls / cnt) : 1;
        CLAMP = SC.look.clamp_ind * 3 * avg;
        if (verbose) say("note", "mean brightness %.3g: bounced light clamped at %.3g", avg, CLAMP);
    }
    int done = 0;
    double t0 = omp_get_wtime();
#pragma omp parallel for schedule(dynamic, 1)
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            V3 acc = vs(0), alb = vs(0), nrm = vs(0);
            float sep = 0;
            V3 can = vs(0);
            int id = ID_SKY;
            for (int s = 0; s < spp; s++) {
                Rng r = rng_seed(i * 9781u + SC.seed, s);
                // stratified jitter (a rotated rank-1 lattice) in the pixel
                float jx = fractf(0.5f + s * 0.7548777f + h01(hash32((uint32_t)i * 3u + 1)));
                float jy = fractf(0.5f + s * 0.5698403f + h01(hash32((uint32_t)i * 3u + 2)));
                Sample sm;
                eye_sample(x + jx, y + jy, &r, &sm);
                float m = maxc(sm.L);
                if (!(m == m)) continue;                      // NaN guard
                if (m > 4000) sm.L = scl(sm.L, 4000 / m);
                acc = add(acc, sm.L);
                alb = add(alb, sm.alb);
                nrm = add(nrm, sm.n);
                sep += sm.sep;
                if (s == 0) { can = sm.can; id = sm.id; }
            }
            float inv = 1.0f / spp;
            fr->rgb[i * 3] = acc.x * inv; fr->rgb[i * 3 + 1] = acc.y * inv; fr->rgb[i * 3 + 2] = acc.z * inv;
            fr->alb[i * 3] = alb.x * inv; fr->alb[i * 3 + 1] = alb.y * inv; fr->alb[i * 3 + 2] = alb.z * inv;
            V3 nn = norm(nrm);
            fr->nrm[i * 3] = nn.x; fr->nrm[i * 3 + 1] = nn.y; fr->nrm[i * 3 + 2] = nn.z;
            fr->sep[i] = sep * inv;
            fr->can[i * 3] = can.x; fr->can[i * 3 + 1] = can.y; fr->can[i * 3 + 2] = can.z;
            fr->id[i] = id;
        }
        if (verbose) {
#pragma omp atomic
            done++;
            if (omp_get_thread_num() == 0 && done % 16 == 0)
                fprintf(stderr, "\r  rendering %3d%%  (%.0f s)", done * 100 / H, omp_get_wtime() - t0);
        }
    }
    if (verbose) fprintf(stderr, "\r  rendered in %.1f s                \n", omp_get_wtime() - t0);
}

// ------------------------------------------------------------------------------------------------------ glows
// Point-like glowing balls (fireflies, far lamps): a soft round spot at every copy's place in the picture, as
// bright in all as the ball's light, hidden where something nearer stands in front, dimmed by the haze.
void post_glows(Frame *fr) {
    const Stereo *st = &SC.st;
    const int W = st->W, H = st->H;
    for (int li = 0; li < SC.nlight; li++) {
        const Light *L = &SC.light[li];
        if (L->visible != 2) continue;
        V3 p = L->p;
        float z = p.z;
        if (z - st->z0 < 0.05f) continue;
        float rpx = L->r * st->f / z, sig = fmaxf(0.75f, rpx * 0.7f);
        V3 Lb = scl(L->color, 1 / (PI * L->r * L->r));
        V3 E = scl(Lb, PI * rpx * rpx / (2 * PI * sig * sig));      // the spot's peak
        // where the director moved it: same row, same copy coordinate, the warped depth's repeat
        float zw = dir_zw(L->group, z, p.y), cl = copy_coord(p);
        float sb = sep_at(zw), per = period_m(zw);
        float Y = st->hrow - st->f * (p.y - st->cam_h) / z;
        float xw = cl * per;
        int nlo = (int)floorf((-0.5f * W / st->f * zw - xw) / per) - 1, nhi = (int)ceilf((0.5f * W / st->f * zw - xw) / per) + 1;
        int R = (int)ceilf(sig * 3);
        for (int n = nlo; n <= nhi; n++) {
            float xn = xw + n * per;
            float X = W * 0.5f + st->f * xn / zw;
            int cx = (int)floorf(X), cy = (int)floorf(Y);
            if (cx < -R || cx >= W + R || cy < -R || cy >= H + R) continue;
            // hidden?  what the picture holds there is nearer
            int qx = cx < 0 ? 0 : cx >= W ? W - 1 : cx, qy = cy < 0 ? 0 : cy >= H ? H - 1 : cy;
            if (fr->sep[(size_t)qy * W + qx] < sb - 0.6f) continue;
            float dist = sqrtf(sq(p.x + n * period_m(z)) + sq(p.y - st->cam_h) + z * z);
            float T = expf(-optical_depth(st->cam_h, p.y, dist));
            for (int y = cy - R; y <= cy + R; y++) {
                if (y < 0 || y >= H) continue;
                for (int x = cx - R; x <= cx + R; x++) {
                    if (x < 0 || x >= W) continue;
                    size_t i = (size_t)y * W + x;
                    if (fr->sep[i] < sb - 0.6f) continue;
                    float g = expf(-(sq(x + 0.5f - X) + sq(y + 0.5f - Y)) / (2 * sig * sig)) * T;
                    fr->rgb[i * 3] += E.x * g; fr->rgb[i * 3 + 1] += E.y * g; fr->rgb[i * 3 + 2] += E.z * g;
                    if (g > 0.25f * T) fr->sep[i] = sb;          // the spot is seen at its own depth
                }
            }
        }
    }
}
