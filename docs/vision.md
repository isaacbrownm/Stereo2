# Stereo2: the ceiling, and the road to it

This is the plan the engine is built against: what a single-image stereogram can physically be, what the best
work in neighbouring fields does, and the version of Stereo2 one level beyond both. It also says where the engine
stands today and what comes next.

## 1. What physics allows

A wall-eyed single-image stereogram holds one constraint: along every row, the left eye at `x` and the right eye at
`x + s` must see the same colour, where `s` is the separation of that point's depth. Chain the constraint and every
row repeats, with a period that changes with depth. So **every single-image stereogram repeats.** The only
question is *what* repeats:

| family | what repeats | depth and look | limit |
|---|---|---|---|
| hidden image (Magic Eye, random dots, textures) | a pattern unrelated to the scene | depth of anything, look of nothing | the flat picture says nothing; textures cheapen it |
| **object array** (Stereo2) | a whole photoreal world that repeats under a shear | every copy is a true picture; depth and look agree | each thing must fit its repeat; a copy is at most one repeat wide |
| windows / multi-view strips | neighbouring views of any scene | any scene, unchanged | each window has hard edges |

Two physical numbers bound everything:

- **The repeat must be narrower than the eyes are apart** (about 63 mm), as shown. Wider means the eyes must turn
  outward, which few people can do. One repeat is therefore about 6° of the viewer's sight, on any display.
- **The depth budget**: from the near limit (about 0.8 of infinity's separation) to infinity. On a 24" screen that is
  about 12 mm of separation in total, which has to cover the whole scene.

Readability lives inside a few more rules from vision science: the comfort zone (Shibata et al. 2011: about ±1° of
vergence), the disparity-gradient limit (Burt and Julesz 1980: steps steeper than 1 break fusion), and the
tolerance of binocular fusion to small differences between the eyes in light, colour and blur. Within those rules,
an engine can still do far more than any stereogram tool does today.

## 2. The state of the art the engine draws on

- **Stereo cinema and S3D research.** Nonlinear disparity mapping (Lang et al. 2010) spends a scarce depth budget
  where the content is. Perceptual disparity models (Didyk et al. 2011, 2012) say which disparities are seen and
  which are wasted. Cornsweet disparity profiles make a depth step look larger than its budget.
- **Rendering.** Path tracing with physically based materials (the Cycles and Arnold class), AgX tone mapping,
  edge-aware denoising, glTF 2.0 as the interchange format.
- **Machine stereo.** Semi-global matching (Hirschmüller 2008) is a human-like fuser: matching cost, a smoothness
  prior, left-right consistency. Pointed at a stereogram, it is an objective reader.
- **Agents and generative tools.** Text-to-scene authoring, depth estimation and generative textures all need a
  machine-readable loop: say what you want, render, measure, correct.

Nobody has combined these. Stereogram tools ignore perception research, S3D tools have never met a single-image
stereogram, and none of them closes the loop with a machine that fuses the result.

## 3. Stereo2 at its best

1. **Depth is directed, not inherited.** The budget goes to the steps the picture shows, and every thing is as
   round as it would be seen for real. No cardboard.
2. **Every picture is verified by a machine eye.** After each render, a human-like fuser reads the picture blind,
   compares what it sees with what was meant, marks every region that is ambiguous or broken, and gives a fusion
   score. The engine corrects what it can and reports the rest.
3. **Any scene, unchanged.** Any glTF or OBJ, whether a prop, a character or a whole interior, comes in with its
   materials and looks right. Things are staged automatically: turned to read well, set where they fit their
   repeat, lit. Scenes that cannot repeat (a room, a single vista) render as window stereograms: neighbouring views
   of the real, unrepeated scene.
4. **Comfort by construction.** The engine knows the display and the viewing distance. The far separation never
   asks the eyes to diverge, and every millimetre is reported.
5. **The world can change across the picture.** Light, season and time drift from copy to copy, too little between
   neighbours to break fusion, enough across the picture to tell a story. A stereogram that is also a panorama of
   time.
6. **Everything is drivable by an agent.** Scene lines from the command line, a JSON report of the fit, the
   director and every fix, separation maps as floats, and a checker an agent can run on any picture. Nothing needs
   a human to look.
7. **One level beyond:** pictures composed by an agent from a sentence, checked by the machine eye, refined until
   they fuse at a glance; generated textures and assets made to fit the repeat by construction; prints made to the
   millimetre for any wall.

## 4. Where it stands (this pass)

| capability | state |
|---|---|
| Depth director: budget allocation by occlusion steps (EM, proportional fairness) and roundness per thing, as a warp used only by eye rays, so the picture keeps its look | built; on by default; A/B below |
| Physical display model: safe default repeat (58 mm on a 24" screen), millimetres and divergence warnings in the report | built |
| JSON report, `--set`, `--preview`, float separation maps | built |
| Machine eye (`stereocheck`): blind decoding, confidence, ambiguity, a fusion score and trouble maps | built (see docs/check.md) |
| Import: JPEG and the full glTF material set (normal, metal-roughness, emissive, alpha, transmission) | built |
| Self-check: every render fuses its own picture with the machine eye and writes the score into the report | built |
| Fusion grain: a grain fixed to the surfaces where the finished picture is too flat to lock on, the same in every copy | built; on by default; A/B below |
| Twin averaging across one object's copies when their separations agree within half a pixel (water, fine foliage) | built |
| Drift: exposure, warmth and saturation changing across copies, eased to steps that still fuse | built |
| World mode: any scene file used whole and unchanged, staged automatically (where to stand and face), cut into its repeat along surfaces both eyes see the same way | built; Sponza unchanged scores 88–92 |
| `show`: one model in a studio, turned, sized, framed and lit automatically | built; fusion 98–99 on the glTF samples tried |
| Cornsweet depth edges; cross-eyed mode; a machine-readable scene schema; stories told across the copies | next |

### The director, measured

Separation maps of the same scenes rendered with the director off and on (960×540, depth steps measured at every
depth edge of the central repeat, where the picture is unchanged):

| scene | geometric-mean step | steps under 1 px (too small to read) |
|---|---|---|
| golden_bridge | 3.12 → 3.60 px | 10.2% → 7.8% |
| starry_village | 1.95 → 2.18 px | 26.5% → 21.3% |
| night_village | 1.59 → 1.78 px | 18.9% → 15.6% |

The steps are measured at allocation 0.85. The default is 0.75, so the default gains are a little smaller.
Separately, placed things gain relief toward what they would show for real. For example, a birch at 15 m goes from
0.7 to 3.4 px. Each thing is limited so that its outline never passes behind what is seen behind it.

### What the machine eye found, and what it changed

The first blind reads of the examples (golden_bridge 960×540, draft) found two weaknesses. Twins disagreed in water
glitter and fine foliage, and 11–18% of each picture was too flat for anything to lock on. Shaded bark, haze, night
sky and dark water have almost no horizontal steps left after the tone curve.

Two fixes followed:

- Twins of the same object are now also averaged when their separations agree within half a pixel. The share of
  twins averaged went from 75% to 82%, and the twin difference fell from 3.7 to 3.2 grey levels.
- The fusion grain is measured and laid on in the grey levels of the finished picture, and keyed to the point's
  canonical position, so the copies carry the same grain at the right depth.

The fusion grain, measured by the self-check (960×540, draft), off → on:

| scene | fusion score | flat (nothing to lock on) | locked | within 1 px of the depth meant | wrong by over 4 px |
|---|---|---|---|---|---|
| golden_bridge | 76.2 → 79.7 | 18.3% → 2.2% | 73.0% → 88.6% | 78.6% → 81.4% | 2.3% → 2.0% |
| golden_forest | 77.4 → 80.1 | 14.7% → 2.2% | 77.2% → 89.2% | 79.9% → 81.8% | 2.4% → 2.2% |
| moonlit_lake | 75.2 → 79.1 | 11.3% → 0.8% | 80.5% → 91.5% | 77.1% → 81.3% | 3.9% → 3.4% |
| starry_village | 78.0 → 81.0 | 16.6% → 1.4% | 77.3% → 91.9% | 84.8% → 85.9% | 3.9% → 3.4% |
| night_village | 84.0 → 86.7 | 9.3% → 1.4% | 87.2% → 95.0% | 83.4% → 84.8% | 2.6% → 2.2% |

Agreement with the intended depth rises and wrong depths fall. So the grain helps the picture lock where it should,
and does not just lock it somewhere. It reads as a faint film grain, at most about 3 grey levels either way.

### Worlds: the window stereogram, without its broken seams

Window (strip) stereograms show any scene by giving each strip the view from a camera shifted along. Next to each seam,
though, a band up to a fifth of a strip wide has its twin in the wrong view. There, depth is broken, which the
readability rule forbids.

World mode gets the same "any scene" reach from the shear instead. The world is cut along surfaces of constant copy
coordinate, so each copy is a slice of it, and the cut moves with depth exactly as a twin does. Both eyes see the
same cut surfaces, so every pixel has a true twin.

The remaining question is where to stand, and the stager answers it by search. Sponza, unchanged, with nothing but
`look day` and the file:

| view | score | locked | within 1 px of the depth meant |
|---|---|---|---|
| 1 (balustrade, blue curtains, vines) | 88 | 94% | 94% |
| 2 (balustrade, red curtains) | 91 | 96% | 95% |
| 3 (green curtains, the arcade beyond; since the stager became independent of picture size: hanging lamps, red curtains, vines, scoring 87 at 1920x1080 full quality) | 92 | 95% | 93% |
| by hand, facing the lion wall | 96 (91 at 1920x1080 full quality) | 96% | 97% |
| by hand, facing a wall 0.3 m away | 86 | 90% | 81% (the report warns that the view is cramped) |
