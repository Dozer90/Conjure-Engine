[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [Rendering](index.md)

# Renderer assets
<!-- doc-template:guide -->

|---|---|
| Name | Renderer assets |
| Module | Renderer |
| `#include` | `conjure/renderer/environment_asset.h`, `conjure/renderer/gltf_importer.h`, `conjure/renderer/material_asset.h`, `conjure/renderer/mesh_asset.h`, `conjure/renderer/model_asset.h`, `conjure/renderer/shader_asset.h`, `conjure/renderer/sprite_sheet.h`, `conjure/renderer/texture_asset.h` |
| Overview | [Renderer](../../renderer.md) |

<!-- doc-content:purpose:start -->
The CPU-side asset types the renderer draws from and the importers that produce them: meshes, textures,
materials, models (glTF node trees), environments (HDR skies with baked lighting) and the built-in shader programs.
Headers: `conjure/renderer/mesh_asset.h`, `conjure/renderer/texture_asset.h`, `conjure/renderer/material_asset.h`,
`conjure/renderer/model_asset.h`, `conjure/renderer/environment_asset.h`, `conjure/renderer/shader_asset.h` and
`conjure/renderer/gltf_importer.h`. Everything is in `namespace conjure::renderer`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/renderer.h"

using namespace conjure;

core::result<void> import_and_upload(renderer::renderer &frame, const std::filesystem::path &file) {
    const renderer::gltf_importer importer = {};
    CONJURE_TRY_ASSIGN(const renderer::gltf_import_result result, importer.import(file, {}));
    u64 next = 1;
    for (const renderer::texture_asset &texture : result.textures) {
        CONJURE_UNUSED(frame.upload_texture(assets::asset_id(7, next++), texture));
    }
    for (const renderer::material_asset &material : result.materials) {
        CONJURE_UNUSED(frame.upload_material(assets::asset_id(7, next++), material));
    }
    for (const renderer::mesh_asset &mesh : result.meshes) {
        CONJURE_UNUSED(frame.upload_mesh(assets::asset_id(7, next++), mesh));
    }
    // result.model names meshes and materials by index; result.warnings lists skipped features.
    return core::result<void>::success();
}
```

In a game the asset pipeline does this for you: the `.gltf` is imported once into the cache, the model and its
sub-assets (`#mesh/0`, `#material/0`, `#texture/0`) are loaded through `asset_manager`, and the engine uploads
them when they become `LOADED`. The example is what a tool without the pipeline does.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Register the five asset types and four importers | `renderer::register_asset_types(types, importers, jobs)` (the engine does it at start-up) |
| Build a mesh in code | `mesh_asset::unit_cube()`, `uv_sphere(radius, rings, segments)`, `quad(halfSize)`, `mesh_asset::from_geometry(geometry, name, missingTangents)` |
| Build a texture in code | `texture_asset::solid_colour(...)`, `checker(...)`, `from_rgba8(...)`, `from_image(image, ...)`, `decode(bytes, ...)` |
| Make a small picture of a cooked texture | `texture_asset::read_preview(file, offset, side)`: a square of `side` to just under twice `side` texels, smaller for a smaller texture, read without loading the whole texture |
| Read or write JPEG XL | `decode` reads it like any image; `encode_jpeg_xl(image, options)` writes it ([JPEG XL images](jpeg-xl.md)) |
| Describe a material | fill a `material_desc` and construct `material_asset(desc, name)`; `material_asset::fallback()` is the magenta one |
| Import a glTF in code | `gltf_importer().import(path, options)` or `import_bytes(bytes, options, reader)` |
| Read a model's node tree | `model_asset::nodes()`, `meshes()`, `materials()`, `root_nodes()`, `children_of(node)`, `world_transform(node)` |
| Bake lighting from an HDR | `bake_environment(equirect, options, jobs)` or let the `.hdr` importer do it (a JPEG XL sky too) |
| Look at a mesh on the CPU (picking) | `mesh_asset::cpu_geometry()` (Debug and Development builds) |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The asset types

| Type name | C++ type | Source | Importer | Notes |
|---|---|---|---|---|
| `conjure.renderer.mesh` | `mesh_asset` | sub-asset of a glTF | glTF | packed vertex streams, submeshes, bounds; positions and indices stay resident for CPU picking |
| `conjure.renderer.texture` | `texture_asset` | `.png .jpg .jpeg .tga .bmp .jxl` | `texture_importer` with `texture_import_settings` | RGBA8, sRGB or linear, optional mips, filter, wrap, pixels per unit, and optional [sprite sheet](#sprite-sheets) |
| `conjure.renderer.material` | `material_asset` | `.cmat` (JSON) or a glTF sub-asset | `material_importer` | `material_desc` below |
| `conjure.renderer.model` | `model_asset` | `.gltf .glb` (the primary asset) | `gltf_asset_importer` | the node tree; the scene module turns it into a prefab |
| `conjure.renderer.environment` | `environment_asset` | `.hdr` (a JPEG XL through "import as") | `environment_importer` (`environment_bake_options`) | sky cubemap, prefiltered specular mips, SH9 irradiance, baked on the CPU at import |

Every type has a loader (`mesh_loader`, `texture_loader`,...) that parses the cooked blob on a job; none of them
touches the GPU (that is `renderer::upload_*`). Each loader but the model's also creates the fallback that
`asset_manager::get_or_fallback` returns for an asset that is not loaded: the unit cube, a 1x1 white texture, the
magenta unlit material (`material_asset::fallback()`) and the uniform grey environment. The renderer keeps GPU
copies of its own: a broken material reference draws the same magenta, and an empty material slot draws the
renderer's default grey material, which is not an asset ([Material slots](rendering-a-frame.md#material-slots)).

### Meshes

`mesh_geometry` is the unpacked input (`positions`, `normals`, `tangents`, `uv0`, `uv1`, `colours`, `indices`,
`submeshIndexCounts`, `submeshMaterialSlots`); `mesh_asset::from_geometry` packs it into the GPU layout (`mesh_streams`:
12-byte positions plus packed attributes, 16- or 32-bit indices), computes bounds and validates (`INVALID_ARGUMENT` for
a non-triangle index count, an index out of range, inconsistent submeshes or a non-finite (NaN or infinite) position).
Normals a geometry lacks are computed flat per face. Tangents it lacks are built as the third argument says:
`tangent_generation::FROM_UVS` (the default) takes them from the `uv0` derivatives, which is the frame a normal map
needs; `tangent_generation::FROM_NORMAL` builds a unit vector perpendicular to the normal, handedness +1, and reads no
UV. A geometry without `uv0` gets the `FROM_NORMAL` tangent under either value, and tangents the geometry carries are
kept whatever the argument says. `submeshes()` lists `{firstIndex, indexCount, materialSlot, bounds}`; `bounds()`,
`vertex_count()`, `index_count()`, `triangle_count()`, `gpu_byte_size()` and `name()` describe it. `parse_blob` /
`write_blob` are the cooked form (`MESH_BLOB_VERSION`); `parse_blob` also rejects non-finite positions and non-finite or
inverted (min above max) submesh and mesh bounds with `INVALID_ASSET`.

### Textures

`texture_asset` holds RGBA8 mips (`mips()`, `width()`, `height()`, `mip_count()`), a colour space
(`texture_colour_space::SRGB` or `LINEAR`), a `sampler_filter` and a `texture_wrap`; `pixel(x, y)` reads the top mip.
`decode(bytes, colourSpace, generateMips, jobs)` runs the image decoders, chosen by the file's signature and not its
name (JPEG XL, PNG, JPEG, TGA, BMP), `from_image` wraps a `core::image`, `load_from_file` reads a file (any path,
Unicode included; `name()` is its UTF-8 filename), `mip_count_for(width, height)` says how many mips a size gets.
`MAX_DIMENSION` is 16384: `decode` reads the image header first and refuses a larger image with `INVALID_ARGUMENT`
before decoding any of it. Only JPEG XL is colour-managed (converted to sRGB for an sRGB texture, kept as stored for a
linear one); [JPEG XL images](jpeg-xl.md) lists what its decoder does. `parse_blob` accepts only a mip chain the base
size allows and an RGBA8 format that matches the colour space (`RGBA8_SRGB` for sRGB, `RGBA8_UNORM` for linear).

With mipmaps enabled, the importer keeps the base pixels. For an sRGB image with any transparency, each
smaller texel averages linear colour by visible area and alpha by area. A white pixel beside three transparent
black pixels therefore stays white at one-quarter opacity. Fully transparent footprints keep their area-averaged
colour. Odd widths and heights include the last column and row. Opaque sRGB and linear data maps keep the
original box filter. `TEXTURE_IMPORTER_VERSION` is 3.

A game UI `IMAGE` command samples its texture with the texture's `sampler_filter` and `texture_wrap`. The UI's text
does not: the `SDF_TEXT` and `COVERAGE_TEXT` materials sample their glyph page bilinearly with clamped edges, or
nearest where a `COVERAGE_TEXT` command asks for it, whatever the page's entry says ([The game UI's draw path](rendering-a-frame.md#the-game-uis-draw-path)).

### Sprite Sheets

A sheet uses one texture for all its frames. See the
[import example](../../assets/guides/database-and-import.md#sprite-sheet-settings) for the JSON.
`sprite_sheet::from_json` in `conjure/renderer/sprite_sheet.h` checks the settings. Call
`layout(width, height)` with the oriented image dimensions to resolve a `sprite_grid`.

- In `grid` mode (the default), `x` and `y` count columns and rows. They must divide the image exactly.
- In `cell` mode, `x` and `y` give one cell's width and height in pixels. Skip `margin` pixels on
  the left and top and `spacing` pixels between cells. At least one whole cell must fit.
  `unusedRight` and `unusedBottom` count the remaining pixels.
- Both dimensions default to 1 and accept integers from 1 to 16,384. Margin and spacing accept
  integers from 0 to 16,384 and default to zero. A grid requires both to be zero.

Frames run from left to right, then top to bottom, up to 4,096 in all. Supply a name per frame or
omit `names` for `Frame 1`, `Frame 2`, and so on. Each of up to 128 clips selects an inclusive,
one-based range (`first` through `last`) and an integer `fps` from 1 to 120 (default 12).
Frame and clip names have separate sets of unique, non-zero hashes. Use nonblank UTF-8 names of
up to 64 bytes without ASCII control characters. A `#` followed by 16 bytes that the scene reader
can parse as an unsigned hexadecimal value is reserved.

On a plain `texture_asset` (`conjure/renderer/texture_asset.h`), `sheet()` and `grid()` return null.
On a sheet, `sheet_index(key, clip)` searches the sorted hashes of frame names or, when `clip` is true,
clip names. It returns a one-based index or zero for a miss. Pass a **zero-based frame index** to
`sprite_grid::uv(index, linear)`. Point sampling uses the cell edges. Linear sampling moves each
edge in by half a texel. The importer builds any mips from the whole image before applying the cut.

### Materials

`material_desc` is the glTF metallic-roughness model: `baseColourFactor`, `emissiveFactor` and `emissiveStrength`,
`metallicFactor`, `roughnessFactor`, `normalScale`, `occlusionStrength`, `alphaCutoff`, `alphaMode`
(`alpha_mode::SOLID`, `MASK`, `BLEND`; `SOLID` is glTF's opaque mode under a name that is not a Windows macro),
`doubleSided`, `unlit`, and `textures[MATERIAL_TEXTURE_SLOTS]` as `asset_ref<texture_asset>` (base colour,
metallic-roughness, normal, occlusion, emissive; `material_texture` names the slots) with per-slot UV set
indices. `parse_json` / `to_json` are the `.cmat` text form, `parse_blob` / `write_blob` the cooked one. The
`.cmat` keys are the British spellings `to_json` writes; unknown keys import with a warning, which names the
`.cmat` key for a glTF spelling when that key exists at the same level (a top-level `baseColorFactor` is reported
as "did you mean 'baseColourFactor'?", a `baseColor` inside `textures` as "did you mean 'baseColour'?").

For a new material, `asset.create_material` starts with metallic 0 and roughness 0.5.
A hand-written `.cmat` that omits both factors gets the glTF defaults of 1 and 1.

Every factor in a `.cmat` must be a finite number within the `f32` range. `parse_json` refuses anything else with
`INVALID_ARGUMENT` naming the factor: `null`, `"inf"` and a number such as `1e39`, also as a component of
`baseColourFactor` or `emissiveFactor`. A missing factor keeps its default. A `material_desc` built in code can still
hold an infinity or a NaN, which JSON has no number for: `to_json` writes such a scalar factor as `null` and a vector
component as `"inf"`, `"-inf"` or `null`. `parse_json` refuses both, so the material fails to load with an error
instead of reaching the shaders.

### Models

`model_asset` is a flat, parent-first list of `model_node {name, parent, localTransform, mesh, materials[],
hasLight, lightData, hasCamera, cameraData}` plus the mesh and material asset ids the nodes index. `add_node`,
`add_mesh`, `add_material` build one; `root_nodes()`, `children_of(node)` and `world_transform(node)` walk it. The
JSON form (`parse_json`, `to_json`) is what the importer cooks (`.cmodel`); `-1` is the written form of "no index",
and an index of 4294967295 or more fails with `INVALID_ARGUMENT` instead of wrapping.

`parse_json` also refuses, with `INVALID_ARGUMENT` naming the value, a node transform or a light colour that is not
finite, and a light or camera scalar that is not a finite number within the `f32` range (`null`, `"inf"` and `1e39`
included). The scalars are the light's `intensity`, `range`, `innerConeRadians`, `outerConeRadians` and
`sourceRadius` and the camera's `verticalFovRadians`, `orthographicHeight`, `nearPlane` and `farPlane`; a missing one
keeps its default. A model built in code can hold an infinity or a NaN: `to_json` writes such a scalar as `null` and a
transform or colour component as `"inf"`, `"-inf"` or `null`, and `parse_json` refuses both.

### Environments

An `environment_asset` carries the sky `cubemap_data` (six faces, mip chain), the `prefiltered()` specular cubemap
(`ENVIRONMENT_MIP_COUNT` roughness levels) and the `irradiance()` SH9 coefficients. `bake_environment(equirect_image,
environment_bake_options {skySize, prefilteredSize, sampleCount}, jobs)` produces one from a decoded `.hdr` or JPEG XL
(`equirect_image::decode_hdr(bytes, jobs)`). The bake reads every texel as finite, non-negative radiance: NaN and
negative values count as 0 and anything above `MAX_ENVIRONMENT_RADIANCE` (about 5.2e33, +inf included) as that bound, so
an image filled by hand cannot turn the irradiance into NaN and no sum of the bake overflows. Finite radiance below it
is integrated as it is, so a sun of 1e5 lights the SH9 irradiance and the rough prefiltered mips fully; only the stored
cubemap texels are clamped to the finite half range (65504), so the sun's own texels bake as 65504 rather than infinity.
`decode_hdr` returns its samples already made finite, and a PQ or HLG JPEG XL with 1.0 at 203 nits (C++ guide: [JPEG XL
images](jpeg-xl.md#hdr-skies)). `ENVIRONMENT_IMPORTER_VERSION` is 4, so an environment that an earlier version baked is
baked again once. `environment_asset::read_preview(file, offset, side)` makes a small square picture of a cooked sky for
a thumbnail: its +Z face, tone-mapped to sRGB, from the smallest mip that is at least `side` texels wide.
`environment_asset::uniform(radiance, size)` is a flat sky for tests; the loader's fallback and the renderer's ambient
for a scene without an environment are both `uniform(FALLBACK_ENVIRONMENT_RADIANCE)` (0.25). `evaluate_sh9_irradiance`
and `cubemap_texel_direction` are the helpers the shaders mirror.

Both the HDR and the eight-bit decode paths recognise Radiance by its signature and use the renderer's
RGBE reader. The eight-bit path then reduces the decoded image. The build disables stb_image's Radiance
reader with `STBI_NO_HDR` but still uses `stbi_loadf_from_memory` for other formats.

> [!NOTE]
> Baking is CPU work at import time (seconds per HDRI), cached like every other import; it is job-parallel per
> face when `register_asset_types` is given a job system.

## The glTF importer

`gltf_importer::import(path, options)` reads a `.gltf` or `.glb` with its external buffers and images; those URIs must
stay inside the model's directory: absolute paths and `..` segments that leave it fail with `NOT_FOUND`.
`import_bytes(bytes, options, reader)` reads from memory and asks `reader(relativePath)` for the rest. The result holds
`meshes`, `materials` (plus `materialTextures`, the texture indices per material slot), `textures`, the `model` and
`warnings`. `gltf_import_options` has `generateTangents` (below), `scale`, `importCameras`, `importLights`
(KHR_lights_punctual), and `collision` (`model_collision::NONE`, `EXACT`, or `SIMPLIFIED`), which makes a collision mesh
for each mesh of a model imported into a project (C++ guide: [Collision
meshes](../../physics/guides/bodies-and-colliders.md#collision-meshes)). Skins, animations, texture transforms and
unknown extensions are warnings; malformed files are `PARSE_FAILURE` (the document is validated first: an accessor or
buffer view that reaches past its buffer, a `byteStride` above 252, a node cycle or a `COLOR_0` that is not `VEC3` or
`VEC4` is malformed), missing buffers `NOT_FOUND`, points and lines `UNSUPPORTED`. Node trees of any depth import.

A missing, unsupported, or damaged picture leaves every affected slot at `INVALID_INDEX` and adds one
warning per glTF texture. The model still imports. Other read errors, such as a locked file, fail the import.
A custom reader should distinguish a missing file from an I/O failure.

Use `materialTextures` to index the packed `textures` array and `textureSubPaths` for stable asset names.
For example, if the first picture fails, `textures[0]` can have the path `texture/1`. No placeholder takes
`texture/0`. Repair the picture and reimport the model to restore that slot and its reserved asset id.
The watcher logs each warning with the source path. A direct editor import groups the model's warnings
on one line.

If you construct a `gltf_asset_importer` yourself, supply a collision cooker as well as a collision
mode. The cooker can also rebuild an existing `collision/<index>` part after collision is turned off
so references to its UUID keep working. With `EXACT`, a warning counts lost triangles against
distinct faces. If one mesh cannot make a shape, the warning names it and the others can still cook.

The importer also refuses what would make a broken or oversized asset:

- **Values that are not finite**: `PARSE_FAILURE` naming the material, light, camera or node and the glTF field. A
  number past the `f32` range in the file, such as `1e39` or `1e999`, reads as an infinity and a bare `nan` as NaN.
  Checked are every material factor (`baseColorFactor`, `metallicFactor`, `roughnessFactor`, `normalTexture.scale`,
  `occlusionTexture.strength`, `emissiveFactor`, `emissiveStrength`, `alphaCutoff`), an imported light's `color`,
  `intensity`, `range` and spot cone angles, an imported camera's `yfov`, `ymag`, `znear` and `zfar`, and every node's
  translation, rotation and scale. A camera is checked after the importer has corrected its planes and a node after
  the import `scale`, because either step can overflow finite input.
- **Oversized meshes**: a mesh past 2^28 vertices or 2^30 indices (the limits of `mesh_asset`) is `PARSE_FAILURE`,
  checked before any accessor is unpacked; a triangle strip or fan counts the three indices of each of its triangles.
  A `POSITION` accessor without a buffer view is all zeros except its sparse elements, so no byte of the file backs
  the rest: one whose sparse elements leave more than 2^20 vertices unset is `PARSE_FAILURE` too. Without these
  checks a file of a few hundred bytes could ask for gigabytes.
- **Sparse index accessors**: `UNSUPPORTED`.
- **Repeated roots**: glTF requires a scene's root nodes to be unique, but the parser does not check it. A root the
  scene lists more than once is imported once, with one warning that counts the repeats.

A glTF point or spot light without a `range` (infinite in glTF) gets the distance at which its light,
`intensity / d^2`, falls to `GLTF_LIGHT_RANGE_CUTOFF` (0.01 lux): `sqrt(intensity / GLTF_LIGHT_RANGE_CUTOFF)`,
about 32 m for 10 candela, clamped to `GLTF_MIN_LIGHT_RANGE` and `GLTF_MAX_LIGHT_RANGE` (0.1 m and 100 m), with a
warning. The range is also the light's shadow far plane and decides how much of the screen its light culling
touches. A directional light keeps the default range, which it ignores. A texture uses its sampler's `wrapS` on
both axes, because a `texture_asset` holds one wrap mode; a sampler whose `wrapT` differs is a warning.

> [!WARNING]
> The derived range is fixed at import: raising the light's intensity later, in the editor or a script, does not
> lengthen it. Set `range` yourself when you change the intensity a lot.

An imported light keeps the file's `intensity` unchanged, in glTF's units (lux for a directional light, candela for
a point or spot light). The engine's own scenes are lit at an EV 0 scale, so a file authored at physical scale, such
as a sun of about 100000 lux, needs automatic exposure or a manual EV100 of about 12
([Light units and exposure](rendering-a-frame.md#light-units-and-exposure)).

### Material slots past the eighth part

Each mesh renderer has `MAX_MATERIAL_SLOTS` (8) slots. The first eight glTF primitives keep a slot each,
even for repeated materials, so a scene can override them independently. A later primitive reuses slot 7
if its source material matches, then tries the first matching slot. Two missing materials match.

When a primitive has no match, the model uses numbered meshes. For example, 20 primitives with distinct
materials on a node called `Rig` give three renderers.

| Node | Mesh subpath for the first mesh | Source materials in file order |
| --- | --- | --- |
| `Rig` | `mesh/0/part/1` | 1–8 |
| `Rig part 2` | `mesh/0/part/2` | 9–16 |
| `Rig part 3` | `mesh/0/part/3` | 17–20 |

Part 1 includes every later primitive that matched one of the original slots. The remaining materials
take slots in order of first use, eight per part. Repeats share a slot, and an absent material can take
one. An override affects every primitive sharing that slot. Each triangle belongs to one part.
Additional parts are identity children of the original node. Occurrences share meshes, with a separate
set of children per occurrence. Lights and cameras stay on the original nodes.

The whole mesh in this example keeps its id at `mesh/0` and the slot 7 fallback for unmatched materials.
Saved scenes that reference it keep their appearance. If one mesh would need more than 32 parts, the
model uses the whole mesh too. The first substitution on that mesh adds one warning giving the primitive,
both materials, and the Inspector slot (`Materials [7]`). Split the mesh in the source file to avoid it.

`GLTF_IMPORTER_VERSION` is 6. Older models are reimported with the [updated mip filter](#textures).
The importer appends parts after all whole meshes and children after all authored nodes.
`gltf_import_result::meshSubPaths` follows the mesh table. Part ids follow the compact mesh index and
one-based part number across exports. The sidecar reserves ids for removed parts.
Reordering the source meshes can change which mesh occupies an index. Update older sidecars on a
writable copy before shipping content on a read-only mount.

### Tangents and `generateTangents`

Every imported vertex has a tangent. Where it comes from is decided for each primitive of a glTF mesh:

| The primitive has | `generateTangents = true` (default) | `generateTangents = false` |
|---|---|---|
| `TANGENT`, one per vertex, as every primitive of the mesh | the file's tangents | the file's tangents |
| `TANGENT`, one per vertex, while another primitive has none | generated from the UVs, like the rest of the mesh | the file's tangents |
| no `TANGENT` | generated from the `TEXCOORD_0` derivatives (`tangent_generation::FROM_UVS`) | built from the normal alone (`FROM_NORMAL`) |

A tangent built from the normal alone is enough for lighting, but it does not follow the texture, so a normal
map drawn there is applied in the wrong direction. Turn the option off only for models without normal maps.
When it is off, a mesh adds one entry to `warnings` if a primitive of the last row draws with a lit,
normal-mapped material, naming the mesh and each such material (one line, wrapped here):

```
mesh 'wall': generateTangents is false and it has no TANGENT, so its tangents are built from the normal alone;
the normal texture of material 'bricks' will not shade correctly
```

A mesh with `TANGENT` on only some primitives is told so instead of "it has no TANGENT", and the materials named
are those of the primitives without it; the others keep the file's tangents and shade as authored.

> [!WARNING]
> Under either value, one mesh keeps none of the file's tangents: a mesh that has `TANGENT` on only some
> primitives and lacks `NORMAL` on at least one. Its normals are generated per face for every primitive, and all
> its tangents are then built as the option says. With the option off the warning says that the file's tangents
> are not used.

> [!NOTE]
> The check follows the material each primitive draws with in the imported model. On a split mesh it
> checks the primitive's own material. Above the part limit it checks slot 7 for an unmatched primitive.
> It skips unlit materials, which never sample the normal texture, and later scene overrides.
> With `generateTangents = true`, a primitive without `TEXCOORD_0` also gets tangents from the normal
> alone and is not reported.

Changing the setting in a model's `.meta` makes the model stale, like any change to an importer's settings (see
[Database, importers and hot reload](../../assets/guides/database-and-import.md)).

`gltf_asset_importer` makes the model the primary asset. Its sub-assets have stable uuids under
`mesh/<i>`, `mesh/<i>/part/<n>`, `material/<i>`, and `texture/<i>`. Loading the model brings in the
meshes and materials, and each material brings in its textures. The settings JSON mirrors the options
(`gltf_import_options_from_json`, `gltf_import_options_to_document`).

## Shader programs

`shader_asset::built_in_programs()` is the list of shaders the renderer loads: one `shader_program_desc` per
program permutation, holding the shader's name, the entry point of each stage it has (`vertexEntry`, `pixelEntry`,
`computeEntry`; `""` for a stage it lacks) and the define strings of its pixel and vertex stages. Every pipeline
the renderer builds, and the Dear ImGui backend in editor builds, takes its shaders from this list and
nowhere else. `find_built_in(name, pixelDefines, vertexDefines)` returns one program or `NOT_FOUND`; the define
strings must match exactly (`""` means "no defines", it is not a wildcard, so `find_built_in("forward_pbr")`
fails while `find_built_in("forward_pbr", "ALPHA_MASK=0")` succeeds). `validate(library)` checks that a
`rhi::shader_library` lists a blob for its backend for every stage of the program and fails with
`SHADER_NOT_FOUND` naming the first missing shader key.

The two ambient occlusion blur passes share a four-tap filter in `ssao_blur.hlsli` and the same
binding layout. Both read visibility at `t0` and depth at `t1`, and write visibility at `u0` in
space 0. The program selects the direction and the
[storage image format](../../rhi/guides/shaders.md#match-storage-images-to-their-views).

| Program | Compute entry | Output |
| --- | --- | --- |
| `ssao_blur_h` | `cs_horizontal` | `R16_FLOAT` keeps the unclamped horizontal mean, including values above one. |
| `ssao_blur_v` | `cs_vertical` | `R8_UNORM` stores the clamped mean after applying intensity. Zero intensity writes one. |

Each program has its own compute pipeline. The renderer still dispatches once per direction.

`renderer::create` calls `validate` for each program before it creates any of the program's shaders, so its
`SHADER_NOT_FOUND` names the same key. `validate` reads the library's index, not the blob files: a blob the
index lists but the shader directory lacks passes `validate` and fails `renderer::create` when it is loaded, also
with `SHADER_NOT_FOUND`. The ImGui program is in the list in every configuration but is loaded only by an editor
build's renderer created with `renderer_desc::enableImGui` and a swapchain. Game code does not need any of this;
it is useful for checking a shader directory before starting the renderer (an export, a tool) and it is where
custom shader programs will enter later.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `static result<mesh_asset> mesh_asset::from_geometry(const mesh_geometry &, std::string name = {}, tangent_generation missingTangents = tangent_generation::FROM_UVS)` | pack and validate; how missing tangents are built |
| `static mesh_asset mesh_asset::unit_cube()`, `uv_sphere(f32 radius, u32 rings = 16, u32 segments = 32)`, `quad(f32 halfSize = 0.5f)` | primitives |
| `static result<mesh_asset> mesh_asset::parse_blob(span<const byte>)`, `vector<byte> write_blob() const` | cooked form |
| `static texture_asset texture_asset::solid_colour(...)`, `checker(...)`, `static result<texture_asset> from_rgba8(...)`, `from_image(...)`, `decode(...)`, `load_from_file(...)` | construction |
| `material_asset(material_desc, std::string name = {})`, `static material_asset fallback()`, `static result<material_asset> parse_json(string_view)`, `std::string to_json() const` | materials |
| `u32 model_asset::add_node(model_node)`, `add_mesh(const asset_id &)`, `add_material(const asset_id &)`; `vector<u32> root_nodes() const`, `children_of(u32) const`; `transform world_transform(u32) const` | models |
| `result<environment_asset> bake_environment(const equirect_image &, const environment_bake_options &, job_system *)`, `static environment_asset environment_asset::uniform(const vec3 &, u32 size = 8)` | environments |
| `MAX_ENVIRONMENT_RADIANCE`, `ENVIRONMENT_IMPORTER_VERSION` (4), `FALLBACK_ENVIRONMENT_RADIANCE` | the brightest radiance the bake integrates, the importer's cache version, the fallback grey |
| `result<gltf_import_result> gltf_importer::import(const path &, const gltf_import_options &) const`, `import_bytes(span<const byte>, const gltf_import_options &, const gltf_file_reader &) const` | glTF |
| `vector<string> gltf_mesh_sub_paths(span<const u8> partCounts)` | ordered mesh subpaths for import and prefab validation, with zero for each unsplit mesh |
| `static span<const shader_program_desc> shader_asset::built_in_programs()`, `static result<shader_asset> find_built_in(string_view name, string_view pixelDefines = {}, string_view vertexDefines = {})`, `result<void> validate(rhi::shader_library &) const` | the list of shaders the renderer loads, lookup, check against a library |
| `static result<void> renderer::register_asset_types(asset_type_registry &, importer_registry &, job_system * = nullptr)` | registration |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Rendering a frame](rendering-a-frame.md), [JPEG XL images](jpeg-xl.md), [Database, importers and hot reload](../../assets/guides/database-and-import.md), [Processes, libraries and images](../../core/guides/system.md)
- 🛠 Handbook: [Renderer module](../../renderer.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
