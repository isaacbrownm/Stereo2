// assets_built.c - built structures: cottages and houses, retaining walls, stone arch bridges, fences, lanterns.
//
// Everything is real geometry with relief, never a plain box: stones bulge out of dark mortar, roof tiles lie in
// overlapping courses with thickness, windows sit in reveals behind frames and sills, doors in their surrounds.
// Everything is deterministic in its seed, and colours vary per instance (material variants, reused by name).
//
// Houses stand at base (the middle of their footprint), turned by rot.  Joined structures (wall, bridge, fence) are
// built for one repeat in wedge coordinates (x in repeats, y and z in metres) and placed with wedge(): continuous
// fabric is OBJ_JOIN (clipped at the repeat edge), discrete stones, blocks and posts are whole objects.
#include "assets.h"
#include <stdarg.h>

// ============================================================================================== small helpers
static inline V3 lin(uint32_t h) {
    return v3(powf(((h >> 16) & 255) / 255.f, 2.2f), powf(((h >> 8) & 255) / 255.f, 2.2f), powf((h & 255) / 255.f, 2.2f));
}
static inline float sgnpow(float x, float e) { return x < 0 ? -powf(-x, e) : powf(x, e); }
static inline float rr(Rng *r, float a, float b) { return rng_range(r, a, b); }
static inline int ri(Rng *r, int n) { int k = (int)(rng_f(r) * n); return k >= n ? n - 1 : k; }
static inline int chance(Rng *r, float p) { return rng_f(r) < p; }
static int same(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (; *a && *b; a++, b++) if ((*a | 32) != (*b | 32)) return 0;
    return !*a && !*b;
}
// a colour varied: overall brightness and a little per channel
static V3 cvar(Rng *r, V3 c, float a) {
    float k = 1 + a * (rng_f(r) - 0.5f) * 2;
    return v3(c.x * k * (1 + a * 0.3f * (rng_f(r) - 0.5f)), c.y * k * (1 + a * 0.3f * (rng_f(r) - 0.5f)),
              c.z * k * (1 + a * 0.3f * (rng_f(r) - 0.5f)));
}

// ================================================================================================ materials
static Material mbase(const char *n) { int i = mat_find(n); return SC.mat[i < 0 ? 0 : i]; }
static int mreg(const Material *m0, const char *fmt, ...) {
    char nm[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(nm, sizeof nm, fmt, ap);
    va_end(ap);
    nm[31] = 0;
    for (int i = 0; i < SC.nmat; i++) if (!strcmp(SC.mat[i].name, nm)) return i;
    Material m = *m0;
    memset(m.name, 0, sizeof m.name);
    memcpy(m.name, nm, strlen(nm) < sizeof m.name - 1 ? strlen(nm) : sizeof m.name - 1);
    return mat_add(&m);
}
static uint32_t qv(V3 c) { return hash3i((int)(c.x * 600), (int)(c.y * 600), (int)(c.z * 600)); }
// a preset with new colours (c2 zero: keep the preset's ratio), moss (<0 keep) and scale (<=0 keep)
static int mvar(const char *base, V3 c1, V3 c2, float moss, float scale) {
    Material m = mbase(base);
    if (c2.x <= 0 && c2.y <= 0 && c2.z <= 0) {
        V3 o = m.color, o2 = m.color2;
        c2 = v3(c1.x * o2.x / fmaxf(o.x, 1e-3f), c1.y * o2.y / fmaxf(o.y, 1e-3f), c1.z * o2.z / fmaxf(o.z, 1e-3f));
    }
    m.color = c1; m.color2 = c2;
    if (moss >= 0) m.moss = moss;
    if (scale > 0) m.scale = scale;
    uint32_t h = hash32(qv(c1) ^ hash32(qv(c2) + (uint32_t)(m.moss * 100) * 7919u + (uint32_t)(m.scale * 1000) * 104729u));
    return mreg(&m, "%.12s#%08x", base, h);
}

// ============================================================================================== mesh pieces
static void quad_n(V3 a, V3 b, V3 c, V3 d, V3 n, const float *uv) {
    int i0 = mb_vert(a, n, uv[0], uv[1]), i1 = mb_vert(b, n, uv[2], uv[3]);
    int i2 = mb_vert(c, n, uv[4], uv[5]), i3 = mb_vert(d, n, uv[6], uv[7]);
    mb_quad(i0, i1, i2, i3);
}
// a flat face o, o+du, o+du+dv, o+dv with normal n, uvs in metres from (u0, v0)
static void face(V3 o, V3 du, V3 dv, V3 n, float u0, float v0) {
    float lu = len(du), lv = len(dv), uv[8] = {u0, v0, u0 + lu, v0, u0 + lu, v0 + lv, u0, v0 + lv};
    quad_n(o, add(o, du), add(add(o, du), dv), add(o, dv), n, uv);
}
// a convex flat polygon (a fan from its first point), uvs projected in metres; out: a side the normal should face
static void poly(const V3 *p, int n, V3 out) {
    V3 nn = vs(0);
    for (int i = 1; i + 1 < n; i++) nn = add(nn, cross(sub(p[i], p[0]), sub(p[i + 1], p[0])));
    if (dot(nn, nn) < 1e-20f) return;
    nn = norm(nn);
    if (dot(nn, out) < 0) nn = neg(nn);
    V3 e1 = sub(p[1], p[0]);
    if (dot(e1, e1) < 1e-12f) e1 = sub(p[2], p[0]);
    e1 = norm(e1);
    V3 e2 = cross(nn, e1);
    int base = SC.nv;
    for (int i = 0; i < n; i++) mb_vert(p[i], nn, dot(sub(p[i], p[0]), e1), dot(sub(p[i], p[0]), e2));
    for (int i = 1; i + 1 < n; i++) mb_tri(base, base + i, base + i + 1);
}

// A box with rounded edges (radius r, m steps per quarter round), axis-aligned in the current frame.  skip: bit
// (axis*2 + side) leaves that face out (side 0: the low face).  uvs in metres.
static void rbox(V3 lo, V3 hi, float r, int m, int skip) {
    float l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
    for (int a = 0; a < 3; a++) if (h[a] < l[a]) { float t = h[a]; h[a] = l[a]; l[a] = t; }
    float mn = fminf(h[0] - l[0], fminf(h[1] - l[1], h[2] - l[2]));
    if (mn <= 1e-5f) return;
    if (r > mn * 0.5f) r = mn * 0.5f;
    if (m > 6) m = 6;
    if (r < 0.009f || m < 1) { r = 0; m = 0; }      // small bevels are not worth their triangles
    float L[3][16];
    int nl[3];
    for (int a = 0; a < 3; a++) {
        int k = 0;
        if (!m) { L[a][k++] = l[a]; L[a][k++] = h[a]; }
        else {
            for (int i = 0; i <= m; i++) L[a][k++] = l[a] + r * i / m;
            for (int i = 0; i <= m; i++) L[a][k++] = h[a] - r + r * i / m;
        }
        nl[a] = k;
    }
    for (int a = 0; a < 3; a++)
        for (int sd = 0; sd < 2; sd++) {
            if (skip >> (a * 2 + sd) & 1) continue;
            int b = (a + 1) % 3, c = (a + 2) % 3, base = SC.nv;
            for (int j = 0; j < nl[c]; j++)
                for (int i = 0; i < nl[b]; i++) {
                    float q[3], in[3], d[3];
                    q[a] = sd ? h[a] : l[a]; q[b] = L[b][i]; q[c] = L[c][j];
                    for (int k = 0; k < 3; k++) { in[k] = clampf(q[k], l[k] + r, h[k] - r); d[k] = q[k] - in[k]; }
                    V3 dv = v3(d[0], d[1], d[2]), nn, p;
                    if (r > 0 && dot(dv, dv) > 1e-14f) { nn = norm(dv); p = add(v3(in[0], in[1], in[2]), scl(nn, r)); }
                    else { float e[3] = {0, 0, 0}; e[a] = sd ? 1.f : -1.f; nn = v3(e[0], e[1], e[2]); p = v3(q[0], q[1], q[2]); }
                    float u, v;
                    if (a == 1) { u = q[0]; v = q[2]; } else if (a == 0) { u = q[2]; v = q[1]; } else { u = q[0]; v = q[1]; }
                    mb_vert(p, nn, u, v);
                }
            for (int j = 0; j + 1 < nl[c]; j++)
                for (int i = 0; i + 1 < nl[b]; i++) {
                    int v0 = base + j * nl[b] + i;
                    mb_quad(v0, v0 + 1, v0 + nl[b] + 1, v0 + nl[b]);
                }
        }
}

// A block seen from its front (+z) only: a flat face, a rounded bevel all round it, and straight sides back to lo.z.
// 18 triangles: for the many stones and blocks set into walls.
static void pillow(V3 lo, V3 hi, float r) {
    float mn = fminf(hi.x - lo.x, hi.y - lo.y);
    if (mn <= 1e-4f || hi.z <= lo.z) return;
    r = fminf(r, fminf(mn * 0.45f, (hi.z - lo.z) * 0.9f));
    float z1 = hi.z - r;
    V3 oc[4] = {v3(lo.x, lo.y, z1), v3(hi.x, lo.y, z1), v3(hi.x, hi.y, z1), v3(lo.x, hi.y, z1)};
    V3 ic[4] = {v3(lo.x + r, lo.y + r, hi.z), v3(hi.x - r, lo.y + r, hi.z), v3(hi.x - r, hi.y - r, hi.z), v3(lo.x + r, hi.y - r, hi.z)};
    V3 od[4] = {v3(-1, -1, 0), v3(1, -1, 0), v3(1, 1, 0), v3(-1, 1, 0)};
    int base = SC.nv;
    for (int i = 0; i < 4; i++) mb_vert(ic[i], norm(v3(od[i].x * 0.25f, od[i].y * 0.25f, 1)), ic[i].x, ic[i].y);
    for (int i = 0; i < 4; i++) mb_vert(oc[i], norm(v3(od[i].x, od[i].y, 0.35f)), oc[i].x, oc[i].y);
    mb_quad(base, base + 1, base + 2, base + 3);
    for (int i = 0; i < 4; i++) { int j = (i + 1) % 4; mb_quad(base + i, base + 4 + i, base + 4 + j, base + j); }
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) % 4;
        V3 n = norm(v3(od[i].x + od[j].x, od[i].y + od[j].y, 0)), b0 = oc[i], b1 = oc[j];
        V3 a0 = v3(b0.x, b0.y, lo.z), a1 = v3(b1.x, b1.y, lo.z);
        float uv[8] = {0, lo.z, len(sub(b1, b0)), lo.z, len(sub(b1, b0)), z1, 0, z1};
        quad_n(a0, a1, b1, b0, n, uv);
    }
}

// A six-sided block from its corners: p[0..3] one ring, p[4..7] the other, in matching order.  Flat faces, normals
// outward; tuv (optional) gives the uvs of face 1 (p[4..7]).  skip: bit f leaves face f out.
static const int HEXF[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
static void hexa(const V3 *p, const float *tuv, int skip) {
    V3 cen = vs(0);
    for (int i = 0; i < 8; i++) cen = add(cen, scl(p[i], 0.125f));
    for (int f = 0; f < 6; f++) {
        if (skip >> f & 1) continue;
        V3 q[4] = {p[HEXF[f][0]], p[HEXF[f][1]], p[HEXF[f][2]], p[HEXF[f][3]]};
        V3 fc = scl(add(add(q[0], q[1]), add(q[2], q[3])), 0.25f);
        V3 nn = add(cross(sub(q[1], q[0]), sub(q[3], q[0])), cross(sub(q[3], q[2]), sub(q[1], q[2])));
        if (dot(nn, nn) < 1e-20f) continue;
        nn = norm(nn);
        if (dot(nn, sub(fc, cen)) < 0) nn = neg(nn);
        V3 e1 = sub(q[1], q[0]);
        if (dot(e1, e1) < 1e-12f) e1 = sub(q[2], q[3]);
        e1 = norm(e1);
        V3 e2 = cross(nn, e1);
        float uv[8];
        for (int k = 0; k < 4; k++) {
            if (f == 1 && tuv) { uv[k * 2] = tuv[k * 2]; uv[k * 2 + 1] = tuv[k * 2 + 1]; }
            else { uv[k * 2] = dot(sub(q[k], q[0]), e1); uv[k * 2 + 1] = dot(sub(q[k], q[0]), e2); }
        }
        quad_n(q[0], q[1], q[2], q[3], nn, uv);
    }
}

// a block from a box in a local frame (o, ax, ay, az): corners lo..hi
static void obox(V3 o, V3 ax, V3 ay, V3 az, V3 lo, V3 hi) {
    V3 p[8];
    for (int i = 0; i < 8; i++) {
        float x = (i == 1 || i == 2 || i == 5 || i == 6) ? hi.x : lo.x, y = (i == 2 || i == 3 || i == 6 || i == 7) ? hi.y : lo.y;
        float z = i >= 4 ? hi.z : lo.z;
        p[i] = add(o, add(scl(ax, x), add(scl(ay, y), scl(az, z))));
    }
    hexa(p, 0, 0);
}

// a closed tube (ring of n points) - used for handles and hooks
static void ring_tube(V3 c, V3 ax, V3 ay, float R, float r, int n, int seg) {
    V3 pts[33];
    float rad[33];
    if (n > 32) n = 32;
    for (int i = 0; i <= n; i++) {
        float a = TAU * i / n;
        pts[i] = add(c, add(scl(ax, R * cosf(a)), scl(ay, R * sinf(a))));
        rad[i] = r;
    }
    mb_tube(pts, rad, n + 1, seg, 1);
}

// --------------------------------------------------------------------------------------- stones (blobs)
typedef struct { V3 h; float e, bump, freq, back, sag; V3 off; } StoneP;
static V3 stone_fn(V3 u, void *up) {
    const StoneP *s = up;
    V3 q = v3(sgnpow(u.x, s->e), sgnpow(u.y, s->e * 1.1f), sgnpow(u.z, s->e));
    float n = 1 + s->bump * fbm3(add(scl(u, s->freq), s->off), 3) + s->bump * 0.4f * noise3(add(scl(u, s->freq * 3.1f), s->off));
    V3 p = v3(q.x * s->h.x * n, q.y * s->h.y * n, q.z * s->h.z * n);
    // the top settles a little toward the front, the back is flat (it sits in the wall)
    p.y -= s->sag * s->h.y * sq(u.x);
    if (p.z > s->back) p.z = s->back + (p.z - s->back) * 0.12f;
    return p;
}
// a pillowy stone of half sizes h centred at c (current frame is the identity of its object), front toward -z
static void stone_blob(V3 c, V3 h, float roll, float yaw, float e, float bump, int seed, int subdiv) {
    StoneP sp = {h, e, bump, 1.6f, h.z * 0.35f, 0.08f, v3((seed % 97) * 3.7f, (seed % 31) * 1.3f, (seed % 13) * 5.1f)};
    Xf x = xf_mul(xf_trs(c, yaw, 1), xf_from_basis(vs(0), v3(cosf(roll), sinf(roll), 0), v3(-sinf(roll), cosf(roll), 0), v3(0, 0, 1)));
    mb_set_xf(x);
    mb_blob(subdiv, stone_fn, &sp);
}

// --------------------------------------------------------------------------------------- wedge surfaces
// a surface in wedge coordinates: f(c, t) gives (c, y, z); smooth normals over the patch
typedef V3 (*wfn)(float c, float t, void *u);
static void wgrid(wfn f, void *u, float c0, float c1, int nc, float t0, float t1, int nt) {
    int base = SC.nv;
    for (int j = 0; j <= nt; j++)
        for (int i = 0; i <= nc; i++) {
            float c = c0 + (c1 - c0) * i / nc, t = t0 + (t1 - t0) * j / nt;
            V3 l = f(c, t, u), p = wedge(l);
            mb_vert(p, v3(0, 1, 0), p.x, l.y + l.z);
        }
    for (int j = 0; j < nt; j++)
        for (int i = 0; i < nc; i++) {
            int a = base + j * (nc + 1) + i;
            mb_quad(a, a + 1, a + nc + 2, a + nc + 1);
        }
    mb_smooth_normals(base);
}
// a flat-ish patch between wedge points: a(c) .. b(c), each (c, y, z) with y, z fixed per edge
typedef struct { float ya, za, yb, zb; } WSeg;
static V3 wseg_fn(float c, float t, void *u) { const WSeg *s = u; return v3(c, mixf(s->ya, s->yb, t), mixf(s->za, s->zb, t)); }
static void wquad(float c0, float c1, int nc, float ya, float za, float yb, float zb, int nt) {
    WSeg s = {ya, za, yb, zb};
    wgrid(wseg_fn, &s, c0, c1, nc, 0, 1, nt);
}
// a profile (y, z points) swept across the repeat: crisp edges between its segments
static void wextrude(const float (*yz)[2], int np, float c0, float c1, int nc) {
    for (int k = 0; k + 1 < np; k++) wquad(c0, c1, nc, yz[k][0], yz[k][1], yz[k + 1][0], yz[k + 1][1], 1);
}

// ==================================================================================================== lights
void asset_lamp_light(V3 p, float radius, V3 color, float brightness, int visible) {
    if (SC.nlight == SC.clight) { SC.clight = SC.clight ? SC.clight * 2 : 32; SC.light = realloc(SC.light, sizeof(Light) * SC.clight); }
    Light *L = &SC.light[SC.nlight++];
    memset(L, 0, sizeof *L);
    L->group = MB_GROUP;
    L->p = p;
    L->r = fmaxf(radius, 0.005f);
    L->color = scl(color, brightness);
    L->range = sqrtf(fmaxf(lum(L->color), 1e-6f) / 0.002f);
    L->visible = visible;
}

// =================================================================================================== lanterns
// The body of a lantern in frame F (y up, base at the origin): a tray, iron corner posts, glass panes, a pyramid
// roof with a finial and ring, a candle, and the light inside.  hh: body height, hw: half width.
static void lantern_body(Xf F, float hh, float hw, V3 col, float bright, int handle, Rng *r) {
    int iron = mvar("iron", cvar(r, lin(0x2c2a28), 0.15f), vs(0), -1, 0), glass = mat_find("glass");
    int wax = mvar("ceramic", lin(0xf0e4c8), vs(0), -1, 0);
    mb_set_xf(F);
    mb_material(iron);
    float t0 = hh * 0.12f, t1 = hh * 0.8f, pw = fmaxf(hw * 0.09f, 0.006f);
    // the tray: a tapered block
    {
        V3 p[8] = {v3(-hw * 0.7f, 0, -hw * 0.7f), v3(hw * 0.7f, 0, -hw * 0.7f), v3(hw * 0.7f, 0, hw * 0.7f), v3(-hw * 0.7f, 0, hw * 0.7f),
                   v3(-hw * 1.06f, t0, -hw * 1.06f), v3(hw * 1.06f, t0, -hw * 1.06f), v3(hw * 1.06f, t0, hw * 1.06f), v3(-hw * 1.06f, t0, hw * 1.06f)};
        hexa(p, 0, 0);
    }
    // corner posts and the band under the roof
    for (int i = 0; i < 4; i++) {
        float sx = (i & 1) ? 1 : -1, sz = (i & 2) ? 1 : -1;
        rbox(v3(sx * hw - pw, t0, sz * hw - pw), v3(sx * hw + pw, t1, sz * hw + pw), pw * 0.4f, 1, 0);
    }
    rbox(v3(-hw - pw, t1, -hw - pw), v3(hw + pw, t1 + hh * 0.06f, hw + pw), pw * 0.4f, 1, 0);
    rbox(v3(-hw - pw, t0, -hw - pw), v3(hw + pw, t0 + hh * 0.04f, hw + pw), pw * 0.4f, 1, 0);
    // the roof: a pyramid with flared eaves, a finial and a ring
    float y0 = t1 + hh * 0.06f, y1 = hh * 0.97f, ro = hw * 1.3f;
    {
        V3 p[8] = {v3(-ro, y0, -ro), v3(ro, y0, -ro), v3(ro, y0, ro), v3(-ro, y0, ro),
                   v3(-hw * 0.12f, y1, -hw * 0.12f), v3(hw * 0.12f, y1, -hw * 0.12f), v3(hw * 0.12f, y1, hw * 0.12f), v3(-hw * 0.12f, y1, hw * 0.12f)};
        hexa(p, 0, 0);
        V3 q[8] = {v3(-ro, y0 - hh * 0.025f, -ro), v3(ro, y0 - hh * 0.025f, -ro), v3(ro, y0 - hh * 0.025f, ro), v3(-ro, y0 - hh * 0.025f, ro),
                   p[0], p[1], p[2], p[3]};
        hexa(q, 0, 2);
    }
    mb_sphere(v3(0, y1 + hw * 0.12f, 0), hw * 0.14f, 10);
    if (handle) ring_tube(v3(0, y1 + hw * 0.55f, 0), v3(1, 0, 0), v3(0, 1, 0), hw * 0.38f, fmaxf(hw * 0.045f, 0.004f), 16, 6);
    // panes between the posts: frosted glass lit from within (it glows, and lets the light out)
    {
        Material g = mbase("glass");
        V3 c = scl(col, 1.0f / fmaxf(maxc(col), 1e-3f));
        g.pat = PAT_PLAIN; g.transmit = 0; g.metal = 0; g.rough = 0.25f; g.bump = 0.2f; g.scale = 0.05f;
        g.color = scl(c, 0.35f); g.color2 = scl(c, 0.2f);
        g.emit = scl(v3(c.x, c.y * 0.85f, c.z * 0.6f), 0.7f * fminf(bright, 4.0f));
        glass = mreg(&g, "pane#%08x", hash32(qv(c) + (uint32_t)(fminf(bright, 4.0f) * 100)));
    }
    // glazing bars across each pane
    float gb = fmaxf(hw * 0.035f, 0.003f), ym = (t0 + t1) / 2;
    rbox(v3(-hw, ym - gb, -hw - gb * 1.5f), v3(hw, ym + gb, -hw + gb * 0.5f), 0, 0, 0);
    rbox(v3(-hw, ym - gb, hw - gb * 0.5f), v3(hw, ym + gb, hw + gb * 1.5f), 0, 0, 0);
    rbox(v3(-hw - gb * 1.5f, ym - gb, -hw), v3(-hw + gb * 0.5f, ym + gb, hw), 0, 0, 0);
    rbox(v3(hw - gb * 0.5f, ym - gb, -hw), v3(hw + gb * 1.5f, ym + gb, hw), 0, 0, 0);
    rbox(v3(-gb, t0, -hw - gb * 1.5f), v3(gb, t1, -hw + gb * 0.5f), 0, 0, 0);
    rbox(v3(-gb, t0, hw - gb * 0.5f), v3(gb, t1, hw + gb * 1.5f), 0, 0, 0);
    rbox(v3(-hw - gb * 1.5f, t0, -gb), v3(-hw + gb * 0.5f, t1, gb), 0, 0, 0);
    rbox(v3(hw - gb * 0.5f, t0, -gb), v3(hw + gb * 1.5f, t1, gb), 0, 0, 0);
    mb_material(glass);
    float gt = fmaxf(hw * 0.015f, 0.0015f);
    rbox(v3(-hw + pw, t0, -hw - gt), v3(hw - pw, t1, -hw + gt), 0, 0, 0);
    rbox(v3(-hw + pw, t0, hw - gt), v3(hw - pw, t1, hw + gt), 0, 0, 0);
    rbox(v3(-hw - gt, t0, -hw + pw), v3(-hw + gt, t1, hw - pw), 0, 0, 0);
    rbox(v3(hw - gt, t0, -hw + pw), v3(hw + gt, t1, hw - pw), 0, 0, 0);
    // the candle and its light
    mb_material(wax);
    float ch = hh * rr(r, 0.18f, 0.28f);
    mb_cylinder(v3(0, t0, 0), v3(0, t0 + ch, 0), hw * 0.26f, hw * 0.24f, 12, 2);
    // the flame: a small glowing teardrop (the light itself is not drawn: seen through glass it would sparkle)
    {
        Material g = mbase("glow");
        V3 c = scl(col, 1.0f / fmaxf(maxc(col), 1e-3f));
        g.color = c; g.color2 = c; g.emit = scl(v3(c.x, c.y * 0.92f, c.z * 0.8f), 22);
        mb_material(mreg(&g, "glow#%08x", qv(c)));
        float fr = hw * 0.11f, fy = t0 + ch + fr * 1.6f;
        mb_set_xf(xf_mul(F, xf_from_basis(v3(0, fy, 0), v3(fr, 0, 0), v3(0, fr * 2.2f, 0), v3(0, 0, fr))));
        mb_sphere(vs(0), 1, 10);
        mb_set_xf(F);
    }
    V3 lp = xf_p(&F, v3(0, t0 + ch + hw * 0.3f, 0));
    asset_lamp_light(lp, hw * 0.18f, col, bright, 0);
}

void asset_lantern(V3 base, float height, V3 color, float brightness, int seed) {
    Rng r = rng_seed((uint64_t)seed, 0x1a7e);
    float rot = rr(&r, -0.4f, 0.4f);
    Xf B = xf_trs(base, rot, 1);
    mb_begin_object("lantern", 0);
    SC.obj[SC.nobj - 1].pos = base; SC.obj[SC.nobj - 1].rot = rot; SC.obj[SC.nobj - 1].scale = 1;
    if (height <= 0.6f) {          // a small standing lantern
        float hh = height * 0.78f, hw = hh * 0.3f;
        lantern_body(B, hh, hw, color, brightness, 1, &r);
        mb_end_object();
        return;
    }
    int iron = mvar("iron", cvar(&r, lin(0x2a2826), 0.15f), vs(0), -1, 0);
    int stone = mvar("stone", cvar(&r, lin(0x8e897f), 0.1f), vs(0), 0.3f, 0);
    float s = height / 3.2f;       // proportions of a 3.2 m lamp post
    float hh = clampf(height * 0.15f, 0.28f, 0.7f), hw = hh * 0.3f;
    int crook = chance(&r, 0.4f) && height > 1.6f;
    mb_set_xf(B);
    // a stone footing, then an iron base with collars
    mb_material(stone);
    rbox(v3(-0.2f * s, -0.15f, -0.2f * s), v3(0.2f * s, 0.12f * s, 0.2f * s), 0.03f * s, 2, 4);
    mb_material(iron);
    float y = 0.12f * s;
    mb_cylinder(v3(0, y, 0), v3(0, y + 0.42f * s, 0), 0.13f * s, 0.06f * s, 14, 0);
    mb_cylinder(v3(0, y + 0.06f * s, 0), v3(0, y + 0.1f * s, 0), 0.15f * s, 0.14f * s, 14, 2);
    mb_cylinder(v3(0, y + 0.42f * s, 0), v3(0, y + 0.47f * s, 0), 0.075f * s, 0.075f * s, 14, 3);
    float top = crook ? height : height - hh - 0.08f * s;
    mb_cylinder(v3(0, y + 0.47f * s, 0), v3(0, top, 0), 0.045f * s, 0.035f * s, 10, 0);
    mb_cylinder(v3(0, y + 1.1f * s, 0), v3(0, y + 1.15f * s, 0), 0.06f * s, 0.06f * s, 10, 3);
    if (!crook) {
        // a flared capital under the lantern
        mb_cylinder(v3(0, top - 0.12f * s, 0), v3(0, top, 0), 0.04f * s, hw * 0.75f, 12, 2);
        lantern_body(xf_mul(B, xf_trs(v3(0, top, 0), 0, 1)), hh, hw, color, brightness, 0, &r);
    } else {
        // a shepherd's crook: the post bends over and the lantern hangs from its end
        V3 pts[14];
        float rad[14], R = 0.32f * s;
        int n = 12;
        for (int i = 0; i <= n; i++) {
            float a = PI * i / n;
            pts[i] = v3(R - R * cosf(a), top + R * sinf(a) * 0.9f, 0);
            rad[i] = 0.035f * s;
        }
        pts[0].y -= 0.01f;
        mb_tube(pts, rad, n + 1, 8, 1);
        mb_sphere(pts[n], 0.045f * s, 8);
        float hx = 2 * R;
        mb_cylinder(v3(hx, top - 0.02f, 0), v3(hx, top - 0.14f * s, 0), 0.01f * s, 0.01f * s, 6, 0);
        lantern_body(xf_mul(B, xf_trs(v3(hx, top - 0.14f * s - hh * 1.05f, 0), 0, 1)), hh, hw, color, brightness, 1, &r);
    }
    mb_end_object();
}

// ====================================================================================================== houses
float HOUSE_LIT = -1;   // the share of windows lit from within (below 0: the style's own, more at night)
enum { H_COTTAGE, H_STONE, H_BRICK, H_VILLAGE, H_BARN };
enum { O_WIN, O_DOOR, O_ATTIC, O_BIGDOOR, O_LOFT };
typedef struct { float s0, s1, h0, h1; int kind, lit, arch; } Open;     // arch: h1 is the crown
typedef struct { V3 o, e, n; float len; int gable, front, vis; Open op[24]; int nop; } WallF;
typedef struct { int wall; float s0, s1, h0, h1, d; int lit, arch; } Pane;

typedef struct {
    Xf H; Rng r; int style, seed;
    float L, S, Hw, R, oe, og, tdk, ph, rd, tile_c;
    int storeys;
    float win_w, win_h, door_w, door_h, lit_p;
    int timber, quoins, relief, shutters, louvres, flowers, battens, arch_door, arch_win, archit, thatch, slate, hood,
        walllamp, plinth, cornice, string, chimney, soldier, stone_sur;
    int m_wall, m_mortar, m_plinth, m_trim, m_timber, m_roof, m_door, m_shutter, m_sill, m_stone[3], m_iron, m_chim,
        m_chimcap, m_pot, m_gable, m_frame, m_leaf, m_flower[3], m_quoin, m_step, m_soffit, m_box, m_brick2;
    WallF w[4];
    Pane pane[64]; int npane;
    int lamp; V3 lamp_p;
} House;

static Xf wall_frame(const House *h, int wi) { const WallF *w = &h->w[wi]; return xf_mul(h->H, xf_from_basis(w->o, w->e, v3(0, 1, 0), w->n)); }
static void at_wall(const House *h, int wi) { mb_set_xf(wall_frame(h, wi)); }
static void at_wall_b(const House *h, int wi, V3 o, V3 ax, V3 ay, V3 az) { mb_set_xf(xf_mul(wall_frame(h, wi), xf_from_basis(o, ax, ay, az))); }
static void at_wall_rot(const House *h, int wi, float s, float y, float d, float a) {
    at_wall_b(h, wi, v3(s, y, d), v3(cosf(a), sinf(a), 0), v3(-sinf(a), cosf(a), 0), v3(0, 0, 1));
}
static float spring_of(const Open *o) { return o->arch ? o->h1 - (o->s1 - o->s0) * 0.5f : o->h1; }
static int in_open(const WallF *w, float s0, float s1, float h0, float h1, float pad) {
    for (int i = 0; i < w->nop; i++) {
        const Open *o = &w->op[i];
        if (s1 > o->s0 - pad && s0 < o->s1 + pad && h1 > o->h0 - pad && h0 < o->h1 + pad) return i + 1;
    }
    return 0;
}
static void add_open(WallF *w, float s0, float s1, float h0, float h1, int kind, int lit, int arch) {
    if (w->nop >= 24 || s1 - s0 < 0.2f || h1 - h0 < 0.2f) return;
    Open *o = &w->op[w->nop++];
    o->s0 = s0; o->s1 = s1; o->h0 = h0; o->h1 = h1; o->kind = kind; o->lit = lit; o->arch = arch;
}
// window centres spread evenly over a stretch of wall
static int fill(float a, float b, float ww, float gap, float *cs, int nc, int maxk) {
    float use = b - a;
    int k = (int)floorf((use + gap) / (ww + gap));
    if (k > maxk) k = maxk;
    for (int j = 0; j < k && nc < 8; j++) cs[nc++] = a + use * (j + 0.5f) / k;
    return nc;
}

static void plan_walls(House *h) {
    Rng *r = &h->r;
    float Hs = h->Hw / h->storeys, ww = h->win_w, wh = h->win_h;
    float side = h->shutters ? ww * 0.5f + 0.08f : 0;
    float gap = 0.45f + 2 * side, corner = 0.35f + side + (h->quoins ? 0.3f : 0) + (h->timber ? 0.12f : 0);
    float g0 = fmaxf(h->ph + 0.3f, 0.82f);
    if (g0 + wh > Hs - 0.3f) wh = fmaxf(Hs - 0.3f - g0, 0.5f);
    for (int wi = 0; wi < 4; wi++) {
        WallF *w = &h->w[wi];
        w->nop = 0;
        if (!w->vis) continue;
        float len = w->len, cs[8], sd = -1;
        int nc = 0;
        side = h->shutters ? ww * 0.5f + 0.08f : 0;
        if (h->style == H_BARN) {
            if (w->front) {
                float dw = fminf(2.6f, len * 0.48f), dh = fminf(2.9f, h->Hw - 0.35f);
                sd = len * 0.5f;
                add_open(w, sd - dw / 2, sd + dw / 2, 0, dh, O_BIGDOOR, chance(r, 0.35f), 0);
                if (len - dw > 2.6f) { cs[nc++] = (sd - dw / 2) * 0.5f; cs[nc++] = len - (sd - dw / 2) * 0.5f; }
                for (int i = 0; i < nc; i++) add_open(w, cs[i] - 0.3f, cs[i] + 0.3f, h->Hw - 1.1f, h->Hw - 0.45f, O_WIN, chance(r, h->lit_p), 0);
            } else {
                nc = fill(corner, len - corner, 0.6f, 1.2f, cs, 0, 3);
                for (int i = 0; i < nc; i++) add_open(w, cs[i] - 0.3f, cs[i] + 0.3f, h->Hw - 1.1f, h->Hw - 0.45f, O_WIN, chance(r, h->lit_p), 0);
            }
            if (w->gable && w->front && h->R > 1.4f) {
                float lw = fminf(1.0f, len * 0.25f), lh = fminf(1.2f, h->R * 0.45f), y0 = h->Hw + 0.15f;
                float half = (len / 2) * (1 - (y0 + lh - h->Hw) / h->R);
                if (half > lw / 2 + 0.2f) add_open(w, len / 2 - lw / 2, len / 2 + lw / 2, y0, y0 + lh, O_LOFT, 0, 0);
            }
            continue;
        }
        if (w->front) {
            float dw = h->door_w;
            sd = len * 0.5f;
            if (len > 3.6f && chance(r, 0.5f)) sd = len * (chance(r, 0.5f) ? 0.36f : 0.64f);
            // a narrow front: the door to one side, a window beside it
            int narrow = len < 2 * dw + 2 * corner + ww + 0.6f;
            if (narrow) {
                float c0 = 0.32f + (h->quoins ? 0.3f : 0) + (h->timber ? 0.1f : 0) + dw / 2;
                sd = chance(r, 0.5f) ? c0 : len - c0;
                side = 0;
            }
            float dh = fminf(h->door_h, Hs - 0.25f);
            if (h->arch_door) dh = fmaxf(dh, 1.75f + dw * 0.5f);
            add_open(w, sd - dw / 2, sd + dw / 2, 0, dh, O_DOOR, 0, h->arch_door);
            float cm = fminf(corner, 0.3f + side);
            nc = fill(cm, sd - dw / 2 - 0.25f - side, ww, gap, cs, nc, 3);
            nc = fill(sd + dw / 2 + 0.25f + side, len - cm, ww, gap, cs, nc, 3);
        } else nc = fill(corner, len - corner, ww, gap, cs, nc, 3);
        for (int i = 0; i < nc; i++) {
            int arch = h->arch_win && ww < 0.95f;
            add_open(w, cs[i] - ww / 2, cs[i] + ww / 2, g0, g0 + wh + (arch ? ww * 0.25f : 0), O_WIN, chance(r, h->lit_p), arch);
        }
        if (h->storeys > 1) {
            float u0 = Hs + 0.62f, u1 = fminf(u0 + wh * 0.92f, h->Hw - 0.25f);
            if (u1 - u0 > 0.45f) {
                float us[9];
                int nu = 0;
                for (int i = 0; i < nc; i++) us[nu++] = cs[i];
                if (sd > 0) us[nu++] = sd;
                if (!nu) us[nu++] = len / 2;
                for (int i = 0; i < nu; i++) add_open(w, us[i] - ww / 2, us[i] + ww / 2, u0, u1, O_WIN, chance(r, h->lit_p), 0);
            }
        } else {
            if (!nc && sd < 0 && len > 1.6f) { cs[nc++] = len / 2; add_open(w, len / 2 - ww / 2, len / 2 + ww / 2, g0, g0 + wh, O_WIN, chance(r, h->lit_p), 0); }
            // a tall single storey: small windows up under the eaves
            float top0 = fmaxf(g0 + wh, sd > 0 ? h->door_h + 0.15f : 0) + 0.35f, top1 = h->Hw - 0.28f;
            if (top1 - top0 > 0.42f && !w->gable) {
                float sh = fminf(top1 - top0, ww * 0.85f), y0 = top1 - sh;
                float us[9];
                int nu = 0;
                for (int i = 0; i < nc; i++) us[nu++] = cs[i];
                if (sd > 0) us[nu++] = sd;
                for (int i = 0; i < nu; i++) add_open(w, us[i] - ww * 0.42f, us[i] + ww * 0.42f, y0, top1, O_WIN, chance(r, h->lit_p), 0);
            }
        }
        // a small window up in the gable
        if (w->gable && h->R > 1.25f) {
            float aw = fminf(0.55f, len * 0.16f), ah = fminf(0.75f, h->R * 0.36f), y0 = h->Hw + fmaxf(0.25f, h->R * 0.18f);
            float half = (len / 2) * (1 - (y0 + ah - h->Hw) / h->R);
            if (half > aw / 2 + 0.25f) add_open(w, len / 2 - aw / 2, len / 2 + aw / 2, y0, y0 + ah, O_ATTIC, chance(r, h->lit_p * 0.8f), chance(r, 0.4f));
        }
    }
}

// the wall face: [sa, sb] x [ha, hb] at d = 0, less the openings in it
static void cells(float sa, float sb, float ha, float hb, const WallF *w) {
    float xs[64], ys[64];
    int nx = 0, ny = 0;
    xs[nx++] = sa; xs[nx++] = sb; ys[ny++] = ha; ys[ny++] = hb;
    for (int i = 0; i < w->nop; i++) {
        const Open *o = &w->op[i];
        if (o->h0 >= hb || o->h1 <= ha) continue;
        xs[nx++] = clampf(o->s0, sa, sb); xs[nx++] = clampf(o->s1, sa, sb);
        ys[ny++] = clampf(o->h0, ha, hb); ys[ny++] = clampf(o->h1, ha, hb);
    }
    for (int i = 1; i < nx; i++) for (int j = i; j > 0 && xs[j] < xs[j - 1]; j--) { float t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; }
    for (int i = 1; i < ny; i++) for (int j = i; j > 0 && ys[j] < ys[j - 1]; j--) { float t = ys[j]; ys[j] = ys[j - 1]; ys[j - 1] = t; }
    for (int j = 0; j + 1 < ny; j++) {
        if (ys[j + 1] - ys[j] < 1e-4f) continue;
        for (int i = 0; i + 1 < nx; i++) {
            if (xs[i + 1] - xs[i] < 1e-4f) continue;
            float cx = (xs[i] + xs[i + 1]) / 2, cy = (ys[j] + ys[j + 1]) / 2;
            int hole = 0;
            for (int k = 0; k < w->nop && !hole; k++) {
                const Open *o = &w->op[k];
                hole = cx > o->s0 && cx < o->s1 && cy > o->h0 && cy < o->h1;
            }
            if (!hole) face(v3(xs[i], ys[j], 0), v3(xs[i + 1] - xs[i], 0, 0), v3(0, ys[j + 1] - ys[j], 0), v3(0, 0, 1), xs[i], ys[j]);
        }
    }
}
// the gable triangle above the eaves, in horizontal bands, less the openings in it
static void gable_face(const House *h, const WallF *w) {
    float len = w->len, H0 = h->Hw, R = h->R, lv[16];
    int nl = 0;
    lv[nl++] = H0; lv[nl++] = H0 + R;
    for (int i = 0; i < w->nop; i++) if (w->op[i].h0 >= H0) { lv[nl++] = w->op[i].h0; lv[nl++] = w->op[i].h1; }
    for (int i = 1; i < nl; i++) for (int j = i; j > 0 && lv[j] < lv[j - 1]; j--) { float t = lv[j]; lv[j] = lv[j - 1]; lv[j - 1] = t; }
    for (int k = 0; k + 1 < nl; k++) {
        float y0 = lv[k], y1 = lv[k + 1];
        if (y1 - y0 < 1e-4f) continue;
        float l0 = len / 2 * (y0 - H0) / R, l1 = len / 2 * (y1 - H0) / R;
        float cuts[8][2];
        int nc = 0;
        for (int i = 0; i < w->nop; i++) {
            const Open *o = &w->op[i];
            if (o->h0 < H0 || o->h0 > (y0 + y1) / 2 || o->h1 < (y0 + y1) / 2) continue;
            cuts[nc][0] = o->s0; cuts[nc][1] = o->s1; nc++;
        }
        // the band runs from the left rake to the right rake; the cuts split it
        float left0 = l0, left1 = l1, right0 = len - l0, right1 = len - l1;
        float cur0 = left0, cur1 = left1;
        for (int i = 0; i < nc; i++) {
            // a trapezoid from the current left edge to the cut's left side
            V3 p[4] = {v3(cur0, y0, 0), v3(cuts[i][0], y0, 0), v3(cuts[i][0], y1, 0), v3(cur1, y1, 0)};
            poly(p, 4, v3(0, 0, 1));
            cur0 = cur1 = cuts[i][1];
        }
        V3 p[4] = {v3(cur0, y0, 0), v3(right0, y0, 0), v3(right1, y1, 0), v3(cur1, y1, 0)};
        if (right1 - cur1 < 1e-4f) { V3 t[3] = {p[0], p[1], p[2]}; poly(t, 3, v3(0, 0, 1)); }
        else poly(p, 4, v3(0, 0, 1));
    }
}

// blocks around an arc (in the wall frame): radii r0..r1 from angle a0 to a1 in n pieces
static void arc_blocks(float cx, float cy, float r0, float r1, float a0, float a1, int n, float gap, float d0, float d1, int key, Rng *r) {
    for (int k = 0; k < n; k++) {
        float ta = a0 + (a1 - a0) * k / n + gap * 0.5f, tb = a0 + (a1 - a0) * (k + 1) / n - gap * 0.5f;
        float ro = r1, dd = d1;
        if (key && k == n / 2 && (n & 1)) { ro = r1 + (r1 - r0) * 0.3f; dd = d1 + 0.02f; }
        else if (key && r) ro = r1 - (r1 - r0) * rr(r, 0, 0.15f);
        V3 p[8] = {v3(cx + r0 * cosf(ta), cy + r0 * sinf(ta), d0), v3(cx + r0 * cosf(tb), cy + r0 * sinf(tb), d0),
                   v3(cx + ro * cosf(tb), cy + ro * sinf(tb), d0), v3(cx + ro * cosf(ta), cy + ro * sinf(ta), d0),
                   v3(cx + r0 * cosf(ta), cy + r0 * sinf(ta), dd), v3(cx + r0 * cosf(tb), cy + r0 * sinf(tb), dd),
                   v3(cx + ro * cosf(tb), cy + ro * sinf(tb), dd), v3(cx + ro * cosf(ta), cy + ro * sinf(ta), dd)};
        hexa(p, 0, 1);
    }
}

// the reveals of an opening (its sides into the wall), and for an arch the curved head and the spandrels
static void reveals(const House *h, const Open *o, float rd) {
    float sp = spring_of(o), w = o->s1 - o->s0, cx = (o->s0 + o->s1) / 2, rad = w / 2;
    face(v3(o->s0, o->h0, -rd), v3(0, 0, rd), v3(0, sp - o->h0, 0), v3(1, 0, 0), 0, o->h0);
    face(v3(o->s1, o->h0, 0), v3(0, 0, -rd), v3(0, sp - o->h0, 0), v3(-1, 0, 0), 0, o->h0);
    if (o->h0 > 0.01f) face(v3(o->s0, o->h0, -rd), v3(w, 0, 0), v3(0, 0, rd), v3(0, 1, 0), o->s0, 0);
    if (!o->arch) { face(v3(o->s0, o->h1, 0), v3(w, 0, 0), v3(0, 0, -rd), v3(0, -1, 0), o->s0, 0); return; }
    int n = 16, base = SC.nv;
    for (int k = 0; k <= n; k++) {
        float a = PI * k / n;
        V3 nn = v3(-cosf(a), -sinf(a), 0);
        mb_vert(v3(cx + rad * cosf(a), sp + rad * sinf(a), 0), nn, rad * a, 0);
        mb_vert(v3(cx + rad * cosf(a), sp + rad * sinf(a), -rd), nn, rad * a, rd);
    }
    for (int k = 0; k < n; k++) mb_quad(base + k * 2, base + k * 2 + 1, base + k * 2 + 3, base + k * 2 + 2);
    (void)h;
    // spandrels: from the opening's top corners to the arc
    for (int sd = 0; sd < 2; sd++) {
        V3 c = v3(sd ? o->s1 : o->s0, o->h1, 0);
        for (int k = 0; k < n / 2; k++) {
            float a = sd ? PI * 0.5f * k / (n / 2) : PI * 0.5f + PI * 0.5f * k / (n / 2);
            float b = sd ? PI * 0.5f * (k + 1) / (n / 2) : PI * 0.5f + PI * 0.5f * (k + 1) / (n / 2);
            V3 t[3] = {c, v3(cx + rad * cosf(a), sp + rad * sinf(a), 0), v3(cx + rad * cosf(b), sp + rad * sinf(b), 0)};
            poly(t, 3, v3(0, 0, 1));
        }
    }
}

// outline of an opening (rectangle, or with a round head) as points in the wall plane
static int outline(const Open *o, float inset, float (*pt)[2]) {
    float sp = spring_of(o), s0 = o->s0 + inset, s1 = o->s1 - inset, h0 = o->h0 + (o->h0 > 0.01f ? inset : 0);
    int n = 0;
    pt[n][0] = s0; pt[n][1] = h0; n++;
    pt[n][0] = s1; pt[n][1] = h0; n++;
    if (!o->arch) { pt[n][0] = s1; pt[n][1] = o->h1 - inset; n++; pt[n][0] = s0; pt[n][1] = o->h1 - inset; n++; return n; }
    float cx = (o->s0 + o->s1) / 2, rad = (o->s1 - o->s0) / 2 - inset;
    for (int k = 0; k <= 16; k++) { float a = PI * k / 16; pt[n][0] = cx + rad * cosf(a); pt[n][1] = sp + rad * sinf(a); n++; }
    return n;
}
// a flat slab of that outline between d0 and d1 (convex)
static void slab(const float (*pt)[2], int n, float d0, float d1) {
    V3 f[24] = {{0}}, b[24] = {{0}};
    if (n > 24) n = 24;
    for (int i = 0; i < n; i++) { f[i] = v3(pt[i][0], pt[i][1], d1); b[i] = v3(pt[i][0], pt[i][1], d0); }
    poly(f, n, v3(0, 0, 1));
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        V3 q[4] = {b[i], b[j], f[j], f[i]};
        V3 mid = scl(add(f[i], f[j]), 0.5f), c = vs(0);
        for (int k = 0; k < n; k++) c = add(c, scl(f[k], 1.0f / n));
        poly(q, 4, sub(mid, c));
    }
}

static void window_dress(House *h, int wi, const Open *o) {
    Rng *r = &h->r;
    WallF *w = &h->w[wi];
    float wd = o->s1 - o->s0, ht = o->h1 - o->h0, sp = spring_of(o), cx = (o->s0 + o->s1) / 2;
    float rd = h->rd, dp = -rd * 0.7f, fw = fminf(0.06f, wd * 0.09f);
    at_wall(h, wi);
    // the casement frame in the opening, at the glass
    mb_material(h->m_frame);
    rbox(v3(o->s0, o->h0, dp - 0.03f), v3(o->s0 + fw, sp, dp + 0.035f), 0.008f, 1, 0);
    rbox(v3(o->s1 - fw, o->h0, dp - 0.03f), v3(o->s1, sp, dp + 0.035f), 0.008f, 1, 0);
    rbox(v3(o->s0, o->h0, dp - 0.03f), v3(o->s1, o->h0 + fw, dp + 0.035f), 0.008f, 1, 0);
    int split = 0;
    if (!o->arch) {
        rbox(v3(o->s0, o->h1 - fw, dp - 0.03f), v3(o->s1, o->h1, dp + 0.035f), 0.008f, 1, 0);
        if (ht > wd * 1.3f && o->kind == O_WIN) split = 1;                // two sashes, one above the other
        else if (wd > ht * 1.15f) split = 2;                               // two casements side by side
    } else arc_blocks(cx, sp, wd / 2 - fw, wd / 2, 0, PI, 10, 0, dp - 0.03f, dp + 0.035f, 0, 0);
    float ts = o->h0 + (ht - fw) * 0.55f;
    if (split == 1) rbox(v3(o->s0, ts, dp - 0.03f), v3(o->s1, ts + fw * 1.2f, dp + 0.045f), 0.008f, 1, 0);
    if (split == 2) rbox(v3(cx - fw * 0.6f, o->h0, dp - 0.03f), v3(cx + fw * 0.6f, o->h1, dp + 0.045f), 0.008f, 1, 0);
    // the panes (drawn later in the window object)
    if (h->npane < 62) {
        Pane base = {wi, o->s0 + fw, o->s1 - fw, o->h0 + fw, o->arch ? o->h1 - fw : o->h1 - fw, dp, o->lit, o->arch};
        if (split == 1) {
            Pane a = base, b = base;
            a.h1 = ts; b.h0 = ts + fw * 1.2f;
            h->pane[h->npane++] = a; h->pane[h->npane++] = b;
        } else if (split == 2) {
            Pane a = base, b = base;
            a.s1 = cx - fw * 0.6f; b.s0 = cx + fw * 0.6f;
            h->pane[h->npane++] = a; h->pane[h->npane++] = b;
        } else h->pane[h->npane++] = base;
    }
    if (o->lit && !h->lamp && w->front) {
        h->lamp = 1;
        Xf F = wall_frame(h, wi);
        h->lamp_p = xf_p(&F, v3(cx, o->h0 + ht * 0.55f, -fminf(0.9f, h->S * 0.3f)));
    }
    // the sill
    mb_material(h->m_sill);
    float sh = h->style == H_STONE || h->style == H_BRICK ? 0.09f : 0.06f;
    rbox(v3(o->s0 - 0.07f, o->h0 - sh, -rd * 0.7f), v3(o->s1 + 0.07f, o->h0 + 0.004f, 0.075f), 0.015f, 1, 0);
    // surrounds by style
    if (h->stone_sur) {
        mb_material(h->m_quoin);
        float bw = 0.15f;
        int nb = (int)fmaxf(2, roundf((sp - o->h0) / 0.3f));
        for (int k = 0; k < nb; k++) {
            float y0 = o->h0 + (sp - o->h0) * k / nb, y1 = o->h0 + (sp - o->h0) * (k + 1) / nb - 0.012f;
            float wl = (k & 1) ? bw : bw * 1.5f;
            pillow(v3(o->s0 - wl, y0, -0.03f), v3(o->s0, y1, 0.035f), 0.02f);
            pillow(v3(o->s1, y0, -0.03f), v3(o->s1 + wl, y1, 0.035f), 0.02f);
        }
        if (o->arch) arc_blocks(cx, sp, wd / 2, wd / 2 + 0.2f, 0, PI, 9, 0.03f, -0.03f, 0.04f, 1, r);
        else pillow(v3(o->s0 - 0.12f, o->h1, -0.03f), v3(o->s1 + 0.12f, o->h1 + 0.2f, 0.045f), 0.025f);
    } else if (h->soldier) {
        mb_material(h->m_brick2);
        if (o->arch) arc_blocks(cx, sp, wd / 2, wd / 2 + 0.2f, 0, PI, 13, 0.025f, -0.02f, 0.018f, 0, 0);
        else {
            int nb = (int)roundf((wd + 0.12f) / 0.075f);
            float a = o->s0 - 0.06f, step = (wd + 0.12f) / nb;
            for (int k = 0; k < nb; k++) rbox(v3(a + step * k + 0.005f, o->h1, -0.02f), v3(a + step * (k + 1) - 0.005f, o->h1 + 0.21f, 0.018f), 0, 0, 16);
        }
    } else if (h->archit) {
        mb_material(h->m_trim);
        float bw = 0.09f;
        rbox(v3(o->s0 - bw, o->h0 - 0.02f, -0.02f), v3(o->s0, sp, 0.025f), 0.01f, 1, 16);
        rbox(v3(o->s1, o->h0 - 0.02f, -0.02f), v3(o->s1 + bw, sp, 0.025f), 0.01f, 1, 16);
        if (o->arch) arc_blocks(cx, sp, wd / 2, wd / 2 + bw, 0, PI, 12, 0, -0.02f, 0.025f, 0, 0);
        else {
            rbox(v3(o->s0 - bw - 0.03f, o->h1, -0.02f), v3(o->s1 + bw + 0.03f, o->h1 + bw * 1.3f, 0.035f), 0.012f, 1, 16);
            rbox(v3(o->s0 - bw - 0.05f, o->h1 + bw * 1.3f, -0.02f), v3(o->s1 + bw + 0.05f, o->h1 + bw * 1.6f, 0.05f), 0.01f, 1, 16);
        }
    } else if (h->timber || h->battens) {
        mb_material(h->m_timber);
        rbox(v3(o->s0 - 0.07f, o->h1, -0.02f), v3(o->s1 + 0.07f, o->h1 + 0.12f, 0.035f), 0.012f, 1, 16);
        if (h->battens) {
            rbox(v3(o->s0 - 0.07f, o->h0 - 0.02f, -0.02f), v3(o->s0, o->h1, 0.03f), 0.01f, 1, 16);
            rbox(v3(o->s1, o->h0 - 0.02f, -0.02f), v3(o->s1 + 0.07f, o->h1, 0.03f), 0.01f, 1, 16);
        }
    }
    // shutters, open against the wall
    if (h->shutters && o->kind == O_WIN && !o->arch) {
        float lw = wd * 0.5f, off = h->archit ? 0.11f : 0.03f;
        mb_material(h->m_shutter);
        for (int sd = 0; sd < 2; sd++) {
            float a = sd ? o->s1 + off : o->s0 - off - lw, b = a + lw, y0 = o->h0 - 0.01f, y1 = o->h1 + 0.01f;
            float qz = h->quoins ? 0.45f : 0.08f;
            if (a < qz || b > w->len - qz) continue;
            int clash = 0;
            for (int k = 0; k < w->nop; k++) {
                const Open *q = &w->op[k];
                if (q == o) continue;
                if (b > q->s0 - 0.15f && a < q->s1 + 0.15f && y1 > q->h0 - 0.1f && y0 < q->h1 + 0.2f) clash = 1;
            }
            if (clash) continue;
            float ang = (sd ? 1 : -1) * rr(r, 0.0f, 0.06f);
            (void)ang;
            if (h->louvres) {
                float st = 0.035f;
                rbox(v3(a, y0, 0.02f), v3(a + st, y1, 0.055f), 0.006f, 1, 0);
                rbox(v3(b - st, y0, 0.02f), v3(b, y1, 0.055f), 0.006f, 1, 0);
                rbox(v3(a, y0, 0.02f), v3(b, y0 + st * 1.4f, 0.055f), 0.006f, 1, 0);
                rbox(v3(a, y1 - st * 1.4f, 0.02f), v3(b, y1, 0.055f), 0.006f, 1, 0);
                rbox(v3(a, (y0 + y1) / 2 - st * 0.6f, 0.02f), v3(b, (y0 + y1) / 2 + st * 0.6f, 0.055f), 0.006f, 1, 0);
                int ns = (int)((y1 - y0 - st * 4) / 0.065f);
                for (int k = 0; k < ns; k++) {
                    float y = y0 + st * 1.4f + (y1 - y0 - st * 2.8f) * (k + 0.5f) / ns;
                    if (fabsf(y - (y0 + y1) / 2) < st) continue;
                    at_wall_b(h, wi, v3(0, y, 0.037f), v3(1, 0, 0), v3(0, cosf(0.7f), sinf(0.7f)), v3(0, -sinf(0.7f), cosf(0.7f)));
                    obox(vs(0), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), v3(a + st, -0.022f, -0.004f), v3(b - st, 0.022f, 0.004f));
                    at_wall(h, wi);
                }
            } else {
                rbox(v3(a, y0, 0.02f), v3(b, y1, 0.05f), 0.006f, 1, 0);
                mb_material(h->m_timber);
                rbox(v3(a + 0.02f, y0 + 0.08f, 0.05f), v3(b - 0.02f, y0 + 0.15f, 0.07f), 0.005f, 1, 16);
                rbox(v3(a + 0.02f, y1 - 0.15f, 0.05f), v3(b - 0.02f, y1 - 0.08f, 0.07f), 0.005f, 1, 16);
                mb_material(h->m_shutter);
            }
        }
    }
    // a flower box under the window
    if (h->flowers && o->kind == O_WIN && o->h0 > 0.6f && chance(r, 0.75f)) {
        float y1 = o->h0 - sh - 0.005f, y0 = y1 - 0.17f;
        mb_material(h->m_box);
        rbox(v3(o->s0 - 0.03f, y0, 0.0f), v3(o->s1 + 0.03f, y1, 0.2f), 0.012f, 1, 16);
        int nb = (int)fmaxf(2, roundf(wd / 0.2f));
        for (int k = 0; k < nb; k++) {
            float x = o->s0 + wd * (k + 0.5f) / nb;
            StoneP sp2 = {v3(wd / nb * 0.62f, rr(r, 0.07f, 0.11f), 0.1f), 0.9f, 0.25f, 3.0f, 1, 0, v3(k * 3.1f, h->seed * 0.37f, 1)};
            at_wall_b(h, wi, v3(x, y1 + 0.02f, 0.1f), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1));
            mb_material(h->m_leaf);
            mb_blob(1, stone_fn, &sp2);
        }
        int nf = (int)(wd / 0.09f);
        for (int k = 0; k < nf; k++) {
            at_wall(h, wi);
            mb_material(h->m_flower[ri(r, 3)]);
            V3 c = v3(o->s0 + rr(r, 0, wd), y1 + rr(r, 0.06f, 0.15f), rr(r, 0.03f, 0.22f));
            mb_sphere(c, rr(r, 0.022f, 0.035f), 6);
        }
        // trailing greenery over the front
        at_wall(h, wi);
    }
}

static void door_dress(House *h, int wi, const Open *o) {
    Rng *r = &h->r;
    float wd = o->s1 - o->s0, sp = spring_of(o), cx = (o->s0 + o->s1) / 2, rd = h->rd, dp = -rd * 0.55f;
    float pt[24][2];
    at_wall(h, wi);
    if (o->kind == O_BIGDOOR) {
        // two big leaves with a frame, a Z brace each and strap hinges
        mb_material(h->m_door);
        for (int sd = 0; sd < 2; sd++) {
            float a = sd ? cx + 0.01f : o->s0, b = sd ? o->s1 : cx - 0.01f;
            rbox(v3(a, 0.0f, dp - 0.05f), v3(b, o->h1, dp), 0.01f, 1, 0);
            float bw = 0.13f;
            rbox(v3(a, 0.05f, dp), v3(a + bw, o->h1 - 0.05f, dp + 0.035f), 0.01f, 1, 0);
            rbox(v3(b - bw, 0.05f, dp), v3(b, o->h1 - 0.05f, dp + 0.035f), 0.01f, 1, 0);
            rbox(v3(a, 0.05f, dp), v3(b, 0.05f + bw, dp + 0.035f), 0.01f, 1, 0);
            rbox(v3(a, o->h1 * 0.5f - bw / 2, dp), v3(b, o->h1 * 0.5f + bw / 2, dp + 0.035f), 0.01f, 1, 0);
            rbox(v3(a, o->h1 - 0.05f - bw, dp), v3(b, o->h1 - 0.05f, dp + 0.035f), 0.01f, 1, 0);
            for (int k = 0; k < 2; k++) {
                float y0 = k ? o->h1 * 0.5f + bw / 2 : 0.05f + bw, y1 = k ? o->h1 - 0.05f - bw : o->h1 * 0.5f - bw / 2;
                float x0 = a + bw, x1 = b - bw, dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
                float ang = atan2f(dy, sd ? -dx : dx);
                at_wall_rot(h, wi, (x0 + x1) / 2, (y0 + y1) / 2, dp, ang);
                rbox(v3(-l / 2, -bw * 0.45f, 0), v3(l / 2, bw * 0.45f, 0.03f), 0.008f, 1, 0);
                at_wall(h, wi);
            }
        }
        mb_material(h->m_iron);
        for (int k = 0; k < 3; k++) {
            float y = 0.3f + (o->h1 - 0.6f) * k / 2;
            rbox(v3(o->s0 + 0.02f, y - 0.03f, dp + 0.035f), v3(o->s0 + wd * 0.3f, y + 0.03f, dp + 0.05f), 0.005f, 1, 0);
            rbox(v3(o->s1 - wd * 0.3f, y - 0.03f, dp + 0.035f), v3(o->s1 - 0.02f, y + 0.03f, dp + 0.05f), 0.005f, 1, 0);
        }
    } else if (o->kind == O_LOFT) {
        mb_material(h->m_door);
        int n = outline(o, 0, pt);
        slab((const float (*)[2])pt, n, dp - 0.04f, dp);
        mb_material(h->m_timber);
        rbox(v3(o->s0 - 0.12f, o->h1, -0.02f), v3(o->s1 + 0.12f, o->h1 + 0.14f, 0.04f), 0.01f, 1, 16);
        rbox(v3(cx - 0.06f, o->h1 + 0.14f, -0.02f), v3(cx + 0.06f, o->h1 + 0.24f, 0.6f), 0.01f, 1, 0);   // hoist beam
    } else {
        // a planked door with strap hinges, a ring handle and a stone step
        mb_material(h->m_door);
        int n = outline(o, 0, pt);
        slab((const float (*)[2])pt, n, dp - 0.05f, dp);
        mb_material(h->m_iron);
        for (int k = 0; k < 2; k++) {
            float y = k ? sp - 0.35f : 0.35f;
            rbox(v3(o->s0 + 0.03f, y - 0.025f, dp), v3(o->s0 + wd * 0.72f, y + 0.025f, dp + 0.012f), 0.004f, 1, 0);
            mb_sphere(v3(o->s0 + wd * 0.72f, y, dp + 0.008f), 0.03f, 8);
        }
        mb_sphere(v3(o->s1 - 0.13f, 1.0f, dp + 0.035f), 0.028f, 10);
        ring_tube(v3(o->s1 - 0.13f, 0.95f, dp + 0.045f), v3(1, 0, 0), v3(0, 1, 0), 0.045f, 0.007f, 12, 5);
        if (o->arch) {   // a little window in a round-headed door
            Pane p = {wi, cx - 0.1f, cx + 0.1f, sp - 0.05f, sp + 0.17f, dp + 0.002f, o->lit || chance(r, 0.5f), 0};
            if (h->npane < 64) h->pane[h->npane++] = p;
            mb_material(h->m_frame);
            rbox(v3(cx - 0.13f, sp - 0.08f, dp), v3(cx + 0.13f, sp - 0.05f, dp + 0.03f), 0.005f, 1, 0);
            rbox(v3(cx - 0.13f, sp + 0.17f, dp), v3(cx + 0.13f, sp + 0.2f, dp + 0.03f), 0.005f, 1, 0);
            rbox(v3(cx - 0.13f, sp - 0.08f, dp), v3(cx - 0.1f, sp + 0.2f, dp + 0.03f), 0.005f, 1, 0);
            rbox(v3(cx + 0.1f, sp - 0.08f, dp), v3(cx + 0.13f, sp + 0.2f, dp + 0.03f), 0.005f, 1, 0);
        }
    }
    at_wall(h, wi);
    // the step
    if (o->kind == O_DOOR || o->kind == O_BIGDOOR) {
        mb_material(h->m_step);
        rbox(v3(o->s0 - 0.16f, -0.12f, -rd * 0.55f), v3(o->s1 + 0.16f, 0.13f, 0.4f), 0.025f, 2, 0);
    }
    // surrounds
    if (o->kind == O_DOOR) {
        if (h->stone_sur || (h->timber && o->arch)) {
            mb_material(h->m_quoin);
            int nb = (int)fmaxf(3, roundf(sp / 0.32f));
            for (int k = 0; k < nb; k++) {
                float y0 = 0.13f + (sp - 0.13f) * k / nb, y1 = 0.13f + (sp - 0.13f) * (k + 1) / nb - 0.012f;
                float wl = (k & 1) ? 0.16f : 0.25f;
                pillow(v3(o->s0 - wl, y0, -0.03f), v3(o->s0, y1, 0.04f), 0.02f);
                pillow(v3(o->s1, y0, -0.03f), v3(o->s1 + wl, y1, 0.04f), 0.02f);
            }
            if (o->arch) arc_blocks(cx, sp, wd / 2, wd / 2 + 0.24f, 0, PI, 11, 0.03f, -0.03f, 0.05f, 1, r);
            else pillow(v3(o->s0 - 0.2f, o->h1, -0.03f), v3(o->s1 + 0.2f, o->h1 + 0.24f, 0.05f), 0.025f);
        } else if (h->soldier) {
            mb_material(h->m_brick2);
            if (o->arch) arc_blocks(cx, sp, wd / 2, wd / 2 + 0.21f, 0, PI, 17, 0.022f, -0.02f, 0.018f, 0, 0);
            else {
                int nb = (int)roundf((wd + 0.14f) / 0.075f);
                float a = o->s0 - 0.07f, step = (wd + 0.14f) / nb;
                for (int k = 0; k < nb; k++) rbox(v3(a + step * k + 0.005f, o->h1, -0.02f), v3(a + step * (k + 1) - 0.005f, o->h1 + 0.21f, 0.018f), 0, 0, 16);
            }
        } else if (h->archit) {
            mb_material(h->m_trim);
            float bw = 0.11f;
            rbox(v3(o->s0 - bw, 0.1f, -0.02f), v3(o->s0, sp, 0.03f), 0.012f, 1, 16);
            rbox(v3(o->s1, 0.1f, -0.02f), v3(o->s1 + bw, sp, 0.03f), 0.012f, 1, 16);
            if (o->arch) arc_blocks(cx, sp, wd / 2, wd / 2 + bw, 0, PI, 12, 0, -0.02f, 0.03f, 0, 0);
            else {
                rbox(v3(o->s0 - bw - 0.04f, o->h1, -0.02f), v3(o->s1 + bw + 0.04f, o->h1 + 0.13f, 0.04f), 0.012f, 1, 16);
                rbox(v3(o->s0 - bw - 0.07f, o->h1 + 0.13f, -0.02f), v3(o->s1 + bw + 0.07f, o->h1 + 0.17f, 0.07f), 0.01f, 1, 16);
            }
        } else if (h->timber) {
            mb_material(h->m_timber);
            rbox(v3(o->s0 - 0.08f, o->h1, -0.02f), v3(o->s1 + 0.08f, o->h1 + 0.14f, 0.035f), 0.012f, 1, 16);
        }
        // a hood over the door on two brackets
        if (h->hood && o->h1 + 0.75f < h->Hw - 0.1f) {
            float a = 0.38f, depth = 0.62f, y = o->h1 + 0.34f, x0 = fmaxf(o->s0 - 0.28f, 0.06f), x1 = fminf(o->s1 + 0.28f, h->w[wi].len - 0.06f);
            mb_material(h->m_timber);
            for (int sd = 0; sd < 2; sd++) {
                float x = sd ? x1 - 0.1f : x0 + 0.03f;
                rbox(v3(x, y - 0.42f, 0), v3(x + 0.07f, y - 0.32f, depth * 0.85f), 0.01f, 1, 0);
                at_wall_b(h, wi, v3(x, y - 0.6f, 0.02f), v3(1, 0, 0), norm(v3(0, 0.75f, 1)), norm(v3(0, -1, 0.75f)));
                rbox(v3(0, -0.035f, -0.05f), v3(0.07f, 0.035f, 0.55f), 0.01f, 1, 0);
                at_wall(h, wi);
            }
            V3 dn = v3(0, -sinf(a), cosf(a)), up = v3(0, cosf(a), sinf(a));
            at_wall_b(h, wi, v3(x0, y, -0.02f), v3(1, 0, 0), up, dn);
            mb_material(h->m_soffit);
            rbox(v3(0, -0.05f, 0), v3(x1 - x0, 0.0f, depth / cosf(a)), 0, 0, 0);
            mb_material(h->m_roof);
            float c = h->tile_c * 0.8f;
            int rows = (int)fmaxf(2, roundf(depth / cosf(a) / c));
            for (int rw = 0; rw < rows; rw++)
                for (float u = x0 - x0 + (rw & 1 ? -c * 0.55f : 0); u < x1 - x0; u += c * 1.1f) {
                    float u0 = fmaxf(u, 0), u1 = fminf(u + c * 1.1f - 0.006f, x1 - x0);
                    if (u1 - u0 < 0.02f) continue;
                    float w1 = depth / cosf(a) + 0.03f - rw * c, w0 = w1 - c * 1.4f;
                    V3 p[8] = {v3(u0, 0.0f, w0), v3(u1, 0, w0), v3(u1, 0.025f, w1), v3(u0, 0.025f, w1),
                               v3(u0, 0.018f, w0), v3(u1, 0.018f, w0), v3(u1, 0.045f, w1), v3(u0, 0.045f, w1)};
                    float tuv[8] = {u0, w0, u1, w0, u1, w1, u0, w1};
                    hexa(p, tuv, 0);
                }
            at_wall(h, wi);
        }
        // a lantern beside the door
        if (h->walllamp) {
            float s = o->s1 + (h->archit || h->stone_sur ? 0.42f : 0.3f), y = fminf(o->h1 + 0.05f, h->Hw - 0.6f);
            if (s + 0.2f < h->w[wi].len - 0.2f && !in_open(&h->w[wi], s - 0.15f, s + 0.15f, y - 0.5f, y + 0.2f, 0.02f)) {
                mb_material(h->m_iron);
                rbox(v3(s - 0.05f, y - 0.1f, 0), v3(s + 0.05f, y + 0.1f, 0.02f), 0.005f, 1, 0);
                rbox(v3(s - 0.012f, y + 0.02f, 0), v3(s + 0.012f, y + 0.05f, 0.3f), 0.004f, 1, 0);
                Xf F = xf_mul(wall_frame(h, wi), xf_trs(v3(s, y - 0.31f, 0.27f), 0, 1));
                lantern_body(F, 0.3f, 0.085f, v3(1.0f, 0.62f, 0.3f), 0.35f, 1, r);
                at_wall(h, wi);
            }
        }
    }
}

// timber framing over a plaster wall (posts, rails, braces), around the openings
static void timber_frame(House *h, int wi) {
    WallF *w = &h->w[wi];
    Rng *r = &h->r;
    float len = w->len, bw = 0.13f, y0 = h->ph, y1 = h->Hw, d0 = -0.01f, d1 = 0.032f;
    float Hs = h->Hw / h->storeys;
    at_wall(h, wi);
    mb_material(h->m_timber);
    // posts: at the corners, beside the openings, and filling long stretches
    float ps[40];
    int np = 0;
    ps[np++] = bw / 2; ps[np++] = len - bw / 2;
    for (int i = 0; i < w->nop; i++) {
        const Open *o = &w->op[i];
        if (o->h0 >= h->Hw) continue;
        ps[np++] = o->s0 - bw / 2; ps[np++] = o->s1 + bw / 2;
    }
    for (int i = 1; i < np; i++) for (int j = i; j > 0 && ps[j] < ps[j - 1]; j--) { float t = ps[j]; ps[j] = ps[j - 1]; ps[j - 1] = t; }
    int m = 0;
    for (int i = 0; i < np; i++) if (!m || ps[i] - ps[m - 1] > bw * 1.6f) ps[m++] = ps[i];
    np = m;
    float all[60];
    int na = 0;
    for (int i = 0; i < np; i++) {
        all[na++] = ps[i];
        if (i + 1 < np) {
            float gap = ps[i + 1] - ps[i];
            int k = (int)(gap / 1.15f);
            for (int j = 1; j <= k && na < 58; j++) all[na++] = ps[i] + gap * j / (k + 1);
        }
    }
    // horizontal: sill beam, top plate, floor beam between storeys
    rbox(v3(0, y0, d0), v3(len, y0 + bw, d1), 0.012f, 1, 16);
    rbox(v3(0, y1 - bw, d0), v3(len, y1, d1), 0.012f, 1, 16);
    if (h->storeys > 1) rbox(v3(0, Hs - bw / 2, d0), v3(len, Hs + bw / 2, d1 + 0.01f), 0.012f, 1, 16);
    // vertical posts, stopping at doors
    for (int i = 0; i < na; i++) {
        float s = all[i];
        if (in_open(w, s - bw / 2, s + bw / 2, y0 + bw, y1 - bw, -0.001f)) continue;
        rbox(v3(s - bw / 2, y0 + bw, d0), v3(s + bw / 2, y1 - bw, d1 - 0.004f), 0.012f, 1, 16);
    }
    // rails under and over the windows, braces in the empty panels
    for (int i = 0; i + 1 < na; i++) {
        float a = all[i] + bw / 2, b = all[i + 1] - bw / 2;
        if (b - a < 0.25f) continue;
        for (int st = 0; st < h->storeys; st++) {
            float lo = st ? Hs + bw / 2 : y0 + bw, hi = (st + 1 < h->storeys) ? Hs - bw / 2 : y1 - bw;
            int oi = in_open(w, a + 0.01f, b - 0.01f, lo, hi, 0);
            if (oi) {
                const Open *o = &w->op[oi - 1];
                if (o->kind != O_WIN) continue;
                if (o->h0 - lo > 0.2f) rbox(v3(a, o->h0 - bw * 0.85f - 0.06f, d0), v3(b, o->h0 - 0.06f, d1 - 0.006f), 0.01f, 1, 16);
                if (hi - o->h1 > 0.3f) rbox(v3(a, o->h1 + 0.12f, d0), v3(b, o->h1 + 0.12f + bw * 0.8f, d1 - 0.006f), 0.01f, 1, 16);
                continue;
            }
            // a mid rail and a brace (or a cross) in the panel
            float mid = (lo + hi) / 2;
            int cross = (hi - lo) < (b - a) * 2.2f && chance(r, 0.35f);
            float ylo = lo, yhi = hi;
            if (!cross && hi - lo > 1.4f) { rbox(v3(a, mid - bw * 0.4f, d0), v3(b, mid + bw * 0.4f, d1 - 0.006f), 0.01f, 1, 16); yhi = mid - bw * 0.4f; }
            float dx = b - a, dy = yhi - ylo, l = sqrtf(dx * dx + dy * dy), ang = atan2f(dy, ((i + wi) & 1) ? dx : -dx);
            at_wall_rot(h, wi, (a + b) / 2, (ylo + yhi) / 2, 0, ang);
            rbox(v3(-l / 2, -bw * 0.4f, d0), v3(l / 2, bw * 0.4f, d1 - 0.008f), 0.01f, 1, 16);
            if (cross) {
                at_wall_rot(h, wi, (a + b) / 2, (ylo + yhi) / 2, 0, PI - ang);
                rbox(v3(-l / 2, -bw * 0.4f, d0), v3(l / 2, bw * 0.4f, d1 - 0.012f), 0.01f, 1, 16);
            }
            at_wall(h, wi);
        }
    }
    // the gable: a king post and two struts
    if (w->gable) {
        float R = h->R, hw = len / 2;
        if (!in_open(w, hw - bw / 2, hw + bw / 2, y1, y1 + R, 0))
            rbox(v3(hw - bw / 2, y1, d0), v3(hw + bw / 2, y1 + R - 0.1f, d1), 0.012f, 1, 16);
        for (int sd = 0; sd < 2; sd++) {
            float s = sd ? len * 0.75f : len * 0.25f, top = y1 + R * 0.5f - 0.08f;
            if (in_open(w, s - bw / 2, s + bw / 2, y1, top, 0)) continue;
            rbox(v3(s - bw / 2, y1, d0), v3(s + bw / 2, top, d1), 0.012f, 1, 16);
        }
        rbox(v3(len * 0.12f, y1 + R * 0.25f - bw / 2, d0), v3(len * 0.88f, y1 + R * 0.25f + bw / 2, d1 + 0.004f), 0.012f, 1, 16);
    }
}

// coursed stones standing out of the mortar of a stone wall (and its gable)
static void stone_courses(House *h, int wi) {
    WallF *w = &h->w[wi];
    Rng *r = &h->r;
    float len = w->len, top = w->gable ? h->Hw + h->R : h->Hw;
    float cs = clampf(h->Hw / 9, 0.24f, 0.36f);
    at_wall(h, wi);
    float y = -0.05f;
    int row = 0;
    while (y < top - 0.05f) {
        float ch = cs * rr(r, 0.75f, 1.25f);
        if (y + ch > top) ch = top - y;
        if (ch < 0.06f) break;
        float sa = -0.03f, sb = len + 0.03f;
        if (y + ch > h->Hw) {
            float ytop = y + ch;
            float inset = (len / 2) * (ytop - h->Hw) / h->R;
            sa = inset + 0.02f; sb = len - inset - 0.02f;
            if (sb - sa < 0.1f) break;
        }
        float s = sa - rr(r, 0, cs) * ((row & 1) ? 1 : 0);
        while (s < sb) {
            float sl = ch * rr(r, 1.0f, 2.4f), a = fmaxf(s, sa), b = fminf(s + sl, sb);
            s += sl;
            if (b - a < 0.08f) continue;
            // split the stone around openings (their surrounds stand there)
            float pieces[6][2];
            int npc = 1;
            pieces[0][0] = a; pieces[0][1] = b;
            for (int i = 0; i < w->nop; i++) {
                const Open *o = &w->op[i];
                float pad = o->kind == O_DOOR ? 0.27f : 0.24f;
                if (y + ch <= o->h0 - 0.1f || y >= o->h1 + 0.23f) continue;
                int nn = 0;
                float np2[6][2];
                for (int k = 0; k < npc; k++) {
                    float pa = pieces[k][0], pb = pieces[k][1];
                    if (pb <= o->s0 - pad || pa >= o->s1 + pad) { np2[nn][0] = pa; np2[nn][1] = pb; nn++; continue; }
                    if (o->s0 - pad - pa > 0.1f && nn < 6) { np2[nn][0] = pa; np2[nn][1] = o->s0 - pad; nn++; }
                    if (pb - (o->s1 + pad) > 0.1f && nn < 6) { np2[nn][0] = o->s1 + pad; np2[nn][1] = pb; nn++; }
                }
                npc = nn;
                memcpy(pieces, np2, sizeof(float) * 2 * nn);
            }
            for (int k = 0; k < npc; k++) {
                float g = 0.02f, pa = pieces[k][0] + g, pb = pieces[k][1] - g, prot = rr(r, 0.02f, 0.06f);
                if (pb - pa < 0.06f) continue;
                mb_material(h->m_stone[ri(r, 3)]);
                float tilt = rr(r, -0.02f, 0.02f);
                at_wall_rot(h, wi, (pa + pb) / 2, y + ch / 2, 0, tilt);
                float hy = ch / 2 - g - rr(r, 0, 0.012f);
                pillow(v3(-(pb - pa) / 2, -hy, -0.03f), v3((pb - pa) / 2, hy, prot), fminf(0.045f, hy * 0.45f));
            }
        }
        y += ch;
        row++;
    }
    at_wall(h, wi);
}

// quoins: dressed blocks at the corners, long and short in turn
static void quoins(House *h, int wi) {
    WallF *w = &h->w[wi];
    float qh = clampf(h->Hw / 10, 0.22f, 0.32f), prot = 0.035f;
    int n = (int)(h->Hw / qh);
    qh = h->Hw / n;
    at_wall(h, wi);
    mb_material(h->m_quoin);
    for (int end = 0; end < 2; end++)
        for (int k = 0; k < n; k++) {
            float lq = ((k + end) & 1) ? 0.42f : 0.26f;
            float y0 = k * qh + 0.008f, y1 = (k + 1) * qh - 0.008f;
            if (y1 < h->ph) continue;
            y0 = fmaxf(y0, h->ph);
            float a = end ? w->len - lq : -prot, b = end ? w->len + prot : lq;
            pillow(v3(a, y0, -0.03f), v3(b, y1, prot), 0.025f);
        }
}

// vertical battens over planked walls
static void battens(House *h, int wi) {
    WallF *w = &h->w[wi];
    at_wall(h, wi);
    mb_material(h->m_timber);
    float step = 0.32f, top = h->Hw;
    for (float s = 0.1f; s < w->len - 0.05f; s += step) {
        float t = top;
        if (w->gable) t = h->Hw + h->R * (1 - fabsf(s - w->len / 2) / (w->len / 2)) - 0.05f;
        float y = h->ph;
        // runs between openings
        float lv[16];
        int nl = 0;
        lv[nl++] = y;
        for (int i = 0; i < w->nop; i++) {
            const Open *o = &w->op[i];
            if (s + 0.03f > o->s0 - 0.08f && s - 0.03f < o->s1 + 0.08f) { lv[nl++] = o->h0 - 0.02f; lv[nl++] = o->h1 + 0.13f; }
        }
        lv[nl++] = t;
        for (int i = 1; i < nl; i++) for (int j = i; j > 0 && lv[j] < lv[j - 1]; j--) { float q = lv[j]; lv[j] = lv[j - 1]; lv[j - 1] = q; }
        for (int i = 0; i + 1 < nl; i += 2)
            if (lv[i + 1] - lv[i] > 0.1f) rbox(v3(s - 0.025f, lv[i], -0.01f), v3(s + 0.025f, lv[i + 1], 0.022f), 0.006f, 1, 16);
    }
}

static void plinth(House *h, int wi) {
    WallF *w = &h->w[wi];
    float pp = 0.06f, ph = h->ph;
    at_wall(h, wi);
    mb_material(h->m_plinth);
    float xs[10];
    int n = 0;
    xs[n++] = -pp;
    for (int i = 0; i < w->nop; i++) if (w->op[i].h0 < ph) { xs[n++] = w->op[i].s0; xs[n++] = w->op[i].s1; }
    xs[n++] = w->len + pp;
    for (int i = 0; i + 1 < n; i += 2) {
        if (xs[i + 1] - xs[i] < 0.02f) continue;
        rbox(v3(xs[i], -0.15f, -0.03f), v3(xs[i + 1], ph, pp), 0.03f, 2, 16);
    }
}

// --------------------------------------------------------------------------------------------- the roof
static void roof(House *h) {
    Rng *r = &h->r;
    float L = h->L, S = h->S, Hw = h->Hw, R = h->R, oe = h->oe, og = h->og, tdk = h->tdk, half = S / 2, sl = R / half;
    float Lr = L + 2 * og;
    float Ls = sqrtf(sq(half + oe) + sq(R + oe * sl));
    float c = h->tile_c;
    int rows = (int)fmaxf(3, roundf(Ls / c));
    c = Ls / rows;
    float tw = c * 1.6f / 1.4f;
    // the roof material: its tile grid fits the tiles' size
    {
        Material m = SC.mat[h->m_roof];
        m.scale = c * 1.6f;
        h->m_roof = mreg(&m, "%.10s~%03d", m.name, (int)(c * 1000));
    }
    float sag = rr(r, 0.0f, 0.04f) * (h->style == H_COTTAGE || h->style == H_BARN ? 1.5f : 0.6f);
    float ytop = 0;
    for (int side = 0; side < 2; side++) {
        float sd = side ? 1.f : -1.f;
        V3 up = norm(v3(0, R, -sd * half)), nr = norm(v3(0, half, sd * R));
        V3 Oe = v3(-L / 2 - og, Hw - oe * sl, sd * (half + oe));
        Xf F = xf_mul(h->H, xf_from_basis(Oe, v3(1, 0, 0), up, nr));
        mb_set_xf(F);
        // the deck: its underside is the soffit seen under the eaves
        mb_material(h->m_soffit);
        rbox(v3(0, 0, 0), v3(Lr, Ls, tdk), 0, 0, 0);
        // rafter tails under the eaves
        float ww = oe / (half + oe) * Ls;
        mb_material(h->m_timber);
        int nr_ = (int)(Lr / 0.55f);
        for (int k = 0; k <= nr_; k++) {
            float u = 0.08f + (Lr - 0.16f) * k / fmaxf(nr_, 1);
            rbox(v3(u - 0.04f, 0.03f, -0.11f), v3(u + 0.04f, ww + 0.05f, 0), 0.01f, 1, 0);
        }
        // fascia and barge boards
        mb_material(h->m_trim);
        rbox(v3(-0.03f, -0.035f, -0.17f), v3(Lr + 0.03f, 0.0f, tdk + 0.012f), 0.008f, 1, 0);
        rbox(v3(-0.05f, -0.03f, -0.21f), v3(0.0f, Ls + 0.02f, tdk + 0.02f), 0.008f, 1, 0);
        rbox(v3(Lr, -0.03f, -0.21f), v3(Lr + 0.05f, Ls + 0.02f, tdk + 0.02f), 0.008f, 1, 0);
        mb_material(h->m_roof);
        if (h->thatch) {
            // thatch: thick courses with rounded drip edges
            int nc = (int)fmaxf(3, roundf(Ls / 0.55f));
            float cl = Ls / nc;
            for (int k = 0; k < nc; k++) {
                float w0 = k * cl - (k == 0 ? 0.12f : 0), w1 = fminf((k + 1) * cl + cl * 0.8f, Ls + 0.1f);
                float t0 = tdk - 0.02f + k * 0.0f, th = 0.26f - 0.02f * k;
                rbox(v3(-0.12f, w0, t0), v3(Lr + 0.12f, w1, t0 + fmaxf(th, 0.14f)), fmaxf(th, 0.14f) * 0.48f, 3, 0);
            }
        } else {
            float lift = c * (h->slate ? 0.1f : 0.17f), th = c * (h->slate ? 0.06f : 0.1f), gap = h->slate ? 0.004f : 0.007f;
            for (int rw = 0; rw < rows; rw++) {
                int prow = rows - 1 - rw;
                float off = (prow & 1) ? -0.5f * tw : 0;
                float w0 = rw * c - (rw == 0 ? 0.06f : 0), w1 = fminf((rw + 1) * c + 0.45f * c, Ls + 0.02f);
                int j0 = (int)floorf((-0.04f - off) / tw), j1 = (int)ceilf((Lr + 0.04f - off) / tw);
                for (int j = j0; j <= j1; j++) {
                    float u0 = off + j * tw, u1 = u0 + tw;
                    if (h->slate) { u0 += rr(r, -0.15f, 0.15f) * tw * 0.3f; u1 += rr(r, -0.15f, 0.15f) * tw * 0.3f; }
                    u0 = fmaxf(u0, -0.04f) + gap * 0.5f; u1 = fminf(u1, Lr + 0.04f) - gap * 0.5f;
                    if (u1 - u0 < tw * 0.25f) continue;
                    float el = rr(r, 0, c * 0.05f), tl = rr(r, -1, 1) * c * 0.03f, sk = rr(r, -1, 1) * 0.012f * tw;
                    float um = (u0 + u1) / 2, sgz = -sag * sinf(PI * clampf(um / Lr, 0, 1)) * clampf((rw + 0.5f) / rows, 0, 1);
                    float b0 = tdk + lift + el + sgz, b1 = tdk + sgz + el * 0.3f;
                    V3 p[8] = {v3(u0 + sk, w0, b0 + tl), v3(u1 + sk, w0, b0 - tl), v3(u1 - sk, w1, b1), v3(u0 - sk, w1, b1),
                               v3(u0 + sk, w0, b0 + th + tl), v3(u1 + sk, w0, b0 + th - tl), v3(u1 - sk, w1, b1 + th), v3(u0 - sk, w1, b1 + th)};
                    float Vt = rows * c, tuv[8] = {u0, Vt - w0 - 0.001f, u1, Vt - w0 - 0.001f, u1, Vt - w1, u0, Vt - w1};
                    hexa(p, tuv, 1);
                }
            }
        }
        ytop = Hw + R + (tdk + (h->thatch ? 0.2f : c * 0.2f)) / (half / sqrtf(half * half + R * R));
    }
    // the ridge: overlapping round ridge tiles, or a thick thatch roll
    mb_set_xf(h->H);
    mb_material(h->m_roof);
    float x0 = -L / 2 - og - 0.04f, x1 = L / 2 + og + 0.04f;
    if (h->thatch) {
        mb_cylinder(v3(x0 - 0.05f, ytop - 0.08f, 0), v3(x1 + 0.05f, ytop - 0.08f, 0), 0.2f, 0.2f, 16, 3);
    } else {
        float rr_ = fmaxf(0.075f, c * 0.55f), lt = rr_ * 3.6f;
        int n = (int)ceilf((x1 - x0) / (lt * 0.88f));
        float step = (x1 - x0 - lt) / fmaxf(n - 1, 1);
        for (int k = 0; k < n; k++) {
            float a = x0 + step * k;
            float sgz = -sag * sinf(PI * clampf((a + lt / 2 - x0) / (x1 - x0), 0, 1));
            mb_cylinder(v3(a, ytop - rr_ * 0.45f + sgz, 0), v3(a + lt, ytop - rr_ * 0.55f + sgz, 0), rr_, rr_ * 0.9f, 12, 1);
        }
    }
}

static void chimney(House *h) {
    Rng *r = &h->r;
    float L = h->L, S = h->S, half = S / 2;
    float cw = rr(r, 0.48f, 0.66f), cd = rr(r, 0.42f, 0.56f);
    float xc = (chance(r, 0.5f) ? -1 : 1) * (L / 2 - cw / 2 - rr(r, 0.2f, fmaxf(0.25f, L * 0.18f)));
    float zc = (chance(r, 0.65f) ? 1 : -1) * rr(r, 0.1f, half * 0.45f);
    float roof_y = h->Hw + h->R * (1 - (fabsf(zc) - cd / 2) / half);
    float ytop = fmaxf(roof_y + rr(r, 0.6f, 1.0f), h->Hw + h->R + 0.35f);
    mb_set_xf(h->H);
    mb_material(h->m_chim);
    rbox(v3(xc - cw / 2, h->Hw - 0.3f, zc - cd / 2), v3(xc + cw / 2, ytop - 0.3f, zc + cd / 2), 0.012f, 1, 4);
    mb_material(h->m_chimcap);
    rbox(v3(xc - cw / 2 - 0.045f, ytop - 0.3f, zc - cd / 2 - 0.045f), v3(xc + cw / 2 + 0.045f, ytop - 0.2f, zc + cd / 2 + 0.045f), 0.015f, 1, 0);
    mb_material(h->m_chim);
    rbox(v3(xc - cw / 2, ytop - 0.2f, zc - cd / 2), v3(xc + cw / 2, ytop - 0.04f, zc + cd / 2), 0.012f, 1, 0);
    mb_material(h->m_chimcap);
    rbox(v3(xc - cw / 2 - 0.06f, ytop - 0.04f, zc - cd / 2 - 0.06f), v3(xc + cw / 2 + 0.06f, ytop + 0.04f, zc + cd / 2 + 0.06f), 0.02f, 1, 0);
    mb_material(h->m_pot);
    int np = cw > 0.56f && chance(r, 0.6f) ? 2 : 1;
    for (int k = 0; k < np; k++) {
        float px = np == 1 ? xc : xc + (k ? 1 : -1) * cw * 0.22f, pr = rr(r, 0.07f, 0.09f), phh = rr(r, 0.22f, 0.4f);
        mb_cylinder(v3(px, ytop + 0.04f, zc), v3(px, ytop + 0.04f + phh, zc), pr * 1.1f, pr * 0.85f, 12, 0);
        mb_cylinder(v3(px, ytop + 0.04f + phh, zc), v3(px, ytop + 0.07f + phh, zc), pr, pr, 12, 3);
        mb_cylinder(v3(px, ytop + 0.04f + phh - 0.03f, zc), v3(px, ytop + 0.07f + phh, zc), pr * 0.88f, pr * 0.88f, 12, 0);
    }
}

// --------------------------------------------------------------------------------------- house materials
static const uint32_t PL_WALL[] = {0xeadfc4, 0xf1ece0, 0xe2c992, 0xe9cdbd, 0xefdfa6, 0xd9cdb5, 0xd2d4b8, 0xf0d8c0};
static const uint32_t PL_ROOF[] = {0x9a3a26, 0xb05a32, 0x7c2c22, 0x3d5080, 0x4a5f88, 0x5c3c70, 0x6e3456, 0x6b4432};
static const uint32_t PL_DOOR[] = {0x2f5a3a, 0x8a2a20, 0x2a4a7a, 0x2a6a6a, 0x5a3a22, 0xa07a28, 0x4a2a4a, 0x3a5a2a};
static const uint32_t PL_SHUT[] = {0x3a6a4a, 0x2a4a7a, 0x8a3a2a, 0x5a7a8a, 0x6a8a5a, 0x4a3a2a};
static const uint32_t PL_STONE[] = {0x9a9286, 0xa89a80, 0x8a8a84, 0xb8a37e, 0x948a7a};
static const uint32_t PL_BRICK[] = {0x8c4a32, 0xa0583a, 0x7a3a2a, 0x965040};

static void house_materials(House *h) {
    Rng *r = &h->r;
    V3 wall = cvar(r, lin(PL_WALL[ri(r, 8)]), 0.06f);
    V3 timber = cvar(r, lin(chance(r, 0.5f) ? 0x3b2a1e : 0x4a3424), 0.12f);
    V3 trim = cvar(r, lin(chance(r, 0.6f) ? 0xf2efe6 : 0xe4d8bc), 0.04f);
    V3 stone = cvar(r, lin(PL_STONE[ri(r, 5)]), 0.08f);
    int roofi;
    switch (h->style) {
    case H_VILLAGE: { int pick[] = {0, 1, 2, 3, 4, 5, 6}; roofi = pick[ri(r, 7)]; break; }
    case H_STONE: roofi = chance(r, 0.6f) ? -1 : ri(r, 3); break;
    case H_BRICK: roofi = chance(r, 0.5f) ? -1 : ri(r, 3); break;
    case H_BARN: roofi = chance(r, 0.4f) ? -1 : (chance(r, 0.5f) ? 7 : 2); break;
    default: roofi = chance(r, 0.8f) ? (chance(r, 0.7f) ? ri(r, 3) : 7) : ri(r, 8); break;
    }
    h->slate = roofi < 0;
    if (h->thatch) h->m_roof = mvar("thatch", cvar(r, lin(0xb08a4a), 0.12f), vs(0), 0.2f, 0);
    else if (h->slate) h->m_roof = mvar("slate", cvar(r, lin(chance(r, 0.5f) ? 0x4a4f58 : 0x55524e), 0.1f), vs(0), 0.3f, 0);
    else h->m_roof = mvar(roofi >= 3 && roofi <= 5 ? "blue roof" : "roof tiles", cvar(r, lin(PL_ROOF[roofi]), 0.1f), vs(0), 0.25f, 0);
    h->m_timber = mvar("wood", timber, scl(timber, 0.6f), 0, 0);
    h->m_trim = mvar("wood", trim, scl(trim, 0.85f), 0, 0);
    h->m_frame = h->style == H_VILLAGE || h->style == H_BRICK ? h->m_trim : (chance(r, 0.5f) ? h->m_trim : h->m_timber);
    h->m_soffit = mvar("planks", cvar(r, lin(0x6a4a30), 0.15f), vs(0), 0, 0);
    h->m_door = mvar("planks", cvar(r, lin(PL_DOOR[ri(r, 8)]), 0.1f), vs(0), 0, 0);
    h->m_shutter = mvar("planks", cvar(r, lin(PL_SHUT[ri(r, 6)]), 0.1f), vs(0), 0, 0);
    h->m_iron = mvar("iron", lin(0x2c2a28), vs(0), -1, 0);
    h->m_step = mvar("stone", cvar(r, lin(0x8a857c), 0.08f), vs(0), 0.4f, 0);
    h->m_box = chance(r, 0.5f) ? h->m_shutter : mvar("ceramic", cvar(r, lin(0xa8583a), 0.08f), vs(0), -1, 0);
    h->m_leaf = mvar("leaves", cvar(r, lin(0x4e7a2a), 0.15f), vs(0), -1, 0);
    h->m_flower[0] = mat_find("red petals"); h->m_flower[1] = mat_find("pink petals"); h->m_flower[2] = mat_find(chance(r, 0.5f) ? "yellow petals" : "petals");
    h->m_pot = mvar("ceramic", cvar(r, lin(0xb0603a), 0.1f), vs(0), -1, 0);
    h->m_plinth = mvar("cobble", cvar(r, lin(0x8a8478), 0.1f), vs(0), 0.5f, 0);
    for (int i = 0; i < 3; i++) h->m_stone[i] = mvar("stone", cvar(r, scl(stone, 1.0f + 0.12f * i), 0.22f), vs(0), 0.25f, 0);
    h->m_quoin = mvar("stone", cvar(r, h->style == H_STONE ? scl(stone, 1.2f) : lin(0xc8bca4), 0.05f), vs(0), 0.15f, 0);
    h->m_sill = h->style == H_COTTAGE || h->style == H_BARN ? h->m_timber : h->m_quoin;
    if (h->style == H_VILLAGE && chance(r, 0.4f)) h->m_sill = h->m_trim;
    V3 brick = cvar(r, lin(PL_BRICK[ri(r, 4)]), 0.08f);
    h->m_brick2 = mvar("brick", scl(brick, 0.8f), lin(0xb8ad98), 0.05f, 0);
    switch (h->style) {
    case H_STONE:
        h->m_wall = h->m_stone[0];
        h->m_mortar = mvar("stone", scl(stone, 0.26f), scl(stone, 0.18f), 0.3f, 0);
        h->m_gable = h->m_mortar;
        h->m_chim = h->m_stone[1]; h->m_chimcap = h->m_quoin;
        break;
    case H_BRICK:
        h->m_wall = mvar("brick", brick, lin(0xb8ad98), 0.08f, 0);
        h->m_mortar = h->m_wall; h->m_gable = h->m_wall;
        h->m_plinth = mvar("brick", scl(brick, 0.7f), lin(0x9a9080), 0.2f, 0);
        h->m_chim = h->m_wall; h->m_chimcap = h->m_quoin;
        break;
    case H_BARN: {
        V3 pc = chance(r, 0.5f) ? cvar(r, lin(0x8a3226), 0.1f) : cvar(r, lin(0x7a6048), 0.15f);
        h->m_wall = mvar("planks", pc, scl(pc, 0.55f), 0.05f, 0);
        h->m_mortar = h->m_wall; h->m_gable = h->m_wall;
        h->m_timber = mvar("planks", scl(pc, 0.8f), scl(pc, 0.45f), 0.05f, 0);
        h->m_door = mvar("planks", cvar(r, scl(pc, 0.9f), 0.1f), vs(0), 0.0f, 0);
        h->m_chim = h->m_stone[0]; h->m_chimcap = h->m_quoin;
        break;
    }
    default:
        h->m_wall = mvar("plaster", wall, scl(wall, 0.78f), 0.05f, 0);
        h->m_mortar = h->m_wall;
        h->m_gable = (h->style == H_COTTAGE && chance(r, 0.45f)) ? mvar("planks", cvar(r, lin(0x6e5236), 0.15f), vs(0), 0, 0) : h->m_wall;
        h->m_chim = chance(r, 0.5f) ? h->m_brick2 : h->m_stone[0];
        if (h->style == H_VILLAGE && chance(r, 0.5f)) h->m_chim = h->m_wall;
        h->m_chimcap = h->m_quoin;
        break;
    }
}

void asset_house(V3 base, float width, float depth, float height, float rot, const char *style, int seed) {
    House *h = calloc(1, sizeof(House));
    h->seed = seed;
    h->r = rng_seed((uint64_t)seed, 0x40e5);
    Rng *r = &h->r;
    h->style = same(style, "stone") ? H_STONE : same(style, "brick") ? H_BRICK : same(style, "village") ? H_VILLAGE
             : same(style, "barn") ? H_BARN : H_COTTAGE;
    if (!same(style, "cottage") && h->style == H_COTTAGE && style && *style)
        say("warning", "house style '%s' unknown: cottage, stone, brick, village or barn (using cottage)", style);
    width = fmaxf(width, 2.2f); depth = fmaxf(depth, 2.2f); height = fmaxf(height, 3.2f);
    int gf = h->style == H_BARN ? chance(r, 0.7f) : h->style == H_VILLAGE ? chance(r, 0.5f) : chance(r, 0.25f);
    h->L = gf ? depth : width; h->S = gf ? width : depth;
    float rot_t = gf ? rot - PI / 2 : rot;
    float pitch = h->style == H_BARN ? rr(r, 0.72f, 0.85f) : h->style == H_COTTAGE ? rr(r, 0.72f, 0.86f) : h->style == H_BRICK ? rr(r, 0.6f, 0.72f) : rr(r, 0.62f, 0.8f);
    h->R = h->S / 2 * tanf(pitch);
    h->Hw = height - h->R;
    if (h->Hw < 2.5f) { h->Hw = fminf(2.5f, height * 0.55f); h->R = height - h->Hw; }
    h->storeys = h->Hw > 4.3f ? 2 : 1;
    h->oe = clampf(h->S * 0.08f, 0.22f, 0.45f);
    h->og = clampf(h->L * 0.05f, 0.15f, 0.35f);
    h->tdk = 0.1f;
    h->thatch = h->style == H_COTTAGE && chance(r, 0.22f);
    if (h->thatch) { h->oe += 0.15f; h->og += 0.08f; }
    h->tile_c = clampf(sqrtf(h->S * h->S / 4 + h->R * h->R) / 10.5f, 0.15f, 0.3f);
    h->win_w = rr(r, 0.62f, 0.8f);
    h->win_h = h->win_w * rr(r, 1.3f, 1.6f);
    h->door_w = rr(r, 0.92f, 1.05f);
    h->door_h = rr(r, 2.0f, 2.15f);
    h->lit_p = HOUSE_LIT >= 0 ? HOUSE_LIT : (h->style == H_BARN ? 0.3f : 0.62f) * (SC.sky.night ? 1.4f : 1);
    h->rd = h->style == H_STONE ? 0.24f : 0.15f;
    switch (h->style) {
    case H_COTTAGE:
        h->timber = 1; h->plinth = 1; h->ph = rr(r, 0.45f, 0.62f); h->shutters = chance(r, 0.3f); h->flowers = chance(r, 0.65f);
        h->arch_door = chance(r, 0.4f); h->hood = chance(r, 0.45f); h->walllamp = chance(r, 0.55f); h->chimney = chance(r, 0.85f);
        break;
    case H_STONE:
        h->relief = 1; h->quoins = 1; h->stone_sur = 1; h->arch_door = chance(r, 0.5f); h->arch_win = chance(r, 0.35f);
        h->flowers = chance(r, 0.4f); h->walllamp = chance(r, 0.6f); h->chimney = 1; h->cornice = chance(r, 0.4f);
        break;
    case H_BRICK:
        h->soldier = 1; h->quoins = chance(r, 0.5f); h->plinth = 1; h->ph = rr(r, 0.35f, 0.5f); h->cornice = 1;
        h->string = h->storeys > 1; h->arch_door = chance(r, 0.3f); h->flowers = chance(r, 0.3f); h->walllamp = chance(r, 0.5f);
        h->chimney = 1; h->shutters = chance(r, 0.2f); h->louvres = 1;
        break;
    case H_VILLAGE:
        h->archit = 1; h->plinth = 1; h->ph = rr(r, 0.4f, 0.6f); h->shutters = chance(r, 0.6f); h->louvres = chance(r, 0.7f);
        h->flowers = chance(r, 0.55f); h->quoins = chance(r, 0.4f); h->cornice = chance(r, 0.6f); h->string = h->storeys > 1 && chance(r, 0.6f);
        h->walllamp = chance(r, 0.5f); h->hood = chance(r, 0.25f); h->chimney = chance(r, 0.75f); h->arch_door = chance(r, 0.25f);
        break;
    case H_BARN:
        h->battens = 1; h->plinth = 1; h->ph = rr(r, 0.5f, 0.75f); h->walllamp = chance(r, 0.4f); h->chimney = chance(r, 0.15f);
        break;
    }
    house_materials(h);
    h->H = xf_trs(base, rot_t, 1);
    float L = h->L, S = h->S;
    WallF *w = h->w;
    w[0].o = v3(-L / 2, 0, -S / 2); w[0].e = v3(1, 0, 0); w[0].n = v3(0, 0, -1); w[0].len = L; w[0].gable = 0;
    w[1].o = v3(L / 2, 0, S / 2); w[1].e = v3(-1, 0, 0); w[1].n = v3(0, 0, 1); w[1].len = L; w[1].gable = 0;
    w[2].o = v3(-L / 2, 0, S / 2); w[2].e = v3(0, 0, -1); w[2].n = v3(-1, 0, 0); w[2].len = S; w[2].gable = 1;
    w[3].o = v3(L / 2, 0, -S / 2); w[3].e = v3(0, 0, 1); w[3].n = v3(1, 0, 0); w[3].len = S; w[3].gable = 1;
    for (int i = 0; i < 4; i++) {
        V3 nw = xf_v(&h->H, w[i].n);
        w[i].vis = nw.z < 0.35f;
        w[i].front = i == (gf ? 2 : 0);
    }
    plan_walls(h);
    int t0 = SC.nt;
    mb_begin_object("house", 0);
    SC.obj[SC.nobj - 1].pos = base; SC.obj[SC.nobj - 1].rot = rot_t; SC.obj[SC.nobj - 1].scale = 1;
    for (int wi = 0; wi < 4; wi++) {
        WallF *wl = &w[wi];
        at_wall(h, wi);
        mb_material(h->relief ? h->m_mortar : h->m_wall);
        cells(0, wl->len, -0.15f, h->Hw, wl);
        if (wl->gable) { mb_material(h->m_gable); gable_face(h, wl); }
        for (int i = 0; i < wl->nop; i++) {
            mb_material(h->relief ? h->m_stone[2] : h->m_wall);
            if (wl->op[i].kind == O_LOFT || wl->op[i].kind == O_ATTIC) mb_material(h->m_gable == h->m_wall ? h->m_wall : h->m_timber);
            reveals(h, &wl->op[i], wl->op[i].kind == O_BIGDOOR ? 0.15f : h->rd);
        }
        if (!wl->vis) continue;
        if (h->relief) stone_courses(h, wi);
        if (h->timber) timber_frame(h, wi);
        if (h->battens) battens(h, wi);
        if (h->quoins) quoins(h, wi);
        if (h->plinth) plinth(h, wi);
        at_wall(h, wi);
        if (h->string && h->storeys > 1) {
            mb_material(h->style == H_BRICK ? h->m_brick2 : h->m_trim);
            float Hs = h->Hw / h->storeys;
            rbox(v3(-0.05f, Hs - 0.06f, -0.02f), v3(wl->len + 0.05f, Hs + 0.08f, 0.05f), 0.015f, 1, 16);
        }
        if (h->cornice && !wl->gable) {
            mb_material(h->style == H_BRICK ? h->m_brick2 : h->style == H_STONE ? h->m_quoin : h->m_trim);
            rbox(v3(-0.06f, h->Hw - 0.22f, -0.02f), v3(wl->len + 0.06f, h->Hw - 0.12f, 0.05f), 0.012f, 1, 16);
            rbox(v3(-0.08f, h->Hw - 0.12f, -0.02f), v3(wl->len + 0.08f, h->Hw, 0.09f), 0.015f, 1, 16);
        }
        for (int i = 0; i < wl->nop; i++) {
            const Open *o = &wl->op[i];
            if (o->kind == O_WIN || o->kind == O_ATTIC) window_dress(h, wi, o);
            else door_dress(h, wi, o);
        }
    }
    roof(h);
    if (h->chimney) chimney(h);
    mb_end_object();
    // the glass: its own object that casts no shadow, so the light inside shines out through it
    mb_begin_object("house windows", OBJ_NOSHADOW);
    SC.obj[SC.nobj - 1].pos = base; SC.obj[SC.nobj - 1].rot = rot_t; SC.obj[SC.nobj - 1].scale = 1;
    int mw = mat_find("window"), md = mat_find("dark window");
    for (int i = 0; i < h->npane; i++) {
        const Pane *p = &h->pane[i];
        at_wall(h, p->wall);
        mb_material(p->lit ? mw : md);
        float pw = p->s1 - p->s0, ph = p->h1 - p->h0;
        if (!p->arch) {
            float uv[8] = {0, 0, 1, 0, 1, 1, 0, 1};
            quad_n(v3(p->s0, p->h0, p->d), v3(p->s1, p->h0, p->d), v3(p->s1, p->h1, p->d), v3(p->s0, p->h1, p->d), v3(0, 0, 1), uv);
        } else {
            float sp = p->h1 - pw / 2, cx = (p->s0 + p->s1) / 2;
            int base_v = SC.nv, n = 0;
            mb_vert(v3(cx, (p->h0 + sp) / 2, p->d), v3(0, 0, 1), 0.5f, ((p->h0 + sp) / 2 - p->h0) / ph);
            V3 pts[24];
            pts[n++] = v3(p->s0, p->h0, p->d); pts[n++] = v3(p->s1, p->h0, p->d);
            for (int k = 0; k <= 16; k++) { float a = PI * k / 16; pts[n++] = v3(cx + pw / 2 * cosf(a), sp + pw / 2 * sinf(a), p->d); }
            for (int k = 0; k < n; k++) mb_vert(pts[k], v3(0, 0, 1), (pts[k].x - p->s0) / pw, (pts[k].y - p->h0) / ph);
            for (int k = 0; k < n; k++) mb_tri(base_v, base_v + 1 + k, base_v + 1 + (k + 1) % n);
        }
    }
    mb_end_object();
    if (h->lamp) asset_lamp_light(h->lamp_p, 0.08f, v3(1.0f, 0.6f, 0.27f), 1.6f, 0);
    say("note", "house '%s' seed %d: %.1f x %.1f m, walls %.1f m, roof %.1f m%s, %d triangles", style ? style : "cottage",
        seed, width, depth, h->Hw, h->R, gf ? " (gable to the front)" : "", SC.nt - t0);
    free(h);
}

// ================================================================================================ joined: walls
typedef struct { float z, T, H, capH, front; int K; float seed; } CapP;
static V3 cap_fn(float c, float t, void *u) {
    const CapP *p = u;
    // across the depth: draped over the front of the top stones, a rounded mound, down to the back
    float z = mixf(p->z + p->front, p->z + p->T + 0.06f, t);
    float prof = sinf(PI * clampf(t * 1.08f, 0, 1));
    prof = sqrtf(fmaxf(prof, 0));
    float n = noise3_px(v3(c * p->K, t * 3, p->seed), p->K) * 0.6f + noise3_px(v3(c * p->K * 3, t * 7, p->seed + 5), p->K * 3) * 0.3f;
    float y = p->H - 0.1f + (p->capH + 0.1f) * prof + p->capH * 0.5f * n * prof;
    if (t < 0.12f) y -= (0.12f - t) * 1.6f * (1 + 0.8f * noise3_px(v3(c * p->K * 4, 0.3f, p->seed + 9), p->K * 4));
    return v3(c, y, z);
}

void asset_wall(float z, float height, float thick, int n, const char *style, int seed) {
    Rng r = rng_seed((uint64_t)seed, 0x3a11);
    int st = same(style, "brick") ? 2 : same(style, "dressed") ? 3 : same(style, "cobble") ? 1 : 0;   // 0 mossy
    float P = period_m(z), H = height, T = fmaxf(thick, 0.3f);
    if (n <= 0) n = (int)fmaxf(1, roundf(P / (st == 2 ? 0.24f : st == 3 ? H / 2.5f : H / 2.6f)));
    float sw = P / n;                                   // a stone's width in the bottom row
    float hr = st == 2 ? sw / 3.2f : st == 3 ? sw * 0.5f : sw * 0.68f;
    int nr = (int)fmaxf(1, roundf((H + 0.15f) / hr));
    float rowh[64], tot = 0;
    if (nr > 64) nr = 64;
    for (int i = 0; i < nr; i++) { rowh[i] = (st >= 2 ? 1 : rr(&r, 0.8f, 1.2f)) * (1 - 0.25f * i / nr); tot += rowh[i]; }
    for (int i = 0; i < nr; i++) rowh[i] *= (H + 0.15f) / tot;
    // materials
    int mst[4], mbody, mcap;
    for (int i = 0; i < 4; i++) {
        if (st == 2) { V3 bc = cvar(&r, lin(PL_BRICK[ri(&r, 4)]), 0.14f); mst[i] = mvar("stone", bc, scl(bc, 0.7f), 0.15f, 0.2f); }
        else if (st == 3) mst[i] = mvar("stone", cvar(&r, lin(0xb3a68e), 0.1f), vs(0), 0.3f, 0);
        else mst[i] = mvar("stone", cvar(&r, lin(i & 1 ? 0x8e897f : 0x8a8270), 0.16f), vs(0), st == 0 ? 0.8f : 0.35f, 0);
    }
    if (st == 2) mbody = mvar("stone", lin(0x9a948a), lin(0x6f6a62), 0.2f, 0);
    else if (st == 3) mbody = mvar("stone", lin(0x6a6458), lin(0x4a463e), 0.3f, 0);
    else mbody = mvar("mossy stone", scl(lin(0x6f7368), 0.35f), scl(lin(0x4a4d45), 0.35f), 1, 0);
    mcap = st <= 1 ? mvar("moss", cvar(&r, lin(0x5a7d27), 0.1f), vs(0), -1, 0) : mvar("stone", lin(0xb8ad98), vs(0), 0.4f, 0);
    // the stones, row by row (whole objects, every row a whole number per repeat)
    float recess = 0;
    mb_begin_object("wall stones", 0);
    SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
    float y = -0.15f;
    for (int row = 0; row < nr; row++) {
        float h = rowh[row];
        int k = n + (st <= 1 && row > 0 && chance(&r, 0.35f) ? 1 : 0) + (st <= 1 && row > nr / 2 && chance(&r, 0.3f) ? 1 : 0);
        float off = st >= 2 ? (row & 1) * 0.5f / k : rng_f(&r) / k;
        float b[40];
        if (k > 38) k = 38;
        for (int i = 0; i <= k; i++) b[i] = (i + off + (st >= 2 || i == k ? 0 : rr(&r, -0.22f, 0.22f))) / k;
        b[k] = b[0] + 1;
        for (int i = 0; i < k; i++) {
            float c = (b[i] + b[i + 1]) / 2;
            c = fractf(c + 0.5f) - 0.5f;
            float wm = (b[i + 1] - b[i]) * P;
            if (st == 2 || st == 3) {
                float g = st == 2 ? 0.012f : 0.018f, hz = st == 2 ? 0.055f : 0.12f;
                mb_material(mst[ri(&r, 4)]);
                float x = c * P, prot = rr(&r, 0, st == 2 ? 0.008f : 0.02f);
                mb_set_xf(xf_identity());
                rbox(v3(x - wm / 2 + g, y + g, z - prot), v3(x + wm / 2 - g, y + h - g, z + hz * 2), st == 2 ? 0.012f : 0.03f, st == 2 ? 1 : 2, 32);
                recess = hz * 0.8f;
            } else {
                // a rounded field stone: its own height in the row, sitting low, some standing out further
                float g = st == 0 ? 0.028f : 0.022f;
                float sy = rr(&r, 0.8f, 1.0f);
                V3 hs = v3((wm / 2 - g) * rr(&r, 0.9f, 1.0f), (h / 2 - g) * sy, 0);
                hs.z = clampf(fminf(hs.x, hs.y) * rr(&r, 0.6f, 0.85f), 0.1f, 0.5f);
                float zc = z + hs.z - rr(&r, 0, 0.07f) * hs.z;
                float yc = y + g + hs.y + rr(&r, 0, 1) * (h / 2 - g - hs.y) * 0.6f;
                mb_material(mst[ri(&r, 4)]);
                stone_blob(v3(c * P, yc, zc), hs, rr(&r, -0.1f, 0.1f), rr(&r, -0.08f, 0.08f),
                           st == 0 ? rr(&r, 0.36f, 0.7f) : rr(&r, 0.3f, 0.5f), st == 0 ? 0.1f : 0.06f, seed * 131 + row * 37 + i, 3);
                recess = fmaxf(recess, hs.z * 0.9f);
                // a small chinking stone wedged in the joint beside it
                if (row > 0 && chance(&r, 0.55f)) {
                    float cb = fractf(b[i + 1] + 0.5f) - 0.5f, sz = h * rr(&r, 0.12f, 0.2f);
                    mb_material(mst[ri(&r, 4)]);
                    stone_blob(v3(cb * P, y + h * rr(&r, 0.25f, 0.8f), z + sz * 0.9f), v3(sz * 1.2f, sz, sz), rr(&r, -0.5f, 0.5f), 0,
                               0.6f, 0.08f, seed * 977 + row * 53 + i, 2);
                }
            }
        }
        y += h;
    }
    mb_end_object();
    // the body behind: dark mortar showing in the gaps (joined)
    mb_begin_object("wall body", OBJ_JOIN);
    SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
    mb_material(mbody);
    float zb = z + recess, c0 = -0.55f, c1 = 0.55f;
    int nc = 12;
    wquad(c0, c1, nc, -0.4f, zb, H - 0.02f, zb, 2);
    wquad(c0, c1, nc, H - 0.02f, zb, H - 0.02f, z + T, 2);
    wquad(c0, c1, nc, H - 0.02f, z + T, -0.4f, z + T, 1);
    mb_end_object();
    // the cap
    if (st <= 1) {
        mb_begin_object("wall cap", OBJ_JOIN);
        SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
        mb_material(mcap);
        CapP cp = {z, T, H, st == 0 ? 0.22f : 0.12f, st == 0 ? -0.07f : 0.0f, (int)fmaxf(4, roundf(P / 0.5f)), (float)(seed % 101)};
        wgrid(cap_fn, &cp, c0, c1, 64, 0, 1, 10);
        mb_end_object();
    } else {
        // coping: dressed blocks along the top, with chamfered tops (whole objects)
        mb_begin_object("wall coping", 0);
        SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
        mb_material(mcap);
        int ncb = (int)fmaxf(1, roundf(P / (st == 2 ? 0.45f : 0.7f)));
        for (int i = 0; i < ncb; i++) {
            float c = (i + 0.5f) / ncb - 0.5f, x = c * period_m(z + T / 2), wcb = P / ncb;
            mb_set_xf(xf_identity());
            rbox(v3(x - wcb / 2 + 0.006f, H - 0.02f, z - 0.05f), v3(x + wcb / 2 - 0.006f, H + 0.14f, z + T + 0.05f), 0.035f, 2, 4);
        }
        mb_end_object();
    }
    say("note", "wall at %.1f m: %d stones per repeat, %d rows, %.2f m repeat", z, n, nr, P);
}

// ============================================================================================== joined: bridge
typedef struct { float cc, P, R, yc, a, z0, z1; } VaultP;
static V3 vault_fn(float c, float t, void *u) {
    const VaultP *v = u;
    float th0 = acosf(clampf(v->a / v->R, -1, 1)), th = th0 + (PI - 2 * th0) * c;
    float x = v->R * cosf(th);
    return v3(v->cc + x / v->P, v->yc + v->R * sinf(th), mixf(v->z0, v->z1, t));
}

void asset_bridge(float z, float height, float width, int n, const char *style, int seed) {
    Rng r = rng_seed((uint64_t)seed, 0xb71d);
    (void)style;
    if (n < 1) n = 1;
    float P = period_m(z), W = fmaxf(width, 1.5f), Hd = height;
    float bay = P / n, pm = clampf(bay * 0.2f, 0.45f, 2.5f), a = (bay - pm) / 2;
    float rt = clampf(a * 0.17f, 0.28f, 0.7f);               // the ring's depth
    // springing: above the water, and high enough that the arch is round with a modest spandrel over it (tall piers)
    float ys = fmaxf(clampf(Hd * 0.12f, 0.2f, 1.0f), Hd - a - rt - 0.45f);
    float f = fminf(a, Hd - ys - rt - 0.22f);                // the rise
    if (f < 0.3f) { f = fmaxf(Hd - ys - 0.35f, 0.25f); rt = 0.22f; }
    float R = (a * a + f * f) / (2 * f), yc = ys + f - R;
    float ph = 0.85f, pt = 0.36f, ybot = -1.6f;
    // materials: ashlar coursing that fits the repeat (no blending at the front face)
    V3 sc = cvar(&r, lin(chance(&r, 0.5f) ? 0xa89a82 : 0x8e8a80), 0.08f);
    float want = 1.5f, cells = powf(2, roundf(log2f(P / want)));
    int mfab = mvar("brick", sc, scl(sc, 0.5f), 0.45f, P / cells);
    int mvs = mvar("stone", scl(sc, 1.08f), vs(0), 0.3f, 0);
    int mvk = mvar("stone", scl(sc, 1.18f), vs(0), 0.25f, 0);
    int mcop = mvar("stone", scl(sc, 1.12f), vs(0), 0.5f, 0);
    int mdeck = mat_find("cobble");
    int nc = 24 * n;
    // ---- the fabric (joined)
    mb_begin_object("bridge", OBJ_JOIN);
    SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
    mb_material(mfab);
    // front and back faces: the profile of the arches along the repeat
    for (int face_i = 0; face_i < 2; face_i++) {
        float zf = face_i ? z + W : z, Pf = P;
        float cs[600], yb[600];
        int ns = 0;
        float ac = a / Pf;
        for (int i = 0; i <= nc && ns < 590; i++) {
            float c = -0.55f + 1.1f * i / nc;
            // insert the jambs of openings passed since the last sample
            if (i > 0) {
                float cprev = -0.55f + 1.1f * (i - 1) / nc;
                for (int k = -1; k <= n; k++) {
                    float cc = (k + 0.5f) / n - 0.5f, cl = cc - ac, cr = cc + ac;
                    if (cl > cprev && cl <= c) { cs[ns] = cl; yb[ns++] = ybot; cs[ns] = cl; yb[ns++] = ys; }
                    if (cr > cprev && cr <= c) { cs[ns] = cr; yb[ns++] = ys; cs[ns] = cr; yb[ns++] = ybot; }
                }
            }
            float y = ybot;
            for (int k = -1; k <= n; k++) {
                float cc = (k + 0.5f) / n - 0.5f, x = (c - cc) * Pf;
                if (fabsf(x) < a - 1e-4f) y = yc + sqrtf(fmaxf(R * R - x * x, 0));
            }
            cs[ns] = c; yb[ns++] = y;
        }
        int base = SC.nv;
        V3 nn = v3(0, 0, face_i ? 1.f : -1.f);
        for (int i = 0; i < ns; i++) {
            V3 lo = wedge(v3(cs[i], yb[i], zf)), hi = wedge(v3(cs[i], Hd + ph, zf));
            mb_vert(lo, nn, lo.x, lo.y);
            mb_vert(hi, nn, hi.x, hi.y);
        }
        for (int i = 0; i + 1 < ns; i++) mb_quad(base + i * 2, base + i * 2 + 2, base + i * 2 + 3, base + i * 2 + 1);
    }
    // the vaults and the pier sides under them
    for (int k = 0; k < n; k++) {
        float cc = (k + 0.5f) / n - 0.5f, ac = a / P;
        VaultP v = {cc, P, R, yc, a, z, z + W};
        wgrid(vault_fn, &v, 0, 1, 28, 0, 1, 4);
        for (int sd = 0; sd < 2; sd++) {
            float cj = sd ? cc + ac : cc - ac;
            int base = SC.nv;
            V3 p0 = wedge(v3(cj, ybot, z)), p1 = wedge(v3(cj, ys, z)), p2 = wedge(v3(cj, ys, z + W)), p3 = wedge(v3(cj, ybot, z + W));
            V3 nn = norm(cross(sub(p1, p0), sub(p3, p0)));
            mb_vert(p0, nn, 0, ybot); mb_vert(p1, nn, 0, ys); mb_vert(p2, nn, W, ys); mb_vert(p3, nn, W, ybot);
            mb_quad(base, base + 1, base + 2, base + 3);
        }
    }
    // parapet inner faces and tops, the deck
    float c0 = -0.55f, c1 = 0.55f;
    wquad(c0, c1, 16, Hd, z + pt, Hd + ph, z + pt, 1);
    wquad(c0, c1, 16, Hd + ph, z, Hd + ph, z + pt, 1);
    wquad(c0, c1, 16, Hd, z + W - pt, Hd + ph, z + W - pt, 1);
    wquad(c0, c1, 16, Hd + ph, z + W - pt, Hd + ph, z + W, 1);
    mb_material(mdeck);
    wquad(c0, c1, 16, Hd, z + pt, Hd, z + W - pt, 4);
    // a string course along the front under the parapet
    mb_material(mvk);
    float yb0 = Hd - 0.26f, pr = 0.1f;
    float prof[5][2] = {{yb0, z + 0.01f}, {yb0 + 0.02f, z - pr + 0.02f}, {yb0 + 0.15f, z - pr}, {yb0 + 0.22f, z - pr + 0.06f}, {yb0 + 0.24f, z + 0.01f}};
    wextrude((const float (*)[2])prof, 5, c0, c1, 16);
    mb_end_object();
    // ---- voussoirs: the protruding ring of each arch (whole objects)
    mb_begin_object("bridge arches", 0);
    SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
    float th0 = acosf(clampf(a / R, -1, 1));
    float arc = (PI - 2 * th0) * R;
    int nv = (int)roundf(arc / 0.36f) | 1;
    if (nv < 7) nv = 7;
    for (int k = 0; k < n; k++) {
        float cc = (k + 0.5f) / n - 0.5f, xc = cc * P;
        mb_set_xf(xf_identity());
        for (int i = 0; i < nv; i++) {
            float g = 0.022f / R;
            float ta = th0 + (PI - 2 * th0) * i / nv + g / 2, tb = th0 + (PI - 2 * th0) * (i + 1) / nv - g / 2;
            int key = i == nv / 2;
            float ro = R + rt * (key ? 1.3f : (i & 1) ? 1.0f : 0.86f), ri_ = R - 0.015f;
            float zf = z - (key ? 0.12f : 0.07f) - rr(&r, 0, 0.015f), zb = z + 0.3f;
            mb_material(key ? mvk : mvs);
            V3 p[8] = {v3(xc + ri_ * cosf(ta), yc + ri_ * sinf(ta), zf), v3(xc + ri_ * cosf(tb), yc + ri_ * sinf(tb), zf),
                       v3(xc + ro * cosf(tb), yc + ro * sinf(tb), zf), v3(xc + ro * cosf(ta), yc + ro * sinf(ta), zf),
                       v3(xc + ri_ * cosf(ta), yc + ri_ * sinf(ta), zb), v3(xc + ri_ * cosf(tb), yc + ri_ * sinf(tb), zb),
                       v3(xc + ro * cosf(tb), yc + ro * sinf(tb), zb), v3(xc + ro * cosf(ta), yc + ro * sinf(ta), zb)};
            // bevel the front: a slightly smaller front ring, set forward
            V3 m = scl(add(add(p[0], p[1]), add(p[2], p[3])), 0.25f);
            V3 q[8];
            for (int j = 0; j < 4; j++) { q[j] = lerp3(p[j], m, 0.06f); q[j].z = zf; q[j + 4] = p[j]; q[j + 4].z = zf + 0.03f; }
            hexa(q, 0, 2);
            for (int j = 0; j < 4; j++) p[j].z = zf + 0.03f;
            hexa(p, 0, 1);
        }
        // impost blocks at the springing
        mb_material(mvs);
        for (int sd = 0; sd < 2; sd++) {
            float x = xc + (sd ? 1 : -1) * a;
            float xa = sd ? x - 0.05f : x - 0.35f, xb = sd ? x + 0.35f : x + 0.05f;
            float yi = yc + R * sinf(th0);
            rbox(v3(xa, yi - 0.2f, z - 0.06f), v3(xb, yi + 0.02f, z + 0.3f), 0.025f, 2, 32);
        }
    }
    // cutwaters on the piers, with pyramid caps
    for (int k = 0; k < n; k++) {
        float cp = (float)k / n - 0.5f, xp = cp * P, hw = pm * 0.5f, dep = pm * 0.7f, ytop = ys + 0.15f;
        mb_material(mfab);
        V3 tri[3] = {v3(xp, 0, z - dep), v3(xp - hw, 0, z + 0.05f), v3(xp + hw, 0, z + 0.05f)};
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            V3 q[4] = {v3(tri[i].x, ybot, tri[i].z), v3(tri[j].x, ybot, tri[j].z), v3(tri[j].x, ytop, tri[j].z), v3(tri[i].x, ytop, tri[i].z)};
            if (i == 1) continue;
            poly(q, 4, sub(scl(add(tri[i], tri[j]), 0.5f), v3(xp, 0, z)));
        }
        mb_material(mcop);
        V3 apex = v3(xp, ytop + hw * 0.9f, z + 0.05f);
        V3 c1v = v3(xp, ytop, z - dep - 0.04f), c2v = v3(xp - hw - 0.04f, ytop, z + 0.05f), c3v = v3(xp + hw + 0.04f, ytop, z + 0.05f);
        V3 t1[3] = {c1v, c2v, apex}, t2[3] = {c3v, c1v, apex}, t3[4] = {c1v, c2v, v3(c2v.x, ytop - 0.08f, c2v.z), v3(c1v.x, ytop - 0.08f, c1v.z)};
        V3 t4[4] = {c1v, c3v, v3(c3v.x, ytop - 0.08f, c3v.z), v3(c1v.x, ytop - 0.08f, c1v.z)};
        poly(t1, 3, v3(-1, 1, -1)); poly(t2, 3, v3(1, 1, -1)); poly(t3, 4, v3(-1, 0, -1)); poly(t4, 4, v3(1, 0, -1));
    }
    // coping blocks on both parapets
    mb_material(mcop);
    for (int sd = 0; sd < 2; sd++) {
        float za = sd ? z + W - pt : z, zm = za + pt / 2, Pm = period_m(zm);
        int ncb = (int)fmaxf(2, roundf(Pm / 0.62f));
        for (int i = 0; i < ncb; i++) {
            float c = (i + 0.5f) / ncb - 0.5f, x = c * Pm, wb = Pm / ncb;
            rbox(v3(x - wb / 2 + 0.008f, Hd + ph, za - 0.05f), v3(x + wb / 2 - 0.008f, Hd + ph + 0.17f + rr(&r, 0, 0.012f), za + pt + 0.05f), 0.045f, 2, 4);
        }
    }
    mb_end_object();
    say("note", "bridge at %.1f m: %d arches per repeat of %.2f m, span %.2f m, rise %.2f m", z, n, P, 2 * a, f);
}

// =============================================================================================== joined: fence
typedef struct { float y, z, hy, hz; int K; float seed; int side; } RailP;
static V3 rail_fn(float c, float t, void *u) {
    const RailP *p = u;
    float sag = 0.012f * noise3_px(v3(c * p->K, p->seed, 0.5f), p->K);
    // around the rail's section: 4 sides, t runs along one side
    float a, b;
    switch (p->side) {
    case 0: a = -1 + 2 * t; b = -1; break;      // front
    case 1: a = 1; b = -1 + 2 * t; break;       // top
    case 2: a = 1 - 2 * t; b = 1; break;        // back
    default: a = -1; b = 1 - 2 * t; break;      // bottom
    }
    return v3(c, p->y + sag + a * p->hy, p->z + b * p->hz);
}

void asset_fence(float z, float height, int n, int seed) {
    Rng r = rng_seed((uint64_t)seed, 0xfe2c);
    float P = period_m(z);
    if (n < 1) n = (int)fmaxf(1, roundf(P / 1.6f));
    V3 wc = cvar(&r, lin(chance(&r, 0.5f) ? 0x7a6a58 : 0x8a7454), 0.1f);
    int mpost = mvar("wood", wc, scl(wc, 0.55f), 0.25f, 0), mrail = mvar("wood", scl(wc, 1.08f), scl(wc, 0.6f), 0.15f, 0);
    float pw = clampf(height * 0.11f, 0.08f, 0.16f);
    mb_begin_object("fence posts", 0);
    SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
    mb_material(mpost);
    for (int i = 0; i < n; i++) {
        float c = (i + 0.5f) / n - 0.5f + rr(&r, -0.12f, 0.12f) / n;
        float x = c * P, ht = height * rr(&r, 0.94f, 1.05f), lean = rr(&r, -0.04f, 0.04f), lz = rr(&r, -0.03f, 0.03f), w = pw * rr(&r, 0.9f, 1.1f);
        V3 up = norm(v3(sinf(lean), 1, lz)), ax = norm(cross(up, v3(0, 0, 1))), az = cross(ax, up);
        mb_set_xf(xf_mul(xf_from_basis(v3(x, 0, z), ax, up, az), xf_trs(vs(0), rr(&r, -0.15f, 0.15f), 1)));
        rbox(v3(-w / 2, -0.3f, -w / 2), v3(w / 2, ht - w * 0.35f, w / 2), 0.012f, 1, 4);
        // a pointed top
        float y0 = ht - w * 0.35f;
        V3 p[8] = {v3(-w / 2, y0, -w / 2), v3(w / 2, y0, -w / 2), v3(w / 2, y0, w / 2), v3(-w / 2, y0, w / 2),
                   v3(-w * 0.08f, ht, -w * 0.08f), v3(w * 0.08f, ht, -w * 0.08f), v3(w * 0.08f, ht, w * 0.08f), v3(-w * 0.08f, ht, w * 0.08f)};
        hexa(p, 0, 1);
    }
    mb_end_object();
    mb_begin_object("fence rails", OBJ_JOIN);
    SC.obj[SC.nobj - 1].pos = v3(0, 0, z);
    mb_material(mrail);
    int nrail = height > 1.3f ? 3 : 2;
    for (int k = 0; k < nrail; k++) {
        float y = height * (nrail == 2 ? (k ? 0.78f : 0.38f) : 0.25f + 0.27f * k);
        RailP rp = {y, z - pw / 2 - 0.028f, 0.045f, 0.022f, (int)fmaxf(2, roundf(P / 1.2f)), (float)(seed % 89 + k * 7)};
        for (int sd = 0; sd < 4; sd++) { rp.side = sd; wgrid(rail_fn, &rp, -0.55f, 0.55f, 24, 0, 1, 1); }
    }
    mb_end_object();
}
