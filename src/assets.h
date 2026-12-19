// assets.h - the asset library: procedural things that build themselves into the scene (mesh.c's builder) at real
// sizes, in metres.  Every asset is deterministic in its seed.
//
// THINGS stand at a base point (the middle of their footprint, on the ground), turned by rot (radians, to the right,
// about y).  They are whole objects; place them within the repeat at their depth (stereo.c: period_m(z)) and their
// copies make the rows of the picture.
//
// JOINED STRUCTURES (walls, bridges, fences, the ground, mountains) run across the picture: they are built for one
// repeat in "wedge coordinates" - x measured in repeats (-0.5 .. 0.5), y and z in metres - and placed by wedge(), so
// that a whole number of stones, arches or posts fills the repeat at every depth and the copies join without a seam.
// Their objects carry OBJ_JOIN (clipped to the repeat; textures periodic).
#ifndef ASSETS_H
#define ASSETS_H
#include "sm.h"

static inline V3 wedge(V3 l) { return v3(l.x * period_m(l.z), l.y, l.z); }

// --- terrain (assets_nature.c)
typedef struct {
    float hills;        // height of rolling hills (m)
    float scale;        // their size along the depth (m)
    float rough;        // small bumps (m)
    float flat_near;    // the ground near the viewer stays this flat (0..1)
    float terrace_z, terrace_h;   // a step up in the land (behind a retaining wall): from this depth, this much higher
    int seed;
} Terrain;
extern Terrain TERRAIN;
float terrain_h(float x, float z);                       // ground height under (x, z); periodic across the repeat
V3 terrain_n(float x, float z);
void asset_ground(float z1, float z2, int mat, float water_from);
void asset_mountains(float dist, float height, float snow, int mat, int seed);

// --- vegetation (assets_nature.c)
enum { TREE_OAK, TREE_PINE, TREE_BIRCH, TREE_CYPRESS, TREE_WILLOW, TREE_TALLPINE, TREE_DEAD, TREE_FRUIT, TREE_COUNT };
int tree_species(const char *name);                      // -1 if unknown
void asset_tree(int species, V3 base, float height, float rot, int seed, int leafmat, int barkmat);
void asset_bush(V3 base, float size, int seed, int leafmat);
void asset_grass_clump(V3 base, float height, int blades, int seed, int mat);
void asset_flower(V3 base, float height, int seed, int petalmat);
void asset_fern(V3 base, float size, int seed, int mat);
void asset_reeds(V3 base, float height, int seed);
void asset_rock(V3 base, float size, float rot, int seed, int mat);
void asset_lilypad(V3 c, float r, int seed, int mat);
void asset_mushroom(V3 base, float size, int seed);
void asset_ivy(V3 o, V3 up, V3 across, float height, float width, int seed);   // a sheet of ivy on a wall face

// --- built structures (assets_built.c)
extern float HOUSE_LIT;
void asset_house(V3 base, float width, float depth, float height, float rot, const char *style, int seed);
void asset_wall(float z, float height, float thick, int stones_per_repeat, const char *style, int seed);
void asset_bridge(float z, float height, float width, int arches_per_repeat, const char *style, int seed);
void asset_fence(float z, float height, int posts_per_repeat, int seed);
void asset_lantern(V3 base, float height, V3 color, float brightness, int seed);
void asset_lamp_light(V3 p, float radius, V3 color, float brightness, int visible);

// --- scatter: whole things, spread evenly over the ground between two depths, one repeat wide
typedef void (*scatter_fn)(V3 base, float scale, float rot, int seed, void *user);
int scatter(float z1, float z2, float per_m2, float scale_lo, float scale_hi, int seed, int on_water,
            scatter_fn fn, void *user);
#endif
