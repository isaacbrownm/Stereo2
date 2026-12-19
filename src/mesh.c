// mesh.c - building the canonical scene: objects, vertices, triangles, and the basic shapes the assets are made of.
#include "sm.h"

Scene SC;

static Xf CUR;
static int CUR_MAT, CUR_OBJ = -1;
static uint8_t CUR_FLAGS;

Xf xf_identity(void) { Xf x = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}}; return x; }
Xf xf_trs(V3 t, float a, float s) {
    float c = cosf(a) * s, n = sinf(a) * s;
    Xf x = {{c, 0, n, t.x, 0, s, 0, t.y, -n, 0, c, t.z}};
    return x;
}
Xf xf_from_basis(V3 o, V3 ax, V3 ay, V3 az) {
    Xf x = {{ax.x, ay.x, az.x, o.x, ax.y, ay.y, az.y, o.y, ax.z, ay.z, az.z, o.z}};
    return x;
}
Xf xf_mul(Xf a, Xf b) {         // a after b
    Xf r;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            r.m[i * 4 + j] = a.m[i * 4] * b.m[j] + a.m[i * 4 + 1] * b.m[4 + j] + a.m[i * 4 + 2] * b.m[8 + j];
        r.m[i * 4 + 3] = a.m[i * 4] * b.m[3] + a.m[i * 4 + 1] * b.m[7] + a.m[i * 4 + 2] * b.m[11] + a.m[i * 4 + 3];
    }
    return r;
}
V3 xf_p(const Xf *x, V3 p) {
    const float *m = x->m;
    return v3(m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
              m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]);
}
V3 xf_v(const Xf *x, V3 p) {
    const float *m = x->m;
    return v3(m[0] * p.x + m[1] * p.y + m[2] * p.z, m[4] * p.x + m[5] * p.y + m[6] * p.z, m[8] * p.x + m[9] * p.y + m[10] * p.z);
}
V3 xf_n(const Xf *x, V3 n) {    // inverse transpose, by the cofactors
    const float *m = x->m;
    V3 c0 = v3(m[0], m[4], m[8]), c1 = v3(m[1], m[5], m[9]), c2 = v3(m[2], m[6], m[10]);
    V3 r0 = cross(c1, c2), r1 = cross(c2, c0), r2 = cross(c0, c1);
    return norm(v3(r0.x * n.x + r1.x * n.y + r2.x * n.z, r0.y * n.x + r1.y * n.y + r2.y * n.z, r0.z * n.x + r1.z * n.y + r2.z * n.z));
}

void mb_set_xf(Xf x) { CUR = x; }
Xf mb_get_xf(void) { return CUR; }
void mb_material(int m) { CUR_MAT = m < 0 ? 0 : m; }
void mb_flags(uint8_t f) { CUR_FLAGS = f; }

int MB_GROUP = -1;
void mb_begin_object(const char *name, int flags) {
    if (SC.nobj == SC.cobj) { SC.cobj = SC.cobj ? SC.cobj * 2 : 64; SC.obj = realloc(SC.obj, sizeof(Object) * SC.cobj); }
    Object *o = &SC.obj[SC.nobj];
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "%s", name ? name : "thing");
    o->flags = flags;
    o->t0 = o->t1 = SC.nt;
    o->bmin = vs(1e30f); o->bmax = vs(-1e30f);
    o->scale = 1;
    o->seed = (int)hash32(SC.nobj * 7919u + 13);
    o->group = MB_GROUP;
    CUR_OBJ = SC.nobj++;
    CUR = xf_identity();
    CUR_FLAGS = 0;
}
void mb_end_object(void) {
    if (CUR_OBJ >= 0) SC.obj[CUR_OBJ].t1 = SC.nt;
    CUR_OBJ = -1;
    CUR = xf_identity();
}

// the triangle count when each vertex was made: no earlier triangle can use it (smooth normals start there)
static int *VTRI, VTCAP;
int mb_vert(V3 p, V3 n, float u, float v) {
    if (SC.nv == SC.cv) { SC.cv = SC.cv ? SC.cv * 2 : 1 << 16; SC.vert = realloc(SC.vert, sizeof(Vert) * SC.cv); }
    if (SC.nv >= VTCAP) { VTCAP = SC.cv > VTCAP * 2 ? SC.cv : VTCAP * 2 + 1024; VTRI = realloc(VTRI, sizeof(int) * VTCAP); }
    VTRI[SC.nv] = SC.nt;
    Vert *w = &SC.vert[SC.nv];
    w->p = xf_p(&CUR, p);
    w->n = xf_n(&CUR, n);
    w->u = u; w->v = v;
    if (CUR_OBJ >= 0) {
        Object *o = &SC.obj[CUR_OBJ];
        o->bmin = v3(fminf(o->bmin.x, w->p.x), fminf(o->bmin.y, w->p.y), fminf(o->bmin.z, w->p.z));
        o->bmax = v3(fmaxf(o->bmax.x, w->p.x), fmaxf(o->bmax.y, w->p.y), fmaxf(o->bmax.z, w->p.z));
    }
    return SC.nv++;
}
int mb_vmark(void) { return SC.nv; }
int mb_mark(void) { return SC.nt; }

void mb_tri(int a, int b, int c) {
    if (SC.nt == SC.ct) {
        SC.ct = SC.ct ? SC.ct * 2 : 1 << 16;
        SC.tri = realloc(SC.tri, sizeof(int) * 3 * SC.ct);
        SC.tmat = realloc(SC.tmat, sizeof(uint16_t) * SC.ct);
        SC.tobj = realloc(SC.tobj, sizeof(int) * SC.ct);
        SC.tflag = realloc(SC.tflag, SC.ct);
    }
    // drop degenerate triangles (they only cost time)
    V3 e1 = sub(SC.vert[b].p, SC.vert[a].p), e2 = sub(SC.vert[c].p, SC.vert[a].p);
    if (dot(cross(e1, e2), cross(e1, e2)) < 1e-18f) return;
    int i = SC.nt++;
    SC.tri[i * 3] = a; SC.tri[i * 3 + 1] = b; SC.tri[i * 3 + 2] = c;
    SC.tmat[i] = (uint16_t)CUR_MAT;
    SC.tobj[i] = CUR_OBJ;
    SC.tflag[i] = CUR_FLAGS;
}
void mb_quad(int a, int b, int c, int d) { mb_tri(a, b, c); mb_tri(a, c, d); }

void mb_smooth_normals(int v0) {
    for (int i = v0; i < SC.nv; i++) SC.vert[i].n = vs(0);
    if (v0 >= SC.nv) return;
    for (int t = VTRI[v0]; t < SC.nt; t++) {
        int *q = SC.tri + t * 3;
        if (q[0] < v0 && q[1] < v0 && q[2] < v0) continue;
        V3 n = cross(sub(SC.vert[q[1]].p, SC.vert[q[0]].p), sub(SC.vert[q[2]].p, SC.vert[q[0]].p));
        for (int k = 0; k < 3; k++) if (q[k] >= v0) SC.vert[q[k]].n = add(SC.vert[q[k]].n, n);
    }
    for (int i = v0; i < SC.nv; i++) SC.vert[i].n = norm(SC.vert[i].n);
}

// ------------------------------------------------------------------------------------------------------- shapes
void mb_grid(V3 o, V3 du, V3 dv, int nu, int nv_) {
    V3 n = norm(cross(dv, du));
    int base = SC.nv;
    for (int j = 0; j <= nv_; j++)
        for (int i = 0; i <= nu; i++)
            mb_vert(add(o, add(scl(du, (float)i / nu), scl(dv, (float)j / nv_))), n, (float)i / nu, (float)j / nv_);
    for (int j = 0; j < nv_; j++)
        for (int i = 0; i < nu; i++) {
            int a = base + j * (nu + 1) + i;
            mb_quad(a, a + nu + 1, a + nu + 2, a + 1);
        }
}

void mb_box(V3 lo, V3 hi) {
    V3 d = sub(hi, lo);
    // six faces, each a quad facing out (u, v in metres so textures keep their size)
    struct { V3 o, du, dv; } f[6] = {
        {v3(lo.x, lo.y, lo.z), v3(d.x, 0, 0), v3(0, d.y, 0)},          // front (-z)
        {v3(hi.x, lo.y, hi.z), v3(-d.x, 0, 0), v3(0, d.y, 0)},         // back
        {v3(lo.x, lo.y, hi.z), v3(0, 0, -d.z), v3(0, d.y, 0)},         // left
        {v3(hi.x, lo.y, lo.z), v3(0, 0, d.z), v3(0, d.y, 0)},          // right
        {v3(lo.x, hi.y, lo.z), v3(d.x, 0, 0), v3(0, 0, d.z)},          // top
        {v3(lo.x, lo.y, hi.z), v3(d.x, 0, 0), v3(0, 0, -d.z)},         // bottom
    };
    for (int i = 0; i < 6; i++) {
        V3 n = norm(cross(f[i].dv, f[i].du));
        float lu = len(f[i].du), lv = len(f[i].dv);
        int a = mb_vert(f[i].o, n, 0, 0), b = mb_vert(add(f[i].o, f[i].du), n, lu, 0);
        int c = mb_vert(add(add(f[i].o, f[i].du), f[i].dv), n, lu, lv), e = mb_vert(add(f[i].o, f[i].dv), n, 0, lv);
        mb_quad(a, e, c, b);
    }
}

void mb_sphere(V3 c, float r, int seg) {
    int rings = seg / 2 < 3 ? 3 : seg / 2, base = SC.nv;
    for (int j = 0; j <= rings; j++) {
        float th = PI * j / rings;
        for (int i = 0; i <= seg; i++) {
            float ph = TAU * i / seg;
            V3 n = v3(sinf(th) * cosf(ph), cosf(th), sinf(th) * sinf(ph));
            mb_vert(mad(c, n, r), n, (float)i / seg, (float)j / rings);
        }
    }
    for (int j = 0; j < rings; j++)
        for (int i = 0; i < seg; i++) {
            int a = base + j * (seg + 1) + i;
            mb_quad(a, a + 1, a + seg + 2, a + seg + 1);
        }
}

void mb_disc(V3 c, V3 n, float r, int seg) {
    V3 t, b;
    basis(n, &t, &b);
    int ci = mb_vert(c, n, 0.5f, 0.5f), first = SC.nv;
    for (int i = 0; i < seg; i++) {
        float a = TAU * i / seg;
        mb_vert(add(c, add(scl(t, cosf(a) * r), scl(b, sinf(a) * r))), n, 0.5f + 0.5f * cosf(a), 0.5f + 0.5f * sinf(a));
    }
    for (int i = 0; i < seg; i++) mb_tri(ci, first + (i + 1) % seg, first + i);
}

void mb_cylinder(V3 a, V3 b, float ra, float rb, int seg, int caps) {
    V3 pts[2] = {a, b};
    float rad[2] = {ra, rb};
    mb_tube(pts, rad, 2, seg, 1);
    V3 ax = norm(sub(b, a));
    if (caps & 1) mb_disc(a, neg(ax), ra, seg);
    if (caps & 2 && rb > 0) mb_disc(b, ax, rb, seg);
}

// A tube along a polyline, its rings turned with a frame carried along the curve (no twist).
void mb_tube(const V3 *p, const float *r, int n, int seg, float vscale) {
    if (n < 2) return;
    V3 t0 = norm(sub(p[1], p[0])), u, w;
    basis(t0, &u, &w);
    int base = SC.nv;
    float vacc = 0;
    for (int i = 0; i < n; i++) {
        V3 t = i == 0 ? t0 : i == n - 1 ? norm(sub(p[i], p[i - 1])) : norm(sub(p[i + 1], p[i - 1]));
        // parallel transport: remove the tangent part of u
        u = norm(sub(u, scl(t, dot(u, t))));
        w = cross(t, u);
        if (i) vacc += len(sub(p[i], p[i - 1]));
        for (int k = 0; k <= seg; k++) {
            float a = TAU * k / seg;
            V3 d = add(scl(u, cosf(a)), scl(w, sinf(a)));
            mb_vert(mad(p[i], d, r[i]), d, (float)k / seg, vacc * vscale);
        }
    }
    for (int i = 0; i < n - 1; i++)
        for (int k = 0; k < seg; k++) {
            int a = base + i * (seg + 1) + k;
            mb_quad(a, a + seg + 1, a + seg + 2, a + 1);
        }
}

// ------------------------------------------------------------------------------------- blobs (rocks, canopies)
// An icosphere subdivided `subdiv` times; every vertex moved by fn; smooth normals.
typedef struct { int a, b, v; } EdgeMid;
static int mid_lookup(EdgeMid *tab, int cap, int a, int b, int *nvl, V3 *P) {
    if (a > b) { int t = a; a = b; b = t; }
    uint32_t h = hash32((uint32_t)a * 92821u ^ (uint32_t)b) % (uint32_t)cap;
    while (tab[h].v >= 0) {
        if (tab[h].a == a && tab[h].b == b) return tab[h].v;
        h = (h + 1) % cap;
    }
    tab[h].a = a; tab[h].b = b; tab[h].v = (*nvl)++;
    P[tab[h].v] = norm(add(P[a], P[b]));
    return tab[h].v;
}
void mb_blob(int subdiv, mb_disp_fn fn, void *user) {
    float t = (1 + sqrtf(5)) / 2;
    V3 iv[12] = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                 {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    int ifc[20][3] = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2},
                      {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5},
                      {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    int nf = 20, maxf = 20, maxv = 12;
    for (int s = 0; s < subdiv; s++) maxf *= 4;
    maxv = maxf / 2 + 2;
    V3 *P = malloc(sizeof(V3) * maxv);
    int (*F)[3] = malloc(sizeof(int) * 3 * maxf), (*F2)[3] = malloc(sizeof(int) * 3 * maxf);
    int nvl = 12;
    for (int i = 0; i < 12; i++) P[i] = norm(iv[i]);
    memcpy(F, ifc, sizeof ifc);
    for (int s = 0; s < subdiv; s++) {
        int cap = nf * 4 + 7;
        EdgeMid *tab = malloc(sizeof(EdgeMid) * cap);
        for (int i = 0; i < cap; i++) tab[i].v = -1;
        int m = 0;
        for (int f = 0; f < nf; f++) {
            int a = F[f][0], b = F[f][1], c = F[f][2];
            int ab = mid_lookup(tab, cap, a, b, &nvl, P), bc = mid_lookup(tab, cap, b, c, &nvl, P), ca = mid_lookup(tab, cap, c, a, &nvl, P);
            int q[4][3] = {{a, ab, ca}, {b, bc, ab}, {c, ca, bc}, {ab, bc, ca}};
            memcpy(F2[m], q, sizeof q);
            m += 4;
        }
        free(tab);
        nf = m;
        int (*tt)[3] = F; F = F2; F2 = tt;
    }
    int base = SC.nv;
    for (int i = 0; i < nvl; i++) {
        V3 q = fn ? fn(P[i], user) : P[i];
        mb_vert(q, P[i], 0.5f + atan2f(P[i].z, P[i].x) / TAU, acosf(clampf(P[i].y, -1, 1)) / PI);
    }
    // wind every face outward (the table's order is tested once: all faces share it)
    V3 fa = P[F[0][0]], fb = P[F[0][1]], fc = P[F[0][2]];
    int out = dot(cross(sub(fb, fa), sub(fc, fa)), add(add(fa, fb), fc)) > 0;
    for (int f = 0; f < nf; f++)
        if (out) mb_tri(base + F[f][0], base + F[f][1], base + F[f][2]);
        else mb_tri(base + F[f][0], base + F[f][2], base + F[f][1]);
    mb_smooth_normals(base);
    free(P); free(F); free(F2);
}
