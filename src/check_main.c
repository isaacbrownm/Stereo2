// check_main.c - stereocheck: the machine eye on the command line.  It fuses any single-image autostereogram (ours
// or anyone's) without being told what it holds, and says how well it reads - so that an agent that cannot
// free-view a picture can still know whether it fuses, and where it does not.
//
//   stereocheck picture.png                          blind: the separation range is found from the picture
//   stereocheck picture.png --sep picture_sep.pfm    also compare with the separation the engine meant
//   stereocheck picture.png --display-mm 600 --json
#include "eye.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// png.c (the engine's reader and writer: they need nothing else of it)
int png_write(const char *path, int w, int h, int chans, const unsigned char *px);
unsigned char *png_read(const char *path, int *w, int *h);

static void usage(void) {
    fprintf(stderr,
            "stereocheck - fuse a single-image autostereogram blind and measure how well it reads\n\n"
            "  stereocheck PICTURE.png [options]\n\n"
            "  --sep FILE.pfm     the separation the picture was meant to hold (stereomaker's NAME_sep.pfm):\n"
            "                     its range is searched, and the decoded map is compared with it\n"
            "  --range A:B        search separations A..B pixels (default: from --sep, else found blind)\n"
            "  --out PREFIX       output prefix (default: the picture's name without .png)\n"
            "  --display-mm W     the picture's physical width: separations in mm, divergence and depth-span checks\n"
            "  --view-mm D        viewing distance (default 600)\n"
            "  --eye-mm E         distance between the eyes (default 63)\n"
            "  --json             print the JSON report to stdout instead of the summary\n"
            "  --quiet            no summary\n\n"
            "Writes PREFIX_decoded.png (near bright), PREFIX_decoded.pfm (separation in px), PREFIX_confidence.png,\n"
            "PREFIX_trouble.png (where fusion fails), PREFIX_error.png and PREFIX_twins.png (with --sep) and\n"
            "PREFIX_check.json.\n"
            "Exit status: 0 it reads (fusion score 60 or more), 1 error, 3 it does not fuse cleanly (below 60).\n"
            "See docs/check.md.\n");
}

// ------------------------------------------------------------------------------------------------------ files
// a PFM (grey "Pf" or colour "PF": the first channel), to rows top to bottom
static float *pfm_read(const char *path, int *w, int *h) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char tag[3] = {0};
    float scale;
    if (fscanf(f, "%2s %d %d %f", tag, w, h, &scale) != 4 || tag[0] != 'P' || (tag[1] != 'f' && tag[1] != 'F') || *w <= 0 ||
        *h <= 0) {
        fclose(f);
        return 0;
    }
    fgetc(f);                                       // the single whitespace before the data
    int ch = tag[1] == 'F' ? 3 : 1;
    size_t n = (size_t)*w * *h;
    float *raw = malloc(sizeof(float) * n * ch), *out = malloc(sizeof(float) * n);
    if (fread(raw, sizeof(float) * ch, n, f) != n) { fclose(f); free(raw); free(out); return 0; }
    fclose(f);
    int big = scale > 0;                             // the sign of the scale is the byte order
    for (int y = 0; y < *h; y++)
        for (int x = 0; x < *w; x++) {
            float v = raw[((size_t)(*h - 1 - y) * *w + x) * ch];
            if (big) {
                unsigned char *b = (unsigned char *)&v, t;
                t = b[0]; b[0] = b[3]; b[3] = t; t = b[1]; b[1] = b[2]; b[2] = t;
            }
            out[(size_t)y * *w + x] = v;
        }
    free(raw);
    return out;
}

static int pfm_write(const char *path, const float *v, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "Pf\n%d %d\n-1.0\n", w, h);
    for (int y = h - 1; y >= 0; y--) fwrite(v + (size_t)y * w, sizeof(float), w, f);
    return fclose(f);
}

// ------------------------------------------------------------------------------------------------------ images
// depth as grey, near bright, the engine's convention: (far - s) / (far - near)
static void write_decoded(const char *path, const EyeResult *r, float near, float far) {
    size_t n = (size_t)r->W * r->H;
    unsigned char *px = malloc(n);
    for (size_t i = 0; i < n; i++) {
        float t = (far - r->sep[i]) / fmaxf(far - near, 1);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        px[i] = (unsigned char)(255 * t + 0.5f);
    }
    png_write(path, r->W, r->H, 1, px);
    free(px);
}

static void write_confidence(const char *path, const EyeResult *r) {
    size_t n = (size_t)r->W * r->H;
    unsigned char *px = malloc(n);
    for (size_t i = 0; i < n; i++) px[i] = (unsigned char)(255 * r->conf[i] + 0.5f);
    png_write(path, r->W, r->H, 1, px);
    free(px);
}

// the picture, greyed and dimmed, with every problem painted over it (docs/check.md has the key):
//   red: unmatched   magenta: ambiguous   yellow: > 4 px off   orange: 1..4 px off   blue: flat   teal: occluded
static int comparable(const float *I, int W, size_t i, float u) {   // as eye.c: the intended map promises a twin
    int x = (int)(i % W), k = (int)ceilf(u);
    const float *row = I + (i - x);
    float s = row[x];
    if ((x >= k && fabsf(row[x - k] - s) > 2 * u) || (x + k < W && fabsf(row[x + k] - s) > 2 * u)) return 0;
    int f = (int)lroundf(x + s), b = (int)lroundf(x - s);
    return (f < W && fabsf(row[f] - s) <= 1.5f * u) || (b >= 0 && fabsf(row[b] - s) <= 1.5f * u);
}

static void write_trouble(const char *path, const EyeResult *r, const unsigned char *rgb, const float *intended) {
    size_t n = (size_t)r->W * r->H;
    unsigned char *px = malloc(n * 3);
    float u = r->scale > 1 ? r->scale : 1;
    for (size_t i = 0; i < n; i++) {
        float g = 0.55f * (0.299f * rgb[i * 3] + 0.587f * rgb[i * 3 + 1] + 0.114f * rgb[i * 3 + 2]);
        float o[3] = {0, 0, 0}, a = 0;
        int k = r->cls[i];
        switch (k) {
        case EYE_UNMATCHED: o[0] = 255; o[1] = 30; o[2] = 30; a = 0.8f; break;
        case EYE_AMBIGUOUS: o[0] = 255; o[1] = 0; o[2] = 255; a = 0.8f; break;
        case EYE_FLAT: o[0] = 40; o[1] = 100; o[2] = 255; a = 0.45f; break;
        case EYE_OCCLUDED: o[0] = 0; o[1] = 190; o[2] = 190; a = 0.35f; break;
        default: break;
        }
        if (intended && k == EYE_OK && comparable(intended, r->W, i, u)) {
            float e = fabsf(r->sep[i] - intended[i]) / u;
            if (e > 4) { o[0] = 255; o[1] = 230; o[2] = 0; a = 0.85f; }
            else if (e > 1) { o[0] = 255; o[1] = 140; o[2] = 0; a = 0.45f; }
        }
        for (int c = 0; c < 3; c++) px[i * 3 + c] = (unsigned char)(g * (1 - a) + o[c] * a + 0.5f);
    }
    png_write(path, r->W, r->H, 3, px);
    free(px);
}

// decoded minus intended: grey where they agree, red where the eye sees it nearer, blue farther (full at 4 px)
static void write_error(const char *path, const EyeResult *r, const float *intended) {
    size_t n = (size_t)r->W * r->H;
    unsigned char *px = malloc(n * 3);
    for (size_t i = 0; i < n; i++) {
        if (r->cls[i] == EYE_UNMATCHED || r->cls[i] == EYE_OCCLUDED) { px[i * 3] = px[i * 3 + 1] = px[i * 3 + 2] = 0; continue; }
        float e = (r->sep[i] - intended[i]) / (4 * (r->scale > 1 ? r->scale : 1));
        e = e < -1 ? -1 : e > 1 ? 1 : e;
        float red = e < 0 ? -e : 0, blue = e > 0 ? e : 0;
        px[i * 3] = (unsigned char)(128 + 127 * red - 100 * blue);
        px[i * 3 + 1] = (unsigned char)(128 - 100 * (red + blue));
        px[i * 3 + 2] = (unsigned char)(128 + 127 * blue - 100 * red);
    }
    png_write(path, r->W, r->H, 3, px);
    free(px);
}

// each pixel's difference from its intended twin, x4, as grey (black: the map gives it no twin)
static void write_twins(const char *path, const unsigned char *rgb, const float *intended, int W, int H) {
    size_t n = (size_t)W * H;
    float *d = malloc(sizeof(float) * n);
    unsigned char *px = malloc(n);
    eye_twins(rgb, intended, W, H, d);
    for (size_t i = 0; i < n; i++) px[i] = d[i] < 0 ? 0 : (unsigned char)fminf(255, 4 * d[i] + 0.5f);
    png_write(path, W, H, 1, px);
    free(d);
    free(px);
}

// ------------------------------------------------------------------------------------------------------ report
static void json_string(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if ((unsigned char)*s < 32) fprintf(f, "\\u%04x", *s);
        else fputc(*s, f);
    }
    fputc('"', f);
}

static const char *cause_name(int c) {
    return c == EYE_AMBIGUOUS ? "ambiguous" : c == EYE_UNMATCHED ? "unmatched" : c == EYE_WRONG ? "wrong_depth" : "?";
}

static const char *verdict(double score) {
    return score >= 85 ? "fuses cleanly" : score >= 70 ? "fuses, with weak patches" : score >= 60 ? "hard in places"
                                                                                                  : "does not fuse cleanly";
}

static void write_json(FILE *f, const char *pic, const EyeResult *r, const char *range_src, const EyeCompare *c,
                       const EyeComfort *k, const EyeRegion *rg, int nrg, double score, double seconds) {
    fprintf(f, "{\n  \"picture\": ");
    json_string(f, pic);
    fprintf(f, ",\n  \"width\": %d,\n  \"height\": %d,\n", r->W, r->H);
    fprintf(f, "  \"range\": {\"min\": %.2f, \"max\": %.2f, \"source\": \"%s\", \"match_scale\": %.3f},\n", r->smin, r->smax,
            range_src, r->scale);
    fprintf(f, "  \"fusion_score\": %.1f,\n  \"verdict\": \"%s\",\n", score, verdict(score));
    fprintf(f, "  \"coverage\": %.4f,\n  \"flat\": %.4f,\n  \"occluded\": %.4f,\n  \"ambiguous\": %.4f,\n  \"unmatched\": %.4f,\n",
            r->share[EYE_OK], r->share[EYE_FLAT], r->share[EYE_OCCLUDED], r->share[EYE_AMBIGUOUS], r->share[EYE_UNMATCHED]);
    fprintf(f, "  \"decoded\": {\"min\": %.2f, \"p01\": %.2f, \"median\": %.2f, \"p99\": %.2f, \"max\": %.2f},\n", r->dec_min,
            r->dec_lo, r->dec_med, r->dec_hi, r->dec_max);
    if (c) {
        fprintf(f, "  \"intended\": {\"compared\": %.4f, \"monocular\": %.4f, \"agree_1px\": %.4f, \"agree_2px\": %.4f, "
                   "\"median_error_px\": %.3f, \"bad_4px\": %.4f, \"confident_bad_4px\": %.4f, \"missed\": %.4f, \"twin_diff\": %.2f, "
                   "\"twin_bad\": %.4f,\n    \"bands\": [",
                c->compared, c->monocular, c->agree1, c->agree2, c->median_err, c->bad4, c->ok_bad4, c->missed, c->twin_diff,
                c->twin_bad);
        static const char *bn[3] = {"near", "middle", "far"};
        for (int b = 0; b < 3; b++)
            fprintf(f, "%s\n      {\"band\": \"%s\", \"sep_from\": %.1f, \"sep_to\": %.1f, \"share\": %.4f, \"agree_1px\": %.4f, "
                       "\"median_error_px\": %.3f, \"bad_4px\": %.4f}", b ? "," : "", bn[b], c->band_lo[b], c->band_hi[b],
                    c->band_share[b], c->band_agree1[b], c->band_median[b], c->band_bad4[b]);
        fprintf(f, "]},\n");
    }
    if (k)
        fprintf(f, "  \"comfort\": {\"display_mm\": %.1f, \"view_mm\": %.1f, \"eye_mm\": %.1f, \"far_mm\": %.2f, \"near_mm\": %.2f, "
                   "\"diverge_deg\": %.3f, \"span_deg\": %.3f, \"warn_diverge\": %s, \"warn_span\": %s},\n",
                k->display_mm, k->view_mm, k->eye_mm, k->far_mm, k->near_mm, k->diverge_deg, k->span_deg,
                k->warn_diverge ? "true" : "false", k->warn_span ? "true" : "false");
    fprintf(f, "  \"trouble_regions\": [");
    for (int i = 0; i < nrg; i++)
        fprintf(f, "%s\n    {\"x0\": %d, \"y0\": %d, \"x1\": %d, \"y1\": %d, \"area\": %.4f, \"cause\": \"%s\", \"ambiguous\": %.3f, "
                   "\"unmatched\": %.3f, \"wrong\": %.3f}", i ? "," : "", rg[i].x0, rg[i].y0, rg[i].x1, rg[i].y1, rg[i].area,
                cause_name(rg[i].cause), rg[i].ambiguous, rg[i].unmatched, rg[i].wrong);
    fprintf(f, "%s],\n  \"seconds\": %.2f\n}\n", nrg ? "\n  " : "", seconds);
}

static void summary(FILE *f, const char *pic, const EyeResult *r, const char *range_src, const EyeCompare *c,
                    const EyeComfort *k, const EyeRegion *rg, int nrg, double score) {
    fprintf(f, "stereocheck %s (%dx%d)\n", pic, r->W, r->H);
    fprintf(f, "  searched     separations %.1f..%.1f px (%s)%s\n", r->smin, r->smax, range_src,
            r->scale > 1 ? ", matched at reduced size" : "");
    fprintf(f, "  fusion       %.1f / 100: %s\n", score, verdict(score));
    fprintf(f, "  pixels       %.1f%% locked   %.1f%% flat   %.1f%% occluded   %.1f%% ambiguous   %.1f%% unmatched\n",
            100 * r->share[EYE_OK], 100 * r->share[EYE_FLAT], 100 * r->share[EYE_OCCLUDED], 100 * r->share[EYE_AMBIGUOUS],
            100 * r->share[EYE_UNMATCHED]);
    fprintf(f, "  decoded      %.1f (1%%) .. %.1f (median) .. %.1f (99%%) px\n", r->dec_lo, r->dec_med, r->dec_hi);
    if (c) {
        fprintf(f, "  vs intended  compared on %.1f%% of the picture (%.1f%% has no twin by design)", 100 * c->compared,
                100 * c->monocular);
        if (r->scale > 1) fprintf(f, "; errors in units of %.2f px (1 px at the matching size)", r->scale);
        fprintf(f, "\n");
        fprintf(f, "               %.1f%% within 1 px, %.1f%% within 2 px, median error %.2f px; %.1f%% more than 4 px off"
                   " (%.1f%% locked there), %.1f%% twins missed\n", 100 * c->agree1, 100 * c->agree2, c->median_err,
                100 * c->bad4, 100 * c->ok_bad4, 100 * c->missed);
        fprintf(f, "  twins        the twins the map promises differ by %.1f grey levels on average; %.1f%% by more than 24\n",
                c->twin_diff, 100 * c->twin_bad);
        static const char *bn[3] = {"near", "middle", "far"};
        for (int b = 0; b < 3; b++)
            fprintf(f, "    %-7s %5.1f..%5.1f px  %4.1f%% compared: %5.1f%% within 1 px, median %.2f px, %.1f%% > 4 px\n",
                    bn[b], c->band_lo[b], c->band_hi[b], 100 * c->band_share[b], 100 * c->band_agree1[b], c->band_median[b],
                    100 * c->band_bad4[b]);
    }
    if (k) {
        fprintf(f, "  on a %.0f mm wide picture at %.0f mm: far %.1f mm, near %.1f mm apart; depth span %.2f deg\n", k->display_mm,
                k->view_mm, k->far_mm, k->near_mm, k->span_deg);
        if (k->warn_diverge)
            fprintf(f, "  WARNING      the far separation is wider than the eyes (%.0f mm): they must diverge %.2f deg past "
                       "parallel, which most people cannot do - show it smaller\n", k->eye_mm, k->diverge_deg);
        if (k->warn_span) fprintf(f, "  WARNING      the depth span is large (over 2 deg of vergence): tiring to hold\n");
    }
    for (int i = 0; i < nrg && i < 6; i++)
        fprintf(f, "  trouble      %-11s x %d..%d, y %d..%d  (%.1f%% of the picture)\n", cause_name(rg[i].cause), rg[i].x0,
                rg[i].x1, rg[i].y0, rg[i].y1, 100 * rg[i].area);
}

// --------------------------------------------------------------------------------------------------------- main
int main(int argc, char **argv) {
    const char *pic = 0, *sep_path = 0, *prefix = 0;
    float smin = 0, smax = 0;
    double display_mm = 0, view_mm = 600, eye_mm = 63;
    int json = 0, quiet = 0, have_range = 0;
    struct timespec t0, t1;
    timespec_get(&t0, TIME_UTC);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--sep") && i + 1 < argc) sep_path = argv[++i];
        else if (!strcmp(a, "--range") && i + 1 < argc) {
            if (sscanf(argv[++i], "%f:%f", &smin, &smax) != 2 || !(smax > smin) || smin < 1) { usage(); return 1; }
            have_range = 1;
        } else if (!strcmp(a, "--out") && i + 1 < argc) prefix = argv[++i];
        else if (!strcmp(a, "--display-mm") && i + 1 < argc) display_mm = atof(argv[++i]);
        else if (!strcmp(a, "--view-mm") && i + 1 < argc) view_mm = atof(argv[++i]);
        else if (!strcmp(a, "--eye-mm") && i + 1 < argc) eye_mm = atof(argv[++i]);
        else if (!strcmp(a, "--json")) json = 1;
        else if (!strcmp(a, "--quiet")) quiet = 1;
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else if (a[0] == '-') { fprintf(stderr, "unknown option %s\n\n", a); usage(); return 1; }
        else pic = a;
    }
    if (!pic) { usage(); return 1; }
    int W, H;
    unsigned char *rgba = png_read(pic, &W, &H);
    if (!rgba) { fprintf(stderr, "stereocheck: cannot read %s (a PNG is needed)\n", pic); return 1; }
    size_t n = (size_t)W * H;
    unsigned char *rgb = malloc(n * 3);
    for (size_t i = 0; i < n; i++) memcpy(rgb + i * 3, rgba + i * 4, 3);
    free(rgba);
    float *intended = 0;
    const char *range_src = "given";
    if (sep_path) {
        int w2, h2;
        intended = pfm_read(sep_path, &w2, &h2);
        if (!intended) { fprintf(stderr, "stereocheck: cannot read %s (a PFM is needed)\n", sep_path); return 1; }
        if (w2 != W || h2 != H) { fprintf(stderr, "stereocheck: %s is %dx%d, the picture %dx%d\n", sep_path, w2, h2, W, H); return 1; }
        if (!have_range) {
            float a = 1e30f, b = -1e30f;
            for (size_t i = 0; i < n; i++) { a = fminf(a, intended[i]); b = fmaxf(b, intended[i]); }
            float m = fmaxf(4, 0.05f * (b - a));
            smin = fmaxf(2, a - m); smax = b + m;
            range_src = "from the intended map";
            have_range = 1;
        }
    }
    if (!have_range) {
        if (eye_estimate_range(rgb, W, H, &smin, &smax)) {
            fprintf(stderr, "stereocheck: found no repeat in %s: give --range\n", pic);
            return 1;
        }
        range_src = "found blind";
    }
    EyeResult r;
    if (eye_decode(rgb, W, H, smin, smax, &r)) { fprintf(stderr, "stereocheck: cannot decode (range %.1f..%.1f)\n", smin, smax); return 1; }
    EyeCompare cmp, *c = 0;
    if (intended) { eye_compare(&r, intended, rgb, &cmp); c = &cmp; }
    EyeComfort cf, *k = 0;
    if (display_mm > 0) { eye_comfort(&r, display_mm, view_mm, eye_mm, &cf); k = &cf; }
    double score = eye_score(&r, c, k);
    EyeRegion rg[16];
    int nrg = eye_regions(&r, intended, rg, 16);

    char base[1024], path[1100];
    snprintf(base, sizeof base, "%s", prefix ? prefix : pic);
    if (!prefix) { char *d = strrchr(base, '.'); if (d && !strchr(d, '/')) *d = 0; }
    float near = r.dec_lo, far = r.dec_hi;
    if (intended) {
        near = 1e30f; far = -1e30f;
        for (size_t i = 0; i < n; i++) { near = fminf(near, intended[i]); far = fmaxf(far, intended[i]); }
    }
    snprintf(path, sizeof path, "%s_decoded.png", base); write_decoded(path, &r, near, far);
    snprintf(path, sizeof path, "%s_decoded.pfm", base); pfm_write(path, r.sep, W, H);
    snprintf(path, sizeof path, "%s_confidence.png", base); write_confidence(path, &r);
    snprintf(path, sizeof path, "%s_trouble.png", base); write_trouble(path, &r, rgb, intended);
    if (intended) {
        snprintf(path, sizeof path, "%s_error.png", base); write_error(path, &r, intended);
        snprintf(path, sizeof path, "%s_twins.png", base); write_twins(path, rgb, intended, W, H);
    }
    timespec_get(&t1, TIME_UTC);
    double secs = (t1.tv_sec - t0.tv_sec) + 1e-9 * (t1.tv_nsec - t0.tv_nsec);
    snprintf(path, sizeof path, "%s_check.json", base);
    FILE *f = fopen(path, "w");
    if (f) { write_json(f, pic, &r, range_src, c, k, rg, nrg, score, secs); fclose(f); }
    if (json) write_json(stdout, pic, &r, range_src, c, k, rg, nrg, score, secs);
    else if (!quiet) {
        summary(stdout, pic, &r, range_src, c, k, rg, nrg, score);
        printf("  wrote        %s_{decoded,confidence,trouble%s}.png, %s_check.json (%.1f s)\n", base,
               intended ? ",error,twins" : "", base, secs);
    }
    eye_free(&r);
    free(intended);
    free(rgb);
    return score < 60 ? 3 : 0;
}
