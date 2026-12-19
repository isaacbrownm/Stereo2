// main.c - stereomaker: a scene file in, a finished autostereogram out.
//
//   stereomaker scene.sm                      -> scene.png, scene_depth.png, scene_report.txt
//   stereomaker scene.sm -o out.png --size 3840x2160 --quality best
#include "sm.h"
#include "eye.h"
#include <strings.h>
#include <time.h>

int scene_load(const char *path, int W, int H, int quality, int *spp_out);
extern const char *SCENE_EXTRA[64];
extern int SCENE_NEXTRA;

// --------------------------------------------------------------------------------------------- the self-check
// The machine eye (eye.c) fuses the finished picture blind and compares what it sees with the separation the engine
// meant: the render checks itself, the way a viewer's eyes would.
static int CHECKED;
static double CK_SCORE;
static EyeResult CK_R;
static EyeCompare CK_C;
static EyeComfort CK_K;
static void self_check(const unsigned char *px, const float *sep) {
    const Stereo *st = &SC.st;
    float smin = 1e30f, smax = 0;
    for (int i = 0; i < st->W * st->H; i++) { smin = fminf(smin, sep[i]); smax = fmaxf(smax, sep[i]); }
    float m = 0.05f * smax;
    if (eye_decode(px, st->W, st->H, fmaxf(smin - m, 2), smax + m, &CK_R)) return;
    eye_compare(&CK_R, sep, px, &CK_C);
    eye_comfort(&CK_R, st->disp_w * 1000, st->view * 1000, st->ipd * 1000, &CK_K);
    CK_SCORE = eye_score(&CK_R, &CK_C, &CK_K);
    CHECKED = 1;
    say("check", "fusion score %.0f/100 (%s): %.0f%% locked, %.0f%% flat, %.1f%% ambiguous, %.1f%% unmatched; %.0f%% within 1 px of the depth meant",
        CK_SCORE, CK_SCORE >= 85 ? "fuses cleanly" : CK_SCORE >= 70 ? "fuses, with weak patches" : CK_SCORE >= 60 ? "hard in places" : "does not fuse cleanly",
        100 * CK_R.share[EYE_OK], 100 * CK_R.share[EYE_FLAT], 100 * CK_R.share[EYE_AMBIGUOUS], 100 * CK_R.share[EYE_UNMATCHED], 100 * CK_C.agree1);
    EyeRegion rg[4];
    int nr = eye_regions(&CK_R, sep, rg, 4);
    static const char *cause[] = {"ok", "flat", "occluded", "ambiguous", "unmatched", "wrong depth"};
    for (int i = 0; i < nr; i++)
        if (rg[i].area > 0.004)
            say("check", "trouble: %s at x %d..%d, y %d..%d (%.1f%% of the picture)", cause[rg[i].cause], rg[i].x0, rg[i].x1, rg[i].y0, rg[i].y1, 100 * rg[i].area);
}

// ------------------------------------------------------------------------------------------------ the JSON report
// Everything an agent needs to judge and steer a render without reading prose: the fit, the display, what the director
// did to each thing, every line said (with its kind), and the files written.
static void jstr(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if ((unsigned char)*s < 32) fprintf(f, "\\u%04x", *s);
        else fputc(*s, f);
    }
    fputc('"', f);
}
static void report_json(const char *path, const char *scene, const char *base, int spp, double secs) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    const Stereo *st = &SC.st;
    float mm = st->disp_w * 1000 / st->W;
    fprintf(f, "{\n  \"engine\": \"stereomaker\",\n  \"scene\": "); jstr(f, scene);
    fprintf(f, ",\n  \"picture\": {\"width\": %d, \"height\": %d, \"samples\": %d, \"seconds\": %.1f},\n", st->W, st->H, spp, secs);
    fprintf(f, "  \"stereo\": {\"period_px\": %.2f, \"near_depth_m\": %.3f, \"near_sep_px\": %.2f, \"plane_m\": %.4f, \"focal_px\": %.2f, \"horizon_row\": %.1f, \"camera_height_m\": %.3f},\n",
            st->period_px, st->zmin_fit, sep_at(st->zmin_fit), st->z0, st->f, st->hrow, st->cam_h);
    fprintf(f, "  \"display\": {\"width_mm\": %.0f, \"distance_mm\": %.0f, \"eyes_mm\": %.0f, \"far_sep_mm\": %.1f, \"near_sep_mm\": %.1f, \"far_fusable\": %s},\n",
            st->disp_w * 1000, st->view * 1000, st->ipd * 1000, st->period_px * mm, sep_at(st->zmin_fit) * mm, st->period_px * mm <= st->ipd * 1000 ? "true" : "false");
    const Director *D = &SC.dir;
    fprintf(f, "  \"director\": {\"on\": %s, \"allocate\": %.2f, \"round\": %.2f, \"round_max\": %.2f, \"things\": [", D->on ? "true" : "false", D->alloc, D->round, D->gmax);
    for (int g = 0; D->on && D->gwpx && g < D->ngroup; g++) {
        fprintf(f, "%s\n    {\"thing\": %d, \"width_px\": %.1f, \"relief_px\": %.2f, \"gain\": %.2f, \"relief_after_px\": %.2f, \"limit\": ", g ? "," : "", g,
                D->gwpx[g], D->grel[g], D->ggain[g], D->grel[g] * D->ggain[g]);
        jstr(f, D->gwhy[g] ? D->gwhy[g] : "");
        fputc('}', f);
    }
    fprintf(f, "]},\n");
    if (CHECKED)
        fprintf(f, "  \"check\": {\"score\": %.1f, \"locked\": %.4f, \"flat\": %.4f, \"occluded\": %.4f, \"ambiguous\": %.4f, \"unmatched\": %.4f, \"agree_1px\": %.4f, \"agree_2px\": %.4f, \"median_error_px\": %.3f, \"bad_4px\": %.4f, \"twin_diff\": %.2f, \"diverge_deg\": %.2f, \"span_deg\": %.2f},\n",
                CK_SCORE, CK_R.share[EYE_OK], CK_R.share[EYE_FLAT], CK_R.share[EYE_OCCLUDED], CK_R.share[EYE_AMBIGUOUS], CK_R.share[EYE_UNMATCHED],
                CK_C.agree1, CK_C.agree2, CK_C.median_err, CK_C.bad4, CK_C.twin_diff, CK_K.diverge_deg, CK_K.span_deg);
    const WStage *ws = scene_world();
    if (ws) {
        fprintf(f, "  \"world\": {\"eye\": [%.3f, %.3f, %.3f], \"face_deg\": %.1f, \"floor\": %.3f, \"scale\": %.4f, \"near_m\": %.3f, \"budget_used\": %.3f, \"view\": %d, \"tried\": %d, \"views\": [",
                ws->eye.x, ws->eye.y, -ws->eye.z, fmodf(ws->yaw * 180 / PI + 360, 360), ws->floor, ws->scale, ws->znear, ws->spread, ws->pick + 1, ws->tried);
        for (int k = 0; k < ws->nviews; k++)
            fprintf(f, "%s{\"view\": %d, \"eye\": [%.3f, %.3f, %.3f], \"face_deg\": %.1f, \"score\": %.4f, \"near_m\": %.3f, \"budget_used\": %.3f}", k ? ", " : "", k + 1,
                    ws->views[k].eye.x, ws->views[k].eye.y, -ws->views[k].eye.z, fmodf(ws->views[k].yaw * 180 / PI + 360, 360), ws->views[k].score, ws->views[k].znear, ws->views[k].spread);
        fprintf(f, "]},\n");
    }
    float st_t, st_w, st_h, st_d, st_z;
    if (scene_show(&st_t, &st_w, &st_h, &st_d, &st_z))
        fprintf(f, "  \"show\": {\"turn_deg\": %.1f, \"size_m\": [%.3f, %.3f, %.3f], \"depth_m\": %.3f},\n", st_t, st_w, st_h, st_d, st_z);
    fprintf(f, "  \"files\": {\"picture\": \"%s.png\", \"depth\": \"%s_depth.png\", \"separation\": \"%s_sep.pfm\", \"report\": \"%s_report.txt\"},\n", base, base, base, base);
    fprintf(f, "  \"problems\": %d,\n  \"lines\": [", report_problems());
    for (int i = 0; i < report_count(); i++) {
        fprintf(f, "%s\n    {\"kind\": ", i ? "," : ""); jstr(f, report_kind(i));
        fprintf(f, ", \"text\": "); jstr(f, report_text(i)); fputc('}', f);
    }
    fprintf(f, "\n  ]\n}\n");
    fclose(f);
}

static void usage(void) {
    fprintf(stderr,
            "stereomaker - photoreal object-array autostereograms\n\n"
            "  stereomaker SCENE.sm [options]\n\n"
            "  -o FILE            the picture (default: the scene's name, .png)\n"
            "  --size WxH         picture size in pixels (default: the scene's, else 1920x1080)\n"
            "  --quality Q        draft, good or best (default: the scene's, else good)\n"
            "  --spp N            samples per pixel (overrides quality)\n"
            "  --no-depth         do not write the depth map\n"
            "  --no-denoise       keep the raw path-traced light\n"
            "  --no-check         skip the machine eye's self-check of the finished picture\n"
            "  --seed N           vary every random choice in the scene\n"
            "  --set \"LINE\"       add a scene line after the file's (repeatable), e.g. --set \"stereo round=2\"\n"
            "  --preview          a quick look: 2 samples per pixel (use with --size for speed)\n\n"
            "Writes the picture, NAME_depth.png (the depth the picture holds), NAME_sep.pfm (the separation of every\n"
            "pixel, float), NAME_report.txt (the stereo fit and every line it fixed or could not read) and\n"
            "NAME_report.json (the same for programs).  See docs/scenes.md for the scene language.\n");
}

int main(int argc, char **argv) {
    const char *scene = 0, *out = 0;
    int W = 0, H = 0, q = -1, spp_force = 0, depth = 1, seed = 0, denoise = 1, preview = 0, check = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(a, "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &W, &H) != 2) { usage(); return 2; } }
        else if (!strcmp(a, "--quality") && i + 1 < argc) {
            const char *v = argv[++i];
            q = !strcasecmp(v, "draft") ? 0 : !strcasecmp(v, "good") ? 1 : !strcasecmp(v, "best") ? 2 : -1;
            if (q < 0) { usage(); return 2; }
        } else if (!strcmp(a, "--spp") && i + 1 < argc) spp_force = atoi(argv[++i]);
        else if (!strcmp(a, "--set") && i + 1 < argc) { if (SCENE_NEXTRA < 64) SCENE_EXTRA[SCENE_NEXTRA++] = argv[++i]; else i++; }
        else if (!strcmp(a, "--preview")) { q = 0; spp_force = 2; preview = 1; }
        else if (!strcmp(a, "--no-depth")) depth = 0;
        else if (!strcmp(a, "--no-check")) check = 0;
        else if (!strcmp(a, "--no-denoise")) denoise = 0;
        else if (!strcmp(a, "--seed") && i + 1 < argc) seed = atoi(argv[++i]);
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else if (a[0] == '-') { fprintf(stderr, "unknown option %s\n\n", a); usage(); return 2; }
        else scene = a;
    }
    if (!scene) { usage(); return 2; }
    char base[1024], path[1100];
    if (out) snprintf(base, sizeof base, "%s", out);
    else {
        const char *sl = strrchr(scene, '/');
        snprintf(base, sizeof base, "%s", sl ? sl + 1 : scene);
    }
    char *dot = strrchr(base, '.');
    if (dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".sm") || !strcasecmp(dot, ".txt"))) *dot = 0;
    snprintf(path, sizeof path, "%s_report.txt", base);
    report_open(path);
    (void)seed;
    time_t t0 = time(0);
    int spp = 32;
    if (scene_load(scene, W, H, q, &spp) < 0) { report_close(); return 1; }
    if (spp_force > 0) spp = spp_force;
    (void)preview;
    scene_finish();
    say("note", "%d triangles in %d objects, %d lights; %dx%d at %d samples", SC.nt, SC.nobj, SC.nlight, SC.st.W, SC.st.H, spp);
    size_t n = (size_t)SC.st.W * SC.st.H;
    Frame fr = {malloc(n * 12), malloc(n * 4), malloc(n * 12), malloc(n * 12), malloc(n * 12), malloc(n * 4)};
    render(&fr, spp, 1);
    post_twins(&fr);
    if (denoise) { post_denoise(&fr, spp); post_twins(&fr); }
    post_glows(&fr);
    unsigned char *px = malloc(n * 3);
    post_finish(&fr, px);
    post_grain(&fr, px);
    snprintf(path, sizeof path, "%s.png", base);
    png_write(path, SC.st.W, SC.st.H, 3, px);
    say("done", "%s (%ld s)", path, (long)(time(0) - t0));
    if (check) self_check(px, fr.sep);
    if (depth) {
        snprintf(path, sizeof path, "%s_depth.png", base); depth_png(path, &fr);
        snprintf(path, sizeof path, "%s_sep.pfm", base); sep_pfm(path, &fr);
    }
    int p = report_problems();
    if (p) say("note", "%d line%s needed attention: see the report", p, p > 1 ? "s" : "");
    snprintf(path, sizeof path, "%s_report.json", base);
    report_json(path, scene, base, spp, (double)(time(0) - t0));
    report_close();
    return 0;
}
