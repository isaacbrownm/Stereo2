// coretest.c - checks sheartrace.h's st_world (every copy a ray crosses, found through the copy-coordinate stretches)
// against brute force (the canonical scene traced once per copy).  Usage: coretest <path to sheartrace.h's dir>
// Build: gcc -O2 -march=native -I<dir> test/coretest.c -o coretest -lm
#define SHEARTRACE_IMPLEMENTATION
#include "sheartrace.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned SEED = 1;
static float rnd(void) { SEED = SEED * 1664525u + 1013904223u; return (SEED >> 8) * (1.0f / 16777216.0f); }

// the nearest hit (or, ST_SHADOW, any hit) among copies -range..range, each traced as the canonical scene
static int brute(const st_scene *S, float a, int range, const float o[3], const float d[3], int mode, st_hit *h) {
    float best = 1e30f;
    int found = 0;
    for (int n = -range; n <= range; n++) {
        const float oc[3] = {o[0] - n * a * o[2], o[1], o[2]}, dc[3] = {d[0] - n * a * d[2], d[1], d[2]};
        st_hit g;
        if (!st_trace(S, oc, dc, 1e-4f, best, mode, &g)) continue;
        if (mode == ST_SHADOW) return 1;
        best = g.t;
        *h = g;
        found = 1;
    }
    return found;
}

// a random triangle soup; width: x half-extent (a wide scene reaches many copies either side)
static st_scene *soup(int n, float width, float a) {
    float *tv = malloc(sizeof(float) * 9 * n);
    unsigned char *fl = malloc(n);
    for (int i = 0; i < n; i++) {
        float *t = tv + i * 9;
        t[0] = (rnd() * 2 - 1) * width;
        t[1] = rnd() * 100 - 50;
        t[2] = 100 + rnd() * 300;
        for (int k = 3; k < 9; k++) t[k] = rnd() * 6 - 3;
        fl[i] = ST_F_SHADOW;
    }
    st_scene *S = st_build(n, tv, 0, 0, fl);
    float bmn[3] = {-width - 10, -60, 90}, bmx[3] = {width + 10, 60, 410};
    st_set_world(S, a, bmn, bmx);
    return S;
}

// the nearest triangle along a ray by testing every one (tv: v0, e1, e2 per triangle)
static float linear(const float *tv, int n, const float o[3], const float d[3]) {
    float best = 1e30f;
    for (int i = 0; i < n; i++) {
        const float *v0 = tv + i * 9, *e1 = v0 + 3, *e2 = v0 + 6;
        float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
        float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (fabsf(det) < 1e-20f) continue;
        float s[3] = {o[0] - v0[0], o[1] - v0[1], o[2] - v0[2]}, inv = 1 / det;
        float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
        float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
        float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
        float t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
        if (u >= 0 && v >= 0 && u + v <= 1 && t > 1e-4f && t < best) best = t;
    }
    return best;
}

static int report(const char *what, int rays, int miss, int wrong) {
    printf("%-46s %6d rays: %5d missed, %5d wrong\n", what, rays, miss, wrong);
    return miss + wrong;
}

int main(void) {
    const float a = 0.05f;
    int bad = 0;

    // 1. eye rays, including ones that run (almost) along the apex line X = Z = 0 seen from the eye
    {
        st_scene *S = soup(20000, 100, a);
        int rays = 0, miss = 0, wrong = 0;
        const float offs[] = {0, 1e-7f, 1e-5f, 1e-3f, 0.1f, 1};
        for (int k = 0; k < 6; k++)
            for (int j = 0; j < 400; j++) {
                float o[3] = {0, 0, -300}, d[3] = {offs[k] * (j % 2 ? 1 : -1), (j - 200) * 0.3f, 300};
                st_hit h, g;
                int w = st_world(S, o, d, 1e-4f, 1e30f, ST_CLOSEST, &h);
                if (!brute(S, a, 60, o, d, ST_CLOSEST, &g)) continue;
                rays++;
                if (!w) miss++;
                else if (fabsf(h.t - g.t) > 1e-3f * g.t) wrong++;
            }
        bad += report("eye rays near the apex line (closest)", rays, miss, wrong);
        st_free(S);
    }

    // 2. shadow rays from points inside the scene, toward a sun, in a scene that reaches many copies either side
    {
        st_scene *S = soup(20000, 900, a);
        int rays = 0, miss = 0, wrong = 0;
        for (int i = 0; i < 20000; i++) {
            float o[3] = {(rnd() * 2 - 1) * 900, rnd() * 100 - 50, 100 + rnd() * 300};
            float d[3] = {rnd() - 0.5f, -1, rnd() - 0.5f};
            st_hit h, g;
            int b = brute(S, a, 400, o, d, ST_SHADOW, &g);
            int w = st_world(S, o, d, 1e-4f, 1e30f, ST_SHADOW, &h);
            if (!b) continue;
            rays++;
            if (!w) miss++;
        }
        bad += report("shadow rays in a wide scene", rays, miss, wrong);
        st_free(S);
    }

    // 3. closest hits along rays that run deep into a wide scene
    {
        st_scene *S = soup(20000, 900, a);
        int rays = 0, miss = 0, wrong = 0;
        for (int i = 0; i < 4000; i++) {
            float o[3] = {(rnd() * 2 - 1) * 900, rnd() * 100 - 50, 95};
            float d[3] = {rnd() * 2 - 1, rnd() * 0.4f - 0.2f, 1};
            st_hit h, g;
            int w = st_world(S, o, d, 1e-4f, 1e30f, ST_CLOSEST, &h);
            if (!brute(S, a, 400, o, d, ST_CLOSEST, &g)) continue;
            rays++;
            if (!w) miss++;
            else if (fabsf(h.t - g.t) > 1e-3f * g.t) wrong++;
        }
        bad += report("closest hits in a wide scene", rays, miss, wrong);
        st_free(S);
    }
    // 4. shadow rays whose line passes through the apex line X = Z = 0: the copy coordinate stays the same along them
    {
        st_scene *S = soup(20000, 100, a);
        int rays = 0, miss = 0, wrong = 0;
        for (int i = 0; i < 20000; i++) {
            float d[3] = {rnd() * 0.2f - 0.1f, -1, 0.3f + rnd()};
            float z = 100 + rnd() * 300, y0 = rnd() * 100 - 50 - d[1] * z / d[2];
            float o[3] = {d[0] * z / d[2], y0 + d[1] * z / d[2], z};
            st_hit h, g;
            int b = brute(S, a, 60, o, d, ST_SHADOW, &g);
            int w = st_world(S, o, d, 1e-4f, 1e30f, ST_SHADOW, &h);
            if (!b) continue;
            rays++;
            if (!w) miss++;
        }
        bad += report("shadow rays along the apex line", rays, miss, wrong);
        st_free(S);
    }
    // 5. degenerate input for the tree: clusters of coincident triangles at exponentially spaced positions (deep trees)
    {
        int n = 6000;
        float *tv = malloc(sizeof(float) * 9 * n);
        unsigned char *fl = malloc(n);
        for (int i = 0; i < n; i++) {
            float *t = tv + i * 9, x = powf(1.02f, (float)(i / 20)) - 1;
            t[0] = x; t[1] = -1; t[2] = 200;
            t[3] = 0.5f; t[4] = 2; t[5] = 0;
            t[6] = -0.5f; t[7] = 2; t[8] = 0;
            fl[i] = ST_F_SHADOW;
        }
        st_scene *S = st_build(n, tv, 0, 0, fl);
        int rays = 0, miss = 0, wrong = 0;
        for (int i = 0; i < 4000; i++) {
            float o[3] = {(float)i * 0.05f, 0, 0}, d[3] = {0, 0, 1};
            st_hit h, g;
            int w = st_trace(S, o, d, 1e-4f, 1e30f, ST_CLOSEST, &h);
            float tl = linear(tv, n, o, d);
            (void)g;
            if (tl >= 1e30f) continue;
            rays++;
            if (!w) miss++;
            else if (fabsf(h.t - tl) > 1e-3f || h.copy != 0) wrong++;
        }
        bad += report("a degenerate (very deep) tree", rays, miss, wrong);
        st_free(S);
        free(tv);
        free(fl);
    }
    printf(bad ? "FAILED\n" : "all agree\n");
    return bad != 0;
}
