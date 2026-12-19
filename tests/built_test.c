// built_test.c - the built structures on show: houses of every style, a mossy retaining wall under a village, a
// stone arch bridge over water, fences and lanterns, by day and by night.
//   built_test <scene> [W H spp outdir]     scene: houses | village | night | bridge | layout | all
#include "../src/assets.h"
#include <omp.h>
#include <sys/stat.h>

static void ground_wedge(float z1, float z2, float y, int mat) {
    mb_begin_object("ground", OBJ_JOIN | OBJ_GROUND);
    mb_material(mat);
    int nz = 200, nc = 24, base = mb_vmark();
    for (int j = 0; j <= nz; j++) {
        float z = z1 * powf(z2 / z1, (float)j / nz);
        for (int i = 0; i <= nc; i++) {
            float c = -0.6f + 1.2f * i / nc;
            mb_vert(v3(c * period_m(z), y, z), v3(0, 1, 0), c, z);
        }
    }
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nc; i++) {
            int a = base + j * (nc + 1) + i;
            mb_quad(a, a + nc + 1, a + nc + 2, a + 1);
        }
    mb_end_object();
}

static void day_sky(void) {
    SC.sky.sun_dir = norm(v3(-0.75f, 0.42f, -0.5f));
    SC.sky.clouds = 1; SC.sky.cloud_cover = 0.35f;
    SC.fog.density = 0.0025f; SC.fog.mist = 0.004f;
}
static void night_sky(void) {
    SC.sky.atmo_sun = norm(v3(0.2f, -0.08f, 1));
    SC.sky.sun_dir = norm(v3(-0.3f, 0.5f, 1));
    SC.sky.sun_rad = v3(0.05f, 0.06f, 0.1f);
    SC.sky.stars = 1; SC.sky.night = 1;
    SC.fog.density = 0.003f; SC.fog.mist = 0.015f;
}

static const char *STY[5] = {"cottage", "stone", "brick", "village", "barn"};

// a close look: five houses in a row, the repeat as wide as the picture
static void scene_houses(int night) {
    stereo_fit(8, 0.8f, 1.0f, 50, 0.42f);
    night ? night_sky() : day_sky();
    sky_setup();
    ground_wedge(3, 400, 0, mat_find("meadow"));
    float z = 22, P = period_m(z);
    for (int i = 0; i < 5; i++) {
        float x = (i + 0.5f) / 5 * P - P / 2;
        asset_house(v3(x, 0, z + (i & 1) * 2.5f), P / 5 * 0.78f, 4.2f, 5.6f + (i == 3) * 1.8f, (i - 2) * 0.12f, STY[i], 11 + i * 7);
    }
    asset_fence(12, 1.0f, 9, 5);
    for (int i = 0; i < 3; i++) asset_lantern(v3((i - 1) * P / 3 + 1.2f, 0, 14), 3.0f, v3(1, 0.62f, 0.3f), 1.2f, 90 + i);
    asset_lantern(v3(-2.0f, 0, 10), 0.45f, v3(1, 0.6f, 0.28f), 0.4f, 3);
}

// variety: more seeds of the storybook styles
static void scene_variety(int night) {
    stereo_fit(8, 0.8f, 1.0f, 50, 0.42f);
    night ? night_sky() : day_sky();
    sky_setup();
    ground_wedge(3, 400, 0, mat_find("meadow"));
    float z = 22, P = period_m(z);
    const char *sty[5] = {"cottage", "village", "cottage", "village", "stone"};
    int seeds[5] = {104, 205, 306, 407, 508};
    for (int i = 0; i < 5; i++) {
        float x = (i + 0.5f) / 5 * P - P / 2;
        asset_house(v3(x, 0, z + (i % 3) * 1.5f), P / 5 * 0.8f, 4.6f, 6.0f + (i & 1) * 1.2f, (i - 2) * -0.1f, sty[i], seeds[i]);
    }
    asset_wall(14, 0.8f, 0.6f, 0, "cobble", 77);
    asset_fence(11, 1.1f, 8, 6);
}

static void scene_walls(int night) {
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.42f);
    night ? night_sky() : day_sky();
    sky_setup();
    ground_wedge(3, 400, 0, mat_find("meadow"));
    asset_wall(8, 0.8f, 0.5f, 0, "brick", 1);
    asset_wall(12, 1.2f, 0.6f, 0, "dressed", 2);
    asset_wall(16, 1.7f, 0.8f, 0, "cobble", 3);
    asset_lantern(v3(0.2f, 0, 6), 0.45f, v3(1, 0.6f, 0.28f), 0.4f, 3);
}

static void scene_village(int night) {
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.42f);
    night ? night_sky() : day_sky();
    sky_setup();
    float zw = 12, T = 1.2f, hw = 2.0f;
    ground_wedge(3, zw + 0.5f, 0, mat_find("meadow"));
    ground_wedge(zw + 0.3f, 400, hw, mat_find("meadow"));
    asset_fence(6.5f, 0.95f, 1, 3);
    asset_lantern(v3(0.25f, 0, 8.5f), 2.8f, v3(1, 0.6f, 0.28f), 1.0f, 7);
    asset_wall(zw, hw, T, 2, "mossy", 4);
    float P40 = period_m(40), P58 = period_m(58);
    asset_house(v3(0, hw, 40), P40 * 0.78f, 4.0f, 6.2f, 0.06f, "village", 21);
    asset_house(v3(-P58 / 4, hw, 58), P58 * 0.4f, 4.5f, 7.0f, -0.08f, "cottage", 33);
    asset_house(v3(P58 / 4, hw, 58), P58 * 0.4f, 4.5f, 6.0f, 0.1f, "stone", 47);
    asset_lantern(v3(P40 * 0.45f, hw, 37), 3.0f, v3(1, 0.62f, 0.3f), 1.2f, 8);
}

static void scene_bridge(int night) {
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.42f);
    night ? night_sky() : day_sky();
    sky_setup();
    ground_wedge(3, 15, 0, mat_find("meadow"));
    ground_wedge(34, 400, 0, mat_find("meadow"));
    SC.water.on = 1; SC.water.level = -0.05f; SC.water.from = 13;
    asset_fence(7, 1.0f, 1, 9);
    asset_lantern(v3(0.3f, 0, 9.5f), 0.5f, v3(1, 0.62f, 0.3f), 0.5f, 12);
    asset_wall(10, 0.7f, 0.5f, 3, "dressed", 6);
    asset_bridge(24, 3.4f, 3.0f, 1, "stone", 2);
    float P = period_m(45);
    asset_house(v3(0, 0, 45), P * 0.75f, 4.5f, 6.5f, -0.05f, "brick", 61);
}

static void scene_layout(int night) {
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.42f);
    night ? night_sky() : day_sky();
    sky_setup();
    ground_wedge(3, 400, 0, mat_find("meadow"));
    asset_fence(7, 1.0f, 1, 1);
    asset_wall(9, 2.5f, 1.0f, 2, "mossy", 2);
    asset_bridge(22, 3.0f, 3.0f, 1, "stone", 3);
    asset_house(v3(0, 0, 40), period_m(40) * 0.78f, 4.0f, 6.0f, 0.05f, "village", 4);
    asset_lantern(v3(0.3f, 0, 8), 2.6f, v3(1, 0.6f, 0.3f), 1.0f, 5);
}

static int run(const char *scene, int night, int W, int H, int spp, const char *dir) {
    double t0 = omp_get_wtime();
    scene_init();
    SC.st.W = W; SC.st.H = H;
    int nt0;
    if (!strcmp(scene, "houses")) scene_houses(night);
    else if (!strcmp(scene, "village")) scene_village(night);
    else if (!strcmp(scene, "bridge")) scene_bridge(night);
    else if (!strcmp(scene, "variety")) scene_variety(night);
    else if (!strcmp(scene, "walls")) scene_walls(night);
    else scene_layout(night);
    nt0 = SC.nt;
    scene_finish();
    double t1 = omp_get_wtime();
    size_t n = (size_t)W * H;
    Frame fr = {malloc(n * 12), malloc(n * 4), malloc(n * 12), malloc(n * 12), malloc(n * 12), malloc(n * 4)};
    render(&fr, spp, 0);
    post_twins(&fr);
    unsigned char *px = malloc(n * 3);
    post_finish(&fr, px);
    char path[512];
    snprintf(path, sizeof path, "%s/%s%s.png", dir, scene, night ? "_night" : "");
    png_write(path, W, H, 3, px);
    double t2 = omp_get_wtime();
    say("note", "%s: %d triangles, %d lights, %d materials; build %.1f s, render %.1f s -> %s", scene, nt0, SC.nlight, SC.nmat,
        t1 - t0, t2 - t1, path);
    free(fr.rgb); free(fr.sep); free(fr.can); free(fr.alb); free(fr.nrm); free(fr.id); free(px);
    return 0;
}

int main(int argc, char **argv) {
    const char *scene = argc > 1 ? argv[1] : "all";
    int W = argc > 2 ? atoi(argv[2]) : 960, H = argc > 3 ? atoi(argv[3]) : 540, spp = argc > 4 ? atoi(argv[4]) : 24;
    const char *dir = argc > 5 ? argv[5] : ".";
    mkdir(dir, 0755);
    char base[64];
    snprintf(base, sizeof base, "%s", scene);
    int night = 0;
    size_t l = strlen(base);
    if (l > 6 && !strcmp(base + l - 6, "_night")) { base[l - 6] = 0; night = 1; }
    if (!strcmp(base, "night")) { snprintf(base, sizeof base, "village"); night = 1; }
    if (!strcmp(base, "all")) {
        const char *all[] = {"houses", "village", "bridge", "layout"};
        for (int i = 0; i < 4; i++) run(all[i], 0, W, H, spp, dir);
        run("village", 1, W, H, spp, dir);
        return 0;
    }
    return run(base, night, W, H, spp, dir);
}
