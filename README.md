# StereoMaker

StereoMaker turns a short scene description into a photoreal **object-array autostereogram**: a picture of a world that repeats across the frame, and that opens into deep 3D when you relax your eyes.

```
look golden
camera height=2 fov=55
water level=-0.1 from=9 to=60
tree species=tall_pine at=-0.4,9 height=22
bridge z=26 height=2.6 arches=2
forest species=tall_pine from=40 to=90
```

```
make
./stereomaker examples/golden_bridge.sm            # -> golden_bridge.png, _depth.png, _sep.pfm, _report.txt/.json
./stereomaker examples/night_village.sm --size 3840x2160 --quality best
./stereocheck golden_bridge.png --sep golden_bridge_sep.pfm   # how well does it fuse?
```

## Gallery

Relax your eyes and look through the screen. Each picture is 1920×1080, rendered straight from the scene file of the same name in `examples/`.

![golden bridge](docs/gallery/golden_bridge.jpg)
![night village](docs/gallery/night_village.jpg)
![moonlit lake](docs/gallery/moonlit_lake.jpg)
![golden forest](docs/gallery/golden_forest.jpg)
![starry village](docs/gallery/starry_village.jpg)

## What's inside

- **A path tracer built for repeats.** The whole picture is rendered as one periodic world under the stereo shear, using an AVX2 BVH (`src/sheartrace.h`). Every copy gets identical geometry, lighting, shadows and reflections, so the copies always fuse. Twin pixels are averaged, which also halves the noise.
- **Automatic stereo fit.** You describe the scene in metres. The engine finds the nearest depth that has to fuse, sets the repeat so that depth and infinity both read comfortably, and shrinks anything that would collide with its own copies. It tells you what it changed in the report.
- **Light.**
  - A physical sky with stars, the Milky Way and the moon.
  - Raymarched volumetric clouds with silver linings.
  - Aerial perspective, ground mist and god rays.
  - Mirror water with ripples.
  - Lamps, windows and fireflies as real light sources.
  - AgX tone mapping with a punchy grade, bloom, auto-exposure, and an edge-aware denoiser.
- **Looks:** `day`, `golden`, `sunset`, `dusk`, `night`, `mist` and `storybook` each set a complete light and grade in one word.
- **Assets.**
  - Trees in eight species.
  - Bushes, grass, flowers, ferns, reeds, lily pads, mushrooms and rocks.
  - Procedural houses in five styles.
  - Stone walls, arched bridges, fences, lanterns and ivy.
  - Terrain with hills, terraces and shores.
- **Import** glTF, GLB and OBJ models unchanged, with their PBR materials (PNG and JPEG images, normal, metal-roughness, emission and occlusion maps, cut-outs, glass): `model file=statue.glb at=0,8 size=2`.
- **One line to show a model.** `show file=helmet.glb` turns the model to its best side and places it at its own size where it just fills its repeat. It solves the camera height and lens shift so the model is centred, and puts it in a studio with a soft key light and a finely mottled sweep the eyes can lock on. Fusion scores are 98–99 on the glTF samples tried.
- **Whole worlds, unchanged.** `world file=Sponza.gltf` takes a whole scene file and makes a stereogram of it. A stager searches hundreds of places and directions for the view with the most depth to show, and fits the stereo to that view. The world is cut into its repeat along surfaces that both eyes see the same way, so the cuts fuse. `view=N` picks among the best views it lists; `eye=` and `face=` set the view by hand.
- **A depth director.** Eye rays see a gently warped copy of the scene, while light is still computed in the true one. The depth budget goes where the picture has edges to show it: a proportional-fairness optimum over every occlusion step the picture holds. Each object is rounded to a target relief, held planted where it touches the ground and kept inside its outline. On the examples, depth steps under 1 px drop by a fifth to a quarter. `stereo allocate= round= round_max= director=off`.
- **Sized for the screen it is seen on.** `display width= distance= eyes=` (or `diagonal=`) sets a physical display. The repeat is chosen so that infinity never asks the eyes to diverge (0.92 of the eye distance), and the report warns when a forced `period=` would.
- **Fusion grain.** Where the finished picture is too flat to lock on, a fine grain is fixed to the surfaces, the same in every copy, at the depth of each. On the five examples, the share that fuses rises from about 77% to about 91%.
- **A machine eye that checks every picture.** `stereocheck` fuses a stereogram blind: census matching, 8-way semi-global matching and a two-way consistency check. It reports what reads, what is flat, ambiguous or unmatched, and where. Every render runs it on itself and writes the fusion score into the report ([docs/check.md](docs/check.md)).
- **Driven by programs.** `NAME_report.json` holds the stereo fit, the display and divergence, each object's depth and roundness, the self-check, every fixed or unread line and the output files. `NAME_sep.pfm` holds the separation of every pixel. Use `--set "LINE"` to change a scene without editing it, `--preview` for a quick look, and `--no-check` to skip the self-check.
- **Outputs.** Besides the picture, each render writes the depth map it holds (`NAME_depth.png`, `NAME_sep.pfm`) and a report on the stereo fit and every line the engine fixed (`NAME_report.txt`, `NAME_report.json`).

## The scene language

See [docs/scenes.md](docs/scenes.md) for every word and key. The [examples](examples) folder has five complete scenes:

| scene | |
|---|---|
| `golden_bridge.sm` | backlit swamp forest, a stone bridge over still water |
| `golden_forest.sm` | late sun through tall pines, a lake beyond the meadow |
| `night_village.sm` | a mossy wall, lantern-lit cottages, fireflies under the moon |
| `starry_village.sm` | cypresses and a village under a deep starry sky |
| `moonlit_lake.sm` | cypresses and reeds on a shore, the moon over a still lake |

## Viewing

Hold the picture close and look through it, as if at something far behind the screen. Let two neighbouring copies drift together until they lock, then slowly move back. The repeat is fitted to a 24" screen seen from 60 cm. For another screen, say so (`display diagonal=27in distance=70cm`), so infinity stays comfortable.

## Building

You need gcc (or clang) with OpenMP, zlib, and an AVX2 CPU. `make` builds `./stereomaker` and `./stereocheck`. The programs in `tests/` are development checks (the shear-trace core against brute force, the importer, the asset libraries); the comment at the top of each says what it checks.
