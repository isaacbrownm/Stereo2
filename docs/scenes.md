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
| `stereo` | `period=` (1/7.5 of the width), `depth=` (0.8), `near=` | the repeat at infinity; the near/far separation ratio (smaller = deeper); the nearest depth that must fuse (default: where the ground leaves the bottom edge, or the nearest thing) |
| `look NAME` | `day`, `golden`, `sunset`, `dusk`, `night`, `mist`, `storybook` | a complete light, sky, fog and grade. Later lines adjust it. |
| `sun` | `azimuth=` (° from straight ahead, clockwise), `elevation=` (°), `strength=`, `color=` | the sun (the moon at night). An azimuth of 180 puts it behind the scene, facing you. |
| `sky` | `clouds=`, `cover=`, `cloud_band=`, `cloud_color=`, `stars=`, `milky=`, `moon=`, `moon_at=u,elevation`, `moon_size=` (°), `sun_disc=`, `glow=`, `haze=` (turbidity), `tint=` | the sky dome and its volumetric clouds |
| `fog` / `air` | `haze=` (per mille per metre), `height=`, `mist=` (%), `mist_height=`, `shafts=`, `glow=`, `color=` | aerial perspective, ground mist and god rays |
| `grade` | `exposure=` (stops), `contrast=`, `saturation=`, `warmth=`, `bloom=`, `punch=`, `lamps=`, `lift=`, `gain=` | the camera's response. `lamps` scales every emitter, such as windows, lanterns and fireflies. |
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

A model keeps its own materials and textures (PNG). It is turned to face the camera and stood on the ground.

## Structures

These span the whole repeat and join with their copies into one continuous structure.

| word | keys |
|---|---|
| `wall` | `z=`, `height=`, `thick=`, `stones=` (per repeat), `style=` mossy, cobble, brick, dressed |
| `bridge` | `z=`, `height=`, `width=`, `arches=`, `style=` |
| `fence` | `z=`, `height=`, `posts=` |
| `ivy` | `at=x,y,z`, `width=`, `height=` |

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
