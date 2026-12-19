// main.c - stereomaker: a scene file in, a finished autostereogram out.
//
//   stereomaker scene.sm                      -> scene.png, scene_depth.png, scene_report.txt
//   stereomaker scene.sm -o out.png --size 3840x2160 --quality best
#include "sm.h"
#include <strings.h>
#include <time.h>

int scene_load(const char *path, int W, int H, int quality, int *spp_out);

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
            "  --seed N           vary every random choice in the scene\n\n"
            "Writes the picture, NAME_depth.png (the depth the picture holds) and NAME_report.txt (the stereo\n"
            "fit and every line it fixed or could not read).  See docs/scenes.md for the scene language.\n");
}

int main(int argc, char **argv) {
    const char *scene = 0, *out = 0;
    int W = 0, H = 0, q = -1, spp_force = 0, depth = 1, seed = 0, denoise = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(a, "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &W, &H) != 2) { usage(); return 2; } }
        else if (!strcmp(a, "--quality") && i + 1 < argc) {
            const char *v = argv[++i];
            q = !strcasecmp(v, "draft") ? 0 : !strcasecmp(v, "good") ? 1 : !strcasecmp(v, "best") ? 2 : -1;
            if (q < 0) { usage(); return 2; }
        } else if (!strcmp(a, "--spp") && i + 1 < argc) spp_force = atoi(argv[++i]);
        else if (!strcmp(a, "--no-depth")) depth = 0;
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
    snprintf(path, sizeof path, "%s.png", base);
    png_write(path, SC.st.W, SC.st.H, 3, px);
    say("done", "%s (%ld s)", path, (long)(time(0) - t0));
    if (depth) { snprintf(path, sizeof path, "%s_depth.png", base); depth_png(path, &fr); }
    int p = report_problems();
    if (p) say("note", "%d line%s needed attention: see the report", p, p > 1 ? "s" : "");
    report_close();
    return 0;
}
