// post.c - from the rendered light to the picture.
//   twins:  every point of the world shows once per repeat, and all its showings carry the same light (it is shaded in
//           its canonical frame).  So each pixel is averaged with its twins, the same point a separation to either
//           side: the noise falls with the number of repeats and the copies become identical, which is what the eyes
//           need to fuse them.
//   bloom:  the glow of bright lights in the eye and the lens (a sum of blurs, energy kept).
//   tone:   AgX (the filmic curve Blender uses): highlights roll off and desaturate gracefully.
//   grade:  exposure, white balance, contrast, saturation, lift and gain.
#include "sm.h"

// is the canonical point b the same as a (to within the size of a pixel at its depth)?
static inline int same_point(const float *a, const float *b, int ida, int idb) {
    if (ida != idb) return 0;
    if (ida == ID_SKY) {                   // sky: phase and elevation
        float du = a[0] - b[0];
        du -= roundf(du);
        return fabsf(du) * SC.st.period_px < 1.5f && fabsf(a[1] - b[1]) * SC.st.f < 1.5f;
    }
    float z = fmaxf(a[2], 0.1f);
    float tol = 2.5f * z / SC.st.f;        // two and a half pixels' width at that depth
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz < tol * tol * (1 + 0.02f * z);
}

void post_twins(Frame *fr) {
    const int W = SC.st.W, H = SC.st.H;
    float *out = malloc(sizeof(float) * W * H * 3);
    long matched = 0, total = 0;
#pragma omp parallel for schedule(dynamic, 4) reduction(+ : matched, total)
    for (int y = 0; y < H; y++) {
        const float *rgb = fr->rgb + (size_t)y * W * 3, *can = fr->can + (size_t)y * W * 3, *sep = fr->sep + (size_t)y * W;
        const int *id = fr->id + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            const float *c0 = can + x * 3;
            V3 acc = v3(rgb[x * 3], rgb[x * 3 + 1], rgb[x * 3 + 2]);
            float wsum = 1;
            for (int dir = -1; dir <= 1; dir += 2) {
                float xp = (float)x;
                for (int step = 0; step < 16; step++) {
                    int xi = (int)floorf(xp + 0.5f);
                    if (xi < 0 || xi >= W) break;
                    float s = sep[xi];
                    if (s < 4) break;
                    float xt = xp + dir * s;
                    int a = (int)floorf(xt), b = a + 1;
                    float t = xt - a;
                    int oka = a >= 0 && a < W && same_point(c0, can + a * 3, id[x], id[a]);
                    int okb = b >= 0 && b < W && same_point(c0, can + b * 3, id[x], id[b]);
                    V3 v;
                    if (oka && okb) v = lerp3(v3(rgb[a * 3], rgb[a * 3 + 1], rgb[a * 3 + 2]), v3(rgb[b * 3], rgb[b * 3 + 1], rgb[b * 3 + 2]), t);
                    else if (oka && t < 0.5f) v = v3(rgb[a * 3], rgb[a * 3 + 1], rgb[a * 3 + 2]);
                    else if (okb && t >= 0.5f) v = v3(rgb[b * 3], rgb[b * 3 + 1], rgb[b * 3 + 2]);
                    else break;
                    acc = add(acc, v);
                    wsum += 1;
                    xp = xt;
                }
            }
            total++;
            if (wsum > 1) matched++;
            float iw = 1 / wsum;
            out[((size_t)y * W + x) * 3] = acc.x * iw;
            out[((size_t)y * W + x) * 3 + 1] = acc.y * iw;
            out[((size_t)y * W + x) * 3 + 2] = acc.z * iw;
        }
    }
    memcpy(fr->rgb, out, sizeof(float) * W * H * 3);
    free(out);
    say("note", "twins: %.0f%% of the pixels were averaged with their copies", 100.0 * matched / (total ? total : 1));
}

// -------------------------------------------------------------------------------------------------------- bloom
static void box_h(const float *in, float *out, int W, int H, int r) {
#pragma omp parallel for
    for (int y = 0; y < H; y++) {
        const float *row = in + (size_t)y * W * 3;
        float *o = out + (size_t)y * W * 3;
        float s[3] = {0, 0, 0};
        for (int x = -r; x <= r; x++) { int xx = x < 0 ? 0 : x >= W ? W - 1 : x; for (int c = 0; c < 3; c++) s[c] += row[xx * 3 + c]; }
        for (int x = 0; x < W; x++) {
            for (int c = 0; c < 3; c++) o[x * 3 + c] = s[c] / (2 * r + 1);
            int xa = x - r < 0 ? 0 : x - r, xb = x + r + 1 >= W ? W - 1 : x + r + 1;
            for (int c = 0; c < 3; c++) s[c] += row[xb * 3 + c] - row[xa * 3 + c];
        }
    }
}
static void box_v(const float *in, float *out, int W, int H, int r) {
#pragma omp parallel for
    for (int x = 0; x < W; x++) {
        float s[3] = {0, 0, 0};
        for (int y = -r; y <= r; y++) { int yy = y < 0 ? 0 : y >= H ? H - 1 : y; for (int c = 0; c < 3; c++) s[c] += in[((size_t)yy * W + x) * 3 + c]; }
        for (int y = 0; y < H; y++) {
            for (int c = 0; c < 3; c++) out[((size_t)y * W + x) * 3 + c] = s[c] / (2 * r + 1);
            int ya = y - r < 0 ? 0 : y - r, yb = y + r + 1 >= H ? H - 1 : y + r + 1;
            for (int c = 0; c < 3; c++) s[c] += in[((size_t)yb * W + x) * 3 + c] - in[((size_t)ya * W + x) * 3 + c];
        }
    }
}
static void blur(const float *in, float *out, float *tmp, int W, int H, int r) {
    // three box passes: close to a gaussian
    memcpy(out, in, sizeof(float) * W * H * 3);
    for (int i = 0; i < 3; i++) { box_h(out, tmp, W, H, r); box_v(tmp, out, W, H, r); }
}

// ----------------------------------------------------------------------------------------------------- AgX tone
static V3 agx(V3 c, float punch) {
    // inset (to a working space that bends toward white gracefully)
    V3 v = v3(0.842479062f * c.x + 0.0784336f * c.y + 0.0792237451f * c.z,
              0.0423282423f * c.x + 0.878468636f * c.y + 0.0791661275f * c.z,
              0.0423756549f * c.x + 0.0784336f * c.y + 0.879142974f * c.z);
    const float mn = -12.47393f, mx = 4.026069f;
    float e[3] = {v.x, v.y, v.z};
    for (int i = 0; i < 3; i++) {
        float x = clampf((log2f(fmaxf(e[i], 1e-10f)) - mn) / (mx - mn), 0, 1);
        float x2 = x * x, x4 = x2 * x2;
        e[i] = 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f;
    }
    v = v3(e[0], e[1], e[2]);
    // the look, in the curve's own space (Blender's "Punchy" at punch 1): deeper shadows, richer colour
    if (punch != 0) {
        float pw = 1 + 0.35f * punch, st = 1 + 0.4f * punch;
        v = v3(powf(fmaxf(v.x, 0), pw), powf(fmaxf(v.y, 0), pw), powf(fmaxf(v.z, 0), pw));
        float l = 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z;
        v = v3(l + st * (v.x - l), l + st * (v.y - l), l + st * (v.z - l));
    }
    // outset
    V3 o = v3(1.19687901f * v.x - 0.0980208811f * v.y - 0.099029744f * v.z,
              -0.0528968518f * v.x + 1.15190313f * v.y - 0.0989611768f * v.z,
              -0.0529716355f * v.x - 0.0980434501f * v.y + 1.15107367f * v.z);
    return v3(powf(fmaxf(o.x, 0), 2.2f), powf(fmaxf(o.y, 0), 2.2f), powf(fmaxf(o.z, 0), 2.2f));
}
static inline float to_srgb(float x) { x = sat(x); return x <= 0.0031308f ? 12.92f * x : 1.055f * powf(x, 1 / 2.4f) - 0.055f; }

void post_finish(Frame *fr, unsigned char *out8) {
    const int W = SC.st.W, H = SC.st.H;
    size_t n = (size_t)W * H;
    const Look *lk = &SC.look;
    float *img = fr->rgb;
    // exposure: the log average of the picture's light, brought to a mid grey
    double ls = 0;
    long cnt = 0;
    for (size_t i = 0; i < n; i += 7) {
        float l = lum(v3(img[i * 3], img[i * 3 + 1], img[i * 3 + 2]));
        if (l > 0 && l == l) { ls += log(l + 1e-4); cnt++; }
    }
    float avg = (float)exp(ls / (cnt ? cnt : 1));
    float ex = 0.2f / fmaxf(avg, 1e-6f) * powf(2, lk->exposure);
    // bloom
    if (lk->bloom > 0) {
        float *b1 = malloc(sizeof(float) * n * 3), *b2 = malloc(sizeof(float) * n * 3), *tmp = malloc(sizeof(float) * n * 3);
        float *acc = calloc(n * 3, sizeof(float));
        int rads[3] = {W / 400 + 1, W / 120 + 1, W / 30 + 1};
        float wts[3] = {0.5f, 0.3f, 0.2f};
        for (int k = 0; k < 3; k++) {
            blur(img, b1, tmp, W, H, rads[k]);
            for (size_t i = 0; i < n * 3; i++) acc[i] += b1[i] * wts[k];
        }
        for (size_t i = 0; i < n * 3; i++) img[i] = img[i] * (1 - lk->bloom) + acc[i] * lk->bloom;
        free(b1); free(b2); free(tmp); free(acc);
    }
    V3 wb = v3(1 + 0.12f * lk->warmth, 1 + 0.02f * lk->warmth, 1 - 0.12f * lk->warmth);
#pragma omp parallel for
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            V3 c = v3(img[i * 3], img[i * 3 + 1], img[i * 3 + 2]);
            c = scl(mul(vclamp0(c), wb), ex);
            // contrast around mid grey, in log space
            if (lk->contrast != 1) {
                float l = lum(c);
                if (l > 1e-6f) { float l2 = 0.18f * powf(l / 0.18f, lk->contrast); c = scl(c, l2 / l); }
            }
            V3 t = agx(c, lk->punch);
            // saturation after the curve
            float l = lum(t);
            t = vclamp0(lerp3(vs(l), t, lk->saturation));
            // lift and gain
            t = add(mul(t, lk->gain), mul(lk->lift, sub(vs(1), t)));
            float dith = (h01(hash32((uint32_t)i * 2654435761u)) - 0.5f) / 255;
            out8[i * 3] = (unsigned char)(to_srgb(t.x + dith) * 255 + 0.5f);
            out8[i * 3 + 1] = (unsigned char)(to_srgb(t.y + dith) * 255 + 0.5f);
            out8[i * 3 + 2] = (unsigned char)(to_srgb(t.z + dith) * 255 + 0.5f);
        }
}

// the depth the picture shows, as grey: near bright, far dark
void depth_png(const char *path, const Frame *fr) {
    const int W = SC.st.W, H = SC.st.H;
    unsigned char *px = malloc((size_t)W * H);
    float smin = 1e9f;
    for (int i = 0; i < W * H; i++) smin = fminf(smin, fr->sep[i]);
    for (int i = 0; i < W * H; i++) {
        float t = (SC.st.period_px - fr->sep[i]) / fmaxf(SC.st.period_px - smin, 1);
        px[i] = (unsigned char)(255 * sat(t) + 0.5f);
    }
    png_write(path, W, H, 1, px);
    free(px);
}

// ----------------------------------------------------------------------------------------------------- denoise
// An edge-aware a-trous filter (the "SVGF" family without the time): the light is divided by the albedo so that
// texture stays sharp, then smoothed over 5x5 taps at growing strides, each tap weighted by how alike the two
// points are - normal, depth (separation), object, and the light itself.  The sky is left alone (stars stay sharp).
void post_denoise(Frame *fr, int spp) {
    const int W = SC.st.W, H = SC.st.H;
    size_t n = (size_t)W * H;
    int passes = spp >= 64 ? 1 : spp >= 16 ? 2 : 3;
    float *a = malloc(sizeof(float) * n * 3), *b = malloc(sizeof(float) * n * 3);
    float *alb = fr->alb;
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++) a[i * 3 + c] = fr->rgb[i * 3 + c] / fmaxf(alb[i * 3 + c], 0.02f);
    // the light's noise level, from its spread between neighbours (a robust global estimate)
    static const float K[3] = {3.f / 8, 1.f / 4, 1.f / 16};
    for (int p = 0; p < passes; p++) {
        int step = 1 << p;
        float sl = 0.35f + 0.15f * p;          // light edge-stop in log units (looser at wide strides)
#pragma omp parallel for schedule(dynamic, 8)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                size_t i = (size_t)y * W + x;
                int id = fr->id[i];
                if (id == ID_SKY || id == ID_WATER) { for (int c = 0; c < 3; c++) b[i * 3 + c] = a[i * 3 + c]; continue; }
                V3 n0 = v3(fr->nrm[i * 3], fr->nrm[i * 3 + 1], fr->nrm[i * 3 + 2]);
                float s0 = fr->sep[i];
                float l0 = logf(lum(v3(a[i * 3], a[i * 3 + 1], a[i * 3 + 2])) + 1e-3f);
                V3 acc = vs(0);
                float wsum = 0;
                for (int dy = -2; dy <= 2; dy++) {
                    int yy = y + dy * step;
                    if (yy < 0 || yy >= H) continue;
                    for (int dx = -2; dx <= 2; dx++) {
                        int xx = x + dx * step;
                        if (xx < 0 || xx >= W) continue;
                        size_t j = (size_t)yy * W + xx;
                        float w = K[abs(dx)] * K[abs(dy)];
                        if (j != i) {
                            if (fr->id[j] != id) continue;
                            V3 n1 = v3(fr->nrm[j * 3], fr->nrm[j * 3 + 1], fr->nrm[j * 3 + 2]);
                            float nd = fmaxf(dot(n0, n1), 0);
                            w *= powf(nd, 32);
                            float ds = fabsf(fr->sep[j] - s0);
                            w *= expf(-ds / (0.35f * step));
                            V3 cj = v3(a[j * 3], a[j * 3 + 1], a[j * 3 + 2]);
                            float dl = fabsf(logf(lum(cj) + 1e-3f) - l0);
                            w *= expf(-dl / sl);
                            V3 da = sub(v3(alb[j * 3], alb[j * 3 + 1], alb[j * 3 + 2]), v3(alb[i * 3], alb[i * 3 + 1], alb[i * 3 + 2]));
                            w *= expf(-dot(da, da) * 40);
                            if (w < 1e-5f) continue;
                        }
                        acc = mad(acc, v3(a[j * 3], a[j * 3 + 1], a[j * 3 + 2]), w);
                        wsum += w;
                    }
                }
                acc = scl(acc, 1 / fmaxf(wsum, 1e-8f));
                b[i * 3] = acc.x; b[i * 3 + 1] = acc.y; b[i * 3 + 2] = acc.z;
            }
        float *t = a; a = b; b = t;
    }
    for (size_t i = 0; i < n; i++) {
        if (fr->id[i] == ID_SKY || fr->id[i] == ID_WATER) continue;
        for (int c = 0; c < 3; c++) fr->rgb[i * 3 + c] = a[i * 3 + c] * fmaxf(alb[i * 3 + c], 0.02f);
    }
    free(a); free(b);
}
