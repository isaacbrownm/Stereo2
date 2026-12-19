# The scene language

A scene is a plain text file (`.sm`). Each line names one thing, followed by `key=value` settings:

```
# a comment
look golden
camera height=2 fov=55
tree species=oak at=0,14 height=10
grass from=4 to=30
```

- **Order** matters only for things that stand on each other. Settings (`picture`, `quality`, `camera`, `stereo`, `look`, `water`, and the terrain keys of `ground`) are read before anything is placed, whatever line they are on.
- **Units.** Numbers are metres unless you add a unit: `30cm`, `5mm`, `2km`, `50%`, or a fraction such as `1/8`.
- **Positions.** `at=x,z` stands a thing on the ground. `x` is metres right of centre and `z` is metres ahead of the camera. Use `at=x,y,z` to place it at a height.
- **Colours** can be written as `#ffcc88`, as linear `r,g,b` (`1,0.6,0.3`), or by name: white, black, grey, red, crimson, orange, amber, yellow, gold, lime, green, olive, teal, cyan, sky, blue, navy, purple, violet, pink, magenta, brown, tan, cream, ivory, silver, copper, bronze, warm, cool, candle, moon, firefly.
- **Mistakes never stop a render.** A misspelt word, key or material is reported with a suggestion ("did you mean …") and left out. Everything the engine changed for you is listed in `NAME_report.txt`.

## How an object array works

The picture is one repeat of the world, copied side by side. Each copy is shifted by an amount that grows with distance, so your eyes fuse neighbouring copies into depth. The repeat is narrow near the camera and wide far away. The engine reports it:

```
note  a repeat is 0.62 m wide at 5 m, 2.31 m at 15 m and 8.0 m at 50 m
```

**Rule of thumb:** keep each thing narrower than the repeat at its depth. If you don't, the engine shrinks it to 90% of the repeat (trees and bushes to 110%, since a canopy may touch its neighbours) and tells you. Add `fit=keep` to stop that.

You don't need to repeat anything yourself: `x` runs over a single repeat. To have several of a thing in each repeat, use `count=` (spaced evenly) or a scatter word.

## Settings

| word | keys | what it does |
|---|---|---|
| `picture W H` | `width=`, `height=` | picture size in pixels (default 1920 1080) |
| `quality Q` | `draft`, `good`, `best` or a number | samples per pixel: 8, 32, 128 |
| `camera` | `height=` (1.6), `fov=` (50°), `horizon=` (0.42 of the way down) | the eye |
| `stereo` | `period=` (the widest that stays under the eyes' spacing on the display, at most 1/7.5 of the width), `depth=` (0.8), `near=`, `allocate=` (0.75), `round=` (1), `round_max=` (5), `director=off` | the repeat at infinity; the near/far separation ratio (smaller = deeper); the nearest depth that must fuse (default: where the ground leaves the bottom edge, or the nearest thing); the depth director (below) |
| `display` | `width=` (53cm), `diagonal=` (e.g. `27in`, a 16:9 screen the picture fills), `distance=` (60cm), `eyes=` (63mm) | where the picture will be seen. The repeat at infinity is kept 8% under the eyes' spacing there, so the eyes never have to turn outward; the report gives every separation in millimetres. |
| `drift` | `exposure=a,b` (stops), `warmth=a,b`, `saturation=a,b`, `spot=` (stops), `spot_width=` (copies) | the grade changes across the picture, from its left end (a) to its right (b), and a pool of light on the middle copies. Neighbouring copies stay close enough to fuse (at most a quarter stop, 0.15 of warmth, 12% of saturation apart); a larger change is eased and reported. |
| `look NAME` | `day`, `golden`, `sunset`, `dusk`, `night`, `mist`, `storybook` | a complete light, sky, fog and grade. Later lines adjust it. |
| `sun` | `azimuth=` (° from straight ahead, clockwise), `elevation=` (°), `strength=`, `color=` | the sun (the moon at night). An azimuth of 180 puts it behind the scene, facing you. |
| `sky` | `clouds=`, `cover=`, `cloud_band=`, `cloud_color=`, `stars=`, `milky=`, `moon=`, `moon_at=u,elevation`, `moon_size=` (°), `sun_disc=`, `glow=`, `haze=` (turbidity), `tint=` | the sky dome and its volumetric clouds |
| `fog` / `air` | `haze=` (per mille per metre), `height=`, `mist=` (%), `mist_height=`, `shafts=`, `glow=`, `color=` | aerial perspective, ground mist and god rays |
| `grade` | `exposure=` (stops), `contrast=`, `saturation=`, `warmth=`, `bloom=`, `punch=`, `lamps=`, `lift=`, `gain=`, `grain=` | the camera's response. `lamps` scales every emitter, such as windows, lanterns and fireflies. `grain` (default 1, 0 for none) is the fusion grain: where the finished picture is too flat for the eyes to lock on (smooth bark in shade, haze, a clear sky, a plain model), a fine grain of about 3 grey levels is laid on, fixed to the surface so every copy carries the same grain at the same depth. It lifts the share of the picture that fuses from about 75% to about 90% on the examples. |
| `exposure N` | | the same as `grade exposure=N` |

## Land and water

| word | keys | what it does |
|---|---|---|
| `ground [material]` | `from=`, `to=`, `hills=`, `bumps=`, `hill_size=`, `terrace=z,h`, `material=`, `color=` | the land. `terrace=8,1.2` raises the ground by 1.2 m beyond 8 m, giving houses and walls a stage. Use `ground none` for no land. |
| `water` | `level=` (−0.3), `from=` (shore), `to=` (far shore), `ripples=`, `color=` | a lake or river. The land slopes into it. With `to=` it rises again beyond. |
| `hills` / `mountains` | `distance=`, `height=`, `snow=`, `material=` | a ridge line. Height defaults to a natural share of the distance. |

## Things

Every thing takes `at=`, `seed=`, `count=`, `turn=` (degrees), `fit=keep` and `name=`.

| word | keys |
|---|---|
| `tree` | `species=` oak, pine, birch, cypress, willow, tall_pine, dead, blossom (also fir, spruce, maple, beech, elm); `height=`, `leaves=` (a material), `material=` (the bark) |
| `bush` | `size=`, `material=`, `color=` |
| `rock` / `boulder` | `size=`, `material=` |
| `fern`, `flower`, `mushroom` | `size=` / `height=`, `material=` |
| `house` | `style=` cottage, stone, brick, village, barn; `width=`, `depth=`, `height=`; `lit=` (the share of windows lit from within: 0 to 1; more are lit at night) |
| `lantern` | `height=`, `color=`, `brightness=` (a post with a glowing lamp) |
| `lamp` | `radius=`, `color=`, `brightness=`, `bulb=no` (a bare light) |
| `sphere`, `box`, `cylinder`, `cone` | `radius=`, `size=` (one or three numbers), `height=`, `material=`, `color=` |
| `model FILE` | `file=` (.gltf, .glb or .obj, relative to the scene), `size=` (largest dimension in metres), `material=` (replaces the file's own) |

A model comes in as its file means it, with its own materials: turned to face the camera and stood on the ground. An OBJ has no up axis; one made Z-up (common for scans) lies on its back.

- **Images:** PNG, JPEG (baseline and progressive), BMP and TGA, embedded or beside the file. Images over 2048 px are halved to fit; all are mip-mapped, so a small or distant model is seen filtered, not flickering.
- **glTF materials:** base colour (factor, image, alpha), metal-roughness, tangent-space normal maps (the file's tangents, or tangents made from the texture coordinates), emission (with `KHR_materials_emissive_strength`), occlusion (half strength: the path tracer finds the rest), vertex colours (`COLOR_0`), `alphaMode` MASK (its `alphaCutoff`) and BLEND (as coverage: dithered finely, so that the right share of light passes and every copy matches), samplers (repeat, clamp, mirror, nearest) and `KHR_texture_transform`. Transmission (`KHR_materials_transmission`, at least a half) is the engine's clear glass, tinted by its base colour and image and by `KHR_materials_volume`'s attenuation; also `KHR_materials_ior`, `_sheen`, `_clearcoat` (as a glossier surface) and the old `_pbrSpecularGlossiness`. Meshes may be quantized (`KHR_mesh_quantization`).
- **OBJ materials (.mtl):** `Kd`, `Ks`/`Ns` (as roughness), `Ke`, `d`/`Tr` (below a half: glass), `Ni`; the images `map_Kd`, `map_d` (cut-outs), `norm`, `map_Bump`/`bump` (a normal map, or heights made into one), `map_Ke`, and the PBR extension `Pr`, `Pm`, `map_Pr`, `map_Pm`, `Pc`; map options `-s`, `-o`, `-clamp`, `-bm`; vertex colours (`v x y z r g b`).
- **Left out, and said in the report:** WebP and KTX2 images, Draco and meshopt compression, animation (a skinned model stands in its bind pose; morph targets show the base shape), lights and cameras in the file, a second set of texture coordinates (an image on it is left out), and material features the engine has no answer for (iridescence, anisotropy, specular, dispersion). Every model's report lines say how many images it used and which maps.

## Structures

These span the whole repeat and join with their copies into one continuous structure.

| word | keys |
|---|---|
| `wall` | `z=`, `height=`, `thick=`, `stones=` (per repeat), `style=` mossy, cobble, brick, dressed |
| `bridge` | `z=`, `height=`, `width=`, `arches=`, `style=` |
| `fence` | `z=`, `height=`, `posts=` |
| `ivy` | `at=x,y,z`, `width=`, `height=` |

## One thing, shown

```
show file=helmet.glb
```

`show FILE` is a whole scene in one line: one model, presented in a studio.

- **Turn.** It is measured at 17 turns within 40 degrees of its front and turned to the one where it is tallest for
  its width (a copy is at most one repeat wide), with the front preferred.
- **Placement.** It keeps its own size (`size=` to set it) and stands at the depth where it just fills 85% of its
  repeat.
- **Camera.** The camera height and lens shift are solved together: the middle of the thing sits on the middle row,
  and the floor at the bottom edge is not much nearer than the thing (the camera never looks down more steeply than
  about 14 degrees).
- **Studio.** A seamless sweep, from floor to wall, stands far enough behind to read clearly in depth. It has a fine
  mottled surface sized to the thing, so the eyes have something to lock on. Unless the scene names a look, the
  studio look adds a soft key light from the front left and the sky as fill.

| key | |
|---|---|
| `file=` | the model (.gltf, .glb or .obj) |
| `turn=` | its turn in degrees (leave it out to have it found) |
| `size=` | its largest dimension in metres (default: its own) |
| `backdrop=` | the sweep's material (any material name), or `none` |
| `material=` | one material for all of it, replacing the file's own |

Fusion score at 960x540 draft, studio against a meadow with the model at 6 m:

| model | meadow | studio |
|---|---|---|
| DamagedHelmet | 96 | 99 |
| FlightHelmet | – | 98 |
| ToyCar | – | 99 |
| CesiumMan | – | 98 |

## A whole world

```
look day
world file=Sponza/glTF/Sponza.gltf
```

`world FILE` uses a whole scene file (.gltf, .glb or .obj: an interior, a courtyard, a city, a landscape) as the
world, unchanged, with its own materials. Where a placed `model` is one thing repeated, a world is joined across the
repeat as terrain is. Every copy shows the same slice of the world straight ahead, about one repeat wide, cut along
surfaces of constant copy coordinate. Those cuts are real surfaces in depth, seen the same way by both eyes, so they
never break fusion the way the seams of strip stereograms do.

| key | |
|---|---|
| `file=` | the scene file, relative to the scene |
| `eye=x,y,z` | where the camera stands, in the file's own coordinates and units (y up). Leave it out to let the stager choose. |
| `face=` | the direction faced, in degrees about the vertical. Leave it out to let the stager choose. |
| `view=N` | of the stager's best distinct views (listed in the report, best first), the Nth (default 1) |
| `scale=` | metres per unit of the file (default 1) |
| `material=` | one material for all of it, replacing the file's own |

**The stager.** It finds the floor (the level with the most upward-facing area) and stands `camera height=` above
it. From 49 places and 16 directions, it renders a small depth buffer of what the repeat's slice would show. It
scores each view by how much of the depth budget the view would use and how many depth edges it holds. A view loses
points when something stands within about a metre of the eyes, and is all but ruled out when the eyes are inside a
wall or column (most of what they see faces away).

The report lists the best distinct views as `world view=N: eye=... face=...` lines with their scores, so a program
can choose among them or copy one into `eye=` and `face=` to adjust it. The nearest depth of the chosen view sets
the stereo fit. Anything nearer than three quarters of that depth is cut away, and the report says so.

On Sponza (262k triangles, 69 images), unchanged, the stager's first three views score 88, 91 and 92 on the machine
eye at 960x540 draft: higher than the hand-built examples. Staging takes about 3 s.

## Scatters

Scatters fill a band of depth: `from=`, `to=` (metres), plus `density=` and `seed=`. They thin out with distance in step with the repeat, so every band stays equally readable.

| word | keys |
|---|---|
| `grass` | `height=`, `blades=`, `material=` |
| `flowers` | `color=` white, yellow, pink, red, blue or any colour; `height=` |
| `ferns`, `bushes`, `mushrooms`, `rocks` / `stones` | `size=`, `material=` |
| `reeds` | `height=` (at the water's edge) |
| `lilies` | `size=` (on the water) |
| `forest` / `trees` | `species=`, `height=`, `leaves=` |
| `fireflies` | `count=`, `color=`, `brightness=`, `low=`, `high=` |

## Materials

stone, rock, granite, cobble, mossy stone, brick, plaster, wood, planks, bark, birch bark, leaves, autumn leaves, needles, grass, dry grass, meadow, ground, dirt, forest floor, path, sand, snow, ice, moss, roof tiles, blue roof, slate, thatch, window, dark window, metal, iron, gold, copper, bronze, silver, chrome, glass, crystal, lily pad, petals, pink petals, yellow petals, red petals, blue petals, paper, lantern, flame, glow, mountain, cloth, plastic, ceramic, marble, matte, fur, white fur.

`material=gold color=#ff8040` makes a coloured variant of any material.

## Making it read well

- **Layer in depth.** A near band (grass, flowers, a wall), a middle subject (a tree, a house, a bridge) and a far backdrop (a forest, hills, sky). Most of the "gasp" comes from the gaps between layers.
- **Leave air around the subject.** One tree that takes half the repeat reads better than one that fills it.
- **Light from the side or behind.** Rim light and long shadows (`look golden`, `sun azimuth=150`) give every copy a strong silhouette.
- **Check the report.** Every "fixed" line is something the engine changed so the picture would fuse. Follow its advice to keep your sizes.

## The depth director

A stereogram has a fixed depth budget: from the near limit to infinity. Plain perspective spends half of it on the
first doubling of depth, and leaves everything in the middle distance as flat cardboard a pixel or two apart. The
director reshapes the depth the picture holds without changing what it shows. Every point keeps its place in its
repeat and its row, and light is still computed in the scene as built:

- **Allocation** (`stereo allocate=`, 0 to 1). The budget is shared out to the depths where the picture shows a
  step, where one thing stands in front of another. It maximises the sum of the logs of all those steps, so steps
  too small to read gain first. Depths with nothing in them are closed up. Nothing can change order.
- **Roundness** (`stereo round=`, `round_max=`). Each placed thing (a tree, a house, a model) is given the relief
  it would have if seen for real at the viewing distance, times `round`. It turns about its own outline, its foot
  stays planted on the ground, and its outline never passes behind what is seen behind it. The report says, for each
  thing, its relief before and after and what limited it.

`stereo director=off` turns both off.

## For programs and agents

- `--set "LINE"` adds a scene line after the file's (repeatable): `--set "stereo round=2" --set "drift spot=0.5"`.
- `--preview` renders a quick look at 2 samples per pixel.
- Every render writes `NAME_report.json`: the fit, the display in millimetres, what the director did to each thing,
  and every line of the report with its kind (`note`, `fixed`, `warning`, `error`).
- `NAME_sep.pfm` holds the separation of every pixel as a float, to check the picture against
  (see [check.md](check.md)).
- The JSON report's `check` section holds the machine eye's verdict on the finished picture: the fusion score, the
  shares locked, flat, ambiguous and unmatched, and agreement with the depth meant. Every render checks itself
  unless given `--no-check`.
- With a `world`, the JSON report's `world` section gives the eye, the direction faced, the floor, the nearest depth,
  the share of the depth budget used, and the stager's best distinct `views`. Each view's `eye` and `face_deg` can be
  given back as `eye=` and `face=`. Staging does not depend on the picture's size, so a small `--preview` chooses the
  same views as the final picture.
- With a `show`, the `show` section gives the turn chosen, the size in metres and the depth it stands at.
- A typical agent loop: render a small `--preview`, read `check.score` and the trouble regions, adjust with `--set`,
  and render the final picture.
