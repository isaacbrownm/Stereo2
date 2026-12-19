// eye.h - the machine eye: fuses a single-image autostereogram blind, the way a viewer's eyes do, and says how well
// it reads.  Independent of the engine (no sm.h): it looks only at the picture's pixels, so it checks anyone's
// stereograms as well as ours, and the engine can call it after a render to check itself.
//
// THE MODEL
// In a wall-eyed autostereogram the left eye looks at pixel x and the right eye at x + s on the same row; s is the
// separation of the point seen there (smaller s: nearer).  Every point of the picture therefore has twins at x - s
// and x + s.  eye_decode finds, for every pixel, the separation at which the picture matches itself: a matching cost
// for every candidate separation (census + colour), aggregated along eight directions with a smoothness prior
// (semi-global matching: the visual system also prefers surfaces), checked both ways (x paired with x + s, and with
// x - s), refined to subpixel.  Where two clearly different separations match about equally the eye could lock at
// either depth (ambiguous); where neither twin is found the point has no partner (unmatched: occlusion or damage);
// where the picture has no local texture the depth there is only filled in (flat).  An unmatched pixel beside a
// depth edge, within the width the nearer object hides, is occluded: every stereo picture has those, and the eye
// accepts them (da Vinci stereopsis); one anywhere else is damage.
#ifndef EYE_H
#define EYE_H

enum { EYE_OK, EYE_FLAT, EYE_OCCLUDED, EYE_AMBIGUOUS, EYE_UNMATCHED, EYE_NCLASS };

typedef struct {
    int W, H;
    float smin, smax;           // the separations searched (px)
    float scale;                // the picture was matched at 1/scale of its width (large pictures); the error
                                // thresholds of eye_compare are in units of scale pixels
    float *sep;                 // decoded separation (px) of the point at each pixel; unmatched pixels are filled
                                // from their farther neighbour (what the eye fills an occlusion with)
    float *conf;                // 0..1: textured, unique and confirmed by the other pairing
    float *uniq;                // 0..1: how much better the winning separation is than any clearly different one
    float *tex;                 // 0..1: local horizontal contrast (the only kind that carries separation)
    unsigned char *cls;         // EYE_OK, EYE_FLAT, EYE_OCCLUDED, EYE_AMBIGUOUS, EYE_UNMATCHED
    double share[EYE_NCLASS];   // share of the pixels in each class
    float dec_lo, dec_med, dec_hi;   // decoded separation over the matched pixels: 1st percentile, median, 99th
    float dec_min, dec_max;
    double seconds;
} EyeResult;

// The comparison is made where the intended map itself promises a twin (the separation at x + s or x - s agrees
// with s), away from its depth edges (a pixel there blends two depths) and where the picture is not flat (the depth
// there is only filled in): elsewhere no eye could do better.
typedef struct {
    double compared;            // share of the pixels compared
    double monocular;           // share the intended map gives no twin at all (occluded by design)
    // shares of the compared pixels:
    double agree1, agree2;      // decoded within 1 px / 2 px of the intended separation
    double median_err;          // median |decoded - intended| over the compared pixels the eye matched (px)
    double bad4;                // matched, but more than 4 px off: a wrong depth
    double ok_bad4;             // ... and confidently so (EYE_OK): the eye would lock there at the wrong depth
    double missed;              // the picture promised a twin the eye did not find (unmatched or occluded)
    double twin_diff;           // mean colour difference between each pixel and its intended twin (grey levels)
    double twin_bad;            // share of the pixels with a twin that differ from it by more than 24 levels
    // the same by depth band: intended separation in the near, middle and far third of its range
    double band_share[3], band_agree1[3], band_median[3], band_bad4[3];
    float band_lo[3], band_hi[3];
} EyeCompare;

typedef struct {               // viewing comfort, from the decoded separations and the picture's physical width
    double display_mm, view_mm, eye_mm;
    double far_mm, near_mm;     // separations on the display (mm)
    double diverge_deg;         // how far past parallel the eyes must turn for the farthest point (0: not at all)
    double span_deg;            // the vergence range between the nearest and the farthest point (deg)
    int warn_diverge, warn_span;
} EyeComfort;

// guess the separation range from the picture alone (the dominant self-match lags); 0 if found
int eye_estimate_range(const unsigned char *rgb, int W, int H, float *smin, float *smax);
// fuse an RGB8 picture (rows top to bottom) searching separations smin..smax; 0 on success
int eye_decode(const unsigned char *rgb, int W, int H, float smin, float smax, EyeResult *out);
void eye_free(EyeResult *r);
// compare with the separation the picture was meant to hold (W*H floats, rows top to bottom); with the picture
// (rgb, may be null) also measure how alike the twins it promises really are
void eye_compare(const EyeResult *r, const float *intended, const unsigned char *rgb, EyeCompare *c);
// each pixel's colour difference from its intended twin (grey levels, -1 where the map gives it none)
void eye_twins(const unsigned char *rgb, const float *intended, int W, int H, float *diff);
// viewing comfort for a picture display_mm wide seen from view_mm (eye_mm: the distance between the eyes)
void eye_comfort(const EyeResult *r, double display_mm, double view_mm, double eye_mm, EyeComfort *c);
// where fusion fails: connected patches of cells mostly ambiguous, unmatched or (given the intended map) more than
// 4 px off, largest first; returns how many were written
enum { EYE_WRONG = EYE_NCLASS };
typedef struct { int x0, y0, x1, y1; double area; int cause; double ambiguous, unmatched, wrong; } EyeRegion;
int eye_regions(const EyeResult *r, const float *intended, EyeRegion *out, int max);
// readability 0..100 (docs/check.md): c and k may be null
double eye_score(const EyeResult *r, const EyeCompare *c, const EyeComfort *k);

#endif
