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
./stereomaker examples/golden_bridge.sm            # -> golden_bridge.png, golden_bridge_depth.png, golden_bridge_report.txt
./stereomaker examples/night_village.sm --size 3840x2160 --quality best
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
- **Import** glTF, GLB and OBJ models with their PNG textures: `model file=statue.glb at=0,8 size=2`.
- **Outputs.** Besides the picture, each render writes the depth map it holds (`NAME_depth.png`) and a report on the stereo fit and every line the engine fixed.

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

Hold the picture close and look through it, as if at something far behind the screen. Let two neighbouring copies drift together until they lock, then slowly move back. A 27" screen at arm's length works well at 1920×1080.

## Building

You need gcc (or clang) with OpenMP, zlib, and an AVX2 CPU. `make` builds `./stereomaker`. The programs in `tests/` are development checks (the shear-trace core against brute force, the importer, the asset libraries); the comment at the top of each says what it checks.
