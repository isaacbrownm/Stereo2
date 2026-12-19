// nature_test.c - the nature library in one scene: a golden forest edge by a lake.
#include "../src/assets.h"

static void grass_cb(V3 b, float s, float rot, int seed, void *u) { (void)rot; (void)u; asset_grass_clump(b, s, 14, seed, -1); }
static void flower_cb(V3 b, float s, float rot, int seed, void *u) { (void)rot; asset_flower(b, s, seed, *(int *)u); }
static void fern_cb(V3 b, float s, float rot, int seed, void *u) { (void)rot; (void)u; asset_fern(b, s, seed, -1); }
static void rock_cb(V3 b, float s, float rot, int seed, void *u) { (void)u; asset_rock(b, s, rot, seed, -1); }
static void lily_cb(V3 b, float s, float rot, int seed, void *u) { (void)rot; (void)u; asset_lilypad(b, s, seed, -1); }

int main(int argc, char **argv) {
    int W = argc > 1 ? atoi(argv[1]) : 960, H = argc > 2 ? atoi(argv[2]) : 540, spp = argc > 3 ? atoi(argv[3]) : 16;
    const char *out = argc > 4 ? argv[4] : "nature";
    scene_init();
    SC.st.W = W; SC.st.H = H;
    stereo_fit(5, 0.8f, 1 / 7.5f, 50, 0.4f);
    SC.sky.sun_dir = norm(v3(0.25f, 0.12f, 1));
    SC.sky.clouds = 0.8f; SC.sky.cloud_cover = 0.4f;
    SC.fog.density = 0.006f; SC.fog.height = 25; SC.fog.color = v3(1, 0.92f, 0.8f);
    SC.look.warmth = 0.3f; SC.look.bloom = 0.06f;
    sky_setup();
    SC.water.on = 1; SC.water.level = -0.1f; SC.water.from = 34;
    TERRAIN.hills = 0.8f; TERRAIN.rough = 0.05f;
    asset_ground(3, 200, mat_find("meadow"), 34);
    mb_begin_object("grass", 0);
    scatter(4.5f, 16, 60, 0.18f, 0.4f, 1, 0, grass_cb, 0);
    scatter(16, 34, 12, 0.3f, 0.6f, 2, 0, grass_cb, 0);
    int pm = mat_find("petals"), ym = mat_find("yellow petals");
    scatter(4.5f, 20, 4, 0.2f, 0.4f, 3, 0, flower_cb, &pm);
    scatter(4.5f, 20, 3, 0.2f, 0.35f, 4, 0, flower_cb, &ym);
    mb_end_object();
    mb_begin_object("ferns", 0);
    scatter(6, 18, 0.5f, 0.4f, 0.7f, 5, 0, fern_cb, 0);
    mb_end_object();
    scatter(5, 30, 0.08f, 0.3f, 0.9f, 6, 0, rock_cb, 0);
    mb_begin_object("lilies", 0);
    scatter(34, 60, 1.2f, 0.25f, 0.5f, 7, 1, lily_cb, 0);
    mb_end_object();
    // trees: tall pines near, oaks and birches behind, a conifer band at the far shore
    asset_tree(TREE_TALLPINE, v3(0.0f, terrain_h(0, 11), 11), 18, 0, 11, -1, -1);
    asset_tree(TREE_BIRCH, v3(-0.9f, terrain_h(-0.9f, 17), 17), 9, 1, 12, -1, -1);
    asset_tree(TREE_OAK, v3(1.2f, terrain_h(1.2f, 24), 24), 11, 2, 13, -1, -1);
    asset_tree(TREE_CYPRESS, v3(-1.0f, terrain_h(-1, 29), 29), 9, 0, 14, -1, -1);
    asset_bush(v3(0.6f, terrain_h(0.6f, 14), 14), 1.2f, 15, -1);
    for (int i = 0; i < 3; i++) {
        float z = 75 + i * 9, x = (i - 1) * period_m(z) * 0.33f;
        asset_tree(TREE_PINE, v3(x, 0.2f, z), 12 + 3 * i, 0, 20 + i, -1, -1);
    }
    asset_mountains(700, 180, 0.5f, -1, 3);
    scene_finish();
    fprintf(stderr, "%d triangles, %d objects\n", SC.nt, SC.nobj);
    size_t n = (size_t)W * H;
    Frame fr = {malloc(n * 12), malloc(n * 4), malloc(n * 12), malloc(n * 12), malloc(n * 12), malloc(n * 4)};
    render(&fr, spp, 1);
    post_twins(&fr);
    unsigned char *px = malloc(n * 3);
    post_finish(&fr, px);
    char p[256];
    snprintf(p, sizeof p, "%s.png", out); png_write(p, W, H, 3, px);
    snprintf(p, sizeof p, "%s_depth.png", out); depth_png(p, &fr);
    return 0;
}
