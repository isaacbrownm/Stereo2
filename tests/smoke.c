// smoke.c - a first light: ground, water, a few shapes, sun and sky.
#include "../src/sm.h"
#include <omp.h>

static void ground_wedge(float z1, float z2, int mat) {
    mb_begin_object("ground", OBJ_JOIN | OBJ_GROUND);
    mb_material(mat);
    int nz = 200, nc = 24, base = mb_vmark();
    for (int j = 0; j <= nz; j++) {
        float z = z1 * powf(z2 / z1, (float)j / nz);
        for (int i = 0; i <= nc; i++) {
            float c = -0.6f + 1.2f * i / nc;
            mb_vert(v3(c * period_m(z), 0, z), v3(0, 1, 0), c, z);
        }
    }
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nc; i++) {
            int a = base + j * (nc + 1) + i;
            mb_quad(a, a + nc + 1, a + nc + 2, a + 1);
        }
    mb_end_object();
}

int main(int argc, char **argv) {
    int W = argc > 1 ? atoi(argv[1]) : 960, H = argc > 2 ? atoi(argv[2]) : 540, spp = argc > 3 ? atoi(argv[3]) : 16;
    scene_init();
    SC.st.W = W; SC.st.H = H;
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.42f);
    SC.sky.sun_dir = norm(v3(-0.5f, 0.18f, 1));
    SC.sky.clouds = 1; SC.sky.cloud_cover = 0.45f;
    SC.fog.density = 0.004f; SC.fog.mist = 0.02f;
    sky_setup();
    say("note", "period at 6 m: %.2f m, at 30 m: %.2f m; z0 %.2f", period_m(6), period_m(30), SC.st.z0);
    ground_wedge(3, 400, mat_find("meadow"));
    SC.water.on = 1; SC.water.level = -0.05f; SC.water.from = 25;
    mb_begin_object("orb", 0); mb_material(mat_find("marble")); mb_sphere(v3(0, 0.45f, 8), 0.4f, 48); mb_end_object();
    mb_begin_object("box", 0); mb_material(mat_find("brick")); mb_box(v3(-0.7f, 0, 14), v3(0.7f, 1.5f, 15)); mb_end_object();
    mb_begin_object("rock", 0); mb_material(mat_find("mossy stone")); mb_box(v3(-1.5f, 0, 20), v3(1.0f, 0.8f, 21)); mb_end_object();
    mb_begin_object("gold", 0); mb_material(mat_find("gold")); mb_sphere(v3(1.5f, 3, 40), 1.5f, 48); mb_end_object();
    scene_finish();
    size_t n = (size_t)W * H;
    Frame fr = {malloc(n * 12), malloc(n * 4), malloc(n * 12), malloc(n * 12), malloc(n * 12), malloc(n * 4)};
    render(&fr, spp, 1);
    unsigned char *px = malloc(n * 3);
    post_finish(&fr, px);
    png_write("smoke_raw.png", W, H, 3, px);
    render(&fr, spp, 0);
    post_twins(&fr);
    post_finish(&fr, px);
    png_write("smoke.png", W, H, 3, px);
    depth_png("smoke_depth.png", &fr);
    return 0;
}
