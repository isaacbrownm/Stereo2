# stereocheck: the machine eye

`stereocheck` looks at a single-image autostereogram, from Stereo2 or any other tool, and does what a viewer's eyes do. It fuses the picture without being told what it holds, recovers the separation at every pixel, and measures how readable the picture is. Its job is verification: an agent that can't free-view a picture can render it, run `stereocheck`, and read the numbers and images to know whether the picture fuses cleanly and where it doesn't.

```
make stereocheck
./stereocheck picture.png                                  # blind: the separation range is found from the picture
./stereocheck picture.png --sep picture_sep.pfm            # also compare with what the engine meant
./stereocheck picture.png --display-mm 520 --json          # comfort on a 520 mm wide screen; JSON on stdout
```

| option | |
|---|---|
| `--sep FILE.pfm` | the intended separation map (`stereomaker` writes `NAME_sep.pfm`). Its range, plus a 5% margin, is searched, and the decoded map is compared with it. |
| `--range A:B` | search separations A..B pixels. If you leave it out, the range comes from `--sep` if given, otherwise from the picture. |
| `--out PREFIX` | output prefix. The default is the picture's path without `.png`. |
| `--display-mm W` | the picture's physical width in mm. Adds the separations in mm and the divergence and depth-span checks. |
| `--view-mm D`, `--eye-mm E` | viewing distance (default 600 mm) and the distance between the eyes (default 63 mm) |
| `--json` | print the JSON report instead of the summary |
| `--quiet` | print nothing |

Exit status: 0 if the picture reads (fusion score 60 or more), 3 if it doesn't, 1 on an error. A script can branch on it.

## How it sees

In a wall-eyed autostereogram, the left eye looks at pixel `x` and the right eye at `x + s` on the same row. `s` is the separation of the point seen there, and a smaller `s` means nearer. So every point has twins at `x - s` and `x + s`.

1. **Size.** A picture wider than 1200 px is area-averaged down to 960 px wide and matched at that size. Flat, unique and "1 px off" then mean the same at any resolution, as they do to a viewer, who takes in the whole picture. A 4K check costs about as much as a 960 px one.
2. **Cost.** For every pixel and every whole separation in the range, the tool measures how unlike `x` and `x + s` are. It combines a 9×7 census of the slightly blurred picture (the pattern of brighter and darker neighbours, which shading, noise and JPEG don't change) with a colour difference that forgives half a pixel of misalignment (Birchfield–Tomasi).
3. **Aggregation.** Semi-global matching runs along 8 directions. A change of 1 px between neighbours costs a little and a jump costs a lot, though less across a colour edge, where depth edges usually are. This is the surface prior that lets the eye fill a weakly textured patch from its surroundings.
4. **Both pairings.** The tool pairs `x` with `x + s`, then pairs `x` with `x - s` by running the same matcher on the mirrored picture. Each winner must be confirmed by the other pairing (the left–right check) before it counts as a match. A parabola through the costs refines the separation to a fraction of a pixel.
5. **Judgement.** Every pixel gets one of the classes below.

## Pixel classes

| class | trouble-map colour | meaning |
|---|---|---|
| **locked** (`coverage`) | the picture, greyed | a unique, confirmed match on real texture: the eye locks here |
| **flat** | blue | the picture has almost no horizontal contrast here (the mean step over 5×5 is under 1.5 grey levels). The eye fills the depth in from the surroundings. It isn't an error, but nothing holds the depth either. |
| **occluded** | teal | no confirmed twin, but the pixel lies beside a depth edge, inside the strip the nearer object hides from one pairing (as wide as the jump in separation). Every stereo picture has these strips, and the eye accepts them (da Vinci stereopsis). |
| **ambiguous** | magenta | a clearly different separation (outside ±2 px, a separate local minimum) matches almost as well as the winner. The eye could lock at either depth: a wallpaper effect. The margin is measured over 5×5, because the eye fuses patches, not pixels. |
| **unmatched** | red | no twin either way, and no depth edge explains it. Damage, rivalry, or twins that don't look alike (noise, view-dependent shading, a pasted patch). |

With `--sep`, two more marks appear, but only on locked pixels where the intended map promises a twin:

| mark | colour | meaning |
|---|---|---|
| wrong depth | yellow | the decoded separation is more than 4 px from the intended one |
| off | orange | 1 to 4 px from the intended one |

Error thresholds are in pixels at the matching size. On a picture matched at reduced size they scale with it: at 1920 px wide, "1 px" means 2 px of the picture. The summary prints the unit.

## Outputs

| file | what to look for |
|---|---|
| `PREFIX_decoded.png` | the depth the eye sees, near bright, in the same convention as the engine's `NAME_depth.png` (and on the same scale when `--sep` is given). Put it beside the intended depth map: shapes that are missing, smeared or merged are what a viewer would miss. |
| `PREFIX_decoded.pfm` | the decoded separation in pixels, as floats in the same PFM layout as `NAME_sep.pfm`. Unmatched pixels are filled from their farther neighbour. |
| `PREFIX_confidence.png` | 0 to 255: margin × texture, and 0 where unmatched. Dark is where the eye has nothing to hold on to. |
| `PREFIX_trouble.png` | the picture, greyed and dimmed, with every problem painted in the colours above. **Start here.** A clean picture is mostly grey, with thin teal strips beside the depth edges. |
| `PREFIX_error.png` | (with `--sep`) decoded minus intended: grey where they agree, red where the eye sees the point nearer, blue where it sees it farther, saturating at 4 px. Black where no match was found. |
| `PREFIX_twins.png` | (with `--sep`) how different each pixel is from the twin the intended map gives it, ×4 as grey. It doesn't depend on the matcher: it shows where the picture itself breaks the stereogram's promise that copies are identical. |
| `PREFIX_check.json` | every number below |

## The numbers

All shares are fractions from 0 to 1.

| key | meaning |
|---|---|
| `range` | `min`, `max`: the separations searched. `source`: `given`, `from the intended map` or `found blind`. `match_scale`: the factor by which the picture was reduced before matching. |
| `coverage`, `flat`, `occluded`, `ambiguous`, `unmatched` | the share of the picture's pixels in each class (they sum to 1) |
| `decoded` | `min`, `p01`, `median`, `p99`, `max` of the decoded separation over the matched pixels (px). `p01`..`p99` is the depth range the picture really shows. |
| `fusion_score`, `verdict` | see below |
| `intended.compared` | the share of pixels compared: the intended map promises a twin (its separation at `x ± s` agrees with `s` within 1.5 px), the pixel is not on one of the map's depth edges (where a pixel blends two depths), and it isn't flat (where the depth is only filled in). Anywhere else, no eye could do better. |
| `intended.monocular` | the share of pixels the intended map gives no twin at all: occluded by design |
| `intended.agree_1px`, `agree_2px` | of the compared pixels, the share decoded within 1 px or 2 px of the intended separation |
| `intended.median_error_px` | the median absolute error over compared pixels that matched |
| `intended.bad_4px` | of the compared pixels, the share matched but more than 4 px off: a wrong depth |
| `intended.confident_bad_4px` | the subset of those that are also locked. The eye would lock at the wrong depth here. This is the worst kind of error. |
| `intended.missed` | of the compared pixels, the share where the map promised a twin that the eye didn't find (unmatched or occluded) |
| `intended.twin_diff`, `twin_bad` | the mean colour difference (grey levels) between each pixel and its intended twin, and the share differing by more than 24 levels. These measure the picture's own binocular consistency, independent of the matcher. On a clean stereogram, `twin_diff` is about 2 (quantisation and dither). |
| `intended.bands` | the same comparison split into the near, middle and far third of the intended separation range |
| `comfort` | (with `--display-mm`) `far_mm`, `near_mm`: the 99th and 1st percentile separations on the display. `diverge_deg`: how far past parallel the eyes must turn to fuse the farthest point (0 if `far_mm` ≤ `eye_mm`). `span_deg`: the vergence range from the nearest point to the farthest. `warn_diverge` is set when the far separation is wider than the eyes, which most people can't hold. `warn_span` is set when the span is over 2° (about 1° is the usual comfort guideline), which is tiring. |
| `trouble_regions` | up to 16 connected patches of 16 px cells (W/60) in which more than 35% of the pixels are ambiguous, unmatched or (with `--sep`) more than 4 px off, largest first. Each has a bounding box (`x0`..`x1`, `y0`..`y1` in picture pixels), its `area` as a share of the picture, its dominant `cause` (`ambiguous`, `unmatched` or `wrong_depth`), and the share of each cause inside it. This is the list to act on. |
| `seconds` | wall time of the whole check |

### Fusion score

A single readability number from 0 to 100:

```
q = locked + 0.7 flat + 0.5 occluded - 2 ambiguous - unmatched - 2 wrong
score = 100 * clamp(q, 0, 1) * comfort
```

- Locked pixels count fully. Flat pixels count 0.7 (they fuse by filling in), and occluded strips count 0.5 (natural, but monocular).
- Ambiguity costs double, because it is what makes a picture hard to lock or makes it lock at the wrong depth.
- `wrong` (only with `--sep`) is `confident_bad_4px × compared`. Those pixels are taken out of `locked` and then charged double.
- `comfort` is 1 unless `--display-mm` is given. It is then `exp(-(diverge_deg / 1.5)²)`, a little past parallel being possible and 1.5° hard, times `exp(-(span_deg - 2) / 2)` when the span is over 2°.

| score | verdict |
|---|---|
| 85 and up | fuses cleanly |
| 70 to 85 | fuses, with weak patches |
| 60 to 70 | hard in places |
| under 60 | does not fuse cleanly (exit status 3) |

## Calibration

These are measured with the five examples at 960×540, draft quality, and with synthetic cases built as exact object arrays, where every pixel's twins are exactly at `x ± s(x)`. The score and `locked` come from runs with `--sep`.

| picture | score | locked | flat | ambiguous | unmatched | within 1 px | > 4 px | twin_diff |
|---|---|---|---|---|---|---|---|---|
| synthetic random dots | 97 | 98.0% | 0% | 0.0% | 0.3% | 98.4% | 0.6% | 2.3 |
| synthetic, flat-coloured objects | 83 | 65% | 34% | 0.0% | 0.3% | 94% | 3.6% | 2.3 |
| synthetic wallpaper (texture repeating every 12 px) | 0 | 58% | 0% | 31% | 3.1% | 68% | 22% | 1.9 |
| golden_bridge | 70 | 71% | 18% | 1.4% | 6.2% | 75% | 3.5% | 3.8 |
| golden_bridge at 1920×1080 | 76 | 69% | 23% | 0.8% | 4.7% | 77% | 2.9% | 2.8 |
| golden_forest | 61 | 70% | 15% | 3.3% | 7.5% | 69% | 5.1% | 5.7 |
| moonlit_lake | 67 | 74% | 14% | 1.1% | 7.2% | 74% | 5.2% | 4.7 |
| night_village | 74 | 81% | 11% | 1.4% | 4.8% | 76% | 3.5% | 4.8 |
| starry_village | 71 | 76% | 14% | 0.9% | 5.4% | 80% | 4.8% | 4.2 |

The broken test is the golden bridge render with three changes: a 200×120 patch pasted from another picture, a 150×120 patch shifted 6 px, and a full-width band shifted 3 px. The trouble map shows the pasted patch as unmatched, along with the strips whose twins it destroyed. With `--sep`, it also shows the shifted patch and its partners as wrong depth. The full-width shift is invisible, as it should be: it moves every copy in those rows together, so the stereo is unchanged.

## Using it from the engine

`src/eye.h` is a small library with no dependency on the engine (`sm.h`). It needs zlib only for reading and writing PNGs, and only in the CLI.

```c
EyeResult r;
float smin, smax;
eye_estimate_range(rgb, W, H, &smin, &smax);          // or take them from the stereo fit, with a margin
eye_decode(rgb, W, H, smin, smax, &r);                // RGB8, rows top to bottom
EyeCompare c; eye_compare(&r, intended_sep, rgb, &c); // optional
double score = eye_score(&r, &c, NULL);
EyeRegion reg[8]; int n = eye_regions(&r, intended_sep, reg, 8);
eye_free(&r);
```

## Limits

- It assumes wall-eyed viewing. A cross-eyed stereogram decodes with its depth inverted, but its readability numbers still hold.
- Separations that differ in the two pairings (a SIRDS-style slanted surface, where the twins on the left and right are not equally far) are reported as the left eye's pairing (`x` with `x + s`).
- A narrow gap between two near objects, hidden from both pairings, can lock onto the edge of the nearer object (foreground fattening). With `--sep` these pixels usually fall outside `compared`.
- Blind range finding takes the dominant cluster of horizontal self-match lags. A picture whose texture itself repeats (wallpaper) can mislead it, so give `--range` for such pictures.
