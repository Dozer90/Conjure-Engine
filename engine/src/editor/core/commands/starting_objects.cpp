#include "editor/core/commands/starting_objects.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/json_conversion.h"
#include "conjure/core/string_id.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/main_camera.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <span>
#include <string>

namespace conjure::editor::support {

    core::result<core::uuid> starting_asset(
      editor_context &context,
      std::string_view path,
      std::string_view importer,
      std::string_view part
    ) {
        auto &files = context.filesystem();
        const auto meta = assets::read_asset_meta(files, assets::meta_path_of(path));
        if (!files.exists(path) || !meta.has_value() || meta.value().importerId != importer) {
            return invalid_args(std::format("Missing or invalid installed asset '{}'", path));
        }
        if (part.empty()) {
            return meta.value().id;
        }
        const auto *entry = meta.value().find_sub_asset(part);
        if (entry == nullptr) {
            return invalid_args(std::format("Missing part '{}' in '{}'", part, path));
        }
        return entry->id;
    }

    core::result<core::json::document> shape_components(editor_context &context, std::string_view kind) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto path = std::format("engine://shapes/{}.glb", kind);
        CONJURE_TRY_ASSIGN(const auto mesh, starting_asset(context, path, "conjure.renderer.gltf", "mesh/0"));
        CONJURE_TRY_ASSIGN(
          const auto material,
          starting_asset(context, "engine://shapes/neutral.cmat", "conjure.renderer.material")
        );
        renderer::mesh_renderer_component model = {};
        model.mesh = decltype(model.mesh)(mesh);
        model.materials[0] = assets::asset_ref<renderer::material_asset>(material);
        CONJURE_TRY_ASSIGN(const auto values, core::reflect::to_json_document(model));
        auto components = core::json::object({{"mesh_renderer", values}});
        if (kind == "plane") {
            // Put the full thickness below the visible face, with no triangle seam across the ground.
            components.set("box_collider", core::json::object({
              {"halfExtents", core::json::array({5.0f, 0.1f, 5.0f})},
              {"offset", core::json::array({0.0f, -0.1f, 0.0f})},
            }));
        } else if (kind == "cylinder") {
            CONJURE_TRY_ASSIGN(
              const auto hull,
              starting_asset(context, "engine://shapes/cylinder-hull.obj", "conjure.physics.collision_mesh_importer")
            );
            components.set("conjure.physics.convex_collider", core::json::object({{"mesh", hull.to_string()}}));
        } else if (kind == "capsule") {
            components.set("capsule_collider", core::json::object({{"radius", 0.25f}, {"halfHeight", 0.25f}}));
        } else {
            components.set(kind == "sphere" ? "sphere_collider" : "box_collider", core::json::document::object());
        }
        return components;
#else
        (void) context;
        (void) kind;
        return invalid_args(std::string(NEEDS_RENDERER));
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        // Use one open file from the cache identity through the mip headers. A large sheet costs no pixel reads.
        [[nodiscard]] core::result<math::uvec2> sprite_picture_size(
          const assets::asset_cache &cache,
          const assets::asset_record &record
        ) {
            CONJURE_TRY_ASSIGN(auto file, cache.vfs().open_read(cache.blob_path(record.id)));
            std::array<std::byte, assets::cooked_blob_header::SIZE> bytes = {};
            CONJURE_TRY_ASSIGN(const auto count, file->read_at(0, bytes));
            CONJURE_TRY_ASSIGN(const auto header, assets::parse_cooked_blob_header(std::span(bytes).first(count)));
            const u64 offset = header.payload_offset();
            if (header.id != record.id || header.type != assets::asset_type_traits<renderer::texture_asset>::id() ||
              header.importerVersion != record.importerVersion || header.sourceHash != record.sourceHash ||
              header.settingsHash != record.settingsHash || header.payloadHash != record.payloadHash ||
              offset > file->size() || header.payloadSize != file->size() - offset) {
                return invalid_args("The cooked picture changed. Reimport it first.");
            }
            return renderer::texture_asset::read_dimensions(*file, offset, header.payloadSize);
        }

        [[nodiscard]] core::result<void> add_picture(
          editor_context &context,
          std::string_view reference,
          std::string &name,
          core::json::document &components
        ) {
            auto *database = context.asset_database();
            if (database == nullptr || database->cache() == nullptr) {
                return not_available("Open a project before placing a picture.");
            }
            CONJURE_TRY_ASSIGN(const auto id, resolve_asset(*database, reference));
            const auto record = database->find(id);
            const auto path = database->asset_path_of(id);
            if (!record || !path) {
                return invalid_args(std::format("'{}' is no longer in the project.", reference));
            }
            const auto &file = record->relativePath;
            if (context.imports().needs_imports(id)) {
                return core::make_error(protocol_error_code::BUSY, std::format("Import '{}' before placing it.", file));
            }
            if (record->is_sub_asset() || record->importerId != renderer::TEXTURE_IMPORTER_ID) {
                return invalid_args(std::format("'{}' is not an imported picture.", file));
            }
            if (presence_of(context, id) != source_presence::THERE) {
                return invalid_args(std::format("'{}' is missing or unreadable.", file));
            }
            if (record->status != assets::asset_record_status::OK) {
                return invalid_args(std::format("'{}' could not be imported. Fix or reimport it first.", file));
            }
            CONJURE_TRY_ASSIGN(const bool blocked, model_path_blocked(context, *path));
            if (blocked) {
                return invalid_args(std::format("'{}' or its sidecar is not a regular file.", file));
            }
            const auto source = context.filesystem().stat(*path);
            if (!source.has_value() || !source.value().isRegular || source.value().size != record->sourceSize ||
              static_cast<i64>(source.value().writeTimeNanoseconds) != record->sourceWriteTime) {
                return invalid_args(std::format("'{}' changed. Reimport it first.", file));
            }
            const auto meta = database->read_meta(id);
            if (!meta.has_value() || meta.value().id != id || meta.value().importerId != record->importerId ||
              assets::canonical_settings_hash(meta.value().settings.root()) != record->settingsHash) {
                return invalid_args(std::format("Import settings changed for '{}'. Reimport it first.", file));
            }
            const auto settings = renderer::texture_import_settings::from_json(meta.value().settings.root());
            const auto size = sprite_picture_size(*database->cache(), *record);
            if (!settings.has_value() || !size.has_value()) {
                const auto &error = !settings.has_value() ? settings.get_error() : size.get_error();
                return invalid_args(std::format("Cannot read '{}'. {} Reimport it first.", file, error.message()));
            }
            auto pixels = size.value();
            if (settings.value().spriteSheet.has_value()) {
                const auto grid = settings.value().spriteSheet->layout(pixels.x, pixels.y);
                if (!grid.has_value()) {
                    return invalid_args(std::format("'{}': {}", file, grid.get_error().message()));
                }
                pixels = math::uvec2(grid.value().width, grid.value().height);
                components.set("sprite_animation", core::json::document::object());
            }
            const math::vec2 metres = math::vec2(pixels) / settings.value().pixelsPerUnit;
            components.set("sprite", core::json::object({
              {"texture", id.to_string()}, {"size", core::json::array({metres.x, metres.y})}
            }));
            name = core::vfs::path_utils::stem(record->relativePath);
            return core::result<void>::success();
        }
    }
#endif

    core::result<core::json::document> expand_kind(editor_context &context, const core::json::value &args) {
        if (args.contains("components")) {
            return invalid_args("Choose either kind or components");
        }
        const auto kind = args["kind"].as_string();
        const auto object = std::ranges::find(STARTING_OBJECTS, kind, &starting_object::kind);
        if (object == STARTING_OBJECTS.end()) {
            return invalid_args("Unknown object kind");
        }
        if (!object->unavailable.empty()) {
            return invalid_args(std::format("{} {}", object->name, object->unavailable));
        }
        auto components = core::json::document::object();
        std::string pictureName = {};
        if (args.contains("texture")) {
            if (kind != "sprite") {
                return invalid_args("args.texture requires the sprite kind");
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            CONJURE_TRY(add_picture(context, args["texture"].as_string(), pictureName, components));
#endif
        } else if (object->group == "Shape") {
            CONJURE_TRY_ASSIGN(components, shape_components(context, kind));
        } else if (kind == "skylight") {
            components.set("conjure.renderer.skylight", core::json::document::object());
        } else if (object->group == "Light") {
            const char *type = kind == "point" ? "POINT" : (kind == "spot" ? "SPOT" : "DIRECTIONAL");
            auto light = core::json::object({{"type", type}});
            if (kind == "point") {
                light.set("innerRange", 1.0f);
            }
            components.set("light", core::json::object({{"lightData", light}}));
        } else if (kind == "camera") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const ecs::world &world = context.world();
            const auto current = engine::find_main_camera(world);
            // The picker also returns a non-main fallback. Only an active main camera claims the role.
            // The engine module names the renderer components in the ECS, so the editor reads one by its registered id.
            const auto *camera = current.is_null() ? nullptr : static_cast<const renderer::camera_component *>(
              world.get_raw(current, context.components().find(core::string_id(renderer::CAMERA_COMPONENT_TYPE_NAME)))
            );
            const bool main = camera == nullptr || !camera->isMain;
            components.set("camera", core::json::object({{"isMain", main}}));
#endif
        } else {
            components.set(kind == "sprite" ? "sprite" : "conjure.audio.audio_source", core::json::document::object());
        }
        auto expanded = core::json::document::from_value(args);
        expanded.erase("kind");
        expanded.erase("texture");
        if (!args.contains("name")) {
            expanded.set("name", pictureName.empty() ? object->name : std::string_view(pictureName));
        }
        if (args.contains("position") || kind == "skylight") {
            auto pose = core::json::document::object();
            if (args.contains("position")) {
                CONJURE_TRY_ASSIGN(const auto position, read_vec3(args["position"], "args.position"));
                pose.set("position", vec3_json(position));
                expanded.erase("position");
            }
            if (kind == "skylight") {
                const auto turn = glm::angleAxis(math::radians(-45.0f), math::vec3(1.0f, 0.0f, 0.0f));
                pose.set("rotation", quat_json(turn));
            }
            components.set("transform", pose);
        }
        expanded.set("components", components);
        return expanded;
    }
}
