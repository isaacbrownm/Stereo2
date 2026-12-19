// sheartrace.h - a ray tracing core for worlds that repeat under a shear (wall-eyed stereogram worlds).
//
// The world is a canonical scene (triangles and spheres) plus every copy of it under the shear
//        T^n : (X, Y, Z) -> (X + n a Z, Y, Z).
// A ray is traced against the copies it passes through: each copy is the canonical scene seen by the ray mapped
// back by T^-n, a linear map, so distances along the ray stay the same.  The canonical scene is held in a wide
// bounding volume hierarchy (8 children per node, tested together with SIMD), its triangles and spheres in blocks of 8.
//
// Single header, private to the one C file that includes it (after #define SHEARTRACE_IMPLEMENTATION): every function
// is static, so none of them is exported from the library.  The box and triangle tests are written once, over a small
// vector layer with three back ends: AVX2 + FMA (8 lanes), SSE2 or NEON (4 lanes), plain C (1 lane; forced by
// ST_PLAIN_C).
//
// Primitive flags, one byte per primitive (triangles first, then spheres):
//   ST_F_SHADOW  casts shadows: found by ST_SHADOW traces
//   ST_F_GLASS   glass: found by ST_GLASS traces
//   ST_F_ALPHA   alpha-tested: every hit is passed to the filter
//   ST_F_CLIP    clipped to the central repeat: every hit is passed to the filter
//   ST_F_VARY    exists in some copies only: every hit is passed to the filter, which asks st_current_copy()
//   ST_F_IMPL    (spheres) the sphere only bounds an implicit surface: where a ray crosses it, the implicit function
//                is asked for the surface's hit
#ifndef SHEARTRACE_H
#define SHEARTRACE_H

enum { ST_F_SHADOW = 1, ST_F_GLASS = 2, ST_F_ALPHA = 8, ST_F_CLIP = 16, ST_F_VARY = 32, ST_F_IMPL = 64 };
// trace modes: the closest hit of anything / any shadow caster that blocks the ray / the closest glass
enum { ST_CLOSEST = 0, ST_SHADOW = 1, ST_GLASS = 2 };

// t along the ray; (u, v): barycentric on a triangle, 0 on a sphere, the implicit function's on an implicit surface
typedef struct { float t, u, v; int prim, copy; } st_hit;
// A hit with a filtered primitive (ST_F_ALPHA, ST_F_CLIP or ST_F_VARY) is kept only if this returns 0.  o, d: the ray
// mapped into the canonical scene, so o + t d is the point on the canonical primitive.
typedef int (*st_filter_fn)(void *user, int prim, float t, float u, float v, const float o[3], const float d[3]);
// The first hit in (tmin, tmax) of the implicit surface bounded by sphere prim (ST_F_IMPL), for the ray o + t d mapped
// into the canonical scene (d not unit length): return 1 with *t, and u, v (free for the engine, e.g. a normal).
typedef int (*st_implicit_fn)(void *user, int prim, const float o[3], const float d[3], float tmin, float tmax,
                              int mode, float *t, float *u, float *v);

typedef struct st_scene st_scene;

// tv: ntri x 9 floats (v0, v1 - v0, v2 - v0); sph: nsph x 4 (centre, radius); flags: ntri + nsph bytes
static st_scene *st_build(int ntri, const float *tv, int nsph, const float *sph, const unsigned char *flags);
static void st_free(st_scene *s);
static inline int st_nodes(const st_scene *s);
// the world: shear per copy a (= E / D) and the slab [bmin, bmax] the canonical scene fills (y and z are used)
static void st_set_world(st_scene *s, float a, const float bmin[3], const float bmax[3]);
static inline void st_set_copy_extent(st_scene *s, float c);         // how far the canonical scene reaches, in copies
static inline void st_set_filter(st_scene *s, st_filter_fn f, void *user);
static inline void st_set_implicit(st_scene *s, st_implicit_fn f, void *user);

// trace the canonical scene alone (the core test's reference)
static inline int st_trace(const st_scene *s, const float o[3], const float d[3], float tmin, float tmax, int mode,
                           st_hit *h);
// trace the whole sheared world (every copy the ray crosses, nearest first)
static int st_world(const st_scene *s, const float o[3], const float d[3], float tmin, float tmax, int mode, st_hit *h);
// the copy being traced (for filters of primitives that exist in some copies only)
static inline int st_current_copy(void);
#endif  // SHEARTRACE_H

// =====================================================================================================================
#ifdef SHEARTRACE_IMPLEMENTATION
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static __thread int ST_COPY;            // the copy being traced, for st_current_copy()
static __thread int ST_COPY_LIMIT = 1 << 30;   // at most this many copies are tried per ray (sideways rays meet endless rows)

// ------------------------------------------------------------------------------------------------------ vector layer
// stv holds ST_W lanes.  stv_le / stv_lt give one bit per lane.  stv_flip(a, s) is a with its sign flipped where s is
// negative.  stv_msub(a, b, c) = a b - c.  stv_dot is a dot product, stv_dot_size the sum of its terms' sizes (for its
// rounding error).  stv_slab(v, k, plane) is the distance along ray v to planes across axis k.
#define ST_INLINE static inline __attribute__((always_inline))
#if defined(__AVX2__) && defined(__FMA__) && !defined(ST_PLAIN_C)
#include <immintrin.h>
#define ST_W 8
typedef __m256 stv;
ST_INLINE stv stv_set(float x) { return _mm256_set1_ps(x); }
ST_INLINE stv stv_load(const float *p) { return _mm256_load_ps(p); }
ST_INLINE void stv_store(float *p, stv a) { _mm256_storeu_ps(p, a); }
ST_INLINE stv stv_add(stv a, stv b) { return _mm256_add_ps(a, b); }
ST_INLINE stv stv_sub(stv a, stv b) { return _mm256_sub_ps(a, b); }
ST_INLINE stv stv_mul(stv a, stv b) { return _mm256_mul_ps(a, b); }
ST_INLINE stv stv_div(stv a, stv b) { return _mm256_div_ps(a, b); }
ST_INLINE stv stv_min(stv a, stv b) { return _mm256_min_ps(a, b); }
ST_INLINE stv stv_max(stv a, stv b) { return _mm256_max_ps(a, b); }
ST_INLINE stv stv_abs(stv a) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), a); }
ST_INLINE stv stv_flip(stv a, stv s) { return _mm256_xor_ps(a, _mm256_and_ps(s, _mm256_set1_ps(-0.0f))); }
ST_INLINE unsigned stv_le(stv a, stv b) { return (unsigned)_mm256_movemask_ps(_mm256_cmp_ps(a, b, _CMP_LE_OQ)); }
ST_INLINE unsigned stv_lt(stv a, stv b) { return (unsigned)_mm256_movemask_ps(_mm256_cmp_ps(a, b, _CMP_LT_OQ)); }
#define ST_FMA 1

#elif defined(__SSE2__) && !defined(ST_PLAIN_C)
#include <emmintrin.h>
#define ST_W 4
typedef __m128 stv;
ST_INLINE stv stv_set(float x) { return _mm_set1_ps(x); }
ST_INLINE stv stv_load(const float *p) { return _mm_load_ps(p); }
ST_INLINE void stv_store(float *p, stv a) { _mm_storeu_ps(p, a); }
ST_INLINE stv stv_add(stv a, stv b) { return _mm_add_ps(a, b); }
ST_INLINE stv stv_sub(stv a, stv b) { return _mm_sub_ps(a, b); }
ST_INLINE stv stv_mul(stv a, stv b) { return _mm_mul_ps(a, b); }
ST_INLINE stv stv_div(stv a, stv b) { return _mm_div_ps(a, b); }
ST_INLINE stv stv_min(stv a, stv b) { return _mm_min_ps(a, b); }
ST_INLINE stv stv_max(stv a, stv b) { return _mm_max_ps(a, b); }
ST_INLINE stv stv_abs(stv a) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), a); }
ST_INLINE stv stv_flip(stv a, stv s) { return _mm_xor_ps(a, _mm_and_ps(s, _mm_set1_ps(-0.0f))); }
ST_INLINE unsigned stv_le(stv a, stv b) { return (unsigned)_mm_movemask_ps(_mm_cmple_ps(a, b)); }
ST_INLINE unsigned stv_lt(stv a, stv b) { return (unsigned)_mm_movemask_ps(_mm_cmplt_ps(a, b)); }

#elif defined(__aarch64__) && !defined(ST_PLAIN_C)
#include <arm_neon.h>
#define ST_W 4
typedef float32x4_t stv;
ST_INLINE uint32x4_t stv_bits(stv a) { return vreinterpretq_u32_f32(a); }
ST_INLINE unsigned stv_mask(uint32x4_t m) { const uint32x4_t w = {1, 2, 4, 8}; return vaddvq_u32(vandq_u32(m, w)); }
ST_INLINE stv stv_set(float x) { return vdupq_n_f32(x); }
ST_INLINE stv stv_load(const float *p) { return vld1q_f32(p); }
ST_INLINE void stv_store(float *p, stv a) { vst1q_f32(p, a); }
ST_INLINE stv stv_add(stv a, stv b) { return vaddq_f32(a, b); }
ST_INLINE stv stv_sub(stv a, stv b) { return vsubq_f32(a, b); }
ST_INLINE stv stv_mul(stv a, stv b) { return vmulq_f32(a, b); }
ST_INLINE stv stv_div(stv a, stv b) { return vdivq_f32(a, b); }
ST_INLINE stv stv_min(stv a, stv b) { return vminq_f32(a, b); }
ST_INLINE stv stv_max(stv a, stv b) { return vmaxq_f32(a, b); }
ST_INLINE stv stv_abs(stv a) { return vabsq_f32(a); }
ST_INLINE stv stv_flip(stv a, stv s) {
    return vreinterpretq_f32_u32(veorq_u32(stv_bits(a), vandq_u32(stv_bits(s), vdupq_n_u32(0x80000000u))));
}
ST_INLINE unsigned stv_le(stv a, stv b) { return stv_mask(vcleq_f32(a, b)); }
ST_INLINE unsigned stv_lt(stv a, stv b) { return stv_mask(vcltq_f32(a, b)); }

#else
#define ST_W 1
typedef float stv;
ST_INLINE stv stv_set(float x) { return x; }
ST_INLINE stv stv_load(const float *p) { return *p; }
ST_INLINE void stv_store(float *p, stv a) { *p = a; }
ST_INLINE stv stv_add(stv a, stv b) { return a + b; }
ST_INLINE stv stv_sub(stv a, stv b) { return a - b; }
ST_INLINE stv stv_mul(stv a, stv b) { return a * b; }
ST_INLINE stv stv_div(stv a, stv b) { return a / b; }
ST_INLINE stv stv_min(stv a, stv b) { return fminf(a, b); }
ST_INLINE stv stv_max(stv a, stv b) { return fmaxf(a, b); }
ST_INLINE stv stv_abs(stv a) { return fabsf(a); }
ST_INLINE stv stv_flip(stv a, stv s) { return signbit(s) ? -a : a; }
ST_INLINE unsigned stv_le(stv a, stv b) { return a <= b; }
ST_INLINE unsigned stv_lt(stv a, stv b) { return a < b; }
#endif

typedef struct { stv o[3], rd[3], ord[3]; } st_vray;     // a ray's origin, 1 / direction and their product, per lane

#ifdef ST_FMA                           // fused multiply-adds, nested
ST_INLINE stv stv_msub(stv a, stv b, stv c) { return _mm256_fmsub_ps(a, b, c); }
ST_INLINE stv stv_dot(stv ax, stv ay, stv az, stv bx, stv by, stv bz) {
    return _mm256_fmadd_ps(ax, bx, _mm256_fmadd_ps(ay, by, stv_mul(az, bz)));
}
ST_INLINE stv stv_dot_size(stv ax, stv ay, stv az, stv bx, stv by, stv bz) {
    return stv_add(stv_abs(stv_mul(ax, bx)), stv_add(stv_abs(stv_mul(ay, by)), stv_abs(stv_mul(az, bz))));
}
ST_INLINE stv stv_slab(const st_vray *v, int k, const float *plane) {
    return _mm256_fmsub_ps(stv_load(plane), v->rd[k], v->ord[k]);
}
#else                                   // plain products, summed left to right
ST_INLINE stv stv_msub(stv a, stv b, stv c) { return stv_sub(stv_mul(a, b), c); }
ST_INLINE stv stv_dot(stv ax, stv ay, stv az, stv bx, stv by, stv bz) {
    return stv_add(stv_add(stv_mul(ax, bx), stv_mul(ay, by)), stv_mul(az, bz));
}
ST_INLINE stv stv_dot_size(stv ax, stv ay, stv az, stv bx, stv by, stv bz) {
    return stv_add(stv_add(stv_abs(stv_mul(ax, bx)), stv_abs(stv_mul(ay, by))), stv_abs(stv_mul(az, bz)));
}
ST_INLINE stv stv_slab(const st_vray *v, int k, const float *plane) {
    return stv_mul(stv_sub(stv_load(plane), v->o[k]), v->rd[k]);
}
#endif
#define ST_WMASK ((1u << ST_W) - 1)     // the lanes of one vector

// ------------------------------------------------------------------------------------------------------ data layout
#define ST_LEAF 0x80000000u             // a child reference to a block: ST_LEAF | block index
#define ST_EMPTY 0xFFFFFFFFu            // no child

typedef struct {                        // 8 children, boxes as structure of arrays
    float lx[8], hx[8], ly[8], hy[8], lz[8], hz[8];
    uint32_t child[8];                  // inner node index, ST_LEAF | block index, or ST_EMPTY
    uint8_t mask[3];                    // per trace mode: the children holding anything it finds
    uint8_t pad[29];
} st_node;                              // 256 bytes

typedef struct {                        // what a block of 8 primitives holds, lane by lane
    int32_t prim[8];                    // primitive number (st_hit.prim), -1 in unused lanes
    uint8_t mask[3];                    // per trace mode: the lanes it finds
    uint8_t filtered;                   // lanes whose hits are passed to the filter
    uint8_t implicit;                   // (spheres) lanes that bound an implicit surface
    uint8_t pad[27];
} st_lanes;                             // 64 bytes

typedef struct {                        // 8 triangles
    float v0x[8], v0y[8], v0z[8], e1x[8], e1y[8], e1z[8], e2x[8], e2y[8], e2z[8];
    st_lanes l;
} st_tblock;                            // 352 bytes

typedef struct {                        // 8 spheres
    float cx[8], cy[8], cz[8], r[8];
    st_lanes l;
} st_sblock;                            // 192 bytes

typedef struct {                        // a wide tree over the triangles or over the spheres
    st_node *nodes;
    int nnodes;
    st_tblock *tblk;                    // the leaves of a triangle tree
    st_sblock *sblk;                    // the leaves of a sphere tree
    int nblk;
    uint32_t root;
    uint8_t has[3];                     // per trace mode: does the tree hold anything it finds
} st_tree;

struct st_scene {
    st_tree tri, sph;
    unsigned char *flags;               // ntri + nsph, triangles first
    float a, cext, bmin[3], bmax[3];    // shear per copy, reach in copies, the slab the scene fills
    st_filter_fn filter;
    void *fuser;
    st_implicit_fn impl;
    void *iuser;
};

// ------------------------------------------------------------------------------- build: binary tree by binned SAH
// The builder sorts the primitive references themselves (box, with the primitive's number in lo[3]), so every pass
// reads memory in order; the centre of a reference's box stands in for its centroid.
typedef struct { float lo[4], hi[4]; } __attribute__((aligned(16))) st_box;      // 4 wide, so growing is 2 vector ops
typedef struct { st_box box; int left, right; int first, count; } st_bnode;     // binary node: a leaf when count > 0
typedef struct { st_bnode *n; int nn; st_box *ref; } st_btree;

#define ST_BINS 32
#define ST_MAXLEAF 8                    // primitives in a leaf: one SIMD block
// Below this depth only degenerate input remains (centres that coincide): lists are then halved, which ends within
// another 31 levels.  So no tree is deeper than ST_MAXDEPTH, and a traversal stack of 7 entries a level never
// overflows.
#define ST_SAHDEPTH 64
#define ST_MAXDEPTH (ST_SAHDEPTH + 32)
#define ST_GRAN 4                       // the SAH counts leaves in blocks of 4
#define ST_TCOST 0.3f                   // cost of a node visit against a block test

// 64-byte aligned memory (aligned_alloc wants a size that is a multiple of the alignment)
static void *st_alloc64(size_t size) { return aligned_alloc(64, (size + 63) & ~(size_t)63); }
static inline void stb_empty(st_box *b) { for (int k = 0; k < 4; k++) { b->lo[k] = 1e30f; b->hi[k] = -1e30f; } }
static inline void stb_grow(st_box *b, const st_box *c) {
    for (int k = 0; k < 4; k++) {
        b->lo[k] = fminf(b->lo[k], c->lo[k]);
        b->hi[k] = fmaxf(b->hi[k], c->hi[k]);
    }
}
static inline void stb_grow_centre(st_box *cb, const st_box *r) {        // bounds of the box centres (times 2)
    for (int k = 0; k < 4; k++) {
        float c = r->lo[k] + r->hi[k];
        cb->lo[k] = fminf(cb->lo[k], c);
        cb->hi[k] = fmaxf(cb->hi[k], c);
    }
}
static inline float stb_area(const st_box *b) {
    float dx = b->hi[0] - b->lo[0], dy = b->hi[1] - b->lo[1], dz = b->hi[2] - b->lo[2];
    if (dx < 0 || dy < 0 || dz < 0) return 0;
    return dx * dy + dy * dz + dz * dx;
}
static inline int stb_id(const st_box *r) { int i; memcpy(&i, &r->lo[3], 4); return i; }
static inline float stb_blocks(int n) { return (float)((n + ST_GRAN - 1) / ST_GRAN); }
// the bin of a reference's centre along axis a (lo, scale: the centre bounds mapped to the bins)
static inline int stb_bin(const st_box *r, int a, float lo, float scale) {
    int q = (int)((r->lo[a] + r->hi[a] - lo) * scale);
    return q < 0 ? 0 : (q >= ST_BINS ? ST_BINS - 1 : q);
}
static void stb_bounds(const st_box *R, int first, int count, st_box *box, st_box *cb) {
    stb_empty(box);
    stb_empty(cb);
    for (int i = first; i < first + count; i++) {
        stb_grow(box, &R[i]);
        stb_grow_centre(cb, &R[i]);
    }
}
static int stb_new_pair(st_btree *T) {                                   // two children at once
    int i;
    #pragma omp atomic capture
    { i = T->nn; T->nn += 2; }
    return i;
}

// Node ni over references [first, first + count).  box, cb: the bounds of the references and of their centres (the
// parent finds them while partitioning).
static void stb_build_rec(st_btree *T, int ni, int first, int count, int depth, st_box box, st_box cb) {
    st_box *R = T->ref;
    box.lo[3] = box.hi[3] = 0;
    st_bnode nd = {box, -1, -1, first, count};
    if (count <= 2 || (depth > ST_SAHDEPTH && count <= ST_MAXLEAF)) { T->n[ni] = nd; return; }

    // bin the centres along all three axes in one pass
    float sc[3], ext[3];
    for (int a = 0; a < 3; a++) {
        ext[a] = cb.hi[a] - cb.lo[a];
        sc[a] = ext[a] > 1e-12f ? ST_BINS / ext[a] : 0;
    }
    int bc[3][ST_BINS];
    st_box bb[3][ST_BINS];
    memset(bc, 0, sizeof(bc));
    for (int a = 0; a < 3; a++) for (int q = 0; q < ST_BINS; q++) stb_empty(&bb[a][q]);
    for (int i = first; i < first + count; i++) {
        for (int a = 0; a < 3; a++) {
            int q = stb_bin(&R[i], a, cb.lo[a], sc[a]);
            bc[a][q]++;
            stb_grow(&bb[a][q], &R[i]);
        }
    }

    // the cheapest split between bins (sweeps from the left, then from the right)
    float best = 1e30f;
    int bax = -1, bsplit = -1;
    for (int a = 0; a < 3; a++) {
        if (ext[a] <= 1e-12f || depth > ST_SAHDEPTH) continue;
        float la[ST_BINS];
        int lc[ST_BINS], c = 0;
        st_box acc;
        stb_empty(&acc);
        for (int q = 0; q < ST_BINS; q++) {
            c += bc[a][q];
            stb_grow(&acc, &bb[a][q]);
            la[q] = stb_area(&acc);
            lc[q] = c;
        }
        stb_empty(&acc);
        c = 0;
        for (int q = ST_BINS - 1; q > 0; q--) {
            c += bc[a][q];
            stb_grow(&acc, &bb[a][q]);
            if (!c || !lc[q - 1]) continue;
            float cost = la[q - 1] * stb_blocks(lc[q - 1]) + stb_area(&acc) * stb_blocks(c);
            if (cost < best) { best = cost; bax = a; bsplit = q - 1; }
        }
    }
    float leafcost = stb_area(&box) * stb_blocks(count), trav = ST_TCOST * stb_area(&box);
    if (count <= ST_MAXLEAF && (bax < 0 || best + trav >= leafcost)) { T->n[ni] = nd; return; }

    // partition (growing each side's bounds on the way); halve the list where that fails or all centres coincide
    int mid = first;
    st_box lb, lcb, rb, rcb;
    stb_empty(&lb); stb_empty(&lcb); stb_empty(&rb); stb_empty(&rcb);
    if (bax >= 0) {
        int i = first, j = first + count - 1;
        while (i <= j) {
            if (stb_bin(&R[i], bax, cb.lo[bax], sc[bax]) <= bsplit) {
                stb_grow(&lb, &R[i]);
                stb_grow_centre(&lcb, &R[i]);
                i++;
            } else {
                st_box t = R[i]; R[i] = R[j]; R[j] = t;
                stb_grow(&rb, &R[j]);
                stb_grow_centre(&rcb, &R[j]);
                j--;
            }
        }
        mid = i;
    }
    if (bax < 0 || mid == first || mid == first + count) {
        mid = first + count / 2;
        stb_bounds(R, first, mid - first, &lb, &lcb);
        stb_bounds(R, mid, first + count - mid, &rb, &rcb);
    }

    // the children (as parallel tasks while they are large)
    int l = stb_new_pair(T), r = l + 1;
    nd.left = l; nd.right = r; nd.first = -1; nd.count = 0;
    T->n[ni] = nd;
    if (count > 20000) {
        #pragma omp task
        stb_build_rec(T, l, first, mid - first, depth + 1, lb, lcb);
        #pragma omp task
        stb_build_rec(T, r, mid, first + count - mid, depth + 1, rb, rcb);
        #pragma omp taskwait
    } else {
        stb_build_rec(T, l, first, mid - first, depth + 1, lb, lcb);
        stb_build_rec(T, r, mid, first + count - mid, depth + 1, rb, rcb);
    }
}

// --------------------------------------------------------------------- build: collapse into the 8-wide tree
typedef struct {                        // what collapsing one binary tree needs
    st_tree *t;                         // the wide tree, its nodes and blocks allocated
    const st_btree *b;                  // the binary tree and its sorted references
    const float *prims;                 // the primitives: 9 floats a triangle, 4 a sphere
    const unsigned char *flags;         // the flags of primitive 0, 1, ... of this tree
    int prim0;                          // the number (st_hit.prim) of primitive 0: 0, or ntri for the spheres
    int sphere;
} st_collapser;

// lane i holds something with these flags: mark it in the per trace mode masks
static inline void st_add_lane(uint8_t mask[3], int i, int flags) {
    mask[ST_CLOSEST] |= 1 << i;
    if (flags & ST_F_SHADOW) mask[ST_SHADOW] |= 1 << i;
    if (flags & ST_F_GLASS) mask[ST_GLASS] |= 1 << i;
}
static inline void st_put_triangle(st_tblock *k, int i, const float *v) {
    k->v0x[i] = v[0]; k->v0y[i] = v[1]; k->v0z[i] = v[2];
    k->e1x[i] = v[3]; k->e1y[i] = v[4]; k->e1z[i] = v[5];
    k->e2x[i] = v[6]; k->e2y[i] = v[7]; k->e2z[i] = v[8];
}
static inline void st_put_sphere(st_sblock *k, int i, const float *v) {
    k->cx[i] = v[0]; k->cy[i] = v[1]; k->cz[i] = v[2]; k->r[i] = v[3];
}

// a leaf of the binary tree becomes one block; returns its reference and (*flags) the flags it holds
static uint32_t st_make_leaf(const st_collapser *C, const st_bnode *b, uint8_t *flags) {
    const int bi = C->t->nblk++;
    st_tblock *tk = &C->t->tblk[bi];
    st_sblock *sk = &C->t->sblk[bi];
    st_lanes *L;
    if (C->sphere) { memset(sk, 0, sizeof(*sk)); L = &sk->l; }
    else { memset(tk, 0, sizeof(*tk)); L = &tk->l; }
    for (int i = 0; i < 8; i++) L->prim[i] = -1;
    uint8_t all = 0;
    for (int i = 0; i < b->count; i++) {
        int p = stb_id(&C->b->ref[b->first + i]);
        uint8_t f = C->flags[p];
        if (C->sphere) st_put_sphere(sk, i, C->prims + (size_t)p * 4);
        else st_put_triangle(tk, i, C->prims + (size_t)p * 9);
        L->prim[i] = C->prim0 + p;
        st_add_lane(L->mask, i, f);
        if (f & (ST_F_ALPHA | ST_F_CLIP | ST_F_VARY)) L->filtered |= 1 << i;
        if (C->sphere && (f & ST_F_IMPL)) L->implicit |= 1 << i;
        all |= f;
    }
    *flags = all;
    return ST_LEAF | (uint32_t)bi;
}

// The wide node standing for binary node bn: open the largest inner child until there are 8 children (a root that is
// a leaf gets a node with that one child).  Returns its index and (*flags) the flags it holds.
static uint32_t st_collapse(const st_collapser *C, int bn, uint8_t *flags) {
    const st_bnode *B = C->b->n;
    int ch[8], nch = 1;
    ch[0] = bn;
    while (nch < 8) {
        int bi = -1;
        float ba = -1;
        for (int i = 0; i < nch; i++) {
            if (B[ch[i]].count > 0) continue;
            float ar = stb_area(&B[ch[i]].box);
            if (ar > ba) { ba = ar; bi = i; }
        }
        if (bi < 0) break;
        int x = ch[bi];
        ch[bi] = B[x].left;
        ch[nch++] = B[x].right;
    }

    int ni = C->t->nnodes++;
    st_node *n = &C->t->nodes[ni];
    memset(n, 0, sizeof(*n));
    uint8_t all = 0;
    for (int i = 0; i < 8; i++) {
        n->lx[i] = n->ly[i] = n->lz[i] = 1e30f;
        n->hx[i] = n->hy[i] = n->hz[i] = -1e30f;
        n->child[i] = ST_EMPTY;
    }
    for (int i = 0; i < nch; i++) {
        const st_bnode *c = &B[ch[i]];
        uint8_t f;
        n->child[i] = c->count > 0 ? st_make_leaf(C, c, &f) : st_collapse(C, ch[i], &f);
        n->lx[i] = c->box.lo[0]; n->ly[i] = c->box.lo[1]; n->lz[i] = c->box.lo[2];
        n->hx[i] = c->box.hi[0]; n->hy[i] = c->box.hi[1]; n->hz[i] = c->box.hi[2];
        st_add_lane(n->mask, i, f);
        all |= f;
    }
    *flags = all;
    return (uint32_t)ni;
}

// the wide tree over n primitives (their reference boxes in ref)
static void st_build_tree(st_tree *t, int n, st_box *ref, const float *prims, const unsigned char *flags, int prim0,
                          int sphere) {
    memset(t, 0, sizeof(*t));
    t->root = ST_EMPTY;
    if (n <= 0) return;
    st_btree B = {(st_bnode *)malloc(sizeof(st_bnode) * (size_t)(2 * n + 16)), 1, ref};
    st_box box0, cb0;
    stb_bounds(ref, 0, n, &box0, &cb0);
    #pragma omp parallel
    #pragma omp single
    stb_build_rec(&B, 0, 0, n, 0, box0, cb0);

    // one block per binary leaf; every node has two children or more (or is a root with one): fewer nodes than leaves
    int nleaf = 0;
    for (int i = 0; i < B.nn; i++) nleaf += B.n[i].count > 0;
    int maxnodes = nleaf > 1 ? nleaf - 1 : 1;
    t->nodes = (st_node *)st_alloc64(sizeof(st_node) * (size_t)maxnodes);
    if (sphere) t->sblk = (st_sblock *)st_alloc64(sizeof(st_sblock) * (size_t)nleaf);
    else t->tblk = (st_tblock *)st_alloc64(sizeof(st_tblock) * (size_t)nleaf);
    st_collapser C = {t, &B, prims, flags, prim0, sphere};
    uint8_t all;
    t->root = st_collapse(&C, 0, &all);
    for (int m = 0; m < 3; m++) t->has[m] = t->nodes[t->root].mask[m] != 0;
    free(B.n);
}

static st_scene *st_build(int ntri, const float *tv, int nsph, const float *sph, const unsigned char *flags) {
    st_scene *S = (st_scene *)calloc(1, sizeof(st_scene));
    S->flags = (unsigned char *)malloc((size_t)ntri + nsph + 1);
    memcpy(S->flags, flags, (size_t)ntri + nsph);
    st_box *ref = (st_box *)st_alloc64(sizeof(st_box) * (size_t)(ntri + nsph + 1));
    #pragma omp parallel for schedule(static)
    for (int p = 0; p < ntri; p++) {
        const float *t = tv + (size_t)p * 9;
        for (int k = 0; k < 3; k++) {
            float a = t[k], b = t[k] + t[3 + k], c = t[k] + t[6 + k];
            ref[p].lo[k] = fminf(a, fminf(b, c));
            ref[p].hi[k] = fmaxf(a, fmaxf(b, c));
        }
        memcpy(&ref[p].lo[3], &p, 4);
        ref[p].hi[3] = 0;
    }
    st_build_tree(&S->tri, ntri, ref, tv, S->flags, 0, 0);
    for (int p = 0; p < nsph; p++) {
        for (int k = 0; k < 3; k++) {
            ref[p].lo[k] = sph[p * 4 + k] - sph[p * 4 + 3];
            ref[p].hi[k] = sph[p * 4 + k] + sph[p * 4 + 3];
        }
        memcpy(&ref[p].lo[3], &p, 4);
        ref[p].hi[3] = 0;
    }
    st_build_tree(&S->sph, nsph, ref, sph, S->flags + ntri, ntri, 1);
    free(ref);
    return S;                           // how far the scene reaches, in copies, is set by st_set_world
}

static void st_free(st_scene *S) {
    if (!S) return;
    free(S->tri.nodes); free(S->tri.tblk); free(S->sph.nodes); free(S->sph.sblk);
    free(S->flags);
    free(S);
}
static inline int st_nodes(const st_scene *S) { return S->tri.nnodes + S->sph.nnodes; }
static inline void st_set_filter(st_scene *S, st_filter_fn f, void *user) { S->filter = f; S->fuser = user; }
static inline void st_set_implicit(st_scene *S, st_implicit_fn f, void *user) { S->impl = f; S->iuser = user; }
static inline void st_set_copy_extent(st_scene *S, float c) { S->cext = c; }

// how far (in copies) the primitives that are not clipped to their repeat reach: max |X| / (a Z) over their points
static float st_reach(const st_scene *S) {
    float ce = 0;
    for (int b = 0; b < S->tri.nblk; b++) {
        const st_tblock *k = &S->tri.tblk[b];
        for (int i = 0; i < 8; i++) {
            if (!(k->l.mask[ST_CLOSEST] >> i & 1) || (S->flags[k->l.prim[i]] & ST_F_CLIP)) continue;
            float px[3] = {k->v0x[i], k->v0x[i] + k->e1x[i], k->v0x[i] + k->e2x[i]};
            float pz[3] = {k->v0z[i], k->v0z[i] + k->e1z[i], k->v0z[i] + k->e2z[i]};
            for (int q = 0; q < 3; q++) {
                float c = fabsf(px[q] / (S->a * fmaxf(pz[q], 0.02f)));
                if (c > ce) ce = c;
            }
        }
    }
    float cs = 0;
    for (int b = 0; b < S->sph.nblk; b++) {
        const st_sblock *k = &S->sph.sblk[b];
        for (int i = 0; i < 8; i++) {
            if (!(k->l.mask[ST_CLOSEST] >> i & 1) || (S->flags[k->l.prim[i]] & ST_F_CLIP)) continue;
            float zmin = fmaxf(k->cz[i] - k->r[i], 0.02f), zmax = fmaxf(k->cz[i] + k->r[i], 0.02f);
            float x0 = k->cx[i] - k->r[i], x1 = k->cx[i] + k->r[i];
            float c1 = fmaxf(fabsf(x0 / (S->a * zmin)), fabsf(x1 / (S->a * zmin)));
            float c2 = fmaxf(fabsf(x0 / (S->a * zmax)), fabsf(x1 / (S->a * zmax)));
            cs = fmaxf(cs, fmaxf(c1, c2));
        }
    }
    return fmaxf(0.5f, fmaxf(ce, cs));
}
static void st_set_world(st_scene *S, float a, const float bmin[3], const float bmax[3]) {
    S->a = a;
    for (int k = 0; k < 3; k++) { S->bmin[k] = bmin[k]; S->bmax[k] = bmax[k]; }
    S->cext = st_reach(S) + 0.02f;
}

// ---------------------------------------------------------------------------------------------------------- traverse
// A ray as the tree sees it.  nx, ny, nz: offsets (in floats, within a node) of the near plane of each slab; the far
// plane is 8 floats away.
typedef struct { float o[3], d[3], rd[3]; int nx, ny, nz; } st_ray;
static inline float st_inv(float x) { return fabsf(x) > 1e-25f ? 1.0f / x : (x >= 0 ? 1e25f : -1e25f); }
static inline void st_ray_set(st_ray *r, const float o[3], const float d[3], const float rd[3]) {
    for (int k = 0; k < 3; k++) { r->o[k] = o[k]; r->d[k] = d[k]; r->rd[k] = rd[k]; }
    r->nx = rd[0] >= 0 ? 0 : 8;
    r->ny = rd[1] >= 0 ? 16 : 24;
    r->nz = rd[2] >= 0 ? 32 : 40;
}

// 8 triangles at once (Moller-Trumbore).  Returns a lane mask of hits in (tmin, tmax); t, u, v per lane.  The test is
// made on the unnormalised quantities (u det, v det, t det), so the division is paid only when a lane hits, and not
// at all for a shadow ray (need_tuv = 0) unless a hit has to be filtered.
// Watertight in practice: each edge test allows the rounding error of the sums it is made of (a few float ulps of the
// sum of the terms' sizes), so a ray through an edge two triangles share hits at least one of them instead of slipping
// between both (which showed as pinholes along mesh edges, worst for small triangles far from the eye).
#define ST_EDGE_TOL 2.4e-6f
ST_INLINE unsigned st_tri8(const st_tblock *k, const st_ray *r, float tmin, float tmax, unsigned lanes, float *T,
                           float *U, float *V, int need_tuv) {
    const stv dx = stv_set(r->d[0]), dy = stv_set(r->d[1]), dz = stv_set(r->d[2]);
    const stv ox = stv_set(r->o[0]), oy = stv_set(r->o[1]), oz = stv_set(r->o[2]);
    const stv zero = stv_set(0.0f), tol = stv_set(ST_EDGE_TOL);
    stv vt[8 / ST_W], vu[8 / ST_W], vv[8 / ST_W], vdet[8 / ST_W];      // t det, u det, v det, |det|
    unsigned m = 0;
    for (int i = 0; i < 8; i += ST_W) {
        const int c = i / ST_W;
        if (ST_W < 8 && !(lanes >> i & ST_WMASK)) {   // 4 or 1 lanes: skip empty ones (8 at a leaf never are)
            vdet[c] = stv_set(1.0f);
            vt[c] = vu[c] = vv[c] = zero;
            continue;
        }
        const stv e1x = stv_load(k->e1x + i), e1y = stv_load(k->e1y + i), e1z = stv_load(k->e1z + i);
        const stv e2x = stv_load(k->e2x + i), e2y = stv_load(k->e2y + i), e2z = stv_load(k->e2z + i);
        const stv px = stv_msub(dy, e2z, stv_mul(dz, e2y));
        const stv py = stv_msub(dz, e2x, stv_mul(dx, e2z));
        const stv pz = stv_msub(dx, e2y, stv_mul(dy, e2x));
        const stv det = stv_dot(e1x, e1y, e1z, px, py, pz), ad = stv_abs(det);
        const stv tx = stv_sub(ox, stv_load(k->v0x + i));
        const stv ty = stv_sub(oy, stv_load(k->v0y + i));
        const stv tz = stv_sub(oz, stv_load(k->v0z + i));
        const stv u = stv_flip(stv_dot(tx, ty, tz, px, py, pz), det);
        const stv qx = stv_msub(ty, e1z, stv_mul(tz, e1y));
        const stv qy = stv_msub(tz, e1x, stv_mul(tx, e1z));
        const stv qz = stv_msub(tx, e1y, stv_mul(ty, e1x));
        const stv v = stv_flip(stv_dot(dx, dy, dz, qx, qy, qz), det);
        const stv t = stv_flip(stv_dot(e2x, e2y, e2z, qx, qy, qz), det);
        const stv eu = stv_mul(tol, stv_dot_size(tx, ty, tz, px, py, pz));
        const stv ev = stv_mul(tol, stv_dot_size(dx, dy, dz, qx, qy, qz));
        unsigned ok = stv_le(stv_set(1e-20f), ad);
        ok &= stv_le(zero, stv_add(u, eu));
        ok &= stv_le(zero, stv_add(v, ev));
        ok &= stv_le(stv_add(u, v), stv_add(ad, stv_add(eu, ev)));
        ok &= stv_lt(stv_mul(stv_set(tmin), ad), t);
        ok &= stv_lt(t, stv_mul(stv_set(tmax), ad));
        m |= ok << i;
        vt[c] = t; vu[c] = u; vv[c] = v; vdet[c] = ad;
    }
    m &= lanes;
    if (m && (need_tuv || (k->l.filtered & m))) {
        for (int i = 0; i < 8; i += ST_W) {
            const int c = i / ST_W;
            const stv inv = stv_div(stv_set(1.0f), vdet[c]);
            stv_store(T + i, stv_mul(vt[c], inv));
            stv_store(U + i, stv_mul(vu[c], inv));
            stv_store(V + i, stv_mul(vv[c], inv));
        }
    }
    return m;
}

// 8 spheres at once: the nearer crossing in (tmin, tmax), else the farther one
static inline unsigned st_sph8(const st_sblock *k, const st_ray *r, float tmin, float tmax, unsigned lanes, float *T) {
    unsigned m = 0;
    float a = r->d[0] * r->d[0] + r->d[1] * r->d[1] + r->d[2] * r->d[2];
    for (int i = 0; i < 8; i++) {
        if (!(lanes >> i & 1)) continue;
        float oc[3] = {r->o[0] - k->cx[i], r->o[1] - k->cy[i], r->o[2] - k->cz[i]};
        float b = oc[0] * r->d[0] + oc[1] * r->d[1] + oc[2] * r->d[2];
        float c = oc[0] * oc[0] + oc[1] * oc[1] + oc[2] * oc[2] - k->r[i] * k->r[i];
        float disc = b * b - a * c;
        if (disc < 0) continue;
        float sq = sqrtf(disc), t0 = (-b - sq) / a, t1 = (-b + sq) / a;
        if (t0 > tmin && t0 < tmax) { T[i] = t0; m |= 1u << i; }
        else if (t1 > tmin && t1 < tmax) { T[i] = t1; m |= 1u << i; }
    }
    return m;
}

// the lane of m with the smallest T
static inline int st_nearest(unsigned m, const float *T) {
    int best = __builtin_ctz(m);
    for (unsigned rest = m & (m - 1); rest; rest &= rest - 1) {
        int j = __builtin_ctz(rest);
        if (T[j] < T[best]) best = j;
    }
    return best;
}
// does the filter throw away this hit on lane i
static inline int st_rejected(const st_scene *S, const st_lanes *L, int i, float t, float u, float v, const st_ray *r) {
    return (L->filtered >> i & 1) && S->filter && S->filter(S->fuser, L->prim[i], t, u, v, r->o, r->d);
}
static inline void st_record(st_hit *h, float *best, float t, float u, float v, int prim) {
    *best = t; h->t = t; h->u = u; h->v = v; h->prim = prim;
}
// the nearest hit among lanes m (t, u, v per lane) that the filter keeps; 0 if there is none
static inline int st_take_nearest(const st_scene *S, const st_lanes *L, const st_ray *r, unsigned m, const float *T,
                                  const float *U, const float *V, float *best, st_hit *h) {
    while (m) {
        int i = st_nearest(m, T);
        if (!st_rejected(S, L, i, T[i], U[i], V[i], r)) { st_record(h, best, T[i], U[i], V[i], L->prim[i]); return 1; }
        m &= ~(1u << i);
    }
    return 0;
}

// The closest hit in a tree nearer than *best (which it lowers), or (ST_SHADOW) any blocking hit.
ST_INLINE int st_trace_tree(const st_scene *S, const st_tree *t, int sphere, const st_ray *r, float tmin, float *best,
                            const int mode, st_hit *h) {
    static const float zeros[8];
    if (t->root == ST_EMPTY || !t->has[mode]) return 0;
    struct { uint32_t ref; float t; } stack[7 * ST_MAXDEPTH + 1];
    int sp = 0, found = 0;
    uint32_t ref = t->root;
    st_vray v;
    for (int k = 0; k < 3; k++) {
        v.o[k] = stv_set(r->o[k]);
        v.rd[k] = stv_set(r->rd[k]);
        v.ord[k] = stv_set(r->o[k] * r->rd[k]);
    }
    const stv vtmin = stv_set(tmin);
    const int fx = r->nx ^ 8, fy = r->ny ^ 8, fz = r->nz ^ 8;
    for (;;) {
        if (!(ref & ST_LEAF)) {
            // the children's boxes: entry distance (near) and whether the ray crosses them before *best
            const st_node *n = &t->nodes[ref];
            const float *b = (const float *)n;
            const stv vbest = stv_set(*best);
            stv near[8 / ST_W];
            unsigned mask = 0;
            for (int i = 0; i < 8; i += ST_W) {
                const stv tnx = stv_slab(&v, 0, b + r->nx + i), tfx = stv_slab(&v, 0, b + fx + i);
                const stv tny = stv_slab(&v, 1, b + r->ny + i), tfy = stv_slab(&v, 1, b + fy + i);
                const stv tnz = stv_slab(&v, 2, b + r->nz + i), tfz = stv_slab(&v, 2, b + fz + i);
                const stv tn = stv_max(stv_max(tnx, tny), stv_max(tnz, vtmin));
                const stv tf = stv_min(stv_min(tfx, tfy), stv_min(tfz, vbest));
                near[i / ST_W] = tn;
                mask |= stv_le(tn, tf) << i;
            }
            mask &= n->mask[mode];
            if (!mask) goto pop;
            if (!(mask & (mask - 1))) { ref = n->child[__builtin_ctz(mask)]; continue; }
            if (mode == ST_SHADOW) {                // any blocker will do: no ordering, push all but one
                ref = n->child[__builtin_ctz(mask)];
                for (mask &= mask - 1; mask; mask &= mask - 1) {
                    stack[sp].ref = n->child[__builtin_ctz(mask)];
                    stack[sp].t = -1e30f;
                    sp++;
                }
                continue;
            }
            // nearest first: push the others farthest first
            float tn[8];
            for (int i = 0; i < 8; i += ST_W) stv_store(tn + i, near[i / ST_W]);
            uint32_t cr[8];
            float ct[8];
            int c = 0;
            for (; mask; mask &= mask - 1) {
                int j = __builtin_ctz(mask), q = c++;
                while (q > 0 && ct[q - 1] < tn[j]) { ct[q] = ct[q - 1]; cr[q] = cr[q - 1]; q--; }
                ct[q] = tn[j];
                cr[q] = n->child[j];
            }
            for (int q = 0; q < c - 1; q++) { stack[sp].ref = cr[q]; stack[sp].t = ct[q]; sp++; }
            ref = cr[c - 1];
            continue;
        }

        float T[8], U[8], V[8];
        if (!sphere) {
            const st_tblock *k = &t->tblk[ref & ~ST_LEAF];
            unsigned m = st_tri8(k, r, tmin, *best, k->l.mask[mode], T, U, V, mode != ST_SHADOW);
            if (m && mode == ST_SHADOW && !(k->l.filtered & m)) {         // any unfiltered hit blocks the ray
                h->t = 0; h->u = h->v = 0; h->prim = k->l.prim[__builtin_ctz(m)];
                return 1;
            }
            if (st_take_nearest(S, &k->l, r, m, T, U, V, best, h)) {
                found = 1;
                if (mode == ST_SHADOW) return 1;
            }
        } else {
            const st_sblock *k = &t->sblk[ref & ~ST_LEAF];
            unsigned mi = S->impl ? k->l.mask[mode] & k->l.implicit : 0;
            for (; mi; mi &= mi - 1) {                  // implicit surfaces inside their bounding spheres
                int i = __builtin_ctz(mi);
                float ti, ui, vi;
                if (!S->impl(S->iuser, k->l.prim[i], r->o, r->d, tmin, *best, mode, &ti, &ui, &vi)) continue;
                if (st_rejected(S, &k->l, i, ti, ui, vi, r)) continue;
                st_record(h, best, ti, ui, vi, k->l.prim[i]);
                found = 1;
                if (mode == ST_SHADOW) return 1;
            }
            unsigned m = st_sph8(k, r, tmin, *best, k->l.mask[mode] & ~k->l.implicit, T);
            if (st_take_nearest(S, &k->l, r, m, T, zeros, zeros, best, h)) {
                found = 1;
                if (mode == ST_SHADOW) return 1;
            }
        }
    pop:
        for (;;) {
            if (!sp) return found;
            sp--;
            if (stack[sp].t <= *best) { ref = stack[sp].ref; break; }
        }
    }
}

// both trees (ST_SHADOW: stops at the first blocker)
ST_INLINE int st_trace_scene(const st_scene *S, const st_ray *r, float tmin, float *best, const int mode, st_hit *h) {
    int f = st_trace_tree(S, &S->tri, 0, r, tmin, best, mode, h);
    if (f && mode == ST_SHADOW) return 1;
    return st_trace_tree(S, &S->sph, 1, r, tmin, best, mode, h) | f;
}

static inline int st_current_copy(void) { return ST_COPY; }

// a ray already in the canonical scene, traced as copy n
static int st_trace_as(const st_scene *S, int n, const float o[3], const float d[3], float tmin, float tmax, int mode,
                       st_hit *h) {
    h->copy = n;
    const float rd[3] = {st_inv(d[0]), st_inv(d[1]), st_inv(d[2])};
    st_ray r;
    st_ray_set(&r, o, d, rd);
    ST_COPY = n;
    float best = tmax;
    return st_trace_scene(S, &r, tmin, &best, mode, h);
}

static inline int st_trace(const st_scene *S, const float o[3], const float d[3], float tmin, float tmax, int mode,
                           st_hit *h) {
    return st_trace_as(S, 0, o, d, tmin, tmax, mode, h);
}

// ------------------------------------------------------------------------------------------------------------- world
// A guard against a degenerate slab (one reaching Z = 0, where the copy coordinate runs off to infinity): no real ray
// crosses this many copies.  Within it every copy a ray crosses is traced.
#define ST_MAX_COPIES 100000

// Every copy the ray crosses, nearest first.  The copy coordinate c = X / (a Z) is monotonic along the ray where Z > 0,
// so the copies come in order of their number.
ST_INLINE int st_world_mode(const st_scene *S, const float o[3], const float d[3], float tmin, float best,
                            const int mode, st_hit *h) {
    // the part of the ray inside the slab the scene fills (y and z)
    const float rd1 = st_inv(d[1]), rd2 = st_inv(d[2]);
    float t0 = tmin, t1 = best;
    if (fabsf(d[1]) > 1e-20f) {
        float a = (S->bmin[1] - o[1]) * rd1, b = (S->bmax[1] - o[1]) * rd1;
        t0 = fmaxf(t0, fminf(a, b));
        t1 = fminf(t1, fmaxf(a, b));
    } else if (o[1] < S->bmin[1] || o[1] > S->bmax[1]) return 0;
    if (fabsf(d[2]) > 1e-20f) {
        float a = (S->bmin[2] - o[2]) * rd2, b = (S->bmax[2] - o[2]) * rd2;
        t0 = fmaxf(t0, fminf(a, b));
        t1 = fminf(t1, fmaxf(a, b));
    } else if (o[2] < S->bmin[2] || o[2] > S->bmax[2]) return 0;
    if (t0 >= t1) return 0;

    // the copy coordinates it passes, widened by the scene's reach CE either side
    const float A = S->a, CE = S->cext;
    float za = o[2] + d[2] * t0, zb = o[2] + d[2] * t1;
    float ca = (o[0] + d[0] * t0) / (A * za), cb = (o[0] + d[0] * t1) / (A * zb);
    int up = ca <= cb;
    float cmin = up ? ca : cb, cmax = up ? cb : ca;
    if (!(cmax - cmin + 2 * CE < ST_MAX_COPIES)) {
        // a ray running almost along the picture crosses more copies than can be tried: the ones nearest its start
        // (where it meets a wall a few copies along, it must still meet it)
        if (!(fabsf(ca) < 1e7f)) return 0;                         // (also catches a NaN)
        float span = ST_MAX_COPIES - 2 * CE - 2;
        cmin = up ? ca : ca - span;
        cmax = up ? ca + span : ca;
    }
    int nlo = (int)floorf(cmin - CE), nhi = (int)ceilf(cmax + CE);

    // Each copy in turn, until one starts beyond the nearest hit: its stretch of the ray (t at copy coordinate c is
    // (c al - o.x) / (d.x - c ga)), widened a little so that rounding cannot open a gap between neighbours, then the
    // ray mapped back by T^-n, traced over that stretch.
    const float al = A * o[2], ga = A * d[2];
    int found = 0;
    int tried = 0;
    for (int k = 0; k <= nhi - nlo; k++) {
        int n = up ? nlo + k : nhi - k;
        float clo = fmaxf(cmin, n - CE), chi = fminf(cmax, n + CE);
        if (clo > chi) continue;
        // On a ray whose line meets the apex line X = Z = 0, c is the same everywhere and the formula is 0 / 0: such a
        // ray (or one close to it, where rounding makes the formula unreliable) lies whole in every copy it reaches.
        float lo = t0, hi = t1, dl = d[0] - clo * ga, dh = d[0] - chi * ga;
        float eps = 1e-5f * (fabsf(d[0]) + fabsf(ga) * (fabsf(clo) + fabsf(chi)));
        if (cmax - cmin > 1e-5f * (1 + fabsf(cmin)) && fabsf(dl) > eps && fabsf(dh) > eps) {
            float ta = (clo * al - o[0]) / dl, tb = (chi * al - o[0]) / dh;
            lo = fmaxf(t0, fminf(ta, tb));
            hi = fminf(t1, fmaxf(ta, tb));
        }
        float mg = 2e-3f * (hi - lo) + 1e-3f * (fabsf(lo) + 1);
        float tl = fmaxf(t0, lo - mg), th = fminf(t1, hi + mg);
        if (tl >= best) break;
        if (++tried > ST_COPY_LIMIT) break;

        const float oc[3] = {o[0] - (float)n * al, o[1], o[2]}, dc[3] = {d[0] - (float)n * ga, d[1], d[2]};
        const float rdc[3] = {st_inv(dc[0]), rd1, rd2};
        st_ray r;
        st_ray_set(&r, oc, dc, rdc);
        ST_COPY = n;
        float ts = fmaxf(tmin, tl), b = fminf(best, th);
        st_hit hh;
        if (!st_trace_scene(S, &r, ts, &b, mode, &hh)) continue;
        *h = hh;
        h->copy = n;
        if (mode == ST_SHADOW) return 1;
        best = b;
        found = 1;
    }
    return found;
}

static int st_world(const st_scene *S, const float o[3], const float d[3], float tmin, float tmax, int mode,
                    st_hit *h) {
    switch (mode) {                     // one copy of the loop for each mode
    case ST_SHADOW: return st_world_mode(S, o, d, tmin, tmax, ST_SHADOW, h);
    case ST_GLASS: return st_world_mode(S, o, d, tmin, tmax, ST_GLASS, h);
    default: return st_world_mode(S, o, d, tmin, tmax, ST_CLOSEST, h);
    }
}
#endif  // SHEARTRACE_IMPLEMENTATION
