#pragma once

#include "conjure/renderer/limits.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// glTF 2.0 import (docs/design/02_renderer.md 4.2): .gltf / .glb -> CPU meshes, materials,
// textures and a model node tree. cgltf does the parsing in engine/src; this header carries only
// engine types. Unsupported features (skins, animations, KHR_texture_transform, unknown extensions)
// are warnings, and so is a normal-mapped mesh imported with generateTangents off (R20); parse
// errors, missing buffers, non-triangle topology and unsupported accessor layouts are failures.

namespace conjure::renderer {

    inline constexpr std::string_view GLTF_IMPORTER_ID = "conjure.renderer.gltf";

    /// <summary>
    /// Bumped whenever the importer's output changes for some input: a cached import made by another
    /// version is stale. 2: a light without a range gets one from its intensity. 3: generateTangents
    /// = false builds tangents from the normal alone, and with it a primitive keeps its TANGENT when
    /// other primitives of its mesh have none (sweep-2026-11-12 F391). Version 4 reuses matching
    /// materials for later primitives and reports the first substitution on each mesh (F051).
    /// Version 5 adds numbered mesh parts when one renderer cannot draw all the materials (#373).
    /// Version 6 alpha-weights colour mips and imports the model even when a picture is missing or damaged.
    /// </summary>
    inline constexpr u32 GLTF_IMPORTER_VERSION = 6;
    inline constexpr std::array<std::string_view, 2> GLTF_EXTENSIONS = {".gltf", ".glb"};

    /// <summary>
    /// The model's mesh table in import order. Supply one count per whole mesh, zero for an unsplit
    /// mesh. Whole mesh paths come first, then numbered parts in mesh order, starting at part 1.
    /// A prefab conversion uses the same order to verify the model against its source sidecar.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<std::string> gltf_mesh_sub_paths(std::span<const u8> partCounts);

    /// <summary>
    /// A point or spot light without a glTF range gets the distance at which its inverse-square falloff,
    /// intensity / d^2, drops to GLTF_LIGHT_RANGE_CUTOFF lux: sqrt(intensity / GLTF_LIGHT_RANGE_CUTOFF)
    /// metres (about 32 m for 10 cd), clamped to [GLTF_MIN_LIGHT_RANGE, GLTF_MAX_LIGHT_RANGE] because the
    /// range is also the light's shadow far plane and bounds its light-culling tiles. Fixed at import.
    /// </summary>
    inline constexpr f32 GLTF_LIGHT_RANGE_CUTOFF = 0.01f;
    inline constexpr f32 GLTF_MIN_LIGHT_RANGE = 0.1f;
    inline constexpr f32 GLTF_MAX_LIGHT_RANGE = 100.0f;

    /// <summary>Shapes on the nodes of a generated model prefab. Missing settings keep old models decorative.</summary>
    enum class model_collision : u8 {
        NONE,
        EXACT,
        SIMPLIFIED
    };

    /// <summary>
    /// Cook one original mesh in local space, independently of its material parts and instances.
    /// Report how many triangles remain usable. For Exact the caller also requests the number of
    /// distinct non-degenerate faces in the input, to distinguish holes from harmless duplicates.
    /// </summary>
    using gltf_collision_cooker = core::result<assets::imported_asset> (*)(
      cpu_geometry_view geometry, u32 &retained, u32 *distinct
    );

    /// <summary>
    /// 'generateTangents' decides how a primitive gets its tangents when the file does not give them
    /// (docs/design/02_renderer.md R20): true builds them from the TEXCOORD_0 derivatives
    /// (tangent_generation::FROM_UVS), false from the normal alone (FROM_NORMAL), which is only
    /// right where no normal map is drawn. A mesh whose primitives all have a TANGENT (an element per
    /// vertex) keeps them under either value. In a mesh where only some primitives have one, false
    /// keeps those and builds the others from the normal, while true generates every tangent of the
    /// mesh from the UVs. One exception: in a mesh where some primitive lacks NORMAL the normals of
    /// all primitives are generated, and if only some of its primitives have a TANGENT, none of those
    /// is kept under either value. With false, a mesh gets one import warning when a lit material
    /// with a normal texture is drawn by a primitive whose tangents were built from the normal: the
    /// warning follows the resolved slots at import time. With true there is no tangent warning,
    /// even for a mesh without TEXCOORD_0, whose generated tangents come from the normal alone too.
    /// The first MAX_MATERIAL_SLOTS primitives retain their own slots. A later primitive reuses a
    /// slot with the same source material, preferring the last slot and then the first match. If
    /// there is no match the whole mesh keeps its last-slot fallback, but the model uses up to 32
    /// parts with their own materials. Above that limit it uses the whole mesh and warns once.
    /// 'scale' multiplies the translation and the scale of the root nodes. 'importCameras' and
    /// 'importLights' put glTF cameras and KHR_lights_punctual lights on the model's nodes.
    /// </summary>
    struct gltf_import_options {
        bool generateTangents = true;
        f32 scale = 1.0f;
        bool importCameras = false;
        bool importLights = true;
        model_collision collision = model_collision::NONE;

        [[nodiscard]] bool operator==(const gltf_import_options &other) const noexcept = default;
    };

    /// <summary>
    /// How a material of the result references the result's textures: an index into
    /// gltf_import_result::textures per slot, or INVALID_INDEX.
    /// </summary>
    using material_texture_indices = std::array<u32, MATERIAL_TEXTURE_SLOTS>;

    struct gltf_import_result {
        std::vector<mesh_asset> meshes = {};
        std::vector<material_asset> materials = {};
        std::vector<material_texture_indices> materialTextures = {};   // one per material
        std::vector<texture_asset> textures = {};
        // mesh / material indices into the vectors above
        model_asset model = {};
        std::vector<std::string> warnings = {};
        /// <summary>One stable asset subpath per mesh, including the appended material parts.</summary>
        std::vector<std::string> meshSubPaths = {};
        /// <summary>One subpath per imported texture, numbered by its original glTF index even after a gap.</summary>
        std::vector<std::string> textureSubPaths = {};
    };

    /// <summary>
    /// Reads a file next to the glTF (external buffers and images) by its relative URI.
    /// </summary>
    using gltf_file_reader = std::function<core::result<std::vector<std::byte>>(std::string_view relativePath)>;

    class CONJURE_API gltf_importer {
        public:
            gltf_importer();
            ~gltf_importer();

            gltf_importer(const gltf_importer &) = delete;
            gltf_importer &operator=(const gltf_importer &) = delete;

        public:
            /// <summary>
            /// Imports .gltf/.glb into CPU assets. Unsupported extensions are warned and skipped. Buffers
            /// and images are read only from the model's directory and below: a URI that is absolute or
            /// climbs out of it with '..' fails with NOT_FOUND. Fails with NOT_FOUND when the file does
            /// not exist, IO_FAILURE when it cannot be read, then as import_bytes.
            /// </summary>
            [[nodiscard]] core::result<gltf_import_result> import(
              const std::filesystem::path &sourcePath,
              const gltf_import_options &options
            ) const;

            /// <summary>
            /// Imports from memory. External buffers and images are read through 'reader' (a null reader
            /// treats them as missing). A missing, unsupported or damaged picture leaves its slots empty
            /// with a warning. Other read errors fail the import. Fails with PARSE_FAILURE for malformed glTF (also an
            /// accessor or buffer view reaching past its buffer, a byteStride above 252, a node cycle,
            /// a COLOR_0 that is not VEC3 or VEC4, a mesh past 2^28 vertices or 2^30 indices, a POSITION
            /// without a buffer view whose sparse elements leave more than 2^20 vertices unset, or a
            /// material factor, imported light or camera value or node transform that is not finite, as
            /// 1e999 or nan in the file reads), NOT_FOUND for a missing buffer and UNSUPPORTED for
            /// points / lines topology or an accessor layout the importer cannot read. Node hierarchies of
            /// any depth import without recursion; a root the scene lists more than once is imported once,
            /// with a warning.
            /// </summary>
            [[nodiscard]] core::result<gltf_import_result> import_bytes(
              std::span<const std::byte> bytes,
              const gltf_import_options &options,
              const gltf_file_reader &reader
            ) const;
    };

    /// <summary>
    /// The assets-module adapter: the primary asset is the model (conjure.renderer.model); meshes,
    /// materials and textures are sub-assets ("mesh/<index>", "material/<index>", "texture/<index>")
    /// with stable uuids. Parts use "mesh/<index>/part/<n>" with n starting at 1.
    /// Settings mirror gltf_import_options as
    /// { "generateTangents": true, "scale": 1.0, "importCameras": false, "importLights": true, "collision": "none" }.
    /// Both "exact" and "simplified" publish the same "collision/<index>" geometry. Once issued,
    /// these ids keep their data for placed copies even when the choice goes back to "none".
    /// The importer's warnings become the import's warnings.
    /// </summary>
    class CONJURE_API gltf_asset_importer final : public assets::asset_importer {
        private:
            gltf_collision_cooker mCookCollision = nullptr;

        public:
            gltf_asset_importer();
            explicit gltf_asset_importer(gltf_collision_cooker cooker);
            ~gltf_asset_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::json::document default_settings() const override;
            [[nodiscard]] core::json::document describe_settings() const override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    /// <summary>
    /// Reads the options object; missing keys keep their defaults. Fails with INVALID_ARGUMENT for a
    /// non-object or a wrong member type.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<gltf_import_options> gltf_import_options_from_json(
      const core::json::value &source
    );

    /// <summary>
    /// Writes the options object with sorted keys.
    /// </summary>
    [[nodiscard]] CONJURE_API core::json::document gltf_import_options_to_document(const gltf_import_options &options);
}
