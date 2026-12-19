// eye.c - the machine eye: blind fusion of a single-image autostereogram (see eye.h for the model).
//   size:      a picture is matched at about 960 px wide (larger ones are area-averaged down), so that flat, unique
//              and "1 px off" mean the same at any resolution - as they do to a viewer, who sees the whole picture.
//   cost:      for every pixel x and every whole separation s, how unlike x and x + s are: a 9x7 census of the
//              slightly blurred picture (the pattern of what is brighter and darker around the pixel: robust to
//              shading, noise and compression) plus a colour difference that forgives half a pixel of misalignment,
//              each squashed so that one bad term cannot dominate.
//   aggregate: semi-global matching along eight directions: a small penalty for a 1 px change of separation, a big
//              one for a jump (smaller across a colour edge, where depth edges are).  This is the surface prior that
//              lets the eye fill a weakly textured patch from its surroundings.
//   decide:    the pairing is done both ways - x with x + s, and (in the mirrored picture) x with x - s - and each
//              winner is checked against the other way, then refined to subpixel by a parabola.  Its margin over the
//              best other local minimum says whether the eye could lock at a second depth; the picture's own
//              horizontal contrast says whether there was anything to lock on; an unmatched strip beside a depth
//              edge, as wide as the jump, is the occlusion every stereo picture has.
#include "eye.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _OPENMP
#include <omp.h>
#endif

// the knobs (cost units: a perfect match costs 0, a typical mismatch about 50)
#define EYE_CINV 30         // cost of a separation whose twin is off the picture
#define EYE_CRX 4           // census half-window (x, y): 9x7, 62 bits
#define EYE_CRY 3
#define EYE_P1 6            // a 1 px change of separation between neighbours
#define EYE_P2 48           // a jump (halved and more across a colour edge)
#define EYE_P2_EDGE 10.0f   // the grey-level step that halves the jump penalty
#define EYE_TEX_FULL 6.0f   // mean horizontal grey-level step that counts as fully textured
#define EYE_TEX_FLAT 0.25f  // below this share of it (1.5 levels: dither and smooth gradients): flat
#define EYE_UNIQ_AMB 0.2f   // winning margin (over 5x5) below this: a second depth matches nearly as well
#define EYE_UNIQ_FULL 0.5f  // margin that counts as fully unique
#define EYE_WORK_W 960      // the width pictures are matched at (larger ones are scaled down to it)
#define EYE_MAX_VOLUME 260000000.0   // cost entries at most (one way)

static double eye_clock(void) {
#ifdef _OPENMP
    return omp_get_wtime();
#else
    return (double)clock() / CLOCKS_PER_SEC;
#endif
}
static inline float eye_sat(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static inline int eye_mini(int a, int b) { return a < b ? a : b; }
static inline int eye_maxi(int a, int b) { return a > b ? a : b; }
static int eye_cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }

static float *eye_luma(const unsigned char *rgb, int W, int H) {
    float *Y = malloc(sizeof(float) * W * H);
    for (long i = 0; i < (long)W * H; i++) Y[i] = 0.299f * rgb[i * 3] + 0.587f * rgb[i * 3 + 1] + 0.114f * rgb[i * 3 + 2];
    return Y;
}

// a 2x2 box-averaged copy (the blind range is found on a small picture)
static unsigned char *eye_half(const unsigned char *rgb, int W, int H, int *w2, int *h2) {
    int w = W / 2, h = H / 2;
    unsigned char *o = malloc((size_t)w * h * 3);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                const unsigned char *p = rgb + ((size_t)(2 * y) * W + 2 * x) * 3 + c;
                o[((size_t)y * w + x) * 3 + c] = (unsigned char)((p[0] + p[3] + p[(size_t)W * 3] + p[(size_t)W * 3 + 3] + 2) / 4);
            }
    *w2 = w;
    *h2 = h;
    return o;
}

// an area-averaged copy at w x h (any factor)
static unsigned char *eye_resample(const unsigned char *rgb, int W, int H, int w, int h) {
    float fx = (float)W / w, fy = (float)H / h;
    float *t = malloc(sizeof(float) * (size_t)w * H * 3);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < w; x++) {
            float a = x * fx, b = a + fx, acc[3] = {0, 0, 0};
            for (int k = (int)a; k < W && k < b; k++) {
                float wt = fminf(b, k + 1) - fmaxf(a, k);
                for (int c = 0; c < 3; c++) acc[c] += wt * rgb[((size_t)y * W + k) * 3 + c];
            }
            for (int c = 0; c < 3; c++) t[((size_t)y * w + x) * 3 + c] = acc[c] / fx;
        }
    unsigned char *o = malloc((size_t)w * h * 3);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float a = y * fy, b = a + fy, acc[3] = {0, 0, 0};
            for (int k = (int)a; k < H && k < b; k++) {
                float wt = fminf(b, k + 1) - fmaxf(a, k);
                for (int c = 0; c < 3; c++) acc[c] += wt * t[((size_t)k * w + x) * 3 + c];
            }
            for (int c = 0; c < 3; c++) o[((size_t)y * w + x) * 3 + c] = (unsigned char)fminf(255, acc[c] / fy + 0.5f);
        }
    free(t);
    return o;
}

// ---------------------------------------------------------------------------------------------------------- cost
static void eye_census(const float *Y, int W, int H, uint64_t *out) {
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float c = Y[(size_t)y * W + x];
            uint64_t b = 0;
            for (int dy = -EYE_CRY; dy <= EYE_CRY; dy++) {
                const float *row = Y + (size_t)eye_mini(eye_maxi(y + dy, 0), H - 1) * W;
                for (int dx = -EYE_CRX; dx <= EYE_CRX; dx++) {
                    if (!dx && !dy) continue;
                    b = b << 1 | (row[eye_mini(eye_maxi(x + dx, 0), W - 1)] < c);
                }
            }
            out[(size_t)y * W + x] = b;
        }
}

// The twin of a point lies at a fractional separation, but costs are taken at whole ones: on fine texture half a
// pixel of misalignment would cost as much as a wrong match.  So the colour term is Birchfield-Tomasi's (each pixel
// against the range its neighbour spans within half a pixel either side) and the census looks at a slightly
// blurred picture - as the eye's own optics do.
typedef struct { unsigned char lo[3], hi[3]; } EyeSpan;

static void eye_spans(const unsigned char *rgb, int W, int H, EyeSpan *sp) {
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const unsigned char *p = rgb + ((size_t)y * W + x) * 3;
            const unsigned char *l = x > 0 ? p - 3 : p, *r = x < W - 1 ? p + 3 : p;
            EyeSpan *o = sp + (size_t)y * W + x;
            for (int c = 0; c < 3; c++) {
                int a = (p[c] + l[c] + 1) / 2, b = (p[c] + r[c] + 1) / 2, v = p[c];
                int mn = v < a ? v : a, mx = v > a ? v : a;
                mn = mn < b ? mn : b; mx = mx > b ? mx : b;
                o->lo[c] = (unsigned char)mn; o->hi[c] = (unsigned char)mx;
            }
        }
}

// C[(y W + x) nd + d]: the cost of pairing x with x + d0 + d
static void eye_cost(const unsigned char *rgb, const float *Y, int W, int H, int d0, int ND, int NDp, uint8_t *C) {
    size_t n = (size_t)W * H;
    uint64_t *cen = malloc(sizeof(uint64_t) * n);
    float *Yb = malloc(sizeof(float) * n), *t = malloc(sizeof(float) * n);
    EyeSpan *sp = malloc(sizeof(EyeSpan) * n);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)                        // a [1 2 1] blur each way
        for (int x = 0; x < W; x++) {
            const float *r = Y + (size_t)y * W;
            t[(size_t)y * W + x] = 0.25f * (r[x > 0 ? x - 1 : x] + 2 * r[x] + r[x < W - 1 ? x + 1 : x]);
        }
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            Yb[i] = 0.25f * (t[y > 0 ? i - W : i] + 2 * t[i] + t[y < H - 1 ? i + W : i]);
        }
    eye_census(Yb, W, H, cen);
    eye_spans(rgb, W, H, sp);
    free(Yb); free(t);
    uint8_t tc[65], ta[256];
    for (int i = 0; i <= 64; i++) tc[i] = (uint8_t)(32 * (1 - expf(-i / 30.0f)) + 0.5f);
    for (int i = 0; i < 256; i++) ta[i] = (uint8_t)(32 * (1 - expf(-i / 10.0f)) + 0.5f);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t *c = C + ((size_t)y * W + x) * NDp;
            const uint64_t cl = cen[(size_t)y * W + x];
            const unsigned char *pl = rgb + ((size_t)y * W + x) * 3;
            const EyeSpan *sl = sp + (size_t)y * W + x;
            for (int d = 0; d < NDp; d++) {
                int xr = x + d0 + d;
                if (d >= ND) { c[d] = 120; continue; }
                if (xr >= W || xr < 0) { c[d] = EYE_CINV; continue; }
                const unsigned char *pr = rgb + ((size_t)y * W + xr) * 3;
                const EyeSpan *sr = sp + (size_t)y * W + xr;
                int ad = 0;
                for (int k = 0; k < 3; k++) {
                    int a = pl[k] > sr->hi[k] ? pl[k] - sr->hi[k] : sr->lo[k] > pl[k] ? sr->lo[k] - pl[k] : 0;
                    int b = pr[k] > sl->hi[k] ? pr[k] - sl->hi[k] : sl->lo[k] > pr[k] ? sl->lo[k] - pr[k] : 0;
                    ad += a < b ? a : b;
                }
                c[d] = (uint8_t)(tc[__builtin_popcountll(cl ^ cen[(size_t)y * W + xr])] + ta[ad / 3]);
            }
        }
    free(cen);
    free(sp);
}

// ----------------------------------------------------------------------------------------------- aggregation
// one step along a path: l = c + min(lp, lp(d +- 1) + p1, min(lp) + p2) - min(lp); returns min(l)
static inline uint16_t eye_step(const uint8_t *restrict c, const uint16_t *restrict lp, uint16_t mp, uint16_t *restrict l,
                                int NDp, uint16_t p1, uint16_t p2) {
    uint16_t jump = (uint16_t)(mp + p2);
    {
        uint16_t a = (uint16_t)(lp[1] + p1), v = lp[0] < a ? lp[0] : a;
        v = v < jump ? v : jump;
        l[0] = (uint16_t)(c[0] + v - mp);
    }
    for (int d = 1; d < NDp - 1; d++) {
        uint16_t n = lp[d - 1] < lp[d + 1] ? lp[d - 1] : lp[d + 1];
        n = (uint16_t)(n + p1);
        uint16_t v = lp[d] < n ? lp[d] : n;
        v = v < jump ? v : jump;
        l[d] = (uint16_t)(c[d] + v - mp);
    }
    {
        uint16_t a = (uint16_t)(lp[NDp - 2] + p1), v = lp[NDp - 1] < a ? lp[NDp - 1] : a;
        v = v < jump ? v : jump;
        l[NDp - 1] = (uint16_t)(c[NDp - 1] + v - mp);
    }
    uint16_t m = 0xffff;
    for (int d = 0; d < NDp; d++) m = l[d] < m ? l[d] : m;
    return m;
}
static inline uint16_t eye_start(const uint8_t *c, uint16_t *l, int NDp) {
    uint16_t m = 0xffff;
    for (int d = 0; d < NDp; d++) { l[d] = c[d]; m = l[d] < m ? l[d] : m; }
    return m;
}
static inline void eye_accum(uint16_t *restrict s, const uint16_t *restrict l, int NDp) {
    for (int d = 0; d < NDp; d++) s[d] = (uint16_t)(s[d] + l[d]);
}
static inline uint16_t eye_p2(const float *Y, size_t a, size_t b) {
    float g = fabsf(Y[a] - Y[b]);
    int p = (int)(EYE_P2 * EYE_P2_EDGE / (EYE_P2_EDGE + g));
    return (uint16_t)eye_maxi(p, EYE_P1 + 2);
}

// Each of the eight directions is a set of independent chains (rows, columns, diagonals): the chains run in
// parallel and no two of one direction touch the same pixel, so the only synchronisation is between directions.
static void eye_aggregate(const uint8_t *C, const float *Y, int W, int H, int NDp, uint16_t *S) {
    memset(S, 0, sizeof(uint16_t) * (size_t)W * H * NDp);
    static const int DX[8] = {1, -1, 0, 0, 1, -1, 1, -1}, DY[8] = {0, 0, 1, -1, 1, 1, -1, -1};
    int *start = malloc(sizeof(int) * 2 * (W + H));
    for (int p = 0; p < 8; p++) {
        int dx = DX[p], dy = DY[p], ns = 0;
        // a chain starts where the step back leaves the picture: the left or right column, then the top or bottom
        // row (corners once)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x += W - 1) {
                int px = x - dx, py = y - dy;
                if (px < 0 || px >= W || py < 0 || py >= H) start[ns++] = y * W + x;
                if (W == 1) break;
            }
        for (int y = 0; y < H; y += H - 1) {
            for (int x = 1; x < W - 1; x++) {
                int px = x - dx, py = y - dy;
                if (px < 0 || px >= W || py < 0 || py >= H) start[ns++] = y * W + x;
            }
            if (H == 1) break;
        }
#pragma omp parallel
        {
            uint16_t *a = malloc(sizeof(uint16_t) * NDp), *b = malloc(sizeof(uint16_t) * NDp);
#pragma omp for schedule(dynamic, 8)
            for (int k = 0; k < ns; k++) {
                int x = start[k] % W, y = start[k] / W;
                size_t i = (size_t)y * W + x, ip = i;
                uint16_t m = eye_start(C + i * NDp, b, NDp);
                eye_accum(S + i * NDp, b, NDp);
                for (x += dx, y += dy; x >= 0 && x < W && y >= 0 && y < H; x += dx, y += dy) {
                    uint16_t *t = a; a = b; b = t;
                    i = (size_t)y * W + x;
                    m = eye_step(C + i * NDp, a, m, b, NDp, EYE_P1, eye_p2(Y, i, ip));
                    eye_accum(S + i * NDp, b, NDp);
                    ip = i;
                }
            }
            free(a);
            free(b);
        }
    }
    free(start);
}

// -------------------------------------------------------------------------------------------------- decision
typedef struct { float s, u; int ok; } EyeMatch;

// the best of n costs at stride st (both ways share this): winner, subpixel offset and margin
static EyeMatch eye_best(const uint16_t *S, long st, int lo, int hi, int d0) {
    EyeMatch m = {0, 0, 0};
    if (hi < lo) return m;
    int b = lo;
    uint16_t c1 = 0xffff;
    for (int d = lo; d <= hi; d++) if (S[d * st] < c1) { c1 = S[d * st]; b = d; }
    uint16_t c2 = 0xffff;
    float mean = 0;
    for (int d = lo; d <= hi; d++) {
        uint16_t v = S[d * st];
        mean += v;
        // the best other local minimum: the winner's own slopes are not a second depth
        if (d >= b - 2 && d <= b + 2) continue;
        if ((d > lo && S[(d - 1) * st] < v) || (d < hi && S[(d + 1) * st] < v)) continue;
        if (v < c2) c2 = v;
    }
    mean /= hi - lo + 1;
    float off = 0;
    if (b > lo && b < hi) {
        float cm = S[(b - 1) * st], c0 = c1, cp = S[(b + 1) * st], den = cm - 2 * c0 + cp;
        if (den > 0) off = 0.5f * (cm - cp) / den;
        off = off < -0.5f ? -0.5f : off > 0.5f ? 0.5f : off;
    }
    m.s = d0 + b + off;
    // the margin as a share of the way from the winner to a typical wrong separation: near 1, nothing else comes
    // close; near 0, a second depth matches about as well
    m.u = c2 == 0xffff ? 1 : eye_sat((c2 - c1) / fmaxf(mean - c1, 1));
    m.ok = 1;
    return m;
}

static void eye_box(float *a, int W, int H, int r) {
    float *t = malloc(sizeof(float) * W * H);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++) {
        const float *row = a + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            float s = 0;
            int n = 0;
            for (int k = -r; k <= r; k++) if (x + k >= 0 && x + k < W) { s += row[x + k]; n++; }
            t[(size_t)y * W + x] = s / n;
        }
    }
#pragma omp parallel for schedule(static)
    for (int x = 0; x < W; x++)
        for (int y = 0; y < H; y++) {
            float s = 0;
            int n = 0;
            for (int k = -r; k <= r; k++) if (y + k >= 0 && y + k < H) { s += t[(size_t)(y + k) * W + x]; n++; }
            a[(size_t)y * W + x] = s / n;
        }
    free(t);
}

// One way of pairing: every pixel x with x + s, aggregated with x as the reference.  M gets the winner at every
// pixel.
static int eye_side(const unsigned char *rgb, int W, int H, int d0, int ND, EyeMatch *M) {
    int NDp = (ND + 15) & ~15;
    float *Y = eye_luma(rgb, W, H);
    uint8_t *C = malloc((size_t)W * H * NDp);
    uint16_t *S = malloc(sizeof(uint16_t) * (size_t)W * H * NDp);
    if (!C || !S) { free(Y); free(C); free(S); return -1; }
    eye_cost(rgb, Y, W, H, d0, ND, NDp, C);
    eye_aggregate(C, Y, W, H, NDp, S);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            int nf = eye_mini(ND - 1, W - 1 - x - d0);
            M[i] = eye_best(S + i * NDp, 1, 0, nf, d0);
            // a winner at the picture's edge may be cut short: no match there
            if (M[i].ok && nf < ND - 1 && M[i].s >= d0 + nf - 0.5f) M[i].ok = 0;
        }
    free(Y); free(C); free(S);
    return 0;
}

static int eye_match(const unsigned char *rgb, int W, int H, float smin, float smax, EyeResult *r) {
    int d0 = (int)floorf(smin), ND = (int)ceilf(smax) - d0 + 1;
    if (ND < 6 || d0 < 1) return -1;
    size_t n = (size_t)W * H;
    // forward (x with x + s) and backward (x with x - s): the backward pairing is the forward one of the mirrored
    // picture, aggregated in its own frame so that each side's occlusions are its own
    EyeMatch *F = malloc(sizeof(EyeMatch) * n), *B = malloc(sizeof(EyeMatch) * n), *Bm = malloc(sizeof(EyeMatch) * n);
    unsigned char *mir = malloc(n * 3);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) memcpy(mir + ((size_t)y * W + W - 1 - x) * 3, rgb + ((size_t)y * W + x) * 3, 3);
    int rc = eye_side(rgb, W, H, d0, ND, F);
    if (!rc) rc = eye_side(mir, W, H, d0, ND, Bm);
    free(mir);
    if (rc) { free(F); free(B); free(Bm); return rc; }
    r->W = W; r->H = H;
    r->sep = malloc(sizeof(float) * n);
    r->conf = malloc(sizeof(float) * n);
    r->uniq = malloc(sizeof(float) * n);
    r->tex = malloc(sizeof(float) * n);
    r->cls = malloc(n);
    // texture: the horizontal contrast (the only kind that carries separation), averaged over 5x5
    float *Y = eye_luma(rgb, W, H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x, j = (size_t)y * W + W - 1 - x;
            B[i] = Bm[j];
            r->tex[i] = 0.5f * fabsf(Y[x < W - 1 ? i + 1 : i] - Y[x > 0 ? i - 1 : i]);
        }
    free(Bm); free(Y);
    eye_box(r->tex, W, H, 2);
    unsigned char *hit = malloc(n);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++) {
        const EyeMatch *Fr = F + (size_t)y * W, *Br = B + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            int fx = Fr[x].ok ? (int)lroundf(x + Fr[x].s) : -1, bx = Br[x].ok ? (int)lroundf(x - Br[x].s) : -1;
            int fok = fx >= 0 && fx < W && Br[fx].ok && fabsf(Br[fx].s - Fr[x].s) <= 1.0f;
            int bok = bx >= 0 && bx < W && Fr[bx].ok && fabsf(Fr[bx].s - Br[x].s) <= 1.0f;
            float s = -1, u = 0;
            if (fok && bok && fabsf(Fr[x].s - Br[x].s) <= 1.0f) { s = 0.5f * (Fr[x].s + Br[x].s); u = fmaxf(Fr[x].u, Br[x].u); }
            else if (fok) { s = Fr[x].s; u = Fr[x].u; }        // on a slant the two differ: the left eye's pairing
            else if (bok) { s = Br[x].s; u = Br[x].u; }
            r->sep[i] = s;
            r->uniq[i] = u;
            hit[i] = fok || bok;
        }
    }
    // the eye fuses patches, not pixels: the margin that decides ambiguity is the mean over the matched pixels of
    // a 5x5 patch
    float *us = malloc(sizeof(float) * n), *w = malloc(sizeof(float) * n);
    for (size_t i = 0; i < n; i++) { us[i] = hit[i] ? r->uniq[i] : 0; w[i] = hit[i]; }
    eye_box(us, W, H, 2);
    eye_box(w, W, H, 2);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float t = eye_sat(r->tex[i] / EYE_TEX_FULL), u = w[i] > 0 ? us[i] / w[i] : 0;
            r->tex[i] = t;
            r->uniq[i] = hit[i] ? u : 0;
            r->cls[i] = t < EYE_TEX_FLAT ? EYE_FLAT : !hit[i] ? EYE_UNMATCHED : u < EYE_UNIQ_AMB ? EYE_AMBIGUOUS : EYE_OK;
            r->conf[i] = hit[i] ? eye_sat(u / EYE_UNIQ_FULL) * t : 0;
        }
        // an unmatched run takes the farther of its neighbours (the eye fills an occlusion with background)
        float *sr = r->sep + (size_t)y * W;
        for (int x = 0; x < W;) {
            if (sr[x] >= 0) { x++; continue; }
            int e = x;
            while (e < W && sr[e] < 0) e++;
            float a = x > 0 ? sr[x - 1] : -1, b = e < W ? sr[e] : -1, v = a > b ? a : b;
            if (v < 0) v = smax;
            for (int k = x; k < e; k++) sr[k] = v;
            x = e;
        }
        // beside a depth edge, a strip as wide as the jump is hidden from one eye or the other: unmatched there is
        // occlusion, not damage
        // on the far side of the edge, and only where the nearer side is a real surface (three matched pixels that
        // agree), so that damage, which has no such edges, stays unmatched
        unsigned char *cr = r->cls + (size_t)y * W, *hr = hit + (size_t)y * W;
        for (int x = 0; x + 1 < W; x++) {
            float j = sr[x + 1] - sr[x];
            if (fabsf(j) <= 2) continue;
            int dir = j < 0 ? 1 : -1, e = j < 0 ? x + 1 : x;     // the near side starts at e and runs in dir
            int solid = 1;
            for (int k = 0; k < 3 && solid; k++) {
                int q = e + dir * k;
                solid = q >= 0 && q < W && hr[q] && fabsf(sr[q] - sr[e]) <= 1;
            }
            if (!solid) continue;
            int w = (int)fabsf(j) + 2, f = e - dir;              // the strip the near side hides, from f outward
            for (int k = 0; k < w; k++) {
                int q = f - dir * k;
                if (q < 0 || q >= W) break;
                if (cr[q] == EYE_UNMATCHED) cr[q] = EYE_OCCLUDED;
            }
        }
    }
    free(us); free(w); free(hit);
    free(F); free(B);
    return 0;
}

// --------------------------------------------------------------------------------------------------- the API
int eye_decode(const unsigned char *rgb, int W, int H, float smin, float smax, EyeResult *out) {
    double t0 = eye_clock();
    memset(out, 0, sizeof *out);
    if (!(smax > smin) || smin < 1) return -1;
    // A picture is judged at the size it is seen at, so large ones are matched at about EYE_WORK_W wide: what
    // counts as flat, unique or a small error then means the same at any resolution (and 4K stays fast).
    float scale = W > EYE_WORK_W * 1.25f ? (float)W / EYE_WORK_W : 1;
    while ((double)(W / scale) * (H / scale) * ((smax - smin) / scale + 18) > EYE_MAX_VOLUME) scale *= 1.25f;
    int w = scale > 1 ? (int)lroundf(W / scale) : W, h = scale > 1 ? (int)lroundf(H / scale) : H;
    float sx = (float)W / w, sy = (float)H / h;
    unsigned char *own = scale > 1 ? eye_resample(rgb, W, H, w, h) : 0;
    EyeResult lo;
    memset(&lo, 0, sizeof lo);
    int rc = eye_match(own ? own : rgb, w, h, smin / sx, smax / sx, &lo);
    free(own);
    if (rc) return rc;
    if (scale == 1) *out = lo;
    else {                                              // back to full size: separations scale up, classes nearest
        size_t n = (size_t)W * H;
        out->sep = malloc(sizeof(float) * n); out->conf = malloc(sizeof(float) * n);
        out->uniq = malloc(sizeof(float) * n); out->tex = malloc(sizeof(float) * n); out->cls = malloc(n);
#pragma omp parallel for schedule(static)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                float fx = (x + 0.5f) / sx - 0.5f, fy = (y + 0.5f) / sy - 0.5f;
                int ax = eye_mini(eye_maxi((int)floorf(fx), 0), w - 1), ay = eye_mini(eye_maxi((int)floorf(fy), 0), h - 1);
                int bx = eye_mini(ax + 1, w - 1), by = eye_mini(ay + 1, h - 1);
                float tx = eye_sat(fx - ax), ty = eye_sat(fy - ay);
                size_t i = (size_t)y * W + x, j = (size_t)eye_mini(eye_maxi((int)lroundf(fy), 0), h - 1) * w +
                                                  eye_mini(eye_maxi((int)lroundf(fx), 0), w - 1);
                float s00 = lo.sep[(size_t)ay * w + ax], s10 = lo.sep[(size_t)ay * w + bx];
                float s01 = lo.sep[(size_t)by * w + ax], s11 = lo.sep[(size_t)by * w + bx];
                out->sep[i] = sx * ((s00 * (1 - tx) + s10 * tx) * (1 - ty) + (s01 * (1 - tx) + s11 * tx) * ty);
                out->conf[i] = lo.conf[j]; out->uniq[i] = lo.uniq[j]; out->tex[i] = lo.tex[j]; out->cls[i] = lo.cls[j];
            }
        eye_free(&lo);
    }
    scale = sx;
    out->W = W; out->H = H; out->smin = smin; out->smax = smax; out->scale = scale;
    size_t n = (size_t)W * H;
    long cnt[EYE_NCLASS] = {0};
    for (size_t i = 0; i < n; i++) cnt[out->cls[i]]++;
    for (int k = 0; k < EYE_NCLASS; k++) out->share[k] = (double)cnt[k] / n;
    // the decoded range over the matched pixels (a subsample is plenty)
    size_t m = 0, stride = n > 400000 ? n / 400000 : 1;
    float *v = malloc(sizeof(float) * (n / stride + 1));
    for (size_t i = 0; i < n; i += stride) if (out->cls[i] != EYE_UNMATCHED && out->cls[i] != EYE_OCCLUDED) v[m++] = out->sep[i];
    if (m) {
        qsort(v, m, sizeof(float), eye_cmpf);
        out->dec_min = v[0]; out->dec_max = v[m - 1];
        out->dec_lo = v[m / 100]; out->dec_med = v[m / 2]; out->dec_hi = v[m - 1 - m / 100];
    }
    free(v);
    out->seconds = eye_clock() - t0;
    return 0;
}

void eye_free(EyeResult *r) {
    free(r->sep); free(r->conf); free(r->uniq); free(r->tex); free(r->cls);
    memset(r, 0, sizeof *r);
}

// ---------------------------------------------------------------------------------------------- blind range
// Every textured pixel votes for the lag at which its neighbourhood best repeats along the row; the separations are
// the dominant cluster of votes (its multiples - a twin two copies away - lie outside it).
int eye_estimate_range(const unsigned char *rgb, int W, int H, float *smin, float *smax) {
    int sc = 1, w = W, h = H;
    unsigned char *own = 0;
    const unsigned char *img = rgb;
    while (w > 640) { unsigned char *t = eye_half(img, w, h, &w, &h); free(own); img = own = t; sc *= 2; }
    float *Y = eye_luma(img, w, h);
    free(own);
    int lmin = eye_maxi(4, w / 40), lmax = w / 2, NL = lmax - lmin + 1;
    if (NL < 8) { free(Y); return -1; }
    size_t n = (size_t)w * h;
    float *best = malloc(sizeof(float) * n), *sum = calloc(n, sizeof(float));
    int *arg = malloc(sizeof(int) * n), *cnt = calloc(n, sizeof(int));
    for (size_t i = 0; i < n; i++) { best[i] = 1e30f; arg[i] = -1; }
    // the lags in parallel, each thread keeping its own winners, merged at the end
#pragma omp parallel
    {
        float *tb = malloc(sizeof(float) * n), *ts = calloc(n, sizeof(float)), *hs = malloc(sizeof(float) * n);
        int *ta = malloc(sizeof(int) * n), *tn = calloc(n, sizeof(int));
        for (size_t i = 0; i < n; i++) { tb[i] = 1e30f; ta[i] = -1; }
#pragma omp for schedule(dynamic, 4)
        for (int L = lmin; L <= lmax; L++) {
            // 7x7 sum of |Y(x) - Y(x + L)| where the whole window has a partner: rows, then columns
            int xe = w - 3 - L;
            for (int y = 0; y < h; y++) {
                const float *row = Y + (size_t)y * w;
                float s = 0;
                for (int x = 0; x < 7 && x + L < w; x++) s += fabsf(row[x] - row[x + L]);
                for (int x = 3; x < xe; x++) {
                    hs[(size_t)y * w + x] = s;
                    s += fabsf(row[x + 4] - row[x + 4 + L]) - fabsf(row[x - 3] - row[x - 3 + L]);
                }
            }
            for (int x = 3; x < xe; x++) {
                float s = 0;
                for (int y = 0; y < 7 && y < h; y++) s += hs[(size_t)y * w + x];
                for (int y = 3; y < h - 3; y++) {
                    size_t i = (size_t)y * w + x;
                    ts[i] += s;
                    tn[i]++;
                    if (s < tb[i]) { tb[i] = s; ta[i] = L; }
                    if (y + 4 < h) s += hs[(size_t)(y + 4) * w + x] - hs[(size_t)(y - 3) * w + x];
                }
            }
        }
#pragma omp critical
        for (size_t i = 0; i < n; i++) {
            sum[i] += ts[i];
            cnt[i] += tn[i];
            if (tb[i] < best[i] || (tb[i] == best[i] && ta[i] >= 0 && ta[i] < arg[i])) { best[i] = tb[i]; arg[i] = ta[i]; }
        }
        free(tb); free(ts); free(hs); free(ta); free(tn);
    }
    int *hist = calloc(lmax + 2, sizeof(int));
    long votes = 0;
    for (size_t i = 0; i < n; i++) {
        if (arg[i] < 0 || cnt[i] < NL / 4) continue;
        float mean = sum[i] / cnt[i];
        if (mean < 49 * 3.0f || best[i] > 0.35f * mean) continue;    // flat, or no clear repeat
        hist[arg[i]]++;
        votes++;
    }
    free(best); free(sum); free(arg); free(cnt); free(Y);
    if (votes < 50) { free(hist); return -1; }
    // the mode of the smoothed votes, then the cluster around it
    float *sm = calloc(lmax + 2, sizeof(float)), peak = 0;
    int mode = lmin;
    for (int L = lmin; L <= lmax; L++) {
        for (int k = -2; k <= 2; k++) if (L + k >= lmin && L + k <= lmax) sm[L] += hist[L + k];
        if (sm[L] > peak) { peak = sm[L]; mode = L; }
    }
    int a = mode, b = mode, gap = 0;
    for (int L = mode - 1; L >= lmin && gap <= 3; L--) { if (sm[L] > 0.01f * peak) { a = L; gap = 0; } else gap++; }
    gap = 0;
    for (int L = mode + 1; L <= lmax && gap <= 3; L++) { if (sm[L] > 0.01f * peak) { b = L; gap = 0; } else gap++; }
    long tot = 0, acc = 0;
    for (int L = a; L <= b; L++) tot += hist[L];
    int lo = a, hi = b;
    for (int L = a; L <= b; L++) { acc += hist[L]; if (acc > tot * 0.003) { lo = L; break; } }
    acc = 0;
    for (int L = b; L >= a; L--) { acc += hist[L]; if (acc > tot * 0.003) { hi = L; break; } }
    free(hist); free(sm);
    *smax = (float)(hi * sc + 2 * sc + 2);
    // a repeating texture adds votes at fractions of the separation: no stereogram's nearest point repeats at less
    // than about half its farthest
    *smin = fmaxf(fmaxf(2, (float)(lo * sc - 2 * sc - 2)), 0.45f * *smax);
    return 0;
}

// ---------------------------------------------------------------------------------------------- the verdicts
// does the intended map promise pixel i a twin (and is it away from a depth edge)?
// (u: the size of a pixel at the matching scale)
static int eye_comparable(const float *I, int W, int x, int y, float u) {
    const float *row = I + (size_t)y * W;
    float s = row[x];
    int k = (int)ceilf(u);
    if ((x >= k && fabsf(row[x - k] - s) > 2 * u) || (x + k < W && fabsf(row[x + k] - s) > 2 * u)) return 0;
    int f = (int)lroundf(x + s), b = (int)lroundf(x - s);
    return (f < W && fabsf(row[f] - s) <= 1.5f * u) || (b >= 0 && fabsf(row[b] - s) <= 1.5f * u);
}

// how unlike each pixel is to the twin the intended map gives it (mean over RGB, grey levels; -1: no twin): the
// picture's own binocular consistency, independent of any matching
void eye_twins(const unsigned char *rgb, const float *intended, int W, int H, float *diff) {
#pragma omp parallel for schedule(static)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            const float *row = intended + (size_t)y * W;
            float s = row[x], best = -1;
            for (int dir = 1; dir >= -1; dir -= 2) {
                float xt = x + dir * s;
                int a = (int)floorf(xt);
                if (a < 0 || a + 1 >= W || fabsf(row[(int)lroundf(xt)] - s) > 1.5f) continue;
                float t = xt - a, d = 0;
                for (int c = 0; c < 3; c++) {
                    float v = rgb[((size_t)y * W + a) * 3 + c] * (1 - t) + rgb[((size_t)y * W + a + 1) * 3 + c] * t;
                    d += fabsf(v - rgb[i * 3 + c]);
                }
                d /= 3;
                if (best < 0 || d < best) best = d;
            }
            diff[i] = best;
        }
}

void eye_compare(const EyeResult *r, const float *intended, const unsigned char *rgb, EyeCompare *c) {
    memset(c, 0, sizeof *c);
    int W = r->W, H = r->H;
    size_t n = (size_t)W * H;
    float imin = 1e30f, imax = -1e30f;
    for (size_t i = 0; i < n; i++) { imin = fminf(imin, intended[i]); imax = fmaxf(imax, intended[i]); }
    for (int b = 0; b < 3; b++) { c->band_lo[b] = imin + (imax - imin) * b / 3; c->band_hi[b] = imin + (imax - imin) * (b + 1) / 3; }
    float *err = malloc(sizeof(float) * n), *berr[3];
    size_t m = 0, bm[3] = {0, 0, 0}, bn[3] = {0, 0, 0}, a1[3] = {0, 0, 0}, b4[3] = {0, 0, 0};
    for (int b = 0; b < 3; b++) berr[b] = malloc(sizeof(float) * n);
    long cmp = 0, mono = 0, agree1 = 0, agree2 = 0, bad4 = 0, okbad = 0, missed = 0;
    float u = r->scale > 1 ? r->scale : 1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float t = intended[i];
            int fx = (int)lroundf(x + t), bx = (int)lroundf(x - t);
            if (!((fx < W && fabsf(intended[i - x + fx] - t) <= 1.5f * u) || (bx >= 0 && fabsf(intended[i - x + bx] - t) <= 1.5f * u)))
                mono++;
            if (!eye_comparable(intended, W, x, y, u) || r->cls[i] == EYE_FLAT) continue;   // flat: only filled in
            cmp++;
            int band = imax > imin ? (int)(3 * (t - imin) / (imax - imin)) : 2;
            band = band < 0 ? 0 : band > 2 ? 2 : band;
            bn[band]++;
            if (r->cls[i] == EYE_UNMATCHED || r->cls[i] == EYE_OCCLUDED) { missed++; continue; }
            float e = fabsf(r->sep[i] - t);
            err[m++] = e;
            berr[band][bm[band]++] = e;
            if (e <= u) { agree1++; a1[band]++; }
            if (e <= 2 * u) agree2++;
            if (e > 4 * u) { bad4++; b4[band]++; if (r->cls[i] == EYE_OK) okbad++; }
        }
    double k = cmp ? 1.0 / cmp : 0;
    c->compared = (double)cmp / n; c->monocular = (double)mono / n;
    c->agree1 = agree1 * k; c->agree2 = agree2 * k; c->bad4 = bad4 * k; c->ok_bad4 = okbad * k; c->missed = missed * k;
    if (m) { qsort(err, m, sizeof(float), eye_cmpf); c->median_err = err[m / 2]; }
    if (rgb) {
        float *td = malloc(sizeof(float) * n);
        eye_twins(rgb, intended, W, H, td);
        double sum = 0;
        long tn = 0, tb = 0;
        for (size_t i = 0; i < n; i++) if (td[i] >= 0) { sum += td[i]; tn++; tb += td[i] > 24; }
        c->twin_diff = tn ? sum / tn : 0;
        c->twin_bad = tn ? (double)tb / tn : 0;
        free(td);
    }
    for (int b = 0; b < 3; b++) {
        c->band_share[b] = (double)bn[b] / n;
        c->band_agree1[b] = bn[b] ? (double)a1[b] / bn[b] : 0;
        c->band_bad4[b] = bn[b] ? (double)b4[b] / bn[b] : 0;
        if (bm[b]) { qsort(berr[b], bm[b], sizeof(float), eye_cmpf); c->band_median[b] = berr[b][bm[b] / 2]; }
        free(berr[b]);
    }
    free(err);
}

// the vergence angle (deg) of a separation s_mm on a display view_mm away: negative when the eyes diverge
static double eye_vergence(double s_mm, double view_mm, double eye_mm) {
    return 2 * atan((eye_mm - s_mm) / (2 * view_mm)) * 180 / 3.14159265358979;
}

void eye_comfort(const EyeResult *r, double display_mm, double view_mm, double eye_mm, EyeComfort *c) {
    memset(c, 0, sizeof *c);
    c->display_mm = display_mm; c->view_mm = view_mm; c->eye_mm = eye_mm;
    c->far_mm = r->dec_hi * display_mm / r->W;
    c->near_mm = r->dec_lo * display_mm / r->W;
    double vf = eye_vergence(c->far_mm, view_mm, eye_mm), vn = eye_vergence(c->near_mm, view_mm, eye_mm);
    c->diverge_deg = vf < 0 ? -vf : 0;
    c->span_deg = vn - vf;
    c->warn_diverge = c->far_mm > eye_mm;
    c->warn_span = c->span_deg > 2.0;
}

double eye_score(const EyeResult *r, const EyeCompare *c, const EyeComfort *k) {
    double ok = r->share[EYE_OK], wrong = 0;
    if (c) { wrong = c->ok_bad4 * c->compared; ok -= wrong; }   // locked, but at the wrong depth
    double q = ok + 0.7 * r->share[EYE_FLAT] + 0.5 * r->share[EYE_OCCLUDED] - 2 * r->share[EYE_AMBIGUOUS] -
               r->share[EYE_UNMATCHED] - 2 * wrong;
    q = q < 0 ? 0 : q > 1 ? 1 : q;
    if (k) {
        q *= exp(-k->diverge_deg * k->diverge_deg / 2.25);     // a little past parallel is possible, 1.5 deg hard
        if (k->span_deg > 2) q *= exp(-(k->span_deg - 2) / 2);
    }
    return 100 * q;
}

// ------------------------------------------------------------------------------------------------ trouble regions
static int eye_region_cmp(const void *a, const void *b) {
    double x = ((const EyeRegion *)a)->area, y = ((const EyeRegion *)b)->area;
    return (x < y) - (x > y);
}

int eye_regions(const EyeResult *r, const float *intended, EyeRegion *out, int max) {
    int W = r->W, H = r->H, cs = eye_maxi(8, W / 60), gw = (W + cs - 1) / cs, gh = (H + cs - 1) / cs;
    float u = r->scale > 1 ? r->scale : 1;
    float *ca = calloc((size_t)gw * gh * 4, sizeof(float));   // ambiguous, unmatched, wrong, pixels
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float *c = ca + ((size_t)(y / cs) * gw + x / cs) * 4;
            int k = r->cls[i];
            if (k == EYE_AMBIGUOUS) c[0]++;
            else if (k == EYE_UNMATCHED) c[1]++;
            else if (intended && k == EYE_OK && fabsf(r->sep[i] - intended[i]) > 4 * u && eye_comparable(intended, W, x, y, u)) c[2]++;
            c[3]++;
        }
    int *lab = malloc(sizeof(int) * gw * gh), *stack = malloc(sizeof(int) * gw * gh), nr = 0;
    for (int i = 0; i < gw * gh; i++) lab[i] = (ca[i * 4] + ca[i * 4 + 1] + ca[i * 4 + 2]) > 0.35f * ca[i * 4 + 3] ? 0 : -1;
    EyeRegion *all = malloc(sizeof(EyeRegion) * gw * gh);
    for (int s = 0; s < gw * gh; s++) {
        if (lab[s]) continue;
        EyeRegion g = {W, H, 0, 0, 0, 0, 0, 0, 0};
        double px = 0;
        int sp = 0;
        stack[sp++] = s;
        lab[s] = ++nr;
        while (sp) {
            int q = stack[--sp], qx = q % gw, qy = q / gw;
            const float *c = ca + (size_t)q * 4;
            g.ambiguous += c[0]; g.unmatched += c[1]; g.wrong += c[2]; px += c[3];
            g.x0 = eye_mini(g.x0, qx * cs); g.y0 = eye_mini(g.y0, qy * cs);
            g.x1 = eye_maxi(g.x1, eye_mini((qx + 1) * cs, W)); g.y1 = eye_maxi(g.y1, eye_mini((qy + 1) * cs, H));
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = qx + dx, ny = qy + dy;
                    if (nx < 0 || ny < 0 || nx >= gw || ny >= gh || lab[ny * gw + nx]) continue;
                    lab[ny * gw + nx] = nr;
                    stack[sp++] = ny * gw + nx;
                }
        }
        g.area = px / ((double)W * H);
        g.cause = g.ambiguous >= g.unmatched && g.ambiguous >= g.wrong ? EYE_AMBIGUOUS : g.unmatched >= g.wrong ? EYE_UNMATCHED : EYE_WRONG;
        g.ambiguous /= px; g.unmatched /= px; g.wrong /= px;
        all[nr - 1] = g;
    }
    qsort(all, nr, sizeof(EyeRegion), eye_region_cmp);
    int k = nr < max ? nr : max;
    memcpy(out, all, sizeof(EyeRegion) * k);
    free(ca); free(lab); free(stack); free(all);
    return k;
}
