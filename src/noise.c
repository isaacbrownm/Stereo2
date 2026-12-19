// noise.c - gradient noise, fractal sums, ridged noise and cellular noise; each may be periodic in x so a pattern
// joins its own copies across a repeat.
#include "sm.h"

static int P[512];
static float G[256][3];

void noise_init(uint32_t seed) {
    Rng r = rng_seed(seed, 77);
    for (int i = 0; i < 256; i++) P[i] = i;
    for (int i = 255; i > 0; i--) { int j = rng_u(&r) % (i + 1); int t = P[i]; P[i] = P[j]; P[j] = t; }
    for (int i = 0; i < 256; i++) {
        P[256 + i] = P[i];
        V3 g;
        do g = v3(rng_f(&r) * 2 - 1, rng_f(&r) * 2 - 1, rng_f(&r) * 2 - 1); while (dot(g, g) > 1 || dot(g, g) < 0.05f);
        g = norm(g);
        G[i][0] = g.x; G[i][1] = g.y; G[i][2] = g.z;
    }
}

static inline float fade(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }
static inline int wrap(int i, int p) { if (p <= 0) return i & 255; i %= p; return i < 0 ? i + p : i; }
static inline float gdot(int h, float x, float y, float z) { return G[h][0] * x + G[h][1] * y + G[h][2] * z; }
static inline int hh(int x, int y, int z, int px) {
    // a lattice point's gradient; periodic in x when px > 0 (any period, not only powers of two)
    int xi = px > 0 ? wrap(x, px) : x;
    uint32_t h = hash3i(xi, y, z);
    return (int)(h & 255);
}

float noise3_px(V3 p, int px) {
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int X = (int)fx, Y = (int)fy, Z = (int)fz;
    float x = p.x - fx, y = p.y - fy, z = p.z - fz;
    float u = fade(x), v = fade(y), w = fade(z);
    float n000 = gdot(hh(X, Y, Z, px), x, y, z), n100 = gdot(hh(X + 1, Y, Z, px), x - 1, y, z);
    float n010 = gdot(hh(X, Y + 1, Z, px), x, y - 1, z), n110 = gdot(hh(X + 1, Y + 1, Z, px), x - 1, y - 1, z);
    float n001 = gdot(hh(X, Y, Z + 1, px), x, y, z - 1), n101 = gdot(hh(X + 1, Y, Z + 1, px), x - 1, y, z - 1);
    float n011 = gdot(hh(X, Y + 1, Z + 1, px), x, y - 1, z - 1), n111 = gdot(hh(X + 1, Y + 1, Z + 1, px), x - 1, y - 1, z - 1);
    float a = mixf(mixf(n000, n100, u), mixf(n010, n110, u), v);
    float b = mixf(mixf(n001, n101, u), mixf(n011, n111, u), v);
    return mixf(a, b, w) * 1.4f;
}
float noise3(V3 p) { return noise3_px(p, 0); }

float fbm3_px(V3 p, int oct, int px) {
    float s = 0, a = 0.5f, tot = 0;
    for (int i = 0; i < oct; i++) {
        s += a * noise3_px(p, px);
        tot += a;
        // periodic octaves must double exactly; free ones use 2.03 so their lattices never line up
        p = px > 0 ? v3(p.x * 2, p.y * 2.03f + 17.1f, p.z * 2.03f + 5.3f) : v3(p.x * 2.03f + 3.1f, p.y * 2.03f + 17.1f, p.z * 2.03f + 5.3f);
        px *= 2;
        a *= 0.5f;
    }
    return s / tot;
}
float fbm3(V3 p, int oct) { return fbm3_px(p, oct, 0); }

float ridged3_px(V3 p, int oct, int px) {
    float s = 0, a = 0.5f, w = 1, tot = 0;
    for (int i = 0; i < oct; i++) {
        float n = 1 - fabsf(noise3_px(p, px));
        n *= n;
        n *= w;
        w = sat(n * 1.6f);
        s += n * a;
        tot += a;
        p = px > 0 ? v3(p.x * 2, p.y * 2.03f + 7.7f, p.z * 2.03f + 1.3f) : v3(p.x * 2.03f + 1.9f, p.y * 2.03f + 7.7f, p.z * 2.03f + 1.3f);
        px *= 2;
        a *= 0.5f;
    }
    return s / tot;
}
float ridged3(V3 p, int oct) { return ridged3_px(p, oct, 0); }

void worley3(V3 p, int px, float *f1, float *f2, uint32_t *id, V3 *cp) {
    int X = (int)floorf(p.x), Y = (int)floorf(p.y), Z = (int)floorf(p.z);
    float d1 = 1e9f, d2 = 1e9f;
    uint32_t best = 0;
    V3 bp = p;
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int cx = X + dx, cy = Y + dy, cz = Z + dz;
                int hx = px > 0 ? wrap(cx, px) : cx;
                uint32_t h = hash3i(hx, cy, cz);
                V3 fp = v3(cx + h01(h), cy + h01(hash32(h + 1)), cz + h01(hash32(h + 2)));
                V3 d = sub(fp, p);
                float dd = dot(d, d);
                if (dd < d1) { d2 = d1; d1 = dd; best = h; bp = fp; }
                else if (dd < d2) d2 = dd;
            }
    *f1 = sqrtf(d1);
    *f2 = sqrtf(d2);
    if (id) *id = best;
    if (cp) *cp = bp;
}
