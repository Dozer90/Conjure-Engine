# samples/feature_test

The sample project whose C# scripts exercise the engine's features and the scripting API, each reporting counted
checks through `Conjure.Diagnostics.Check` (design: `docs/design/08_testing.md` 7.2). It holds data and scripts, no
C++: `CMakeLists.txt` builds `scripts/` into `Game.dll` (`conjure_managed_feature_test_scripts`) against this tree's
managed SDK.

## Staging: never open it in place

Opening a project writes into it: `.meta` sidecars, a `.conjure/` folder and, through `script.compile`, a
`scripts/obj/` folder. Tests and editor sessions therefore stage a copy into a scratch folder and never open this one
in place. `conjure::testing::stage_sample_project` (`tests/support/engine/include/conjure/testing/sample_project.h`)
makes the copy: it leaves out `.conjure/`, `bin/`, `obj/` and the top-level `commands/`, and adds the downloaded
assets below, the built `Game.dll` (into `managed/`) and the built `sample_plugin` (into `modules/sample_plugin/`).

## Downloaded assets

`downloaded_assets.json` lists them; `tools/download_test_assets.py` fetches them into `tests/.downloaded/` and checks
each against the SHA-256 in `tools/test_assets.lock`. A stage places them under `assets/downloaded/` with their metas
from `downloaded_meta/`. They are never committed. The licences are as `tools/test_assets.json` records them:

| Asset | Source | Licence |
|---|---|---|
| `models/DamagedHelmet.glb` | Khronos glTF Sample Assets | CC-BY-4.0 (theblueturtle_) |
| `hdri/kloofendal_48d_partly_cloudy_puresky_1k.hdr` | Poly Haven | CC0 (Poly Haven) |

## In-repo assets

Each file under `assets/` has its committed `.meta` beside it.

| Path | How it was made |
|---|---|
| `audio/beep.ogg`, `audio/ambient.ogg` | byte copies of `tests/assets/audio/tone.ogg`, the self-made FFmpeg sine tone whose command `tests/assets/audio/README.txt` records |
| `models/primitives.gltf` | Cube, Sphere, Capsule, Plane, Wedge and Terrain meshes; the file names its generator "Conjure feature_test primitives", which the repository does not hold |
| `textures/sprites.jxl`, `textures/texcoord_test.jxl` | JPEG XL textures (`sprites.jxl` is a sheet of 4 x 4 frames); the repository records no generator for them |
| `materials/*.cmat` | material JSON: `ground`, `helmet_override` and the 25 `sphere_m<m>_r<r>` (metallic m/4, roughness r/4); the repository records no generator for them |
