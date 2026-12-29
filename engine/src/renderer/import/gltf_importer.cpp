#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/jpeg_xl.h"
#include "conjure/renderer/log_category.h"
#include "conjure/renderer/renderer_error.h"
#include "renderer/assets/blob_io.h"
#include "renderer/import/file_bytes.h"
#include "renderer/import/tangent_generator.h"

#include "conjure/assets/assets_error.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/memory/tracked_allocation.h"
#include "conjure/core/vfs/path_utils.h"

#include <cgltf.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <span>
#include <utility>
#include <vector>

// glTF 2.0 through cgltf (docs/design/02_renderer.md 4.2). cgltf parses the JSON / GLB container;
// buffers are resolved here (GLB chunk, data URI, or the caller's reader) so the importer never
// touches the file system itself and runs unchanged on the asset pipeline's worker threads.

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr std::string_view KEY_GENERATE_TANGENTS = "generateTangents";
    constexpr std::string_view KEY_SCALE = "scale";
    constexpr std::string_view KEY_IMPORT_CAMERAS = "importCameras";
    constexpr std::string_view KEY_IMPORT_LIGHTS = "importLights";
    constexpr std::string_view KEY_COLLISION = "collision";

    constexpr int GLTF_FILTER_NEAREST = 9728;
    constexpr int GLTF_FILTER_NEAREST_MIPMAP_NEAREST = 9984;
    constexpr int GLTF_FILTER_NEAREST_MIPMAP_LINEAR = 9986;
    constexpr int GLTF_WRAP_CLAMP = 33071;
    constexpr int GLTF_WRAP_MIRROR = 33648;
    constexpr int GLTF_WRAP_REPEAT = 10497;

    // glTF caps byteStride at 252; cgltf does not, and cgltf_validate multiplies the stride by the
    // element count without an overflow check.
    constexpr cgltf_size MAX_BYTE_STRIDE = 252;

    // The vertex and index limits of a mesh asset (mesh_asset.cpp), checked before an accessor is
    // unpacked. A sparse accessor without a buffer view has a count no file data bounds, so a file of
    // a few hundred bytes could otherwise ask for tens of gigabytes before from_geometry refused the
    // mesh, and the failed allocation ends the process (code sweep A8-1).
    constexpr usize MAX_IMPORTED_VERTICES = usize{1} << 28;
    constexpr usize MAX_IMPORTED_INDICES = usize{1} << 30;
    constexpr usize MAX_MESH_PARTS = 32;

    // A view-less sparse POSITION accessor is all zeros except its sparse elements, so only those are
    // file data. The rest are vertices at the origin that no byte of the file backs; without this cap a
    // file of a few hundred bytes could still commit 12 GB or more below the mesh limit (code sweep A8-1).
    constexpr usize MAX_UNBACKED_VERTICES = usize{1} << 20;

    constexpr std::array<std::string_view, 3> SUPPORTED_EXTENSIONS = {
      "KHR_materials_emissive_strength", "KHR_materials_unlit", "KHR_lights_punctual"
    };

    /// <summary>
    /// cgltf allocates through these hooks so its memory is counted by core::memory like everything
    /// else (CONVENTIONS.md 3: no malloc outside core::memory). tracked_free needs the size back, so
    /// every block carries it in a 16-byte header.
    /// </summary>
    constexpr usize GLTF_IMPORTER_ALLOCATION_HEADER = core::memory::DEFAULT_ALIGNMENT;

    void *gltf_alloc(void *, cgltf_size size) {
        const usize total = static_cast<usize>(size) + GLTF_IMPORTER_ALLOCATION_HEADER;
        void *block = core::memory::tracked_allocate(total, core::memory::DEFAULT_ALIGNMENT);
        if (block == nullptr) {
            return nullptr;
        }
        std::memcpy(block, &total, sizeof(total));
        return static_cast<std::byte *>(block) + GLTF_IMPORTER_ALLOCATION_HEADER;
    }

    void gltf_free(void *, void *pointer) {
        if (pointer == nullptr) {
            return;
        }
        std::byte *block = static_cast<std::byte *>(pointer) - GLTF_IMPORTER_ALLOCATION_HEADER;
        usize total = 0;
        std::memcpy(&total, block, sizeof(total));
        core::memory::tracked_free(block, total);
    }

    [[nodiscard]] cgltf_options make_options() noexcept {
        cgltf_options options = {};
        options.memory.alloc_func = &gltf_alloc;
        options.memory.free_func = &gltf_free;
        return options;
    }

    /// <summary>
    /// Owns the cgltf document and the buffer storage resolved for it.
    /// </summary>
    struct gltf_document {
        cgltf_data *data = nullptr;
        std::vector<std::vector<std::byte>> ownedBuffers = {};

        gltf_document() = default;
        ~gltf_document() {
            if (data != nullptr) {
                cgltf_free(data);
            }
        }

        gltf_document(const gltf_document &) = delete;
        gltf_document &operator=(const gltf_document &) = delete;
    };

    [[nodiscard]] core::error parse_failure(std::string_view detail) {
        return core::make_error(core::error_code::PARSE_FAILURE, "gltf: {}", detail);
    }

    /// <summary>
    /// PARSE_FAILURE naming 'owner' and 'field' unless every value is finite. cgltf reads numbers with
    /// atof, so a valid JSON number such as 1e999 (or 1e39, past the f32 range) arrives as an infinity
    /// and a bare nan as NaN. Neither may reach an asset: material and model payloads are JSON, which
    /// has no such number (the json writer traps on one, code sweep A2-2 and A8-2), and a non-finite
    /// factor, light, camera or transform shades or places nothing sensibly (L-err-1).
    /// </summary>
    [[nodiscard]] core::result<void> require_finite(
      std::string_view owner,
      std::string_view field,
      std::span<const f32> values
    ) {
        const bool finite = std::ranges::all_of(values, [](f32 value) {
            return std::isfinite(value);
        });
        if (finite) {
            return core::result<void>();
        }
        return parse_failure(std::format("{}: {} is not a finite number", owner, field));
    }

    [[nodiscard]] core::result<void> require_finite(std::string_view owner, std::string_view field, f32 value) {
        return require_finite(owner, field, std::span<const f32>(&value, 1));
    }

    [[nodiscard]] core::result<void> require_finite(
      std::string_view owner,
      std::string_view field,
      const math::vec3 &value
    ) {
        return require_finite(owner, field, std::span<const f32>(glm::value_ptr(value), 3));
    }

    [[nodiscard]] core::result<void> require_finite(
      std::string_view owner,
      std::string_view field,
      const math::vec4 &value
    ) {
        return require_finite(owner, field, std::span<const f32>(glm::value_ptr(value), 4));
    }

    [[nodiscard]] std::string_view name_or_empty(const char *name) noexcept {
        return name != nullptr ? std::string_view(name) : std::string_view();
    }

    [[nodiscard]] std::string_view cgltf_result_name(cgltf_result result) noexcept {
        switch (result) {
            case cgltf_result_success:
                return "success";
            case cgltf_result_data_too_short:
                return "data too short";
            case cgltf_result_unknown_format:
                return "unknown format";
            case cgltf_result_invalid_json:
                return "invalid JSON";
            case cgltf_result_invalid_gltf:
                return "invalid glTF";
            case cgltf_result_invalid_options:
                return "invalid options";
            case cgltf_result_file_not_found:
                return "file not found";
            case cgltf_result_io_error:
                return "I/O error";
            case cgltf_result_out_of_memory:
                return "out of memory";
            case cgltf_result_legacy_gltf:
                return "legacy glTF 1.0";
            default:
                return "unknown error";
        }
    }

    [[nodiscard]] u32 index_of(const cgltf_data &data, const cgltf_material *material) noexcept {
        return material == nullptr ? INVALID_INDEX : static_cast<u32>(material - data.materials);
    }

    [[nodiscard]] u32 index_of(const cgltf_data &data, const cgltf_texture *texture) noexcept {
        return texture == nullptr ? INVALID_INDEX : static_cast<u32>(texture - data.textures);
    }

    [[nodiscard]] u32 index_of(const cgltf_data &data, const cgltf_mesh *mesh) noexcept {
        return mesh == nullptr ? INVALID_INDEX : static_cast<u32>(mesh - data.meshes);
    }

    /// <summary>
    /// Resolves every buffer: the GLB binary chunk, an embedded data URI or a file read through
    /// 'reader'. A null reader makes external files fail with NOT_FOUND.
    /// </summary>
    [[nodiscard]] core::result<void> resolve_buffers(gltf_document &document, const gltf_file_reader &reader) {
        cgltf_data &data = *document.data;
        document.ownedBuffers.resize(data.buffers_count);
        for (cgltf_size index = 0; index < data.buffers_count; ++index) {
            cgltf_buffer &buffer = data.buffers[index];
            if (buffer.data != nullptr) {
                continue;
            }
            if (buffer.uri == nullptr) {
                if (data.bin == nullptr || data.bin_size < buffer.size) {
                    return core::make_error(core::error_code::NOT_FOUND, "gltf: buffer {} has no data", index);
                }
                buffer.data = const_cast<void *>(data.bin);
                buffer.data_free_method = cgltf_data_free_method_none;
                continue;
            }
            const std::string_view uri(buffer.uri);
            if (uri.starts_with("data:")) {
                const usize comma = uri.find(',');
                if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64")) {
                    return parse_failure(std::format("buffer {} has a data URI that is not base64", index));
                }
                const cgltf_options options = make_options();
                void *decoded = nullptr;
                const cgltf_result result = cgltf_load_buffer_base64(
                  &options,
                  buffer.size,
                  buffer.uri + comma + 1,
                  &decoded
                );
                if (result != cgltf_result_success || decoded == nullptr) {
                    return parse_failure(std::format("buffer {} base64 data does not decode", index));
                }
                buffer.data = decoded;
                buffer.data_free_method = cgltf_data_free_method_memory_free;
                continue;
            }
            if (!reader) {
                return core::make_error(core::error_code::NOT_FOUND, "gltf: external buffer '{}' cannot be read", uri);
            }
            std::string path(uri);
            cgltf_decode_uri(path.data());
            path.resize(std::strlen(path.c_str()));
            core::result<std::vector<std::byte>> bytes = reader(path);
            if (!bytes.has_value()) {
                return core::make_error(
                  core::error_code::NOT_FOUND,
                  "gltf: external buffer '{}': {}",
                  path,
                  bytes.get_error().message()
                );
            }
            if (bytes.value().size() < buffer.size) {
                return parse_failure(std::format("external buffer '{}' is shorter than declared", path));
            }
            document.ownedBuffers[index] = std::move(bytes).value();
            buffer.data = document.ownedBuffers[index].data();
            buffer.data_free_method = cgltf_data_free_method_none;
        }
        return core::result<void>();
    }

    /// <summary>
    /// Bounds what cgltf_validate multiplies without overflow checks, so its range checks cannot wrap:
    /// every buffer view lies inside its resolved buffer with a byteStride of at most 252, and no
    /// accessor or sparse block has more elements than its views have bytes. cgltf parses offsets as
    /// at most 2^63 - 1, so offset + stride * (count - 1) + element size stays below 2^64. Reads no
    /// buffer data, unlike cgltf_validate, which scans index data through the views.
    /// </summary>
    [[nodiscard]] core::result<void> check_view_ranges(const cgltf_data &data) {
        for (cgltf_size index = 0; index < data.buffer_views_count; ++index) {
            const cgltf_buffer_view &view = data.buffer_views[index];
            const bool outside = view.buffer == nullptr || view.offset > view.buffer->size
              || view.size > view.buffer->size - view.offset;
            if (outside) {
                return parse_failure(std::format("invalid document: buffer view {} lies outside its buffer", index));
            }
            if (view.stride > MAX_BYTE_STRIDE) {
                return parse_failure(
                  std::format("invalid document: buffer view {} has a byteStride above {}", index, MAX_BYTE_STRIDE)
                );
            }
        }
        for (cgltf_size index = 0; index < data.accessors_count; ++index) {
            const cgltf_accessor &accessor = data.accessors[index];
            const cgltf_accessor_sparse &sparse = accessor.sparse;
            const bool denseTooLong = accessor.buffer_view != nullptr && accessor.count > accessor.buffer_view->size;
            // cgltf_parse requires both sparse views, so they are set whenever is_sparse is.
            const bool sparseTooLong = accessor.is_sparse
              && (sparse.count > accessor.count || sparse.count > sparse.indices_buffer_view->size
                  || sparse.count > sparse.values_buffer_view->size);
            if (denseTooLong || sparseTooLong) {
                return parse_failure(
                  std::format("invalid document: accessor {} has more elements than its buffer views hold", index)
                );
            }
        }
        return core::result<void>();
    }

    [[nodiscard]] core::result<std::vector<f32>> unpack_floats(const cgltf_accessor &accessor, cgltf_size components) {
        const cgltf_size available = cgltf_num_components(accessor.type);
        if (available < components) {
            return core::make_error(
              core::error_code::UNSUPPORTED,
              "gltf: accessor has {} components, {} needed",
              available,
              components
            );
        }
        if (accessor.count == 0 || (accessor.buffer_view == nullptr && !accessor.is_sparse)) {
            return core::make_error(core::error_code::UNSUPPORTED, "gltf: accessor without data");
        }
        std::vector<f32> values(accessor.count * available);
        const cgltf_size unpacked = cgltf_accessor_unpack_floats(&accessor, values.data(), values.size());
        if (unpacked != values.size()) {
            return core::make_error(core::error_code::UNSUPPORTED, "gltf: accessor layout cannot be unpacked");
        }
        if (available == components) {
            return values;
        }
        std::vector<f32> narrowed(accessor.count * components);
        for (cgltf_size element = 0; element < accessor.count; ++element) {
            for (cgltf_size component = 0; component < components; ++component) {
                narrowed[element * components + component] = values[element * available + component];
            }
        }
        return narrowed;
    }

    [[nodiscard]] core::result<std::vector<u32>> triangulate(const cgltf_primitive &primitive, u32 vertexCount) {
        std::vector<u32> sequence = {};
        if (primitive.indices != nullptr) {
            const cgltf_accessor &accessor = *primitive.indices;
            if (accessor.buffer_view == nullptr && !accessor.is_sparse) {
                return core::make_error(core::error_code::UNSUPPORTED, "gltf: index accessor without data");
            }
            // cgltf_accessor_read_index reads 0 for every element of a sparse accessor, which made each
            // triangle (0, 0, 0). Refusing it also leaves no index accessor without a view: every count
            // left is bounded by the bytes of its view (code sweep A8-1).
            if (accessor.is_sparse) {
                return core::make_error(
                  core::error_code::UNSUPPORTED,
                  "gltf: sparse index accessors are not supported"
                );
            }
            if (accessor.count > MAX_IMPORTED_INDICES) {
                return parse_failure("index accessor exceeds the index limit");
            }
            sequence.resize(accessor.count);
            for (cgltf_size index = 0; index < accessor.count; ++index) {
                const cgltf_size value = cgltf_accessor_read_index(&accessor, index);
                if (value >= vertexCount) {
                    return parse_failure("index out of range");
                }
                sequence[index] = static_cast<u32>(value);
            }
        } else {
            sequence.resize(vertexCount);
            for (u32 index = 0; index < vertexCount; ++index) {
                sequence[index] = index;
            }
        }

        // A strip or a fan makes three indices of every index after the second.
        const bool list = primitive.type == cgltf_primitive_type_triangles;
        if (!list && sequence.size() > 2 && sequence.size() - 2 > MAX_IMPORTED_INDICES / 3) {
            return parse_failure("primitive exceeds the index limit");
        }
        std::vector<u32> triangles = {};
        switch (primitive.type) {
            case cgltf_primitive_type_triangles: {
                if (sequence.size() < 3) {
                    return parse_failure("triangle list with fewer than three indices");
                }
                triangles.assign(
                  sequence.begin(),
                  sequence.begin() + static_cast<isize>(sequence.size() - sequence.size() % 3)
                );
                break;
            }
            case cgltf_primitive_type_triangle_strip: {
                if (sequence.size() < 3) {
                    return parse_failure("triangle strip with fewer than three indices");
                }
                for (usize index = 0; index + 2 < sequence.size(); ++index) {
                    if (index % 2 == 0) {
                        triangles.insert(triangles.end(), {sequence[index], sequence[index + 1], sequence[index + 2]});
                    } else {
                        triangles.insert(triangles.end(), {sequence[index + 1], sequence[index], sequence[index + 2]});
                    }
                }
                break;
            }
            case cgltf_primitive_type_triangle_fan: {
                if (sequence.size() < 3) {
                    return parse_failure("triangle fan with fewer than three indices");
                }
                for (usize index = 1; index + 1 < sequence.size(); ++index) {
                    triangles.insert(triangles.end(), {sequence[0], sequence[index], sequence[index + 1]});
                }
                break;
            }
            default: {
                return core::make_error(core::error_code::UNSUPPORTED, "gltf: points and lines are not supported");
            }
        }
        return triangles;
    }

    /// <summary>
    /// The name the material asset of a glTF material gets: its own, or "material_<index>".
    /// </summary>
    [[nodiscard]] std::string material_asset_name(const cgltf_data &data, const cgltf_material &material) {
        return material.name != nullptr ? std::string(material.name)
          : std::format("material_{}", index_of(data, &material));
    }

    /// <summary>
    /// One imported glTF mesh and where the tangents of its primitives came from (R20). A mesh whose
    /// primitives all have a usable TANGENT (one element per vertex) keeps them, and a mesh where none
    /// has one gets them built as the caller's tangent_generation says. A mixed mesh, with TANGENT on
    /// some primitives only, keeps it there under FROM_NORMAL and builds the others from the normal;
    /// under FROM_UVS, the default, all of its tangents are generated from the UVs, as before code
    /// sweep F391. A mixed mesh whose normals are generated (a primitive has no usable NORMAL) keeps
    /// none of the file's tangents under either value.
    /// </summary>
    struct imported_mesh {
        mesh_asset asset = {};
        std::vector<bool> fileTangents = {};    // one per primitive: its tangents are the file's TANGENT
        bool unusedTangents = false;            // a mixed mesh whose normals are generated: no TANGENT kept
    };

    /// <summary>
    /// The vertices one primitive owns in the concatenated arrays of its mesh.
    /// </summary>
    struct primitive_vertices {
        u32 first = 0;
        u32 count = 0;
    };

    // The first slots can each have a different scene override, even when they share a source material.
    // Preserve the old last-slot choice when it matches. Otherwise reuse the first matching slot.
    [[nodiscard]] u32 material_slot(const cgltf_mesh &mesh, cgltf_size part) noexcept {
        if (part < MAX_MATERIAL_SLOTS) {
            return static_cast<u32>(part);
        }
        constexpr u32 LAST_SLOT = MAX_MATERIAL_SLOTS - 1;
        const cgltf_material *material = mesh.primitives[part].material;
        if (mesh.primitives[LAST_SLOT].material == material) {
            return LAST_SLOT;
        }
        for (u32 slot = 0; slot < LAST_SLOT; ++slot) {
            if (mesh.primitives[slot].material == material) {
                return slot;
            }
        }
        return LAST_SLOT;
    }

    // Report only the first material substitution per mesh. The part numbers match the order in the file.
    [[nodiscard]] std::string material_slot_warning(
      const cgltf_data &data,
      const cgltf_mesh &mesh,
      const mesh_asset &asset
    ) {
        for (cgltf_size part = MAX_MATERIAL_SLOTS; part < mesh.primitives_count; ++part) {
            const u32 slot = asset.submeshes()[part].materialSlot;
            const cgltf_material *source = mesh.primitives[part].material;
            const cgltf_material *drawn = mesh.primitives[slot].material;
            if (source == drawn) {
                continue;
            }
            const auto describe = [&data](const cgltf_material *material) {
                if (material == nullptr) {
                    return std::string("the default material");
                }
                return std::format(
                  "'{}' (material {})", material_asset_name(data, *material), index_of(data, material)
                );
            };
            return std::format(
              "Mesh '{}' part {} uses {}, which does not appear in its first {} parts. It draws with {} from "
              "Materials [{}]. Reorder the parts so each material appears in the first {}, or split the mesh.",
              asset.name(),
              part + 1,
              describe(source),
              MAX_MATERIAL_SLOTS,
              describe(drawn),
              slot,
              MAX_MATERIAL_SLOTS
            );
        }
        return {};
    }

    struct mesh_part {
        mesh_asset asset = {};
        std::array<u32, MAX_MATERIAL_SLOTS> materials = {};
        u32 gltfMesh = 0;
        u32 number = 0;
    };

    struct part_primitive {
        usize index = 0;
        u32 slot = 0;
    };

    // Every primitive owns a disjoint vertex range. Keep the mesh-wide decisions about missing attributes
    // and tangents, then pack one part at a time. No other part contributes to a vertex's normal or tangent.
    [[nodiscard]] core::result<void> append_mesh_parts(
      const cgltf_data &data,
      const cgltf_mesh &mesh,
      const mesh_geometry &geometry,
      std::span<const primitive_vertices> ranges,
      const mesh_asset &whole,
      tangent_generation missingTangents,
      std::vector<mesh_part> &parts
    ) {
        if (mesh.primitives_count <= MAX_MATERIAL_SLOTS) {
            return core::result<void>();
        }
        // Assign the remaining materials in order of first use, including a missing material. Only a
        // primitive that the whole mesh would draw with the wrong material needs a new slot.
        std::vector<const cgltf_material *> extra = {};
        std::vector<std::vector<part_primitive>> groups = {};
        for (usize index = MAX_MATERIAL_SLOTS; index < mesh.primitives_count; ++index) {
            const cgltf_material *material = mesh.primitives[index].material;
            if (mesh.primitives[geometry.submeshMaterialSlots[index]].material == material) {
                if (!groups.empty()) {
                    groups.front().push_back({index, geometry.submeshMaterialSlots[index]});
                }
                continue;
            }
            if (groups.empty()) {
                groups.emplace_back();
                for (usize earlier = 0; earlier < index; ++earlier) {
                    groups.front().push_back({earlier, geometry.submeshMaterialSlots[earlier]});
                }
            }
            const auto match = std::find(extra.begin(), extra.end(), material);
            const usize ordinal = static_cast<usize>(match - extra.begin());
            if (match == extra.end()) {
                if (extra.size() == (MAX_MESH_PARTS - 1) * MAX_MATERIAL_SLOTS) {
                    return core::result<void>();   // Leave the whole mesh and its substitution warning.
                }
                extra.push_back(material);
                if (ordinal % MAX_MATERIAL_SLOTS == 0) {
                    groups.emplace_back();
                }
            }
            groups[1 + ordinal / MAX_MATERIAL_SLOTS].push_back({index, static_cast<u32>(ordinal % MAX_MATERIAL_SLOTS)});
        }

        for (usize group = 0; group < groups.size(); ++group) {
            mesh_part part = {};
            part.materials.fill(INVALID_INDEX);
            part.gltfMesh = index_of(data, &mesh);
            part.number = static_cast<u32>(group + 1);
            mesh_geometry slice = {};
            for (const part_primitive &primitive : groups[group]) {
                const primitive_vertices range = ranges[primitive.index];
                const u32 base = static_cast<u32>(slice.positions.size());
                const auto append = [range](const auto &source, auto &target) {
                    if (!source.empty()) {
                        const auto values = std::span(source).subspan(range.first, range.count);
                        target.insert(target.end(), values.begin(), values.end());
                    }
                };
                append(geometry.positions, slice.positions);
                append(geometry.normals, slice.normals);
                append(geometry.tangents, slice.tangents);
                append(geometry.uv0, slice.uv0);
                append(geometry.uv1, slice.uv1);
                append(geometry.colours, slice.colours);
                const submesh &source = whole.submeshes()[primitive.index];
                const auto indices = std::span(geometry.indices).subspan(source.firstIndex, source.indexCount);
                for (const u32 index : indices) {
                    slice.indices.push_back(base + (index - range.first));
                }
                slice.submeshIndexCounts.push_back(source.indexCount);
                slice.submeshMaterialSlots.push_back(primitive.slot);
                part.materials[primitive.slot] = index_of(data, mesh.primitives[primitive.index].material);
            }
            // The mesh blob reader bounds names in bytes. Avoid cutting through a UTF-8 character.
            const std::string suffix = std::format(" part {}", part.number);
            std::string name = whole.name().size() > detail::MAX_BLOB_NAME_LENGTH - suffix.size()
              ? std::format("mesh_{}", part.gltfMesh)
              : std::string(whole.name());
            name += suffix;
            CONJURE_TRY_ASSIGN(part.asset, mesh_asset::from_geometry(slice, std::move(name), missingTangents));
            parts.push_back(std::move(part));
        }
        return core::result<void>();
    }

    [[nodiscard]] core::result<imported_mesh> import_mesh(
      const cgltf_data &data,
      const cgltf_mesh &mesh,
      std::string name,
      tangent_generation missingTangents,
      std::vector<mesh_part> &parts
    ) {
        // Every primitive becomes one submesh; the geometry arrays are concatenated with offsets.
        mesh_geometry geometry = {};
        std::vector<primitive_vertices> vertexRanges = {};
        std::vector<bool> fileTangents = {};
        bool anyNormals = false;
        bool anyUv0 = false;
        bool anyUv1 = false;
        bool anyColours = false;
        for (cgltf_size primitiveIndex = 0; primitiveIndex < mesh.primitives_count; ++primitiveIndex) {
            const cgltf_primitive &primitive = mesh.primitives[primitiveIndex];
            for (cgltf_size attributeIndex = 0; attributeIndex < primitive.attributes_count; ++attributeIndex) {
                const cgltf_attribute &attribute = primitive.attributes[attributeIndex];
                anyNormals = anyNormals || attribute.type == cgltf_attribute_type_normal;
                anyUv0 = anyUv0 || (attribute.type == cgltf_attribute_type_texcoord && attribute.index == 0);
                anyUv1 = anyUv1 || (attribute.type == cgltf_attribute_type_texcoord && attribute.index == 1);
                anyColours = anyColours || (attribute.type == cgltf_attribute_type_color && attribute.index == 0);
            }
        }
        // A mesh whose primitives disagree on normals falls back to generated ones for all of them; the
        // common case is uniform attributes across primitives.
        bool allNormals = anyNormals;

        for (cgltf_size primitiveIndex = 0; primitiveIndex < mesh.primitives_count; ++primitiveIndex) {
            const cgltf_primitive &primitive = mesh.primitives[primitiveIndex];
            const cgltf_accessor *positions = nullptr;
            const cgltf_accessor *normals = nullptr;
            const cgltf_accessor *tangents = nullptr;
            const cgltf_accessor *uv0 = nullptr;
            const cgltf_accessor *uv1 = nullptr;
            const cgltf_accessor *colours = nullptr;
            for (cgltf_size attributeIndex = 0; attributeIndex < primitive.attributes_count; ++attributeIndex) {
                const cgltf_attribute &attribute = primitive.attributes[attributeIndex];
                switch (attribute.type) {
                    case cgltf_attribute_type_position: {
                        positions = attribute.data;
                        break;
                    }
                    case cgltf_attribute_type_normal: {
                        normals = attribute.data;
                        break;
                    }
                    case cgltf_attribute_type_tangent: {
                        tangents = attribute.data;
                        break;
                    }
                    case cgltf_attribute_type_texcoord: {
                        if (attribute.index == 0) {
                            uv0 = attribute.data;
                        } else if (attribute.index == 1) {
                            uv1 = attribute.data;
                        }
                        break;
                    }
                    case cgltf_attribute_type_color: {
                        if (attribute.index == 0) {
                            colours = attribute.data;
                        }
                        break;
                    }
                    default: {
                        break;
                    }
                }
            }
            if (positions == nullptr) {
                return parse_failure(std::format("mesh '{}' primitive {} has no POSITION", name, primitiveIndex));
            }
            if (positions->count > MAX_IMPORTED_VERTICES - geometry.positions.size()) {
                return parse_failure(std::format("mesh '{}' exceeds the vertex limit", name));
            }
            // check_view_ranges keeps sparse.count at or below count.
            if (positions->buffer_view == nullptr && positions->is_sparse
                && positions->count - positions->sparse.count > MAX_UNBACKED_VERTICES) {
                return parse_failure(
                  std::format(
                    "mesh '{}' primitive {}: a POSITION without a buffer view has more than {} vertices no "
                    "sparse element sets",
                    name,
                    primitiveIndex,
                    MAX_UNBACKED_VERTICES
                  )
                );
            }
            const u32 baseVertex = static_cast<u32>(geometry.positions.size());
            const u32 vertexCount = static_cast<u32>(positions->count);

            std::vector<f32> positionValues = {};
            CONJURE_TRY_ASSIGN(positionValues, unpack_floats(*positions, 3));
            for (u32 vertex = 0; vertex < vertexCount; ++vertex) {
                geometry.positions.emplace_back(
                  positionValues[vertex * 3],
                  positionValues[vertex * 3 + 1],
                  positionValues[vertex * 3 + 2]
                );
            }
            if (normals != nullptr && normals->count == vertexCount) {
                std::vector<f32> values = {};
                CONJURE_TRY_ASSIGN(values, unpack_floats(*normals, 3));
                for (u32 vertex = 0; vertex < vertexCount; ++vertex) {
                    geometry.normals.emplace_back(values[vertex * 3], values[vertex * 3 + 1], values[vertex * 3 + 2]);
                }
            } else {
                allNormals = false;
            }
            const bool usableTangent = tangents != nullptr && tangents->count == vertexCount;
            if (usableTangent) {
                std::vector<f32> values = {};
                CONJURE_TRY_ASSIGN(values, unpack_floats(*tangents, 4));
                for (u32 vertex = 0; vertex < vertexCount; ++vertex) {
                    geometry.tangents.emplace_back(
                      values[vertex * 4],
                      values[vertex * 4 + 1],
                      values[vertex * 4 + 2],
                      values[vertex * 4 + 3] < 0.0f ? -1.0f : 1.0f
                    );
                }
            } else {
                // A placeholder per vertex keeps the array in step with the positions; it is replaced
                // or the whole array dropped once every primitive is read.
                geometry.tangents.resize(geometry.tangents.size() + vertexCount, math::vec4(0.0f));
            }
            vertexRanges.push_back(primitive_vertices{baseVertex, vertexCount});
            fileTangents.push_back(usableTangent);
            if (anyUv0) {
                if (uv0 != nullptr && uv0->count == vertexCount) {
                    std::vector<f32> values = {};
                    CONJURE_TRY_ASSIGN(values, unpack_floats(*uv0, 2));
                    for (u32 vertex = 0; vertex < vertexCount; ++vertex) {
                        geometry.uv0.emplace_back(values[vertex * 2], values[vertex * 2 + 1]);
                    }
                } else {
                    geometry.uv0.resize(geometry.uv0.size() + vertexCount, math::vec2(0.0f));
                }
            }
            if (anyUv1) {
                if (uv1 != nullptr && uv1->count == vertexCount) {
                    std::vector<f32> values = {};
                    CONJURE_TRY_ASSIGN(values, unpack_floats(*uv1, 2));
                    for (u32 vertex = 0; vertex < vertexCount; ++vertex) {
                        geometry.uv1.emplace_back(values[vertex * 2], values[vertex * 2 + 1]);
                    }
                } else {
                    geometry.uv1.resize(geometry.uv1.size() + vertexCount, math::vec2(0.0f));
                }
            }
            if (anyColours) {
                if (colours != nullptr && colours->count == vertexCount) {
                    const cgltf_size components = cgltf_num_components(colours->type);
                    if (components != 3 && components != 4) {
                        return parse_failure(
                          std::format(
                            "mesh '{}' primitive {}: COLOR_0 must be VEC3 or VEC4, not {} components",
                            name,
                            primitiveIndex,
                            components
                          )
                        );
                    }
                    std::vector<f32> values = {};
                    CONJURE_TRY_ASSIGN(values, unpack_floats(*colours, components));
                    for (u32 vertex = 0; vertex < vertexCount; ++vertex) {
                        const f32 alpha = components >= 4 ? values[vertex * components + 3] : 1.0f;
                        geometry.colours.emplace_back(
                          values[vertex * components],
                          values[vertex * components + 1],
                          values[vertex * components + 2],
                          alpha
                        );
                    }
                } else {
                    geometry.colours.resize(geometry.colours.size() + vertexCount, math::vec4(1.0f));
                }
            }

            std::vector<u32> triangles = {};
            CONJURE_TRY_ASSIGN(triangles, triangulate(primitive, vertexCount));
            if (triangles.size() > MAX_IMPORTED_INDICES - geometry.indices.size()) {
                return parse_failure(std::format("mesh '{}' exceeds the index limit", name));
            }
            for (u32 &index : triangles) {
                index += baseVertex;
            }
            geometry.indices.insert(geometry.indices.end(), triangles.begin(), triangles.end());
            geometry.submeshIndexCounts.push_back(static_cast<u32>(triangles.size()));
            geometry.submeshMaterialSlots.push_back(material_slot(mesh, primitiveIndex));
        }
        if (!allNormals) {
            geometry.normals.clear();
        }
        // Tangents (R20). With FROM_NORMAL a mesh that has TANGENT on some primitives only keeps it
        // there, and the other primitives get theirs built here from the file's normals. Everything is
        // left to from_geometry instead when no primitive has a usable TANGENT, when such a mixed mesh
        // has generated normals (the normals the missing tangents need exist only once from_geometry has
        // given every triangle corner a vertex of its own), and for a mixed mesh under FROM_UVS, the
        // default, whose tangents were all generated from the UVs before F391 decided the FROM_NORMAL
        // case only.
        const usize keptCount = static_cast<usize>(std::count(fileTangents.begin(), fileTangents.end(), true));
        const bool mixedTangents = keptCount != 0 && keptCount != fileTangents.size();
        const bool unusedTangents = mixedTangents && !allNormals;
        const bool keepMixed = mixedTangents && missingTangents == tangent_generation::FROM_NORMAL;
        if (keptCount == 0 || unusedTangents || (mixedTangents && !keepMixed)) {
            geometry.tangents.clear();
            fileTangents.assign(fileTangents.size(), false);
        } else if (keepMixed) {
            const std::vector<math::vec4> builtTangents = detail::missing_tangents(
              geometry.positions,
              geometry.normals,
              geometry.uv0,
              geometry.indices,
              missingTangents
            );
            for (usize primitiveIndex = 0; primitiveIndex < vertexRanges.size(); ++primitiveIndex) {
                if (fileTangents[primitiveIndex]) {
                    continue;
                }
                const primitive_vertices &range = vertexRanges[primitiveIndex];
                const std::span<const math::vec4> source = std::span<const math::vec4>(builtTangents).subspan(
                  range.first,
                  range.count
                );
                std::ranges::copy(source, std::span<math::vec4>(geometry.tangents).subspan(range.first).begin());
            }
        }
        core::result<mesh_asset> built = mesh_asset::from_geometry(geometry, std::move(name), missingTangents);
        if (!built.has_value()) {
            return parse_failure(built.get_error().message());
        }
        imported_mesh imported = {};
        imported.asset = std::move(built).value();
        CONJURE_TRY(append_mesh_parts(data, mesh, geometry, vertexRanges, imported.asset, missingTangents, parts));
        imported.fileTangents = std::move(fileTangents);
        imported.unusedTangents = unusedTangents;
        return imported;
    }

    /// <summary>
    /// The warning for a mesh imported with generateTangents off (docs/design/02_renderer.md R20), or
    /// an empty string when it has nothing to report. It names the materials that need a tangent which
    /// follows the texture (lit, with a normal texture) and are drawn by a primitive whose tangents
    /// were built from the normal alone, each once, in primitive order.
    /// </summary>
    [[nodiscard]] std::string normal_tangent_warning(
      const cgltf_data &data,
      const cgltf_mesh &mesh,
      std::string_view meshName,
      const imported_mesh &imported,
      std::span<const u32> textureMap,
      bool split
    ) {
        std::vector<const cgltf_material *> affected = {};
        bool anyFileTangents = false;
        for (cgltf_size primitiveIndex = 0; primitiveIndex < mesh.primitives_count; ++primitiveIndex) {
            if (imported.fileTangents[primitiveIndex]) {
                anyFileTangents = true;
                continue;
            }
            // Diagnose the material the imported submesh will actually draw, including a fallback.
            const u32 slotOwner = imported.asset.submeshes()[primitiveIndex].materialSlot;
            const cgltf_material *material = mesh.primitives[split ? primitiveIndex : slotOwner].material;
            // The unlit path of the forward shader never samples the normal texture.
            if (material == nullptr || material->unlit || material->normal_texture.texture == nullptr ||
              textureMap[index_of(data, material->normal_texture.texture)] == INVALID_INDEX) {
                continue;
            }
            if (std::find(affected.begin(), affected.end(), material) == affected.end()) {
                affected.push_back(material);
            }
        }
        if (affected.empty()) {
            return std::string();
        }
        std::string names = {};
        for (const cgltf_material *material : affected) {
            names += names.empty() ? "'" : ", '";
            names += material_asset_name(data, *material);
            names += "'";
        }
        std::string_view reason = "it has no TANGENT, so its tangents are built from the normal alone";
        std::string_view where = {};
        if (imported.unusedTangents) {
            reason =
              "only some of its primitives have a usable TANGENT and its normals are generated, so the file's "
              "tangents are not used and all of them are built from the normal alone";
        } else if (anyFileTangents) {
            reason =
              "only some of its primitives have a usable TANGENT, so the tangents of the others are built from "
              "the normal alone";
            where = " on those primitives";
        }
        return std::format(
          "mesh '{}': generateTangents is false and {}; the normal texture of {} {} will not shade correctly{}",
          meshName,
          reason,
          affected.size() == 1 ? "material" : "materials",
          names,
          where
        );
    }

    /// <summary>
    /// The glTF name of a sampler wrap mode (a GL enum value), for import warnings.
    /// </summary>
    [[nodiscard]] std::string_view gltf_wrap_name(cgltf_int mode) noexcept {
        if (mode == GLTF_WRAP_CLAMP) {
            return "CLAMP_TO_EDGE";
        }
        if (mode == GLTF_WRAP_MIRROR) {
            return "MIRRORED_REPEAT";
        }
        if (mode == GLTF_WRAP_REPEAT) {
            return "REPEAT";
        }
        return "unknown";
    }

    void apply_sampler(const cgltf_sampler *sampler, texture_asset &texture) noexcept {
        if (sampler == nullptr) {
            return;
        }
        const bool nearest = sampler->mag_filter == GLTF_FILTER_NEAREST ||
          sampler->min_filter == GLTF_FILTER_NEAREST_MIPMAP_NEAREST
          || sampler->min_filter == GLTF_FILTER_NEAREST_MIPMAP_LINEAR;
        texture.set_filter(nearest ? sampler_filter::POINT : sampler_filter::LINEAR);
        if (sampler->wrap_s == GLTF_WRAP_CLAMP) {
            texture.set_wrap(texture_wrap::CLAMP);
        } else if (sampler->wrap_s == GLTF_WRAP_MIRROR) {
            texture.set_wrap(texture_wrap::MIRROR);
        } else {
            texture.set_wrap(texture_wrap::REPEAT);
        }
    }

    [[nodiscard]] core::result<std::vector<std::byte>> image_bytes(
      const cgltf_image &image,
      const gltf_file_reader &reader,
      u32 imageIndex
    ) {
        if (image.buffer_view != nullptr) {
            const cgltf_buffer_view &view = *image.buffer_view;
            if (view.buffer == nullptr || view.buffer->data == nullptr) {
                return core::make_error(core::error_code::NOT_FOUND, "gltf: image {} buffer has no data", imageIndex);
            }
            // check_view_ranges already bounds every view; the copy below must not depend on that alone.
            if (view.offset > view.buffer->size || view.size > view.buffer->size - view.offset) {
                return parse_failure(std::format("image {} buffer view exceeds its buffer", imageIndex));
            }
            const std::byte *start = static_cast<const std::byte *>(view.buffer->data) + view.offset;
            return std::vector<std::byte>(start, start + view.size);
        }
        if (image.uri == nullptr) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "gltf: image {} has neither a URI nor a buffer view",
              imageIndex
            );
        }
        const std::string_view uri(image.uri);
        if (uri.starts_with("data:")) {
            const usize comma = uri.find(',');
            if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64")) {
                return parse_failure(std::format("image {} has a data URI that is not base64", imageIndex));
            }
            // cgltf needs the exact decoded size: every four characters carry three bytes, a final
            // group of two or three characters carries one or two, with or without '=' padding
            // (many exporters omit it).
            std::string_view encoded = uri.substr(comma + 1);
            while (!encoded.empty() && encoded.back() == '=') {
                encoded.remove_suffix(1);
            }
            const usize decodedSize = (encoded.size() * 3) / 4;
            const cgltf_options options = make_options();
            void *decoded = nullptr;
            const cgltf_result result = cgltf_load_buffer_base64(&options, decodedSize, encoded.data(), &decoded);
            if (result == cgltf_result_out_of_memory) {
                return core::make_error(core::error_code::OUT_OF_MEMORY, "gltf: cannot unpack image {}", imageIndex);
            }
            if (result != cgltf_result_success || decoded == nullptr) {
                return parse_failure(std::format("image {} base64 data does not decode", imageIndex));
            }
            const std::byte *start = static_cast<const std::byte *>(decoded);
            std::vector<std::byte> bytes(start, start + decodedSize);
            gltf_free(nullptr, decoded);
            return bytes;
        }
        if (!reader) {
            return core::make_error(core::error_code::NOT_FOUND, "gltf: external image '{}' cannot be read", uri);
        }
        std::string path(uri);
        cgltf_decode_uri(path.data());
        path.resize(std::strlen(path.c_str()));
        core::result<std::vector<std::byte>> bytes = reader(path);
        if (!bytes.has_value()) {
            const core::error &failure = bytes.get_error();
            const bool missing = failure.generic_code() == core::error_code::NOT_FOUND ||
              failure.is(assets::assets_error::NOT_FOUND);
            // A transient read failure must leave the last good import intact.
            if (failure.generic_code() == core::error_code::INVALID_ARGUMENT) {
                return failure;
            }
            const core::error_code code = missing ? core::error_code::NOT_FOUND : core::error_code::IO_FAILURE;
            return core::make_error(code, "gltf: external image '{}': {}", path, failure.message());
        }
        return bytes;
    }

    /// <summary>
    /// The material_desc of a glTF material. PARSE_FAILURE when a factor is not finite.
    /// </summary>
    [[nodiscard]] core::result<material_desc> import_material(
      const cgltf_data &data,
      const cgltf_material &material,
      std::span<const u32> textureMap,
      material_texture_indices &textureIndices,
      std::vector<std::string> &warnings
    ) {
        material_desc desc = {};
        textureIndices.fill(INVALID_INDEX);
        const auto bind = [&](const cgltf_texture_view &view, material_texture slot) {
            const u32 source = index_of(data, view.texture);
            if (source == INVALID_INDEX || textureMap[source] == INVALID_INDEX) {
                return;
            }
            const usize index = static_cast<usize>(slot);
            textureIndices[index] = textureMap[source];
            desc.textureUvSets[index] = static_cast<u8>(std::min(view.texcoord, 1));
            if (view.has_transform) {
                warnings.push_back(
                  std::format(
                    "material '{}': KHR_texture_transform is ignored",
                    material.name != nullptr ? material.name : ""
                  )
                );
            }
        };
        if (material.has_pbr_metallic_roughness) {
            const cgltf_pbr_metallic_roughness &pbr = material.pbr_metallic_roughness;
            desc.baseColourFactor = math::vec4(
              pbr.base_color_factor[0],
              pbr.base_color_factor[1],
              pbr.base_color_factor[2],
              pbr.base_color_factor[3]
            );
            desc.metallicFactor = pbr.metallic_factor;
            desc.roughnessFactor = pbr.roughness_factor;
            bind(pbr.base_color_texture, material_texture::BASE_COLOUR);
            bind(pbr.metallic_roughness_texture, material_texture::METALLIC_ROUGHNESS);
        }
        bind(material.normal_texture, material_texture::NORMAL);
        if (material.normal_texture.texture != nullptr) {
            desc.normalScale = material.normal_texture.scale;
        }
        bind(material.occlusion_texture, material_texture::OCCLUSION);
        if (material.occlusion_texture.texture != nullptr) {
            desc.occlusionStrength = material.occlusion_texture.scale;
        }
        bind(material.emissive_texture, material_texture::EMISSIVE);
        desc.emissiveFactor = math::vec3(
          material.emissive_factor[0],
          material.emissive_factor[1],
          material.emissive_factor[2]
        );
        if (material.has_emissive_strength) {
            desc.emissiveStrength = material.emissive_strength.emissive_strength;
        }
        switch (material.alpha_mode) {
            case cgltf_alpha_mode_mask: {
                desc.alphaMode = alpha_mode::MASK;
                break;
            }
            case cgltf_alpha_mode_blend: {
                desc.alphaMode = alpha_mode::BLEND;
                break;
            }
            default: {
                desc.alphaMode = alpha_mode::SOLID;
                break;
            }
        }
        desc.alphaCutoff = material.alpha_cutoff;
        desc.doubleSided = material.double_sided;
        desc.unlit = material.unlit;

        // Every factor the file can set, under its glTF name; the ones it leaves out keep finite defaults.
        const std::string owner = std::format(
          "material {} ('{}')",
          index_of(data, &material),
          name_or_empty(material.name)
        );
        CONJURE_TRY(require_finite(owner, "baseColorFactor", desc.baseColourFactor));
        CONJURE_TRY(require_finite(owner, "metallicFactor", desc.metallicFactor));
        CONJURE_TRY(require_finite(owner, "roughnessFactor", desc.roughnessFactor));
        CONJURE_TRY(require_finite(owner, "normalTexture.scale", desc.normalScale));
        CONJURE_TRY(require_finite(owner, "occlusionTexture.strength", desc.occlusionStrength));
        CONJURE_TRY(require_finite(owner, "emissiveFactor", desc.emissiveFactor));
        CONJURE_TRY(require_finite(owner, "emissiveStrength", desc.emissiveStrength));
        CONJURE_TRY(require_finite(owner, "alphaCutoff", desc.alphaCutoff));
        return desc;
    }

    /// <summary>
    /// The range of a point or spot light the glTF gives none (KHR_lights_punctual: infinite): where
    /// its inverse-square falloff drops to GLTF_LIGHT_RANGE_CUTOFF, clamped to the importer's bounds.
    /// </summary>
    [[nodiscard]] f32 range_from_intensity(f32 intensity) noexcept {
        // A dark (or negative) light reaches nowhere: the shortest range.
        if (!(intensity > 0.0f)) {
            return GLTF_MIN_LIGHT_RANGE;
        }
        return std::clamp(std::sqrt(intensity / GLTF_LIGHT_RANGE_CUTOFF), GLTF_MIN_LIGHT_RANGE, GLTF_MAX_LIGHT_RANGE);
    }

    /// <summary>
    /// The light of a KHR_lights_punctual light. PARSE_FAILURE when a value it reads is not finite.
    /// </summary>
    [[nodiscard]] core::result<light> import_light(const cgltf_data &data, const cgltf_light &source) {
        const std::string owner = std::format(
          "light {} ('{}')",
          static_cast<usize>(&source - data.lights),
          name_or_empty(source.name)
        );
        CONJURE_TRY(require_finite(owner, "color", std::span<const f32>(source.color)));
        CONJURE_TRY(require_finite(owner, "intensity", source.intensity));
        CONJURE_TRY(require_finite(owner, "range", source.range));
        if (source.type == cgltf_light_type_spot) {
            CONJURE_TRY(require_finite(owner, "spot.innerConeAngle", source.spot_inner_cone_angle));
            CONJURE_TRY(require_finite(owner, "spot.outerConeAngle", source.spot_outer_cone_angle));
        }
        light value = {};
        switch (source.type) {
            case cgltf_light_type_directional: {
                value.type = light_type::DIRECTIONAL;
                break;
            }
            case cgltf_light_type_spot: {
                value.type = light_type::SPOT;
                break;
            }
            default: {
                value.type = light_type::POINT;
                break;
            }
        }
        value.colour = math::vec3(source.color[0], source.color[1], source.color[2]);
        value.intensity = source.intensity;
        // Directional lights ignore the range and keep the default.
        if (source.range > 0.0f) {
            value.range = source.range;
        } else if (value.type != light_type::DIRECTIONAL) {
            value.range = range_from_intensity(source.intensity);
        }
        if (value.type == light_type::SPOT) {
            value.innerConeRadians = source.spot_inner_cone_angle;
            value.outerConeRadians = source.spot_outer_cone_angle > 0.0f ? source.spot_outer_cone_angle
              : value.outerConeRadians;
        }
        return value;
    }

    /// <summary>
    /// The camera of a glTF camera. PARSE_FAILURE when a value it keeps is not finite.
    /// </summary>
    [[nodiscard]] core::result<camera> import_camera(const cgltf_data &data, const cgltf_camera &source) {
        camera value = {};
        if (source.type == cgltf_camera_type_orthographic) {
            value.projection = projection_type::ORTHOGRAPHIC;
            value.orthographicHeight = source.data.orthographic.ymag * 2.0f;
            value.nearPlane = source.data.orthographic.znear;
            value.farPlane = source.data.orthographic.zfar;
        } else {
            value.projection = projection_type::PERSPECTIVE;
            value.verticalFovRadians = source.data.perspective.yfov;
            value.nearPlane = source.data.perspective.znear;
            value.farPlane = source.data.perspective.has_zfar ? source.data.perspective.zfar : 1000.0f;
        }
        if (value.nearPlane <= 0.0f) {
            value.nearPlane = 0.1f;
        }
        if (value.farPlane <= value.nearPlane) {
            value.farPlane = value.nearPlane + 1000.0f;
        }
        // Checked after the fix-ups: a NaN znear passes 'nearPlane <= 0', and a finite ymag can still
        // overflow when it is doubled.
        const std::string owner = std::format(
          "camera {} ('{}')",
          static_cast<usize>(&source - data.cameras),
          name_or_empty(source.name)
        );
        CONJURE_TRY(require_finite(owner, "yfov", value.verticalFovRadians));
        CONJURE_TRY(require_finite(owner, "ymag", value.orthographicHeight));
        CONJURE_TRY(require_finite(owner, "znear", value.nearPlane));
        CONJURE_TRY(require_finite(owner, "zfar", value.farPlane));
        return value;
    }

    struct node_import_context {
        const cgltf_data &data;
        const gltf_import_options &options;
        gltf_import_result &result;
        std::vector<u32> meshIndexByGltfMesh;
    };

    /// <summary>
    /// A node waiting to be imported: the glTF node and the model index of its parent.
    /// </summary>
    struct pending_node {
        const cgltf_node *node = nullptr;
        u32 parent = INVALID_INDEX;
    };

    /// <summary>
    /// The model node of a glTF node. PARSE_FAILURE when its transform, light or camera is not finite.
    /// </summary>
    [[nodiscard]] core::result<model_node> convert_node(
      const node_import_context &context,
      const cgltf_node &node,
      u32 parent
    ) {
        model_node entry = {};
        entry.name = node.name != nullptr ? node.name : "";
        entry.parent = parent;
        std::array<f32, 16> matrix = {};
        cgltf_node_transform_local(&node, matrix.data());
        const math::mat4 local = glm::make_mat4(matrix.data());
        entry.localTransform = math::transform::from_matrix(local);
        const bool isRoot = parent == INVALID_INDEX;
        if (isRoot && context.options.scale != 1.0f) {
            entry.localTransform.position *= context.options.scale;
            entry.localTransform.scale *= context.options.scale;
        }
        // Checked after the decomposition and the root scale, which can overflow finite input.
        const std::string owner = std::format(
          "node {} ('{}')",
          static_cast<usize>(&node - context.data.nodes),
          name_or_empty(node.name)
        );
        const math::quat &rotation = entry.localTransform.rotation;
        CONJURE_TRY(require_finite(owner, "translation", entry.localTransform.position));
        CONJURE_TRY(require_finite(owner, "rotation", math::vec4(rotation.x, rotation.y, rotation.z, rotation.w)));
        CONJURE_TRY(require_finite(owner, "scale", entry.localTransform.scale));
        if (node.mesh != nullptr) {
            const u32 gltfMesh = index_of(context.data, node.mesh);
            entry.mesh = gltfMesh < context.meshIndexByGltfMesh.size() ? context.meshIndexByGltfMesh[gltfMesh]
              : INVALID_INDEX;
            const cgltf_size slotCount = std::min<cgltf_size>(node.mesh->primitives_count, MAX_MATERIAL_SLOTS);
            for (cgltf_size primitive = 0; primitive < slotCount; ++primitive) {
                entry.materials[primitive] = index_of(context.data, node.mesh->primitives[primitive].material);
            }
        }
        if (context.options.importLights && node.light != nullptr) {
            entry.hasLight = true;
            CONJURE_TRY_ASSIGN(entry.lightData, import_light(context.data, *node.light));
        }
        if (context.options.importCameras && node.camera != nullptr) {
            entry.hasCamera = true;
            CONJURE_TRY_ASSIGN(entry.cameraData, import_camera(context.data, *node.camera));
        }
        return entry;
    }

    /// <summary>
    /// Adds a root node and its subtree to the model, parents before children in document order.
    /// PARSE_FAILURE as convert_node.
    /// </summary>
    [[nodiscard]] core::result<void> import_tree(node_import_context &context, const cgltf_node &root) {
        // An explicit stack instead of recursion: a hostile file can nest nodes as deep as it likes,
        // which would overflow the call stack of an importer worker. Children are pushed in reverse so
        // they pop in document order.
        std::vector<pending_node> stack = {};
        stack.push_back(pending_node{&root, INVALID_INDEX});
        while (!stack.empty()) {
            const pending_node current = stack.back();
            stack.pop_back();
            model_node entry = {};
            CONJURE_TRY_ASSIGN(entry, convert_node(context, *current.node, current.parent));
            const u32 index = context.result.model.add_node(std::move(entry));
            for (cgltf_size child = current.node->children_count; child > 0; --child) {
                const cgltf_node *next = current.node->children[child - 1];
                if (next != nullptr) {
                    stack.push_back(pending_node{next, index});
                }
            }
        }
        return core::result<void>();
    }

    /// <summary>
    /// Reads buffers and images of a model on disk. URIs are UTF-8 and may only name files in the
    /// model's directory or below: an absolute path or a '..' that leaves it fails with INVALID_ARGUMENT.
    /// </summary>
    [[nodiscard]] gltf_file_reader directory_reader(const std::filesystem::path &directory) {
        return [directory](std::string_view relativePath) -> core::result<std::vector<std::byte>> {
            const std::filesystem::path relative =
              std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end())).lexically_normal();
            const bool escapes = relative.empty() || relative.has_root_name() || relative.has_root_directory()
              || *relative.begin() == "..";
            if (escapes) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "gltf: '{}' points outside the model's directory",
                  relativePath
                );
            }
            return detail::read_file_bytes(directory / relative);
        };
    }
}

/*===========================================================================*/
/*===========================================================================*/
// gltf_importer

std::vector<std::string> conjure::renderer::gltf_mesh_sub_paths(std::span<const u8> partCounts) {
    std::vector<std::string> paths = {};
    paths.reserve(partCounts.size());
    for (usize mesh = 0; mesh < partCounts.size(); ++mesh) {
        paths.push_back(std::format("mesh/{}", mesh));
    }
    for (usize mesh = 0; mesh < partCounts.size(); ++mesh) {
        for (u32 part = 1; part <= partCounts[mesh]; ++part) {
            paths.push_back(std::format("mesh/{}/part/{}", mesh, part));
        }
    }
    return paths;
}

gltf_importer::gltf_importer() {}

gltf_importer::~gltf_importer() {}

core::result<gltf_import_result> gltf_importer::import(
  const std::filesystem::path &sourcePath,
  const gltf_import_options &options
) const {
    std::vector<std::byte> bytes = {};
    CONJURE_TRY_ASSIGN(bytes, detail::read_file_bytes(sourcePath));
    core::result<gltf_import_result> imported = import_bytes(
      bytes,
      options,
      directory_reader(sourcePath.parent_path())
    );
    if (imported.has_value() && imported.value().model.name().empty()) {
        imported.value().model.set_name(detail::path_utf8(sourcePath.stem()));
    }
    return imported;
}

core::result<gltf_import_result> gltf_importer::import_bytes(
  std::span<const std::byte> bytes,
  const gltf_import_options &options,
  const gltf_file_reader &reader
) const {
    if (bytes.empty()) {
        return parse_failure("no data");
    }
    gltf_document document = {};
    const cgltf_options parseOptions = make_options();
    const cgltf_result parsed = cgltf_parse(&parseOptions, bytes.data(), bytes.size(), &document.data);
    if (parsed != cgltf_result_success || document.data == nullptr) {
        return parse_failure(cgltf_result_name(parsed));
    }
    CONJURE_TRY(resolve_buffers(document, reader));
    // check_view_ranges keeps cgltf_validate's unchecked size arithmetic from wrapping, so it runs
    // first. cgltf_validate then bounds every accessor by its buffer view and rejects node cycles
    // before anything reads through them; it scans index data, so both need the resolved buffers.
    CONJURE_TRY(check_view_ranges(*document.data));
    const cgltf_result valid = cgltf_validate(document.data);
    if (valid != cgltf_result_success) {
        return parse_failure(std::format("invalid document: {}", cgltf_result_name(valid)));
    }
    const cgltf_data &data = *document.data;

    gltf_import_result result = {};
    for (cgltf_size index = 0; index < data.extensions_used_count; ++index) {
        const std::string_view extension(data.extensions_used[index]);
        const bool supported = std::find(
          SUPPORTED_EXTENSIONS.begin(),
          SUPPORTED_EXTENSIONS.end(),
          extension
        ) != SUPPORTED_EXTENSIONS.end();
        if (!supported) {
            result.warnings.push_back(std::format("extension '{}' is not supported and was ignored", extension));
        }
    }
    if (data.skins_count > 0) {
        result.warnings.push_back("skins are not supported; the mesh is imported unskinned");
    }
    if (data.animations_count > 0) {
        result.warnings.push_back("animations are not supported and were ignored");
    }
    const cgltf_size importedLights = options.importLights ? data.lights_count : 0;
    for (cgltf_size index = 0; index < importedLights; ++index) {
        const cgltf_light &source = data.lights[index];
        if (source.type == cgltf_light_type_directional || source.range > 0.0f) {
            continue;
        }
        result.warnings.push_back(
          std::format(
            "light {} ('{}') has no range; using {:.1f} m from its intensity (fixed at import)",
            index,
            source.name != nullptr ? source.name : "",
            range_from_intensity(source.intensity)
          )
        );
    }
    // texture_asset holds one wrap mode (the .ctex format has one wrap byte).
    for (cgltf_size index = 0; index < data.samplers_count; ++index) {
        const cgltf_sampler &sampler = data.samplers[index];
        if (sampler.wrap_s != sampler.wrap_t) {
            result.warnings.push_back(
              std::format(
                "sampler {}: wrapT {} differs from wrapS {}; wrapS is used on both axes",
                index,
                gltf_wrap_name(sampler.wrap_t),
                gltf_wrap_name(sampler.wrap_s)
              )
            );
        }
    }

    // Textures: one per glTF texture, decoded in the colour space of its first use.
    std::vector<texture_colour_space> colourSpaces(data.textures_count, texture_colour_space::LINEAR);
    std::vector<bool> colourSpaceKnown(data.textures_count, false);
    std::vector<std::pair<u32, std::string_view>> mixedUses = {};
    const auto noteUse = [&](
      const cgltf_texture_view &view,
      texture_colour_space space,
      std::string_view materialName
    ) {
        const u32 index = index_of(data, view.texture);
        if (index == INVALID_INDEX || index >= data.textures_count) {
            return;
        }
        if (!colourSpaceKnown[index]) {
            colourSpaces[index] = space;
            colourSpaceKnown[index] = true;
        } else if (colourSpaces[index] != space) {
            mixedUses.emplace_back(index, materialName);
        }
    };
    for (cgltf_size index = 0; index < data.materials_count; ++index) {
        const cgltf_material &material = data.materials[index];
        const std::string_view materialName = material.name != nullptr ? material.name : "";
        if (material.has_pbr_metallic_roughness) {
            noteUse(material.pbr_metallic_roughness.base_color_texture, texture_colour_space::SRGB, materialName);
            noteUse(
              material.pbr_metallic_roughness.metallic_roughness_texture,
              texture_colour_space::LINEAR,
              materialName
            );
        }
        noteUse(material.normal_texture, texture_colour_space::LINEAR, materialName);
        noteUse(material.occlusion_texture, texture_colour_space::LINEAR, materialName);
        noteUse(material.emissive_texture, texture_colour_space::SRGB, materialName);
    }
    // Slots index the packed successes. Asset paths keep the original indices, including any gaps.
    std::vector<u32> textureMap(data.textures_count, INVALID_INDEX);
    for (cgltf_size index = 0; index < data.textures_count; ++index) {
        const cgltf_texture &texture = data.textures[index];
        const auto skip = [&](std::string_view reason) {
            std::string_view name = name_or_empty(texture.name);
            if (name.empty() && texture.image != nullptr) {
                name = name_or_empty(texture.image->name);
                const std::string_view uri = name_or_empty(texture.image->uri);
                if (name.empty() && !uri.starts_with("data:")) {
                    name = uri;
                }
            }
            result.warnings.push_back(std::format(
              "Texture {}{} was left empty. {} Restore or replace the picture and reimport the model.",
              index,
              name.empty() ? std::string() : std::format(" ('{}')", name),
              reason
            ));
        };
        if (texture.image == nullptr) {
            skip("The model gives no supported picture for this texture.");
            continue;
        }
        const cgltf_image &image = *texture.image;
        const auto encoded = image_bytes(image, reader, static_cast<u32>(&image - data.images));
        if (!encoded.has_value()) {
            const core::error_code code = encoded.get_error().generic_code();
            if (code == core::error_code::INVALID_ARGUMENT) {
                // As for buffers, refusing a path outside the directory still fails with NOT_FOUND.
                return core::make_error(core::error_code::NOT_FOUND, encoded.get_error().message());
            }
            if (image.buffer_view != nullptr ||
              (code != core::error_code::NOT_FOUND && code != core::error_code::PARSE_FAILURE)) {
                return encoded.get_error();
            }
            skip(code == core::error_code::NOT_FOUND ? "The picture is missing." : "The embedded picture is damaged.");
            continue;
        }
        core::result<texture_asset> decoded = texture_asset::decode(encoded.value(), colourSpaces[index], true);
        if (!decoded.has_value()) {
            const core::error &failure = decoded.get_error();
            const core::error_code code = failure.generic_code();
            if (!failure.is(renderer_error::DECODE_FAILED) && code != core::error_code::INVALID_ARGUMENT &&
              code != core::error_code::UNSUPPORTED) {
                return failure;
            }
            skip(is_jpeg_xl(encoded.value()) ? "The JPEG XL picture is damaged or unsupported." :
              "The picture is damaged or in a format Conjure can't read.");
            continue;
        }
        texture_asset &asset = decoded.value();
        apply_sampler(texture.sampler, asset);
        asset.set_name(
          texture.name != nullptr ? texture.name : (
            texture.image->name != nullptr ? texture.image->name : std::format("texture_{}", index)
          )
        );
        textureMap[index] = static_cast<u32>(result.textures.size());
        result.textureSubPaths.push_back(std::format("texture/{}", index));
        result.textures.push_back(std::move(asset));
    }
    for (const auto &[index, materialName] : mixedUses) {
        if (textureMap[index] != INVALID_INDEX) {
            result.warnings.push_back(
              std::format("material '{}': texture {} is used both as colour and as data", materialName, index)
            );
        }
    }

    // Materials.
    for (cgltf_size index = 0; index < data.materials_count; ++index) {
        const cgltf_material &material = data.materials[index];
        material_texture_indices textureIndices = {};
        material_desc desc = {};
        CONJURE_TRY_ASSIGN(desc, import_material(data, material, textureMap, textureIndices, result.warnings));
        result.materials.emplace_back(desc, material_asset_name(data, material));
        result.materialTextures.push_back(textureIndices);
    }

    // Meshes. The packed stream always holds a tangent: the file's or, for a primitive without one,
    // one generated from the UVs or with generateTangents off one built from the normal alone, which
    // a normal map cannot use (R20).
    const tangent_generation missingTangents = options.generateTangents ? tangent_generation::FROM_UVS
      : tangent_generation::FROM_NORMAL;
    std::vector<u32> meshIndexByGltfMesh(data.meshes_count, INVALID_INDEX);
    std::vector<mesh_part> parts = {};
    std::vector<u8> partCounts = {};
    for (cgltf_size index = 0; index < data.meshes_count; ++index) {
        const cgltf_mesh &mesh = data.meshes[index];
        if (mesh.primitives_count == 0) {
            result.warnings.push_back(std::format("mesh {} has no primitives", index));
            continue;
        }
        const std::string meshName = mesh.name != nullptr ? std::string(mesh.name) : std::format("mesh_{}", index);
        imported_mesh imported = {};
        const usize previous = parts.size();
        CONJURE_TRY_ASSIGN(imported, import_mesh(data, mesh, meshName, missingTangents, parts));
        const bool split = parts.size() != previous;
        meshIndexByGltfMesh[index] = static_cast<u32>(result.meshes.size());
        std::string warning = split ? std::string() : material_slot_warning(data, mesh, imported.asset);
        if (!warning.empty()) {
            result.warnings.push_back(std::move(warning));
        }
        if (!options.generateTangents) {
            warning = normal_tangent_warning(data, mesh, meshName, imported, textureMap, split);
            if (!warning.empty()) {
                result.warnings.push_back(std::move(warning));
            }
        }
        partCounts.push_back(static_cast<u8>(parts.size() - previous));
        result.meshes.push_back(std::move(imported.asset));
    }

    // Every old mesh keeps its compact index and subpath. All occurrences of one source mesh share its parts.
    result.meshSubPaths = gltf_mesh_sub_paths(partCounts);
    const usize firstPart = result.meshes.size();
    for (mesh_part &part : parts) {
        if (part.number == 1) {
            meshIndexByGltfMesh[part.gltfMesh] = static_cast<u32>(result.meshes.size());
        }
        result.meshes.push_back(std::move(part.asset));
    }

    // Node tree: the default scene, the first scene, or every parentless node.
    node_import_context context = {data, options, result, std::move(meshIndexByGltfMesh)};
    const cgltf_scene *scene = data.scene != nullptr ? data.scene : (data.scenes_count > 0 ? &data.scenes[0] : nullptr);
    if (scene != nullptr) {
        // glTF requires a scene's root nodes to be unique, and neither cgltf_parse nor cgltf_validate
        // checks it. A root listed again would import its whole subtree again, so a small file listing
        // a deep chain many times multiplied into billions of nodes (code sweep A8-3). Each root is
        // imported once; as every other node has one parent, so is every node.
        std::vector<bool> listed(data.nodes_count, false);
        usize repeats = 0;
        for (cgltf_size index = 0; index < scene->nodes_count; ++index) {
            const cgltf_node *root = scene->nodes[index];
            if (root == nullptr) {
                continue;
            }
            const usize nodeIndex = static_cast<usize>(root - data.nodes);
            if (listed[nodeIndex]) {
                ++repeats;
                continue;
            }
            listed[nodeIndex] = true;
            CONJURE_TRY(import_tree(context, *root));
        }
        if (repeats > 0) {
            result.warnings.push_back(
              std::format("the scene lists root nodes {} more time(s); each root is imported once", repeats)
            );
        }
    } else {
        for (cgltf_size index = 0; index < data.nodes_count; ++index) {
            if (data.nodes[index].parent == nullptr) {
                CONJURE_TRY(import_tree(context, data.nodes[index]));
            }
        }
    }
    // Part one stays on the authored node with its original slots. Append identity children only after
    // the entire authored tree, so every earlier parent index, light and camera stays where it was.
    const usize authoredNodes = result.model.nodes().size();
    for (usize parent = 0; parent < authoredNodes; ++parent) {
        const u32 mesh = result.model.nodes()[parent].mesh;
        if (mesh == INVALID_INDEX || mesh < firstPart) {
            continue;
        }
        for (usize index = mesh - firstPart + 1; index < parts.size() && parts[index].number != 1; ++index) {
            model_node child = {};
            child.name = std::format("{} part {}", result.model.nodes()[parent].name, parts[index].number);
            child.parent = static_cast<u32>(parent);
            child.mesh = static_cast<u32>(firstPart + index);
            child.materials = parts[index].materials;
            static_cast<void>(result.model.add_node(std::move(child)));
        }
    }
    // The model's mesh / material tables are filled by index so node references stay valid.
    for (usize index = 0; index < result.meshes.size(); ++index) {
        static_cast<void>(result.model.add_mesh(assets::asset_id()));
    }
    for (usize index = 0; index < result.materials.size(); ++index) {
        static_cast<void>(result.model.add_material(assets::asset_id()));
    }
    return result;
}

/*===========================================================================*/
/*===========================================================================*/
// Options JSON

core::result<gltf_import_options> conjure::renderer::gltf_import_options_from_json(const core::json::value &source) {
    gltf_import_options options = {};
    if (!source.is_valid() || source.is_null()) {
        return options;
    }
    if (!source.is_object()) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "gltf import settings must be a JSON object");
    }
    const auto readBool = [&source](std::string_view key, bool &target) -> core::result<void> {
        const core::json::value member = source[key];
        if (!member.is_valid()) {
            return core::result<void>();
        }
        if (!member.is_bool()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "gltf import settings: {} must be a boolean",
              key
            );
        }
        target = member.as_bool();
        return core::result<void>();
    };
    CONJURE_TRY(readBool(KEY_GENERATE_TANGENTS, options.generateTangents));
    CONJURE_TRY(readBool(KEY_IMPORT_CAMERAS, options.importCameras));
    CONJURE_TRY(readBool(KEY_IMPORT_LIGHTS, options.importLights));
    if (const auto mode = source[KEY_COLLISION]; mode.is_valid()) {
        if (mode.as_string() == "exact") {
            options.collision = model_collision::EXACT;
        } else if (mode.as_string() == "simplified") {
            options.collision = model_collision::SIMPLIFIED;
        } else if (mode.as_string() != "none") {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT, "gltf collision must be none, exact or simplified"
            );
        }
    }
    if (const core::json::value scale = source[KEY_SCALE]; scale.is_valid()) {
        if (!scale.is_number() || !(scale.as_f32(0.0f) > 0.0f)) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "gltf import settings: scale must be a positive number"
            );
        }
        options.scale = scale.as_f32(1.0f);
    }
    return options;
}

core::json::document conjure::renderer::gltf_import_options_to_document(const gltf_import_options &options) {
    core::json::writer out = {};
    out.begin_object();
    out.key(KEY_COLLISION);
    const std::string_view mode = options.collision == model_collision::EXACT ? "exact" :
      options.collision == model_collision::SIMPLIFIED ? "simplified" : "none";
    out.value(mode);
    out.key(KEY_GENERATE_TANGENTS);
    out.value(options.generateTangents);
    out.key(KEY_IMPORT_CAMERAS);
    out.value(options.importCameras);
    out.key(KEY_IMPORT_LIGHTS);
    out.value(options.importLights);
    out.key(KEY_SCALE);
    out.value(options.scale);
    out.end_object();
    core::result<core::json::document> parsed = core::json::document::parse(out.finish());
    CONJURE_ASSERT(parsed.has_value(), "gltf_import_options writes valid JSON");
    return parsed.has_value() ? std::move(parsed).value() : core::json::document::object();
}

/*===========================================================================*/
/*===========================================================================*/
// gltf_asset_importer

gltf_asset_importer::gltf_asset_importer() {}

gltf_asset_importer::gltf_asset_importer(gltf_collision_cooker cooker) :
    mCookCollision(cooker) {}

gltf_asset_importer::~gltf_asset_importer() {}

std::string_view gltf_asset_importer::id() const noexcept {
    return GLTF_IMPORTER_ID;
}

u32 gltf_asset_importer::version() const noexcept {
    return GLTF_IMPORTER_VERSION;
}

std::span<const std::string_view> gltf_asset_importer::extensions() const noexcept {
    return GLTF_EXTENSIONS;
}

core::json::document gltf_asset_importer::default_settings() const {
    return gltf_import_options_to_document(gltf_import_options());
}

core::json::document gltf_asset_importer::describe_settings() const {
    using core::json::array;
    using core::json::object;
    auto collision = object({
        {"key", KEY_COLLISION}, {"label", "Collision"}, {"kind", "choice"},
        {"choices", array({
            object({{"value", "none"}, {"title", "None"}}),
            object({{"value", "exact"}, {"title", "Exact"}}),
            object({{"value", "simplified"}, {"title", "Simplified"}})
        })}
    });
    if (mCookCollision == nullptr) {
        collision.set("onlyWhile", object({{"key", KEY_COLLISION}, {"values", core::json::document::array()}}));
    }
    return array({
        collision,
        object({{"key", KEY_SCALE}, {"label", "Scale"}, {"kind", "number"}, {"min", 0.0}}),
        object({{"key", KEY_GENERATE_TANGENTS}, {"label", "Generate Tangents"}, {"kind", "switch"}}),
        object({{"key", KEY_IMPORT_CAMERAS}, {"label", "Import Cameras"}, {"kind", "switch"}}),
        object({{"key", KEY_IMPORT_LIGHTS}, {"label", "Import Lights"}, {"kind", "switch"}})
    });
}

core::result<assets::import_output> gltf_asset_importer::import(assets::import_context &context) const {
    core::result<gltf_import_options> options = gltf_import_options_from_json(context.settings());
    if (!options.has_value()) {
        return core::make_error(assets::assets_error::IMPORT_FAILED, options.get_error().message());
    }
    const bool collision = options->collision != model_collision::NONE;
    if (collision && mCookCollision == nullptr) {
        return core::make_error(assets::assets_error::IMPORT_FAILED, "model collision needs physics support");
    }
    const gltf_file_reader reader = [&context](std::string_view relativePath) {
        return context.read_side_file(relativePath);
    };
    const gltf_importer importer = {};
    core::result<gltf_import_result> imported = importer.import_bytes(context.source_bytes(), options.value(), reader);
    if (!imported.has_value()) {
        return core::make_error(assets::assets_error::IMPORT_FAILED, imported.get_error().message());
    }
    gltf_import_result &result = imported.value();
    for (const std::string &warning : result.warnings) {
        context.add_warning(warning);
    }

    assets::import_output output = {};
    std::vector<assets::asset_id> textureIds = {};
    for (usize index = 0; index < result.textures.size(); ++index) {
        assets::imported_asset asset = {};
        asset.subPath = result.textureSubPaths[index];
        textureIds.push_back(context.sub_asset_id(asset.subPath));
        asset.displayName = std::string(result.textures[index].name());
        asset.type = assets::asset_type_traits<texture_asset>::id();
        asset.payload = result.textures[index].write_blob();
        output.assets.push_back(std::move(asset));
    }

    model_asset model = {};
    model.set_name(std::string(core::vfs::path_utils::stem(context.source_path())));
    for (usize index = 0; index < result.materials.size(); ++index) {
        const assets::asset_id id = context.sub_asset_id(std::format("material/{}", index));
        material_asset &material = result.materials[index];
        assets::imported_asset asset = {};
        asset.subPath = std::format("material/{}", index);
        asset.displayName = std::string(material.name());
        asset.type = assets::asset_type_traits<material_asset>::id();
        for (usize slot = 0; slot < MATERIAL_TEXTURE_SLOTS; ++slot) {
            const u32 textureIndex = result.materialTextures[index][slot];
            if (textureIndex != INVALID_INDEX && textureIndex < textureIds.size()) {
                material.desc().textures[slot] = assets::asset_ref<texture_asset>(textureIds[textureIndex]);
                asset.dependencies.push_back(textureIds[textureIndex]);
            }
        }
        std::sort(asset.dependencies.begin(), asset.dependencies.end());
        asset.dependencies.erase(
          std::unique(asset.dependencies.begin(), asset.dependencies.end()),
          asset.dependencies.end()
        );
        asset.payload = material.write_blob();
        output.assets.push_back(std::move(asset));
        static_cast<void>(model.add_material(id));
    }
    for (usize index = 0; index < result.meshes.size(); ++index) {
        const assets::asset_id id = context.sub_asset_id(result.meshSubPaths[index]);
        assets::imported_asset asset = {};
        asset.subPath = result.meshSubPaths[index];
        asset.displayName = std::string(result.meshes[index].name());
        asset.type = assets::asset_type_traits<mesh_asset>::id();
        asset.payload = result.meshes[index].write_blob();
        output.assets.push_back(std::move(asset));
        static_cast<void>(model.add_mesh(id));
        // Originals precede the appended material parts. Never cook a second shape for a part.
        if (mCookCollision == nullptr || result.meshSubPaths[index].find("/part/") != std::string::npos) {
            continue;
        }
        const std::string path = std::format("collision/{}", index);
        if (!collision && !context.has_sub_asset(path)) {
            continue;
        }
        const auto geometry = result.meshes[index].cpu_geometry();
        const bool exact = options->collision == model_collision::EXACT;
        u32 retained = 0;
        u32 distinct = 0;
        auto shape = mCookCollision(geometry, retained, exact ? &distinct : nullptr);
        if (!shape.has_value()) {
            context.add_warning(std::format(
              "No collision for mesh {} '{}': {}", index, result.meshes[index].name(), shape.get_error().message()
            ));
            continue;
        }
        if (exact && retained < distinct) {
            context.add_warning(std::format(
              "Exact collision for mesh {} '{}' omits {} of {} triangles",
              index, result.meshes[index].name(), distinct - retained, distinct
            ));
        }
        shape->subPath = path;
        shape->displayName = std::format("Collision {}", index);
        output.assets.push_back(std::move(shape).value());
    }
    for (const model_node &node : result.model.nodes()) {
        static_cast<void>(model.add_node(node));
    }

    assets::imported_asset primary = {};
    primary.displayName = std::string(model.name());
    primary.type = assets::asset_type_traits<model_asset>::id();
    primary.dependencies.assign(model.meshes().begin(), model.meshes().end());
    primary.dependencies.insert(primary.dependencies.end(), model.materials().begin(), model.materials().end());
    std::sort(primary.dependencies.begin(), primary.dependencies.end());
    primary.dependencies.erase(
      std::unique(primary.dependencies.begin(), primary.dependencies.end()),
      primary.dependencies.end()
    );
    primary.payload = model.write_blob();
    output.assets.insert(output.assets.begin(), std::move(primary));
    return output;
}
