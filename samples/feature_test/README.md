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
| `models/wedge_collision.gltf`, `models/terrain_collision.gltf` | the collision meshes of `ConvexProp`'s `convex_collider` and `Terrain`'s `mesh_collider`: the positions and indices of the Wedge and Terrain meshes of `primitives.gltf` (the generator field says so), imported by `conjure.physics.collision_mesh_importer` with a weld distance of 0.0001 |
| `textures/sprites.jxl`, `textures/texcoord_test.jxl` | JPEG XL textures (`sprites.jxl` is a sheet of 4 x 4 frames); the repository records no generator for them |
| `materials/*.cmat` | material JSON: `ground`, `helmet_override`, `texcoord_test` (base colour `textures/texcoord_test.jxl`, the material of `TexCoordTest`'s `mesh_renderer`) and the 25 `sphere_m<m>_r<r>` (metallic m/4, roughness r/4); the repository records no generator for them. Seven more give every other `mesh_renderer` a real material (#261; an empty slot would draw the renderer's default grey): `crate` (wood brown, the crate prefab and `Stack_*`), `coin` (gold metal, the coin prefab), `particle` (unlit warm white, the particle prefab), `prop` (neutral grey: `DeepChain_*`, `KinematicPlatform`, `SubSceneMarker`, `DisabledEntity`), `physics_body` (blue: `BouncySphere`, `Capsule`, `ConvexProp`, `Layer*_Body`), `player` (orange, `Player`) and `terrain` (moss green, `Terrain`); their `.meta` uuids follow the material rule of the command file (below) |
| `ui/ui_probe.ui.json` | a hand-written UI document, a `SCREEN` whose contract `UiProbePanel` has one property of each kind, `Score` (`INT`), `Speed` (`FLOAT`), `Title` (`STRING`, at most 32 bytes), `Ready` (`BOOL`), `Tint` (`COLOUR`) and `Icon` (`ASSET`), and the event `Pressed`; its root panel takes its colour from `Tint`, and a click on its button `PressButton` emits `Pressed`. Imported by `conjure.ui.document_importer`; its `.meta` uuid follows the UI rule of the command file (below) |
| `ui/feature_test.uiregistry.json` | a hand-written UI registry that creates `ui_probe.ui.json` at startup as the instance `Probe`; `project.json` names it as `ui.registry`. Imported by `conjure.ui.registry_importer`; its `.meta` uuid follows the same UI rule |
| `scenes/*.scene.json` | written by the replay below; their two `.meta` files are pinned inputs |
| `prefabs/*.prefab.json` | written by the replay below, together with their `.meta` files |

## Scripts

`scripts/` holds `Game.csproj`, a byte copy of the game template, and one C# file per script; `CMakeLists.txt` lists
every file. Each reporting script derives from `FeatureScript`, which counts its updates, and reports each check once,
on a fixed update, through `FeatureCheck`. Among them:

- `EventBus.cs`, `EventSender.cs` and `EventReceiver.cs`: the managed API has no custom-event API, so the sample keeps
  its own. `EventBus<TEvent>` is a static typed bus that delivers a payload synchronously, in subscription order, to
  the handlers subscribed when `Send` starts, and subscribes a handler at most once. A hot reload loads the game
  assembly again and starts the bus empty, so `EventReceiver` subscribes on every update until its event arrived. On
  the `EventBus` entity, `EventSender` sends one `BeaconEvent` on its fifth update and checks that it reached one
  handler (`EventBus.send`); `EventReceiver` checks on its sixth that exactly one event arrived, from this entity, sent
  on update 5 with its text (`EventBus.receive`).
- `PlayerController` checks the ground and a ray down to it on update 150 and walks along +X over updates 155 to 170,
  checking the velocity on update 170: the scene check presses gamepad A on frame 30, and the jump keeps the player
  in the air for about 61 frames.
- `ForceApplier` writes a gravity on update 1, reads it back and writes the original again on update 2, and checks
  both reads on update 3, so the round trip spans a fixed step (`Physics.Gravity` takes effect at the next one).
- `QueryApi` retags, renames and moves `QueryUser` to the `Gameplay` layer, finds it under each and restores each
  (`QueryApi.set_layer` for the layer).
- `AudioParams` pauses its source on update 31 and checks on update 33 that `IsPlaying` stays true, since a paused
  voice still counts as playing; it then resumes it.
- `FieldZoo` reads its authored `Link` and `Links` entity fields, which name `Sun`: the command file attaches the
  script with `entityRefs`, a JSON pointer into the fields and a guid each.
- `UiProbe`, on the entity of the same name, exercises the game UI's C# API on the registered instance `Probe`. Its
  file also holds `UiProbePanel`, the facade of `ui/ui_probe.ui.json` written by hand in the shape the editor
  generates, with the document's contract hash, and the `UI.Instances.Probe` accessor. On update 1 it finds `Probe`
  through `UI.Instances` while an unregistered name gives an invalid facade (`UiProbe.find_registered`), reads every
  property's default (`UiProbe.defaults`), writes each kind and reads the writes back in the same update
  (`UiProbe.read_your_writes`), subscribes to `ScoreChanged` and to `Pressed`, disposing the second at once
  (`UiProbe.subscribe`), and shows the instance as the screen (`UiProbe.show_screen`). Updates 1 to 4 each write a new
  `Score`, so updates 2 to 5 each deliver one change made by a script; update 6 checks the four deliveries
  (`UiProbe.changed_delivered`), disposes the subscription twice (`UiProbe.dispose`) and writes `Score` again, and
  update 9 checks that no change reached the handler after the dispose (`UiProbe.no_delivery_after_dispose`). A
  change to the document's contract changes its hash, so the facade must be updated with it.

In an editor session on a staged copy, **Assets > Compile scripts** sends `script.compile`, which builds
`scripts/Game.csproj` into `scripts/bin/<configuration>/Game.dll` (Debug unless the command names another
configuration), and, once the build succeeded, `script.reload`, which loads that build. The staged `project.json`
still names `managed/Game.dll` as its `scripting.assembly`, and `script.compile` never writes that file, so the reload
logs a WARN that the next start loads `managed/Game.dll`, not this build: a fresh start of the staged copy loads the
CMake-built assembly the stage copied in.

## Scenes and prefabs: generated by a replay

`commands/build_feature_test.json` is the authored source of the scenes and prefabs. It is an editor command file, a
list of `{"id", "cmd", "args"}` requests of the editor's AI control protocol, which a headless editor replays over a
staged copy of the sample. The files the editor writes are committed exactly as written (a scene or prefab is one
line of JSON with no trailing newline). Never edit one by hand: edit the command file and regenerate.

`commands/generated.json` lists the files the replay is checked against:

- `compare`: the replay's output, that is the two scene files and the four prefab files with their `.meta` files. The
  stage for the replay leaves them out, so the replay writes each one afresh.
- `pinned`: `assets/scenes/feature_test.scene.json.meta` and `assets/scenes/sub_scene.scene.json.meta`. They are
  inputs: they are staged with the sample, so the scenes the replay saves keep the version-4 ids those files hold.
  They are never copied from a replay. A replay that changes one means a scene's id changed, which is an engine
  finding, not a file to update.

A path may appear in only one of the two lists.

`tests/downloaded/test_feature_test_replay.cpp` checks the result. It stages the sample without the `compare` files,
replays the command file through a headless editor (the null script host, so `script.attach` writes script classes
by hash and no `Game.dll` is needed; the sample plugin is staged) and fails when:

- `compare` and `pinned` share an entry;
- a `compare` file is not byte-equal to the committed one;
- a `pinned` file changed, or a scene's id is not the id of its pinned `.meta`;
- the replayed project's `assets/` folder holds a scene or prefab file, or the `.meta` of one, that `generated.json`
  lists in neither `compare` nor `pinned`;
- the committed and the replayed `feature_test` scene, each loaded into a fresh headless engine, give different world
  hashes.

The case belongs to `conjure_downloaded_tests` (label `downloaded`) and skips without the downloaded assets. It is
built wherever the editor core, scripting and the sample plugin are; a tree without the renderer, physics or audio
the sample uses builds it and fails it at run time, on the components it cannot set.

### Extending the command file

Every id in the command file is fixed, so a replay writes the same bytes each time. A new request follows the same
rules (`generated.json`'s `description` records all of them but the UI rule):

- **Entity guids** are the version-5 uuid of the namespace `6f1e2d3c-4b5a-5968-8776-a5b4c3d2e1f0` and the name
  `feature_test/<entity name>`: the `guid` of `entity.create`, each entry of `guids` in `entity.create_many` (by the
  name of that entity) and the root guid in `guids` of `prefab.instantiate`. The one exception is the `CoinCrate`
  instance made under `CoinTemplate`, which uses `feature_test/CoinTemplate/CoinCrate`. The editor derives the guids
  of the other members of a prefab instance from its pinned root guid, so the file names only the root.
- **Prefab uuids** (the `uuid` of `prefab.create`) are the version-5 uuid of the same namespace and the name
  `feature_test/prefab/<file stem>`, the prefab's file name without `.prefab.json`.
- **Scene ids** are the version-4 ids of the pinned scene `.meta` files; `scene.new` takes no id.
- **Material uuids** of the `.cmat` files added for the command file (the seven of #261: `crate`, `coin`, `particle`,
  `prop`, `physics_body`, `player`, `terrain`) are the version-5 uuid of the same namespace and the name
  `feature_test/material/<file name without .cmat>`, written in their `.meta` files. The `.cmat` and `.meta` files are
  committed inputs, not replay output; the older materials keep the ids their `.meta` files already hold.
- **UI document and registry uuids** are the version-5 uuid of the same namespace and the name
  `feature_test/ui/<file name without .ui.json or .uiregistry.json>`, written in their `.meta` files:
  `feature_test/ui/ui_probe` for `ui_probe.ui.json` and `feature_test/ui/feature_test` for
  `feature_test.uiregistry.json`. Like the materials, the documents, the registry and their `.meta` files are
  committed inputs, not replay output.
- Every other uuid is the id of a committed or downloaded asset, as its `.meta` names it.

For example, in Python, `uuid.uuid5(uuid.UUID("6f1e2d3c-4b5a-5968-8776-a5b4c3d2e1f0"), "feature_test/Player")`
gives the guid of an entity named `Player`. A new scene or prefab also needs its files listed in `generated.json`;
the replay test names any it finds unlisted.

### Regenerating after an edit

`generated.json`'s `description` holds the recipe:

1. Edit `commands/build_feature_test.json`.
2. Fetch the downloaded assets once: `python tools/download_test_assets.py`.
3. Run the downloaded tests, which the test presets leave out:
   `ctest --test-dir <build> -L downloaded --no-tests=error` (or `-R downloaded`).
4. For each `compare` file that differs, the case writes the replayed file to
   `<build>/test_output/conjure_downloaded_tests/feature_test_replay/<path>` and names it in the failure. Review it,
   then copy it over `samples/feature_test/<path>`.
5. Run the case again until it passes. Never copy a `pinned` file from a replay.

## The scene check

`tests/downloaded/test_feature_test_scene.cpp` (CTest `downloaded.feature_test_scene - 600 frames: every component
type present, every binding called, every check passed [downloaded][scripting]`, label `downloaded`) stages the sample
with the downloaded assets, the built `Game.dll` and the sample plugin, and runs it for 600 frames in a headless engine
with the real CLR, the scripting bindings, the renderer on the null device, physics and the null audio backend. Its
input: W tapped at frame 10 (released a frame later), the cursor at (400, 300) on frame 19 and moved by (32, 16) on
frame 20, and gamepad 0 connected with A tapped at frame 30. It then fails when:

- an `ERROR` was logged;
- a registered component type that is neither `EDITOR_HIDDEN` nor `TRANSIENT` (the types the command file authors), or
  a `TRANSIENT` one that is not `EDITOR_HIDDEN` (the types the runtime adds), is carried by no alive entity; the two
  lists are reported separately;
- `tests/binding_exclusions.json` breaks one of its rules (read through `testing::binding_exclusions`), a native entry
  it does not list was never called, or one it lists was called (that entry is reachable: remove its exclusion). A
  Distribution build keeps no call counters and skips this part;
- a check failed, fewer than 120 distinct checks ran (the informational records, such as `feature_test.complete` and
  `PluginProbe.sample_plugin_not_loaded`, do not count), `feature_test.complete` was never reported (the run did not
  reach frame 600), or `PluginProbe.sample_plugin_not_loaded` was reported although the plugin is staged.

It skips (exit 77) only without the downloaded assets. It is built wherever scripting, the bindings, the sample's
`Game.dll` target and the sample plugin are, and a missing .NET runtime or `Game.dll` fails it. Run it with the other
downloaded tests: `ctest --test-dir <build> -L downloaded --no-tests=error`.

`tests/downloaded/test_export_roundtrip.cpp` exports the staged sample too (without `Game.dll` and the plugin), names
`assets://scenes/sub_scene.scene.json` in `alwaysInclude` because only `SceneLoader` names it, checks that both roots
were cooked and boots the result with `conjure_runtime --headless --frames 60`. The CI export smoke exports a copy
with the editor and boots it with `--headless --scripting --frames 120`.
