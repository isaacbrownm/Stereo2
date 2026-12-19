// sm.h - StereoMaker 2: the shared header of the engine (types, small maths, and every part's entry points).
//
// THE MODEL IN ONE PARAGRAPH
// A wall-eyed object-array stereogram is an ordinary perspective picture of a world that repeats under a shear.  The
// world is described in metres (x right, y up, z away from the viewer, ground at y = 0, eye at (0, cam_h, 0)).  Copy n
// of the canonical scene is the scene moved sideways by n k (z - z0): every depth repeats with its own width, and in
// the picture a point at depth z repeats every s(z) = f k (1 - z0 / z) pixels, the separation the eyes need to see it
// at that depth.  z0 is where the separation is zero (the picture plane), f the focal length in pixels and f k the
// repeat of infinity.  sheartrace.h traces rays through all the copies at once.
//
// SHADING IN THE FRAME (what makes every repeat identical and seamless)
// A point q of the world has copy coordinate c(q) = x / (k (z - z0)): its copies are c + n.  Shading q is done in the
// world sheared by -c(q), where q lies on the centre line x = 0.  That sheared world depends only on q's canonical
// point, so q and every copy of it are lit, shadowed and bounce-lit identically, and c is continuous across every
// surface, so nothing jumps at a repeat's edge: a true path tracer with no blending, no caches and no seams.
// Directions are carried between the frame and the world by the shear S_c: d_world = d_frame + c k d_frame.z e_x.
#ifndef SM_H
#define SM_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979f
#define TAU 6.28318530717959f

// ------------------------------------------------------------------------------------------------------------ maths
typedef struct { float x, y, z; } V3;
static inline V3 v3(float x, float y, float z) { V3 r = {x, y, z}; return r; }
static inline V3 vs(float s) { return v3(s, s, s); }
static inline V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline V3 mul(V3 a, V3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline V3 scl(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline V3 mad(V3 a, V3 b, float s) { return v3(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s); }
static inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float len(V3 a) { return sqrtf(dot(a, a)); }
static inline V3 norm(V3 a) { float l = len(a); return l > 1e-30f ? scl(a, 1 / l) : v3(0, 1, 0); }
static inline V3 lerp3(V3 a, V3 b, float t) { return v3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t); }
static inline V3 neg(V3 a) { return v3(-a.x, -a.y, -a.z); }
static inline float maxc(V3 a) { return fmaxf(a.x, fmaxf(a.y, a.z)); }
static inline float lum(V3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
static inline float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static inline float sat(float x) { return clampf(x, 0, 1); }
static inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
static inline float sstep(float a, float b, float x) { float t = sat((x - a) / (b - a)); return t * t * (3 - 2 * t); }
static inline float fractf(float x) { return x - floorf(x); }
static inline float sq(float x) { return x * x; }
static inline V3 vexp(V3 a) { return v3(expf(a.x), expf(a.y), expf(a.z)); }
static inline V3 vclamp0(V3 a) { return v3(fmaxf(a.x, 0), fmaxf(a.y, 0), fmaxf(a.z, 0)); }
static inline V3 reflect(V3 d, V3 n) { return sub(d, scl(n, 2 * dot(d, n))); }
// an orthonormal frame around unit n (Duff et al. 2017)
static inline void basis(V3 n, V3 *t, V3 *b) {
    float s = n.z >= 0 ? 1.0f : -1.0f, a = -1.0f / (s + n.z), c = n.x * n.y * a;
    *t = v3(1 + s * n.x * n.x * a, s * c, -s * n.x);
    *b = v3(c, s + n.y * n.y * a, -n.y);
}
// rotation about y by angle (radians), then a vector in a local frame
static inline V3 roty(V3 p, float a) { float c = cosf(a), s = sinf(a); return v3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z); }
static inline V3 rotx(V3 p, float a) { float c = cosf(a), s = sinf(a); return v3(p.x, c * p.y - s * p.z, s * p.y + c * p.z); }
static inline V3 rotz(V3 p, float a) { float c = cosf(a), s = sinf(a); return v3(c * p.x - s * p.y, s * p.x + c * p.y, p.z); }

// ----------------------------------------------------------------------------------------------- hashes and random
static inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x;
}
static inline uint32_t hash3i(int a, int b, int c) { return hash32((uint32_t)a * 73856093u ^ hash32((uint32_t)b * 19349663u ^ hash32((uint32_t)c * 83492791u))); }
static inline float h01(uint32_t h) { return (h >> 8) * (1.0f / 16777216.0f); }
typedef struct { uint64_t s; } Rng;
static inline uint32_t rng_u(Rng *r) {
    uint64_t o = r->s; r->s = o * 6364136223846793005ULL + 1442695040888963407ULL;
    uint32_t x = (uint32_t)(((o >> 18) ^ o) >> 27), rot = (uint32_t)(o >> 59);
    return (x >> rot) | (x << ((-rot) & 31));
}
static inline float rng_f(Rng *r) { return (rng_u(r) >> 8) * (1.0f / 16777216.0f); }
static inline Rng rng_seed(uint64_t a, uint64_t b) { Rng r = {a * 0x9E3779B97F4A7C15ULL + b + 1}; rng_u(&r); rng_u(&r); return r; }
static inline float rng_range(Rng *r, float a, float b) { return a + (b - a) * rng_f(r); }

// --------------------------------------------------------------------------------------------------------- noise.c
void noise_init(uint32_t seed);
float noise3(V3 p);                                 // gradient noise, about -1..1
float noise3_px(V3 p, int px);                      // periodic in x with integer period px (0: not periodic)
float fbm3(V3 p, int oct);                          // fractal sum, about -1..1
float fbm3_px(V3 p, int oct, int px);               // periodic in x (px cells of the first octave)
float ridged3(V3 p, int oct);                       // ridged multifractal, 0..1
float ridged3_px(V3 p, int oct, int px);
// cellular noise: f1, f2 distances to the nearest feature points, id of the nearest cell; periodic in x when px > 0
void worley3(V3 p, int px, float *f1, float *f2, uint32_t *id, V3 *cell_point);

// ---------------------------------------------------------------------------------------------------- materials
enum {   // procedural patterns (materials.c)
    PAT_PLAIN, PAT_STONE, PAT_ROCK, PAT_COBBLE, PAT_BRICK, PAT_PLASTER, PAT_WOOD, PAT_BARK, PAT_LEAF, PAT_NEEDLE,
    PAT_GRASS, PAT_GROUND, PAT_SAND, PAT_SNOW, PAT_MOSS, PAT_ROOF, PAT_THATCH, PAT_METAL, PAT_GLASS, PAT_WATERLILY,
    PAT_PETAL, PAT_FUR, PAT_PAPER, PAT_WINDOW, PAT_FLAME, PAT_MOUNTAIN, PAT_PLANK, PAT_DIRTPATH,
    PAT_IMAGE,                  // an image texture (tex): color times the texel at (u, v)
    PAT_COUNT
};
typedef struct {
    char name[32];
    int pat;
    V3 color, color2, color3;   // base and secondary colours (pattern-dependent)
    float rough, metal, ior;    // roughness 0..1, metalness 0..1, index (glass)
    float bump;                 // relief strength
    float scale;                // pattern scale in metres
    V3 emit;                    // emitted radiance (linear)
    float transmit;             // 1: clear dielectric (glass, ice)
    float translucent;          // share of diffuse light passed through (leaves, paper)
    float sheen;                // grazing retro-brightening (velvet, moss, grass)
    float moss;                 // moss/lichen overgrowth on upward faces 0..1
    float wet;                  // darker and glossier near the water line
    float alpha;                // 1: pattern decides cut-outs (leaf cards)
    float detail;               // fine stereo texture added to plain materials
    int tex;                    // PAT_IMAGE: its texture (tex_add)
    // PAT_IMAGE only (imported PBR materials; mat_default sets the indices to -1: none)
    int tex_n, tex_mr, tex_e, tex_ao;   // tangent-space normal, metal-roughness (G rough, B metal), emission, occlusion (R)
    float nscale, ao;           // the normal map's strength (glTF normalTexture.scale) and the occlusion's
    float cutoff;               // alpha: cut below this (0: a half); < 0: alpha is coverage (glTF BLEND), dithered
    float opacity;              // the base colour's own alpha (times the image's)
    int vcolor;                 // times the mesh's vertex colours (vert_color)
} Material;

typedef struct {                // what a material gives at a point
    V3 albedo, emit, n;         // n: shading normal (frame)
    float rough, metal, ior, transmit, translucent, sheen;
} Bsdf;

// ------------------------------------------------------------------------------------------------- scene arrays
enum { OBJ_JOIN = 1, OBJ_NOSHADOW = 2, OBJ_GLASS = 4, OBJ_ALPHA = 8, OBJ_EMITONLY = 16, OBJ_GROUND = 32 };  // ground: casts no shadow (rays leave it upward)
typedef struct {
    char name[48];
    V3 pos;                     // where it stands (world)
    float rot, scale;           // its turn about y and scale (for object-space textures)
    V3 bmin, bmax;              // bounds of its canonical triangles (world)
    int flags, seed;
    int t0, t1;                 // its triangles
    int group;                  // the placed thing it belongs to (director.c shapes each as one), -1: none
} Object;

typedef struct {
    V3 p;                       // canonical position (world)
    float r;                    // radius (metres)
    V3 color;                   // intensity: radiance * pi r^2 scaled (watts-ish)
    float range;                // influence radius (metres)
    int visible;                // a glowing ball is seen
    int group;                  // the placed thing it belongs to, -1: none
} Light;

typedef struct {                // per-vertex data
    V3 p, n;
    float u, v;
} Vert;

typedef struct {
    int W, H;
    float f;                    // focal length (pixels)
    float hrow;                 // the horizon's row (from the top)
    float cam_h;                // eye height (metres)
    float k, z0;                // the copy map: copy n moves x by n k (z - z0)
    float period_px;            // f k: the repeat of infinity, in pixels
    float zmin_fit;             // the nearest depth the fit planned for
    float disp_w, view;         // the picture's width as shown and the eyes' distance from it (metres)
    float ipd;                  // the eyes' spacing (metres)
} Stereo;

typedef struct {
    float level, from, to;      // height of the water, the depth where it begins and where the far shore rises (0: none)
    V3 deep, shallow;           // water colours
    float ripple;               // ripple strength
    int on;
} Water;

typedef struct {
    V3 sun_dir;                 // unit, toward the sun (frame = world directions)
    V3 sun_rad;                 // sun radiance colour (already reduced by the atmosphere)
    float sun_size;             // angular radius (radians)
    float turbidity;            // haze in the sky model
    float stars, clouds, cloud_cover, milky, moon;  // night and weather amounts
    float sky_gain;             // exposure of the sky
    V3 tint;                    // colour shift of the sky
    float glow;                 // horizon glow amount (artistic)
    int night;
    V3 atmo_sun;                // the sun the atmosphere is lit by (below the horizon at night; the light is the moon)
    float atmo_gain;            // brightness of that atmosphere
    float moon_u, moon_e, moon_size;  // where a moon disc sits in each repeat (phase 0..1, elevation rad), its radius
    float sun_disc;             // >0: the sun's disc is drawn in every repeat, this bright
    V3 cloud_col;               // cloud tint
    float cloud_height;         // elevation band where clouds gather (0..1 of the sky)
    // the precomputed sky (sky.c): radiance by elevation and azimuth from the sun
    int lut_ok;
    V3 ambient;                 // average sky irradiance / pi (for fog)
    V3 ground_col;              // ground colour seen below the horizon
} Sky;

typedef struct {
    float density;              // haze extinction per metre at the ground
    float height;               // scale height of the haze (m)
    float mist, mist_h;         // low mist extinction and its height
    V3 color;                   // the haze's albedo tint
    float anisotropy;           // forward scattering (god rays toward the sun)
    float shafts;               // 1: volumetric sun shadows (god rays)
} Fog;

typedef struct {
    float exposure;             // stops
    float punch;                // the tone curve's look: 0 neutral AgX, 1 punchy
    float lamps;                // strength of every made light (lamps, windows, flames): lower at night, where the eye adapts
    float contrast, saturation, warmth, bloom, vignette;
    V3 lift, gain;
    int spp, bounces;
    float clamp_ind;            // indirect light clamp (fireflies)
    // drift: the grade changes across the picture, from copy to copy (left end, right end), and a pool of light
    float drift_ex[2], drift_warm[2], drift_sat[2], drift_spot, drift_spot_w;
    float grain;                // fusion grain where the picture is flat (0: none)
} Look;

// The depth director (director.c): a warp of the canonical scene, used by eye rays only, that moves every point to a
// new depth while keeping its copy coordinate and its picture row.  Light is still computed in the unwarped scene,
// so the picture keeps its look while the depth it holds is redistributed: budget goes where the content is, and every
// placed thing is given the roundness it would have if seen for real.
#define DIR_N 1024
typedef struct {
    int on;                     // the warp is in use
    float alloc;                // 0..1: how far the depth budget follows the content (0: plain perspective)
    float round;                // roundness of things: 1 = as round as seen for real at the viewing distance
    float gmax;                 // most a thing's own relief is multiplied
    float unear;                // u (= 1 - z0 / z) at the nearest depth that must fuse
    float map[DIR_N + 1], inv[DIR_N + 1];   // the global remap of t = (u - unear) / (1 - unear) and its inverse
    int ngroup;
    float *gwpx, *grel;         // per group, for the report: its width and relief (px) before shaping
    const char **gwhy;          // what limited its gain
    float *ganchor, *ggain;     // per group: the remapped u it is shaped about, and its relief gain
    float *gy0, *gyh;           // its foot and height (the gain rises from the foot)
    int *gfloat;                // it floats: the gain is whole everywhere
} Director;

typedef struct {
    Stereo st;
    Director dir;
    // geometry (canonical scene, world coordinates)
    Vert *vert; int nv, cv;
    int *tri; int nt, ct;           // 3 indices per triangle
    uint16_t *tmat; int *tobj; uint8_t *tflag;
    Material *mat; int nmat, cmat;
    Object *obj; int nobj, cobj;
    Light *light; int nlight, clight;
    Water water;
    Sky sky;
    Fog fog;
    Look look;
    int seed;
    void *bvh;                      // st_scene
    float ymin, ymax, zmax;         // the world's slab
} Scene;

extern Scene SC;

// ------------------------------------------------------------------------------------------------ mesh building
// The builder writes into SC.  Assets build in their own frame; the current transform places them.
typedef struct { float m[12]; } Xf;     // affine: rows (r0 | t0), (r1 | t1), (r2 | t2)
Xf xf_identity(void);
Xf xf_trs(V3 t, float roty_, float s);
Xf xf_mul(Xf a, Xf b);
Xf xf_from_basis(V3 o, V3 ax, V3 ay, V3 az);
V3 xf_p(const Xf *x, V3 p);
V3 xf_v(const Xf *x, V3 v);
V3 xf_n(const Xf *x, V3 n);
extern int MB_GROUP;                    // the group objects and lights begun now belong to (-1: none)
void mb_begin_object(const char *name, int flags);
void mb_end_object(void);
void mb_set_xf(Xf x);
Xf mb_get_xf(void);
void mb_material(int m);
int mb_vert(V3 p, V3 n, float u, float v);
void mb_tri(int a, int b, int c);
void mb_quad(int a, int b, int c, int d);
void mb_flags(uint8_t f);               // extra per-triangle flags (sheartrace ST_F_*) for what follows
// shapes (in the current transform)
void mb_box(V3 lo, V3 hi);
void mb_sphere(V3 c, float r, int seg);
void mb_cylinder(V3 a, V3 b, float ra, float rb, int seg, int caps);
void mb_disc(V3 c, V3 n, float r, int seg);
void mb_grid(V3 o, V3 du, V3 dv, int nu, int nv_);       // a flat patch
// a tube along a polyline: radii per point; seg around
void mb_tube(const V3 *pts, const float *rad, int n, int seg, float vscale);
// a closed blob: unit sphere, subdivided, every vertex moved by fn
typedef V3 (*mb_disp_fn)(V3 unit, void *user);
void mb_blob(int subdiv, mb_disp_fn fn, void *user);
int mb_mark(void);                      // current triangle count (to recompute normals of a range)
void mb_smooth_normals(int v0);         // average normals of vertices from v0 on, by their triangles
int mb_vmark(void);

// ---------------------------------------------------------------------------------------------- materials.c
int mat_add(const Material *m);
int mat_find(const char *name);         // a preset by name (created on first use), -1 if unknown
const char *mat_suggest(const char *name);
typedef struct {                // what the renderer knows of a surface point, in the canonical scene
    V3 pc;                      // the canonical point (world metres)
    V3 pl;                      // the same point in its object's own frame
    V3 nc, ngc;                 // shading and geometric normal (canonical)
    float u, v;                 // texture coordinates
    float c;                    // copy coordinate of pc
    int obj, join;              // object, and whether it is joined across the repeat (periodic textures)
    int tri;                    // the triangle (-1: none) and the point's barycentrics on it, for per-vertex data
    float bu, bv;               // (vert_tangent, vert_color) that the material interpolates
} ShadeIn;
void mat_eval(const Material *m, const ShadeIn *in, Bsdf *b);   // b->n: perturbed canonical normal
float mat_alpha(const Material *m, float u, float v, V3 pc);
Material mat_default(void);
// image textures: RGBA8 rows from the top (copied); u runs right and v down the image, wrapping
int tex_add(const unsigned char *rgba8, int w, int h);          // its index, -1 if empty
V3 tex_sample(int t, float u, float v, float *alpha);           // bilinear, sRGB-decoded colour; alpha 0..1
// a view of texture t (the same pixels): uv transform (u' = m0 u + m1 v + m2, v' = m3 u + m4 v + m5; 0: none), wrap
// per axis (0 repeat, 1 clamp, 2 mirror), TEX_LINEAR (data: normals, roughness; not sRGB) and TEX_NEAREST
enum { TEX_LINEAR = 1, TEX_NEAREST = 2 };
int tex_view(int t, const float *uvm, int wrap_u, int wrap_v, int flags);
// per-vertex data of imported meshes, by the scene's vertex index: a tangent (the direction of +u) with the sign of
// the bitangent (+1: cross(n, t) points up the image), and a linear colour
void vert_tangent(int vi, V3 t, float sign);
void vert_color(int vi, V3 c);

// --------------------------------------------------------------------------------------------------- import.c
// A model (.gltf, .glb, .obj) as one object: centred on x/z, its lowest point at base.y, its largest side `size`
// metres (<= 0: the file's own units), its front (+z in the file) toward the viewer, turned by rot_y about y.
// mat_override >= 0: that material for all of it.  Returns its triangles, or -1 with the reason in err.
int import_model(const char *path, V3 base, float size, float rot_y, int mat_override, char *err, int errn);
int model_measure(const char *path, int n, const float *turns, float *w, float *d, float *h);   // extents per turn
// a whole scene file as the world (import.c reads and adds it, world.c stages it)
int world_read(const char *path, int mat_override, char *err, int errn);   // triangles, or -1
int world_ntri(void);
void world_tri(int t, V3 *a, V3 *b, V3 *c);       // model space (the scene's hand)
int world_emit(Xf X, float zclip);                // into the scene, joined across the repeat, cut at z = zclip
typedef struct { int W, H; float f, hrow, cam_h, wedge; } WView;     // the picture, and the wedge one copy shows (px)
#define WORLD_VIEWS 5
typedef struct { V3 eye; float yaw, score, znear, spread; } WorldView;
typedef struct {
    Xf X; V3 eye, size; float yaw, floor, scale;  // eye in model units; yaw (radians) and scale of the placement
    float znear, score, spread, edges, back;      // what the chosen view shows
    int tried, nviews, pick;
    WorldView views[WORLD_VIEWS];                 // the best distinct views, best first (pick: the one used)
} WStage;
// stage a world read by world_read: eye (model units) and yaw (NAN) found if not given; pick: which of the best views
int world_stage(float scale, const V3 *eye_given, float yaw_given, int pick, const WView *v, WStage *out);
const WStage *scene_world(void);         // the loaded scene's world staging, or 0
int scene_show(float *turn_deg, float *w, float *h, float *d, float *zc);   // 1 if the scene shows one thing

// ----------------------------------------------------------------------------------------------------- sky.c
void sky_setup(void);
V3 sky_radiance(V3 d);                  // full sky for a frame direction (no sun disc)
void sky_bake(void);                    // the picture's sky, computed once for the frame (render calls it)
V3 sky_picture(V3 d, float u);          // what a primary ray sees: sky + periodic decor (u: copy phase 0..1)
V3 sun_transmit(float elev);

// -------------------------------------------------------------------------------------------------- render.c
typedef struct {
    float *rgb;     // linear radiance W*H*3
    float *sep;     // separation (px) W*H
    float *can;     // canonical point W*H*3 (for twins)
    float *alb;     // albedo W*H*3 (denoise guide)
    float *nrm;     // normal W*H*3
    int *id;        // object id (-1 sky)
} Frame;
enum { ID_SKY = -2000000000, ID_WATER = -1999999999 };   // Frame.id of sky and water pixels
void scene_init(void);
void scene_finish(void);                 // build the tracer
void render(Frame *fr, int spp, int verbose);

// ---------------------------------------------------------------------------------------------------- post.c
void post_glows(Frame *fr);              // point-like glowing balls, drawn as round spots in every copy
void post_twins(Frame *fr);              // average every point with its copies
void post_grain(const Frame *fr, unsigned char *out8);              // a fine grain, the same in every copy, where the picture is flat
void post_denoise(Frame *fr, int spp);  // edge-aware smoothing of the light (texture kept)
void post_finish(Frame *fr, unsigned char *out8);   // bloom, tone, grade -> sRGB 8 bit
int png_write(const char *path, int w, int h, int chans, const unsigned char *px);
unsigned char *png_read(const char *path, int *w, int *h);   // RGBA8
void depth_png(const char *path, const Frame *fr);
int sep_pfm(const char *path, const Frame *fr);   // the separation map in pixels (float)

// -------------------------------------------------------------------------------------------------- stereo.c
float sep_at(float z);                   // separation (px) of depth z, level camera
float period_m(float z);                 // the repeat width in metres at depth z
float copy_coord(V3 p);
void stereo_fit(float znear, float ratio, float period_frac, float fov_deg, float horizon);

// ------------------------------------------------------------------------------------------------- director.c
void director_plan(void);                 // plan the warp from a quick look at the scene (needs the tracer built)
float dir_zw(int group, float z, float y);    // the depth a point of group at (y, z) is moved to
float dir_zinv(int group, float zw, float row);   // and back, for a point on picture row (y - cam_h) / z
V3 dir_warp(int group, V3 p);             // a canonical point, warped (copy coordinate and picture row kept)
V3 dir_unwarp(int group, V3 p);
int render_probe(float sx, float sy, float *z, int *obj);   // render.c: what an eye ray meets, unwarped (0: sky)

// --------------------------------------------------------------------------------------------------- report
void say(const char *kind, const char *fmt, ...);
void report_open(const char *path);
void report_close(void);
int report_problems(void);
int report_count(void);                 // the lines said so far, for the JSON report
const char *report_kind(int i);
const char *report_text(int i);
const char *mat_preset_name(int i);
#endif
