---
kind: header
---

[Engine](../../engine.md) → [Renderer](../renderer.md)

# gltf_importer.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/renderer/gltf_importer.h` |
| C++ guides | [Rendering](guides/index.md), [Renderer assets](guides/renderer-assets.md) |

<p>glTF 2.0 import: .gltf / .glb -&gt; CPU meshes, materials, textures and a model node tree. cgltf does the parsing in engine/src; this header carries only engine types. Unsupported features (skins, animations, <code>KHR_texture_transform</code>, unknown extensions) are warnings, and so is a normal-mapped mesh imported with <code>generateTangents</code> off; parse errors, missing buffers, non-triangle topology and unsupported accessor layouts are failures.</p>

## Structs

| File | Description |
|---|---|
| [`gltf_import_options`](gltf-importer/gltf-import-options.md) | <code>generateTangents</code> decides how a primitive gets its tangents when the file does not give them: <code>true</code> builds them from the <code>TEXCOORD_0</code> derivatives (<code>tangent_generation::FROM_UVS</code>), <code>false</code> from the normal alone (<code>FROM_NORMAL</code>), which is only right where no normal map is drawn. A mesh whose primitives all have a TANGENT (an element per vertex) keeps them under either value. In a mesh where only some primitives have one, <code>false</code> keeps those and builds the others from the normal, while <code>true</code> generates every tangent of the mesh from the UVs. One exception: in a mesh where some primitive lacks <code>NORMAL</code> the normals of all primitives are generated, and if only some of its primitives have a TANGENT, none of those is kept under either value. With <code>false</code>, a mesh gets one import warning when a lit material with a normal texture is drawn by a primitive whose tangents were built from the normal: the warning follows the resolved slots at import time. With <code>true</code> there is no tangent warning, even for a mesh without <code>TEXCOORD_0</code>, whose generated tangents come from the normal alone too. The first <code>MAX_MATERIAL_SLOTS</code> primitives retain their own slots. A later primitive reuses a slot with the same source material, preferring the last slot and then the first match. If there is no match the whole mesh keeps its last-slot fallback, but the model uses up to 32 parts with their own materials. Above that limit it uses the whole mesh and warns once. <code>scale</code> multiplies the translation and the scale of the root nodes. <code>importCameras</code> and <code>importLights</code> put glTF cameras and <code>KHR_lights_punctual</code> lights on the model&#x27;s nodes. |
| [`gltf_import_result`](gltf-importer/gltf-import-result.md) |  |

## Classes

| File | Description |
|---|---|
| [`gltf_asset_importer`](gltf-importer/gltf-asset-importer.md) | The assets-module adapter: the primary asset is the model (<code>conjure.renderer.model</code>); meshes, materials and textures are sub-assets (&quot;mesh/&lt;index&gt;&quot;, &quot;material/&lt;index&gt;&quot;, &quot;texture/&lt;index&gt;&quot;) with stable uuids. Parts use &quot;mesh/&lt;index&gt;/part/&lt;n&gt;&quot; with n starting at 1. Settings mirror <code><a href="gltf-importer/gltf-import-options.html">gltf_import_options</a></code> as { &quot;<code>generateTangents</code>&quot;: <code>true</code>, &quot;scale&quot;: 1.0, &quot;<code>importCameras</code>&quot;: <code>false</code>, &quot;<code>importLights</code>&quot;: <code>true</code>, &quot;collision&quot;: &quot;none&quot; }. Both &quot;exact&quot; and &quot;simplified&quot; publish the same &quot;collision/&lt;index&gt;&quot; geometry. Once issued, these ids keep their data for placed copies even when the choice goes back to &quot;none&quot;. The importer&#x27;s warnings become the import&#x27;s warnings. |
| [`gltf_importer`](gltf-importer/gltf-importer.md) |  |

## Enumerations

### `model_collision` {#symbol-model-collision}

```cpp
enum class model_collision : u8 {
    NONE,
    EXACT,
    SIMPLIFIED
};
```

Shapes on the nodes of a generated model prefab. Missing settings keep old models decorative.

## Type Aliases

### `gltf_collision_cooker` {#symbol-gltf-collision-cooker}

```cpp
using gltf_collision_cooker = core::result<assets::imported_asset> (*)( cpu_geometry_view geometry, u32 &retained, u32 *distinct );
```

Cook one original mesh in local space, independently of its material parts and instances. Report how many triangles remain usable. For Exact the caller also requests the number of distinct non-degenerate faces in the input, to distinguish holes from harmless duplicates.

### `gltf_file_reader` {#symbol-gltf-file-reader}

```cpp
using gltf_file_reader = std::function<core::result<std::vector<std::byte>>(std::string_view relativePath)>;
```

Reads a file next to the glTF (external buffers and images) by its relative URI.

### `material_texture_indices` {#symbol-material-texture-indices}

```cpp
using material_texture_indices = std::array<u32, MATERIAL_TEXTURE_SLOTS>;
```

How a material of the result references the result&#x27;s textures: an index into <code>gltf_import_result::textures</code> per slot, or <code>INVALID_INDEX</code>.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-GLTF_EXTENSIONS"></a><code>GLTF_EXTENSIONS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="mi">2</span>&gt;</code> | <code class="signature">{<span class="s">".gltf"</span>, <span class="s">".glb"</span>}</code> |  |
| <a id="variable-GLTF_IMPORTER_ID"></a><code>GLTF_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.renderer.gltf"</span></code> |  |
| <a id="variable-GLTF_IMPORTER_VERSION"></a><code>GLTF_IMPORTER_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">6</span></code> | Bumped whenever the importer&#x27;s output changes for some input: a cached import made by another version is stale. 2: a light without a range gets one from its intensity. 3: <code>generateTangents</code> = <code>false</code> builds tangents from the normal alone, and with it a primitive keeps its TANGENT when other primitives of its mesh have none (sweep-2026-11-12). Version 4 reuses matching materials for later primitives and reports the first substitution on each mesh. Version 5 adds numbered mesh parts when one renderer cannot draw all the materials (#373). Version 6 alpha-weights colour mips and imports the model even when a picture is missing or damaged. |
| <a id="variable-GLTF_LIGHT_RANGE_CUTOFF"></a><code>GLTF_LIGHT_RANGE_CUTOFF</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.01</span>f</code> | A point or spot light without a glTF range gets the distance at which its inverse-square falloff, intensity / d^2, drops to <code>GLTF_LIGHT_RANGE_CUTOFF</code> lux: <code>sqrt(intensity / GLTF_LIGHT_RANGE_CUTOFF)</code> metres (about 32 m for 10 cd), clamped to [<code>GLTF_MIN_LIGHT_RANGE</code>, <code>GLTF_MAX_LIGHT_RANGE</code>] because the range is also the light&#x27;s shadow far plane and bounds its light-culling tiles. Fixed at import. |
| <a id="variable-GLTF_MAX_LIGHT_RANGE"></a><code>GLTF_MAX_LIGHT_RANGE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">100.0</span>f</code> |  |
| <a id="variable-GLTF_MIN_LIGHT_RANGE"></a><code>GLTF_MIN_LIGHT_RANGE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.1</span>f</code> |  |

## Functions

### Public

#### `gltf_import_options_from_json` {#function-gltf-import-options-from-json}

<div class="function-declaration" id="function-gltf-import-options-from-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="gltf-importer/gltf-import-options.html">gltf_import_options</a>&gt; gltf_import_options_from_json(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;source);</code></pre></div>

<p>Reads the options object; missing keys keep their defaults. Fails with <code>INVALID_ARGUMENT</code> for a non-object or a wrong member type.</p>

#### `gltf_import_options_to_document` {#function-gltf-import-options-to-document}

<div class="function-declaration" id="function-gltf-import-options-to-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/json/document/json-document.html">core::json::document</a> gltf_import_options_to_document(
    <span class="k">const</span> <a href="gltf-importer/gltf-import-options.html">gltf_import_options</a> &amp;options);</code></pre></div>

<p>Writes the options object with sorted keys.</p>

#### `gltf_mesh_sub_paths` {#function-gltf-mesh-sub-paths}

<div class="function-declaration" id="function-gltf-mesh-sub-paths-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;std::string&gt; gltf_mesh_sub_paths(
    std::span&lt;<span class="k">const</span> <a href="../core/types.html#symbol-u8">u8</a>&gt; partCounts);</code></pre></div>

<p>The model&#x27;s mesh table in import order. Supply one count per whole mesh, zero for an unsplit mesh. Whole mesh paths come first, then numbered parts in mesh order, starting at part 1. A prefab conversion uses the same order to verify the model against its source sidecar.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="gltf_asset_importer"></a>
<a id="gltf_asset_importerdefault_settings"></a>
<a id="gltf_asset_importerextensions"></a>
<a id="gltf_asset_importergltf_asset_importer"></a>
<a id="gltf_asset_importergltf_asset_importer_1"></a>
<a id="gltf_asset_importerid"></a>
<a id="gltf_asset_importerimport"></a>
<a id="gltf_asset_importerversion"></a>
<a id="gltf_extensions"></a>
<a id="gltf_file_reader"></a>
<a id="gltf_import_options"></a>
<a id="gltf_import_options_from_json"></a>
<a id="gltf_import_options_to_document"></a>
<a id="gltf_import_optionsgeneratetangents"></a>
<a id="gltf_import_optionsimportcameras"></a>
<a id="gltf_import_optionsimportlights"></a>
<a id="gltf_import_optionsoperator"></a>
<a id="gltf_import_optionsscale"></a>
<a id="gltf_import_result"></a>
<a id="gltf_import_resultmaterials"></a>
<a id="gltf_import_resultmaterialtextures"></a>
<a id="gltf_import_resultmeshes"></a>
<a id="gltf_import_resultmodel"></a>
<a id="gltf_import_resulttextures"></a>
<a id="gltf_import_resultwarnings"></a>
<a id="gltf_importer"></a>
<a id="gltf_importer_id"></a>
<a id="gltf_importer_version"></a>
<a id="gltf_importergltf_importer"></a>
<a id="gltf_importergltf_importer_1"></a>
<a id="gltf_importerimport"></a>
<a id="gltf_importerimport_bytes"></a>
<a id="gltf_importeroperator"></a>
<a id="gltf_light_range_cutoff"></a>
<a id="gltf_max_light_range"></a>
<a id="gltf_min_light_range"></a>
<a id="internals-and-algorithms"></a>
<a id="material_texture_indices"></a>
<a id="other-declarations"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
