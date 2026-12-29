#include "conjure/testing/doctest.h"

#include "editor_test_support.h"
#include "prefab_reload_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "gltf_test_builder.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include "conjure/testing/log_capture.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/core/hash.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/uuid.h"
#include "conjure/core/native_path.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/scene_assets.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/physics/collision_mesh_asset.h"
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/register.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#if CONJURE_PLATFORM_WINDOWS
    #include <share.h>
#elif CONJURE_PLATFORM_LINUX
    #include <sys/stat.h>
#endif

#include <algorithm>
#include <cmath>
#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// asset.* and prefab.* (docs/design/04_editor.md 4.4, R35).

using namespace conjure;
using namespace conjure::editor;
using editor_test::TEST_SCENE;
using editor_test::test_scene_file;

namespace {
    struct stamp_component {
        assets::asset_ref<renderer::texture_asset> texture = {};
    };
}

CONJURE_REFLECT_STRUCT(stamp_component, "test.stamp", CONJURE_FIELD(texture));
CONJURE_COMPONENT(stamp_component, "test.stamp");

namespace {
    // One triangle with an embedded buffer: three u16 indices, then three POSITION vectors.
    constexpr std::string_view TRIANGLE_GLTF = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0, "name": "triangle"}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 1}, "indices": 0}]}],
  "buffers": [{
    "uri": "data:application/octet-stream;base64,AAABAAIAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAA=",
    "byteLength": 44
  }],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 6, "target": 34963},
    {"buffer": 0, "byteOffset": 8, "byteLength": 36, "target": 34962}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR", "max": [2], "min": [0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 0], "min": [0, 0, 0]}
  ]
})";

    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text;
    }

    /// <summary>
    /// Let stat find one sidecar regardless of the host's case rules. The directory still reports its real
    /// spelling, or omits it to reproduce the file disappearing between stat and enumeration.
    /// Optionally count recursive walks of the asset mount during a history step.
    /// </summary>
    class sidecar_lookup final : public core::vfs::file_system {
        private:
            core::vfs::file_system *&mSlot;
            core::vfs::file_system &mFiles;
            usize *mMountWalks = nullptr;
            bool mOmit = false;
            bool mRefuseRecovery = false;

        public:
            // Wrap just the scratch database, refusing the source removal and both sidecar recovery writes.
            explicit sidecar_lookup(core::vfs::file_system *&databaseFiles) :
                mSlot(databaseFiles),
                mFiles(*databaseFiles),
                mRefuseRecovery(true) {
                mSlot = this;
            }

            sidecar_lookup(editor_context &context, bool omit, usize *mountWalks = nullptr) :
                mSlot(context.engine_context().filesystem),
                mFiles(context.filesystem()),
                mMountWalks(mountWalks),
                mOmit(omit) {
                mSlot = this;
            }

            ~sidecar_lookup() override {
                mSlot = &mFiles;
            }

        public:
            [[nodiscard]] core::result<core::vfs::file_stat> stat(std::string_view path) override {
                return mFiles.stat(path == "assets://LEVEL.scene.json.meta" ? "assets://level.scene.json.meta" : path);
            }

            [[nodiscard]] core::result<void> enumerate(
              std::string_view directory,
              core::vfs::enumerate_flags flags,
              const core::vfs::enumerate_callback &callback
            ) override {
                if (mMountWalks != nullptr && directory == "assets://" &&
                  has_flag(flags, core::vfs::enumerate_flags::RECURSIVE)) {
                    ++(*mMountWalks);
                }
                return mFiles.enumerate(directory, flags, [&](std::string_view path, const core::vfs::file_stat &info) {
                    if (!mOmit || path != "assets://level.scene.json.meta") {
                        callback(path, info);
                    }
                });
            }

            [[nodiscard]] core::result<std::vector<std::byte>> read_file(std::string_view path) override {
                return mFiles.read_file(path);
            }

            [[nodiscard]] core::result<void> write_file(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                return mFiles.write_file(path, data);
            }

            [[nodiscard]] core::result<void> write_file_atomic(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                if (mRefuseRecovery && path.find("guard.bin.meta.tmp-delete-") != std::string_view::npos) {
                    return core::error(core::error_code::IO_FAILURE, "the disk is full");
                }
                return mFiles.write_file_atomic(path, data);
            }

            [[nodiscard]] core::result<void> rename(std::string_view from, std::string_view to) override {
                return mFiles.rename(from, to);
            }

            [[nodiscard]] core::result<void> remove(std::string_view path) override {
                if (mRefuseRecovery && path.find("guard.bin.tmp-delete-") != std::string_view::npos) {
                    return core::error(core::error_code::IO_FAILURE, "the source is held");
                }
                return mFiles.remove(path);
            }

            [[nodiscard]] core::result<void> create_directories(std::string_view path) override {
                return mFiles.create_directories(path);
            }

            [[nodiscard]] core::result<std::unique_ptr<core::vfs::file>> open_read(std::string_view path) override {
                return mFiles.open_read(path);
            }
    };

    // Deny reads of one scratch source without removing it or blocking writes to its sidecar.
    class source_read_blocker {
        private:
#if CONJURE_PLATFORM_WINDOWS
            std::ifstream mReader = {};
#else
            std::filesystem::path mFile = {};
            std::filesystem::perms mMode = std::filesystem::perms::unknown;
#endif

        public:
            explicit source_read_blocker(const std::filesystem::path &file) {
#if CONJURE_PLATFORM_WINDOWS
                // Windows permissions() toggles only the read-only attribute. Deny shared reads instead.
                mReader.open(file.c_str(), std::ios::binary, _SH_DENYRD);
                REQUIRE(mReader.is_open());
#else
                mFile = file;
                std::error_code error = {};
                mMode = std::filesystem::status(file, error).permissions();
                REQUIRE_FALSE(error);
                std::filesystem::permissions(file, std::filesystem::perms::none, error);
                REQUIRE_FALSE(error);
#endif
            }

            ~source_read_blocker() {
#if !CONJURE_PLATFORM_WINDOWS
                std::error_code ignored = {};
                std::filesystem::permissions(mFile, mMode, ignored);
#endif
            }

            source_read_blocker(const source_read_blocker &) = delete;
            source_read_blocker &operator=(const source_read_blocker &) = delete;
    };

    constexpr std::string_view TREE_MODEL = "assets://props/tree.gltf";
    constexpr std::string_view TREE_PREFAB = "assets://props/tree.prefab.json";

    struct tree_files {
        std::string model = {};
        std::string modelMeta = {};
        std::string prefab = {};
        std::string prefabMeta = {};

        [[nodiscard]] bool operator==(const tree_files &) const = default;
    };

    [[nodiscard]] tree_files read_tree(const std::filesystem::path &folder) {
        return {
          editor_test::read_text_file(folder / "tree.gltf"),
          editor_test::read_text_file(folder / "tree.gltf.meta"),
          editor_test::read_text_file(folder / "tree.prefab.json"),
          editor_test::read_text_file(folder / "tree.prefab.json.meta"),
        };
    }

    [[nodiscard]] std::string renamed_triangle() {
        constexpr std::string_view NAME = "triangle";
        static_assert(TRIANGLE_GLTF.find(NAME) != std::string_view::npos);
        std::string changed(TRIANGLE_GLTF);
        changed.replace(changed.find(NAME), NAME.size(), "FreshFromExporter");
        return changed;
    }

    [[nodiscard]] core::json::document tree_import_args(bool overwrite = false) {
        return core::json::object({
          {"source", "incoming.gltf"}, {"destination", "props/tree.gltf"}, {"overwrite", overwrite},
        });
    }

    void import_tree(editor_test::headless_editor &editor) {
        write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", tree_import_args());
        REQUIRE(editor.context().filesystem().exists(TREE_PREFAB));
    }

    /// <summary>
    /// 'text' with spaces after it, so that the file is one undo moves to its folder instead of keeping it in memory.
    /// </summary>
    [[nodiscard]] std::string padded_to_undo_file(std::string text) {
        REQUIRE(text.size() <= undo_payload_store::INLINE_LIMIT);
        text.resize(undo_payload_store::INLINE_LIMIT + 1, ' ');
        return text;
    }

    /// <summary>
    /// import_tree() with a model and a prefab that are both too large to be kept in memory.
    /// </summary>
    void import_large_tree(editor_test::headless_editor &editor) {
        const auto prefab = editor.project_directory() / "assets/props/tree.prefab.json";
        write_file(editor.project_directory() / "incoming.gltf", padded_to_undo_file(std::string(TRIANGLE_GLTF)));
        (void) editor.ok("asset.import", tree_import_args());
        // Spaces after the document leave the prefab the one the import generated.
        write_file(prefab, padded_to_undo_file(editor_test::read_text_file(prefab)));
    }

    [[nodiscard]] usize tree_undo_files(const editor_test::headless_editor &editor) {
        usize count = 0;
        std::error_code ignored = {};
        const auto root = editor.project_directory() / ".conjure" / "undo";
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root, ignored)) {
            if (entry.path().extension() == ".tmp") {
                ++count;
            }
        }
        return count;
    }

    void check_tree_absent(editor_test::headless_editor &editor) {
        auto &context = editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        for (const std::string_view path : {TREE_MODEL, TREE_PREFAB}) {
            CAPTURE(path);
            CHECK_FALSE(context.filesystem().exists(path));
            CHECK_FALSE(context.filesystem().exists(assets::meta_path_of(path)));
            CHECK_FALSE(database.find_by_path(path).has_value());
        }
        CHECK_FALSE(database.find_by_path("assets://props/tree.gltf#mesh/0").has_value());
    }

    std::filesystem::path import_triangle_with_settings(editor_test::headless_editor &editor, std::string_view path) {
        write_file(editor.project_directory() / "assets" / path, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({
          {"source", path},
          {"importer", physics::COLLISION_MESH_IMPORTER_ID},
          {"options", core::json::object({{"weld_distance", 0.01}})},
        }));
        REQUIRE(editor.context().undo().size() == 0);
        REQUIRE_FALSE(editor.context().scene_dirty());
        auto meta = editor.project_directory() / "assets" / path;
        meta += ".meta";
        return meta;
    }

    void check_settings_round_trip(
      editor_test::headless_editor &editor,
      const std::filesystem::path &meta,
      std::string_view before
    ) {
        const auto after = editor_test::read_text_file(meta);
        REQUIRE(after != before);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(meta) == before);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(meta) == after);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    /// <summary>
    /// The names directly under the project root, to show that a refused command created nothing there.
    /// </summary>
    std::vector<std::string> project_root_entries(const std::filesystem::path &root) {
        std::vector<std::string> names = {};
        std::error_code ignored = {};
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(root, ignored)) {
            names.push_back(entry.path().filename().generic_string());
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    /// <summary>
    /// Holds the asset manager inside a frame (at its own frame index) for the scope's lifetime. The editor
    /// dispatches commands inside a frame, where asset_manager::load_blocking logs its once-per-frame hitch WARN;
    /// the test harness dispatches between frames, where it does not.
    /// </summary>
    class asset_frame_scope {
        private:
            assets::asset_manager *mManager = nullptr;

        public:
            explicit asset_frame_scope(assets::asset_manager &manager) :
                mManager(&manager) {
                mManager->begin_frame(mManager->frame_index());
            }

            ~asset_frame_scope() {
                mManager->end_frame();
            }

            asset_frame_scope(const asset_frame_scope &) = delete;
            asset_frame_scope &operator=(const asset_frame_scope &) = delete;
    };

    /// <summary>
    /// The first component of the entity's sprite size, read through component.get.
    /// </summary>
    f32 sprite_width(editor_test::headless_editor &editor, const std::string &entity) {
        const core::json::document size = editor.ok(
          "component.get",
          core::json::object({{"entity", entity}, {"path", "sprite.size"}})
        );
        return size.root()["value"][0].as_f32();
    }

    /// <summary>
    /// The file of a prefab asset path under the editor's project ("prefabs/cell" -> assets/prefabs/cell.prefab.json).
    /// </summary>
    std::filesystem::path prefab_file(const editor_test::headless_editor &editor, std::string_view name) {
        return editor.project_directory() / "assets" / std::filesystem::path(std::string(name) + ".prefab.json");
    }

    /// <summary>
    /// The .meta file beside prefab_file().
    /// </summary>
    std::filesystem::path prefab_meta_file(const editor_test::headless_editor &editor, std::string_view name) {
        return editor.project_directory() / "assets" / std::filesystem::path(std::string(name) + ".prefab.json.meta");
    }

    /// <summary>
    /// The args of a component.set that makes the entity's sprite size x size.
    /// </summary>
    core::json::document sprite_size_args(std::string_view guid, f32 size) {
        return core::json::object({
          {"entity", guid},
          {"path", "sprite.size"},
          {"value", core::json::array({size, size})},
        });
    }

    /// <summary>
    /// True when the entity carries the prefab_instance marker.
    /// </summary>
    bool is_instance(editor_test::headless_editor &editor, std::string_view guid) {
        const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        return info.root()["components"].contains("conjure.scene.prefab_instance");
    }

    /// <summary>
    /// A missing link is significant when undo restores a child added after prefab creation.
    /// </summary>
    std::string prefab_link_of(editor_test::headless_editor &editor, std::string_view guid) {
        const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        const auto components = info.root()["components"];
        if (!components.contains("conjure.scene.prefab_link")) {
            return {};
        }
        const auto link = components["conjure.scene.prefab_link"]["assetGuid"].as_string();
        CHECK_FALSE(link.empty());
        return std::string(link);
    }

    /// <summary>
    /// Read entry identities from the file independently of the live instance and its cached asset.
    /// </summary>
    std::vector<std::string> prefab_entry_guids(std::string_view text) {
        const auto parsed = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(parsed);
        const auto entries = parsed->root()["archive"]["entities"];
        std::vector<std::string> guids = {};
        for (usize index = 0; index < entries.size(); ++index) {
            const auto guid = entries[index]["components"]["conjure.scene.guid"]["value"].as_string();
            const auto id = core::uuid::parse(guid);
            REQUIRE(id.has_value());
            CHECK_FALSE(id->is_null());
            guids.emplace_back(guid);
        }
        return guids;
    }

    /// <summary>
    /// An entity "Cell" with a 0.9 x 0.9 sprite, saved as the prefab 'name' (prefab.create waits for its load), and
    /// then made non-resident: the scene lets go of it (scene_assets, #390) and collect() unloads it, so the next
    /// prefab command has to load it again over frames (code sweep F736). Returns the root's guid; 'outUuid' gets
    /// the prefab's.
    /// </summary>
    std::string unloaded_prefab(editor_test::headless_editor &editor, std::string_view name, std::string &outUuid) {
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", root},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({0.9f, 0.9f})}})},
          })
        );
        outUuid = std::string(
          editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", name}})).root()["uuid"].as_string()
        );
        const std::optional<core::uuid> id = core::uuid::parse(outUuid);
        REQUIRE(id.has_value());
        assets::asset_manager *manager = editor.context().assets();
        REQUIRE(manager != nullptr);
        (void) editor.context().assets_of_scene().clear();
        (void) manager->collect();
        REQUIRE(manager->state_of(*id) == assets::asset_state::UNLOADED);
        return root;
    }

    /// <summary>
    /// Creates an entity named 'name' with the guid 'guid' under 'parentGuid' (the scene root when empty).
    /// </summary>
    void create_pinned_entity(
      editor_test::headless_editor &editor,
      std::string_view name,
      std::string_view guid,
      std::string_view parentGuid
    ) {
        core::json::document args = core::json::object({{"name", name}, {"guid", guid}});
        if (!parentGuid.empty()) {
            args.set("parent", parentGuid);
        }
        (void) editor.ok("entity.create", std::move(args));
    }

    /// <summary>
    /// The guids below 'root' (the root left out), depth first in sibling order, read through entity.get.
    /// </summary>
    std::vector<std::string> member_guids(editor_test::headless_editor &editor, const std::string &root) {
        std::vector<std::string> members = {};
        std::vector<std::string> pending = {root};
        while (!pending.empty()) {
            const std::string current = pending.back();
            pending.pop_back();
            if (current != root) {
                members.push_back(current);
            }
            const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", current}}));
            const core::json::value children = info.root()["children"];
            for (usize index = children.size(); index > 0; --index) {
                pending.push_back(std::string(children[index - 1].as_string()));
            }
        }
        return members;
    }

    struct placed_wheel {
        editor_test::headless_editor editor = {};
        std::string source = editor.create_entity("Wheel");
        std::string original = create(source, "wheel");
        std::string originalBytes = editor_test::read_text_file(prefab_file(editor, "wheel"));
        std::string copy = place(original);

        std::string create(std::string_view root, std::string_view path) {
            const auto result = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", path}}));
            return std::string(result.root()["uuid"].as_string());
        }

        std::string place(std::string_view id) {
            const auto result = editor.ok("prefab.instantiate", core::json::object({{"prefab", id}}));
            REQUIRE(result.root()["guids"].size() == 1);
            return std::string(result.root()["guids"][0].as_string());
        }

        std::string owner(std::string_view guid) {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            return std::string(info.root()["components"]["conjure.scene.prefab_instance"]["prefab"].as_string());
        }

        void reopen() {
            (void) editor.ok("scene.save");
            (void) editor.ok("scene.close");
            (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}}));
        }

        void check_apply(const std::string &fresh, std::string_view id) {
            const auto file = prefab_file(editor, "wheel_b");
            const auto before = editor_test::read_text_file(file);
            (void) editor.create_entity("Added Hub", fresh);
            const auto result = editor.ok("prefab.apply", core::json::object({{"entity", fresh}}));
            CHECK(result.root()["uuid"].as_string() == id);
            const auto after = editor_test::read_text_file(file);
            CHECK(after != before);
            CHECK(after.find("Added Hub") != std::string::npos);
            CHECK(prefab_entry_guids(after).size() == 2);
            CHECK(editor_test::read_text_file(prefab_file(editor, "wheel")) == originalBytes);
        }
    };
}

TEST_SUITE("editor/commands_asset_prefab") {

    TEST_CASE("asset.duplicate - a generated pair gets its own IDs and keeps the original instance connected") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        const auto root = editor.project_directory() / "assets/props";
        const auto original = read_tree(root);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto mesh = database.find_by_path("assets://props/tree.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", TREE_PREFAB}}));
        const auto guid = placed.root()["guids"][0].as_string();
        (void) editor.ok("scene.save");
        (void) editor.ok("asset.duplicate", core::json::object({{"assets", core::json::array({TREE_MODEL})}}));
        const auto model = database.find_by_path("assets://props/tree 2.gltf");
        const auto copy = database.find_by_path("assets://props/tree 2.gltf#mesh/0");
        const auto prefab = database.find_by_path("assets://props/tree 2.prefab.json");
        REQUIRE(model.has_value());
        REQUIRE(copy.has_value());
        REQUIRE(prefab.has_value());
        CHECK(model != database.find_by_path(TREE_MODEL));
        CHECK(copy != mesh);
        CHECK(prefab != database.find_by_path(TREE_PREFAB));
        CHECK(is_instance(editor, guid));
        const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        CHECK(info.root()["components"]["conjure.renderer.mesh_renderer"]["mesh"].as_string() == mesh->to_string());
        const auto saved = editor_test::read_text_file(root / "tree 2.prefab.json");
        CHECK(saved.find(copy->to_string()) != std::string::npos);
        CHECK(saved.find(mesh->to_string()) == std::string::npos);
        const auto meta = database.read_meta(*prefab);
        CONJURE_REQUIRE_OK(meta);
        const auto stamp = meta.value().unknown.root()["modelPrefab"];
        CHECK(stamp["model"].as_string() == model->to_string());
        CHECK(stamp["prefab"].as_string() == prefab->to_string());
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*copy));
        CHECK_FALSE(database.contains(*prefab));
        CHECK(read_tree(root) == original);
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path("assets://props/tree 2.gltf#mesh/0") == copy);
        CHECK(editor_test::read_text_file(root / "tree 2.prefab.json") == saved);
        write_file(root / "tree 2.gltf", renamed_triangle());
        (void) editor.ok("asset.reimport", core::json::object({{"asset", model->to_string()}}));
        const auto updated = editor_test::read_text_file(root / "tree 2.prefab.json");
        CHECK(updated.find("FreshFromExporter") != std::string::npos);
        CHECK(read_tree(root) == original);
    }

    TEST_CASE("asset.duplicate - a standalone prefab loses ownership and an edited model pair refuses") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        const auto root = editor.project_directory() / "assets/props";
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        SUBCASE("standalone copy") {
            (void) editor.ok("asset.duplicate", core::json::object({{"assets", core::json::array({TREE_PREFAB})}}));
            const auto id = database.find_by_path("assets://props/tree 2.prefab.json");
            REQUIRE(id.has_value());
            const auto meta = database.read_meta(*id);
            CONJURE_REQUIRE_OK(meta);
            CHECK_FALSE(meta.value().unknown.root().contains("modelPrefab"));
            CHECK_FALSE(std::filesystem::exists(root / "tree 2.gltf"));
            CHECK(editor_test::read_text_file(root / "tree 2.prefab.json") == read_tree(root).prefab);
        }
        SUBCASE("a hand edit after generation") {
            auto source = read_tree(root).prefab;
            const auto name = source.find("triangle");
            REQUIRE(name != std::string::npos);
            source.replace(name, 8, "Different");
            write_file(root / "tree.prefab.json", source);
            const auto before = editor_test::project_file_snapshot(editor.project_directory());
            CHECK_FALSE(editor.send("asset.duplicate", core::json::object({
              {"assets", core::json::array({TREE_MODEL})}
            })).ok);
            CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
        }
    }

    TEST_CASE("asset.move - a connected model keeps its mesh and generated prefab across rename and replay") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto model = database.find_by_path(TREE_MODEL);
        const auto mesh = database.find_by_path("assets://props/tree.gltf#mesh/0");
        const auto prefab = database.find_by_path(TREE_PREFAB);
        REQUIRE(model.has_value());
        REQUIRE(mesh.has_value());
        REQUIRE(prefab.has_value());
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", TREE_PREFAB}}));
        REQUIRE(placed.root()["guids"].size() == 1);
        const auto guid = placed.root()["guids"][0].as_string();
        (void) editor.ok("scene.save");
        constexpr std::string_view SOURCE = "assets://props/oak.gltf";
        constexpr std::string_view INSTANCE = "assets://props/plant.prefab.json";
        const auto moves = core::json::array({
          core::json::object({{"from", TREE_MODEL}, {"to", SOURCE}}),
          core::json::object({{"from", TREE_PREFAB}, {"to", INSTANCE}}),
        });
        const auto check = [&](bool moved) {
            CHECK(database.find_by_path(moved ? SOURCE : TREE_MODEL) == model);
            CHECK(database.find_by_path(moved ? INSTANCE : TREE_PREFAB) == prefab);
            CHECK(database.find_by_path(moved ? "assets://props/oak.gltf#mesh/0" : "assets://props/tree.gltf#mesh/0")
              == mesh);
            CHECK(is_instance(editor, guid));
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            const auto component = info.root()["components"]["conjure.renderer.mesh_renderer"];
            CHECK(component["mesh"].as_string() == mesh->to_string());
            CHECK_FALSE(editor.context().scene_dirty());
        };
        (void) editor.ok("asset.move", core::json::object({{"moves", moves}}));
        check(true);
        (void) editor.ok("history.undo");
        check(false);
        (void) editor.ok("history.redo");
        check(true);
        // The generated prefab is identified by its source even after the names cease to match.
        const auto props = editor.project_directory() / "assets/props";
        write_file(props / "oak.gltf", renamed_triangle());
        (void) editor.ok("asset.reimport", core::json::object({{"asset", SOURCE}}));
        CHECK(database.find_by_path(INSTANCE) == prefab);
        CHECK_FALSE(std::filesystem::exists(props / "oak.prefab.json"));
        const auto text = editor_test::read_text_file(props / "plant.prefab.json");
        CHECK(text.find("FreshFromExporter") != std::string::npos);
    }

    TEST_CASE("asset.move - a glTF keeps embedded data and escapes its external image and buffer paths") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        const auto props = editor.project_directory() / "assets/props";
        const auto source = props / "tree.gltf";
        (void) editor_test::write_tiny_png(props / "art/leaf map.png");
        write_file(props / "art/tree.bin", "abcd");
        // An exporter added these two dependencies after import. The cached side files are stale.
        const auto contents = [](std::string_view folder) {
            std::string gltf(TRIANGLE_GLTF);
            gltf.insert(gltf.find("\"scene\""), std::format(R"("images":[{{"uri":"{}/leaf%20map.png"}}],)", folder));
            gltf.insert(gltf.find(']', gltf.find("\"buffers\"")),
              std::format(R"(,{{"uri":"{}/tree.bin","byteLength":4}})", folder));
            return gltf;
        };
        const auto before = contents("art");
        const auto after = contents("new%20%26%20blue");
        write_file(source, before);
        const auto moves = core::json::array({
          core::json::object({{"from", "assets://props/art"}, {"to", "assets://props/new & blue"}}),
        });
        (void) editor.ok("asset.move", core::json::object({{"moves", moves}}));
        CHECK(editor_test::read_text_file(source) == after);
        CHECK(std::filesystem::exists(props / "new & blue/leaf map.png"));
        CHECK(editor_test::read_text_file(props / "new & blue/tree.bin") == "abcd");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(source) == before);
        CHECK(std::filesystem::exists(props / "art/leaf map.png"));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(source) == after);
    }

    TEST_CASE("asset.import - a model prefab redo that cannot cook leaves neither half and stays retryable") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        auto &files = cache.vfs();
        import_tree(editor);
        const auto prefab = database.find_by_path(TREE_PREFAB);
        const auto model = database.find_by_path(TREE_MODEL);
        REQUIRE(prefab.has_value());
        REQUIRE(model.has_value());
        (void) editor.ok("history.undo");
        const auto cursor = editor.context().undo().cursor();
        const auto blocked = cache.blob_path(*prefab);
        CONJURE_REQUIRE_OK(files.create_directories(blocked));
        editor.log().allow_errors();   // The cache reports that it cannot install the prefab blob.
        const auto refused = editor.send("history.redo");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["willSkip"].as_bool());
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK_FALSE(database.contains(*prefab));
        CHECK_FALSE(database.contains(*model));
        for (const auto path : {TREE_PREFAB, TREE_MODEL}) {
            CHECK_FALSE(editor.context().filesystem().exists(path));
            CHECK_FALSE(editor.context().filesystem().exists(assets::meta_path_of(path)));
        }
        if (files.exists(blocked)) {
            CONJURE_REQUIRE_OK(files.remove(blocked));
        }
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
        CHECK(database.find_by_path(TREE_MODEL) == model);
    }

    TEST_CASE("asset.reimport - an empty model prefab does not donate its placeholder id to a real node") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets" / "props";
        write_file(editor.project_directory() / "incoming.gltf", R"({"asset":{"version":"2.0"}})");
        (void) editor.ok("asset.import", tree_import_args());
        REQUIRE(editor.context().filesystem().exists(TREE_PREFAB));
        const auto old = read_tree(folder);
        REQUIRE(prefab_entry_guids(old.prefab).size() == 1);
        write_file(folder / "tree.gltf", R"({"asset":{"version":"2.0"},"nodes":[{"name":"tree"}]})");
        const testing::log_capture logs = {};
        (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
        CHECK(logs.contains(core::log_level::WARN, "root"));
        CHECK(editor_test::read_text_file(folder / "tree.prefab.json") == old.prefab);
        CHECK(editor_test::read_text_file(folder / "tree.prefab.json.meta") == old.prefabMeta);
    }

    TEST_CASE("asset.reimport - a model prefab cannot transfer overrides from a real root to a generated one") {
        editor_test::headless_editor editor = {};
        auto first = core::json::document::parse(TRIANGLE_GLTF);
        CONJURE_REQUIRE_OK(first);
        first.value().set("nodes", core::json::array({core::json::object({{"name", "tree"}, {"mesh", 0}})}));
        write_file(editor.project_directory() / "incoming.gltf", first.value().to_string());
        (void) editor.ok("asset.import", tree_import_args());
        const auto folder = editor.project_directory() / "assets" / "props";
        const auto old = read_tree(folder);
        first.value().set("nodes", core::json::array({
          core::json::object({{"name", "tree"}, {"mesh", 0}}), core::json::object({{"name", "Birch"}}),
        }));
        first.value().set("scenes", core::json::array({
          core::json::object({{"nodes", core::json::array({0, 1})}}),
        }));
        write_file(folder / "tree.gltf", first.value().to_string());
        const testing::log_capture logs = {};
        (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
        CHECK(logs.contains(core::log_level::WARN, "root"));
        CHECK(editor_test::read_text_file(folder / "tree.prefab.json") == old.prefab);
        CHECK(editor_test::read_text_file(folder / "tree.prefab.json.meta") == old.prefabMeta);
    }

    TEST_CASE("asset.reimport - a model prefab follows both identities across a directory rename") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto folder = editor.project_directory() / "assets/props";
        const auto changed = folder.parent_path() / "plants";
        const auto before = read_tree(folder);
        const auto id = database.find_by_path(TREE_PREFAB);
        REQUIRE(id.has_value());
        std::error_code error = {};
        std::filesystem::rename(core::native_path(folder), core::native_path(changed), error);
        REQUIRE_FALSE(error);
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.find_by_path("assets://plants/tree.prefab.json") == id);
        write_file(changed / "tree.gltf", renamed_triangle());
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "plants/tree.gltf"}}));
        const auto after = read_tree(changed);
        CHECK(after.prefab.find("FreshFromExporter") != std::string::npos);
        CHECK(prefab_entry_guids(before.prefab) == prefab_entry_guids(after.prefab));
        CHECK(database.find_by_path("assets://plants/tree.prefab.json") == id);
    }

    TEST_CASE("asset.reimport - the first undo after deleting a renewed model prefab skips the change") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        auto &files = editor.context().filesystem();
        CONJURE_REQUIRE_OK(files.write_text_file(TREE_MODEL, renamed_triangle()));
        const usize before = editor.context().undo().cursor();
        (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
        REQUIRE(editor.context().undo().cursor() == before + 1);
        CONJURE_REQUIRE_OK(files.remove(TREE_PREFAB));
        const testing::log_capture logs;
        (void) editor.ok("history.undo");
        CHECK(editor.context().undo().cursor() == before);
        CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
        CHECK_FALSE(files.exists(TREE_PREFAB));
        CHECK(files.exists(assets::meta_path_of(TREE_PREFAB)));
    }

    TEST_CASE("asset.reimport - a read-only model without a model prefab needs no destination") {
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view MODEL = R"({"asset":{"version":"2.0"},"nodes":[{"name":"Tree"}]})";
        CONJURE_REQUIRE_OK(vendor.write_file("tree.gltf", std::as_bytes(std::span(MODEL))));
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = "conjure.renderer.gltf";
        CONJURE_REQUIRE_OK(assets::write_asset_meta(vendor, "tree.gltf.meta", meta));
        CONJURE_REQUIRE_OK(database.add_mount("vendor", "", vendor, true));
        CONJURE_REQUIRE_OK(database.add_file("vendor://tree.gltf"));
        const testing::log_capture logs;
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "vendor://tree.gltf"}}));
        CHECK(database.status_of(meta.id) == assets::asset_record_status::OK);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "tree.prefab.json"));
        CHECK_FALSE(vendor.exists("tree.prefab.json"));
        CHECK_FALSE(vendor.exists("tree.prefab.json.meta"));
    }

    TEST_CASE("asset.import - model prefab undo checks the generator identity on disk") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        const auto folder = editor.project_directory() / "assets" / "props";
        const auto meta = folder / "tree.prefab.json.meta";
        auto stamp = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(stamp);
        stamp.value().unknown = core::json::document::object();
        write_file(meta, assets::serialize_asset_meta(stamp.value()));
        const auto kept = read_tree(folder);
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
        CHECK(read_tree(folder) == kept);
    }

    TEST_CASE("asset.import - a blocked model prefab undo restores missing records and permits another attempt") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto folder = editor.project_directory() / "assets" / "props";
        import_tree(editor);
        const auto model = database.find_by_path(TREE_MODEL);
        const auto prefab = database.find_by_path(TREE_PREFAB);
        REQUIRE(model.has_value());
        REQUIRE(prefab.has_value());
        bool retained = false;
        SUBCASE("copy into a folder whose missing entries are still registered") {
            retained = true;
            auto &files = editor.context().filesystem();
            for (const auto path : {TREE_MODEL, TREE_PREFAB}) {
                CONJURE_REQUIRE_OK(files.remove(path));
                CONJURE_REQUIRE_OK(files.remove(assets::meta_path_of(path)));
            }
            CONJURE_REQUIRE_OK(database.scan());
            REQUIRE(database.status_of(*prefab) == assets::asset_record_status::MISSING_SOURCE);
            (void) editor.ok("asset.import", tree_import_args());
            REQUIRE(database.find_by_path(TREE_MODEL) == model);
            REQUIRE(database.find_by_path(TREE_PREFAB) == prefab);
            REQUIRE(files.exists(TREE_PREFAB));
        }
        SUBCASE("an outside deletion already took the entire prefab record") {
            CONJURE_REQUIRE_OK(database.delete_asset(*prefab));
            REQUIRE_FALSE(database.contains(*prefab));
        }
        const auto cursor = editor.context().undo().cursor();
        const auto source = editor_test::read_text_file(folder / "tree.gltf");
        const auto sidecar = editor_test::read_text_file(folder / "tree.gltf.meta");
        const auto before = retained ? read_tree(folder) : tree_files{};
        {
            const editor_test::replace_blocker blocked(folder / "tree.gltf");
            if (!blocked.active()) {
                return;
            }
            const auto refused = editor.send("history.undo");
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorDetails.root()["willSkip"].as_bool());
            CHECK(editor.context().undo().cursor() == cursor);
            CHECK(editor_test::read_text_file(folder / "tree.gltf") == source);
            CHECK(editor_test::read_text_file(folder / "tree.gltf.meta") == sidecar);
            CHECK(database.contains(*prefab) == retained);
            if (retained) {
                CHECK(read_tree(folder) == before);
            }
        }
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf"));
        CHECK_FALSE(std::filesystem::exists(folder / "tree.prefab.json"));
        CHECK(database.contains(*model) == retained);
        CHECK(database.contains(*prefab) == retained);
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(database.find_by_path(TREE_MODEL) == model);
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
        CHECK(std::filesystem::exists(folder / "tree.prefab.json"));
    }

    TEST_CASE("asset.import - a failed model prefab undo rolls both files back and can be retried") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets" / "props";
        import_tree(editor);
        const auto first = read_tree(folder);
        write_file(editor.project_directory() / "incoming.gltf", renamed_triangle());
        (void) editor.ok("asset.import", tree_import_args(true));
        const auto second = read_tree(folder);
        REQUIRE(second.prefab != first.prefab);
        const auto cursor = editor.context().undo().cursor();
        {
            const editor_test::replace_blocker blocked(folder / "tree.gltf");
            if (!blocked.active()) {
                return;
            }
            const auto refused = editor.send("history.undo");
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::IO_ERROR);
            CHECK(refused.errorDetails.root()["willSkip"].as_bool());
            CHECK(editor.context().undo().cursor() == cursor);
            CHECK(read_tree(folder) == second);
        }
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(read_tree(folder) == first);
        (void) editor.ok("history.redo");
        CHECK(read_tree(folder) == second);
    }

    TEST_CASE("asset.import - a large model and the large model prefab beside it go to the undo folder and back") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto folder = editor.project_directory() / "assets" / "props";
        import_large_tree(editor);
        const auto first = read_tree(folder);
        write_file(editor.project_directory() / "incoming.gltf", padded_to_undo_file(renamed_triangle()));
        (void) editor.ok("asset.import", tree_import_args(true));
        const auto second = read_tree(folder);
        REQUIRE(second.model != first.model);
        REQUIRE(second.prefab != first.prefab);
        REQUIRE(context.undo().size() == 2);
        CHECK(tree_undo_files(editor) == 2);
        const undo_entry &step = *context.undo().entries().back();
        REQUIRE(step.undo.size() == 1);
        REQUIRE(step.redo.size() == 1);
        CHECK(step.undo.front().args.to_string().size() < 64 * KIB);
        CHECK(step.redo.front().args.to_string().size() < 64 * KIB);
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            (void) editor.ok("history.undo");
            CHECK(read_tree(folder) == first);
            CHECK(tree_undo_files(editor) == 2);
            (void) editor.ok("history.redo");
            CHECK(read_tree(folder) == second);
            CHECK(tree_undo_files(editor) == 2);
        }
    }

    TEST_CASE("asset.import - a failed undo of a large model prefab pair keeps both undo files for another try") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets" / "props";
        import_large_tree(editor);
        const auto first = read_tree(folder);
        write_file(editor.project_directory() / "incoming.gltf", padded_to_undo_file(renamed_triangle()));
        (void) editor.ok("asset.import", tree_import_args(true));
        const auto second = read_tree(folder);
        {
            const editor_test::replace_blocker blocked(folder / "tree.gltf");
            if (!blocked.active()) {
                return;
            }
            CHECK(editor.fail("history.undo") == protocol_error_code::IO_ERROR);
            CHECK(read_tree(folder) == second);
            CHECK(tree_undo_files(editor) == 2);
        }
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(read_tree(folder) == first);
        (void) editor.ok("history.redo");
        CHECK(read_tree(folder) == second);
    }

    TEST_CASE("asset.import - a large model prefab pair an undo left alone comes back once its place is free") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets" / "props";
        import_large_tree(editor);
        const auto first = read_tree(folder);
        write_file(editor.project_directory() / "incoming.gltf", padded_to_undo_file(renamed_triangle()));
        (void) editor.ok("asset.import", tree_import_args(true));
        const auto second = read_tree(folder);
        std::string_view name = "";
        bool prefabRescued = false;
        SUBCASE("the model") {
            name = "tree.gltf";
            prefabRescued = true;       // without its model nothing could generate the newer prefab again
        }
        SUBCASE("the prefab") {
            name = "tree.prefab.json";
        }
        CAPTURE(name);
        write_file(folder / name, "somebody else's");
        {
            const testing::log_capture logs = {};
            (void) editor.ok("history.undo");
            CHECK(logs.contains(core::log_level::WARN, "Move it away"));
        }
        CHECK(editor_test::read_text_file(folder / name) == "somebody else's");
        CHECK(tree_undo_files(editor) == 2);
        (void) editor.ok("history.redo");
        REQUIRE(std::filesystem::remove(folder / name));
        (void) editor.ok("history.undo");
        CHECK(read_tree(folder) == first);
        const auto recovered = editor.project_directory() / ".conjure" / "recovered";
        REQUIRE(std::filesystem::exists(recovered) == prefabRescued);
        if (prefabRescued) {
            const std::filesystem::directory_iterator files(recovered);
            CHECK(std::distance(begin(files), end(files)) == 1);
            CHECK(editor_test::read_text_file(recovered / "tree.prefab.json") == second.prefab);
        }
    }

    TEST_CASE("regression - F756 a refused undo of a large pair without its model can be tried again") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets" / "props";
        import_large_tree(editor);
        const auto first = read_tree(folder);
        write_file(editor.project_directory() / "incoming.gltf", padded_to_undo_file(renamed_triangle()));
        (void) editor.ok("asset.import", tree_import_args(true));
        const auto second = read_tree(folder);
        const auto cursor = editor.context().undo().cursor();
        REQUIRE(std::filesystem::remove(folder / "tree.gltf"));
        {
            const editor_test::replace_blocker blocked(folder / "tree.prefab.json");
            if (!blocked.active()) {
                return;
            }
            CHECK(editor.fail("history.undo") == protocol_error_code::IO_ERROR);
        }
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf"));
        CHECK(editor_test::read_text_file(folder / "tree.prefab.json") == second.prefab);
        CHECK(tree_undo_files(editor) == 2);
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(read_tree(folder) == first);
    }

    TEST_CASE("regression - F756 undo of import settings waits for a model that is gone") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets" / "props";
        import_large_tree(editor);
        const auto first = read_tree(folder);
        (void) editor.ok("asset.import", core::json::object({
          {"source", TREE_MODEL}, {"options", core::json::object({{"scale", 2.0}})},
        }));
        const auto second = read_tree(folder);
        REQUIRE(second.modelMeta != first.modelMeta);
        REQUIRE(second.prefab != first.prefab);
        REQUIRE(tree_undo_files(editor) == 1);
        const auto away = editor.project_directory() / "away";
        std::filesystem::create_directory(away);
        for (const std::string_view name : {"tree.gltf", "tree.gltf.meta"}) {
            std::filesystem::rename(folder / name, away / name);
        }
        {
            const testing::log_capture logs = {};
            (void) editor.ok("history.undo");
            CHECK(logs.contains(core::log_level::WARN, "Put it back as it was"));
        }
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf"));
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf.meta"));
        CHECK(editor_test::read_text_file(folder / "tree.prefab.json") == second.prefab);
        CHECK(tree_undo_files(editor) == 1);
        // What the message says.
        for (const std::string_view name : {"tree.gltf", "tree.gltf.meta"}) {
            std::filesystem::rename(away / name, folder / name);
        }
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        CHECK(read_tree(folder) == first);
    }

    TEST_CASE("asset.import - a model and its model prefab too large to undo together are refused as a whole") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto folder = editor.project_directory() / "assets" / "props";
        import_large_tree(editor);
        const auto first = read_tree(folder);
        const auto prefab = database.find_by_path(TREE_PREFAB);
        write_file(editor.project_directory() / "incoming.gltf", padded_to_undo_file(renamed_triangle()));
        // Room for either file, not for both.
        context.undo().set_size_limit(undo_payload_store::INLINE_LIMIT + undo_payload_store::INLINE_LIMIT / 2);
        const usize steps = context.undo().size();
        REQUIRE(steps == 1);
        CHECK(editor.fail("asset.import", tree_import_args(true)) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(read_tree(folder) == first);
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
        CHECK(context.undo().size() == steps);
        CHECK(tree_undo_files(editor) == 0);

        // Allowed, both change for good, and neither old file is kept anywhere.
        protocol_request allowed = {};
        allowed.id = make_id(1);
        allowed.command = "asset.import";
        allowed.args = tree_import_args(true);
        allowed.clientId = editor.client_id();
        allowed.allowUnrecorded = true;
        const auto answer = context.dispatcher().dispatch(allowed);
        REQUIRE(answer.has_value());
        REQUIRE(answer->ok);
        CHECK(answer->result.root()["unrecorded"].as_bool());
        const auto second = read_tree(folder);
        CHECK(second.model != first.model);
        CHECK(second.prefab.find("FreshFromExporter") != std::string::npos);
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
        CHECK(context.undo().size() == 0);
        CHECK(tree_undo_files(editor) == 0);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / ".conjure" / "recovered"));
    }

    TEST_CASE("asset.import - a new large model and its model prefab need no room in the undo history") {
        editor_test::headless_editor editor = {};
        editor.context().undo().set_size_limit(64 * KIB);
        import_large_tree(editor);
        CHECK(editor.context().undo().size() == 1);
        CHECK(tree_undo_files(editor) == 0);
        (void) editor.ok("history.undo");
        check_tree_absent(editor);
    }

    TEST_CASE("prefab.create - a model prefab too large to undo leaves neither its file nor its .meta") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto root = editor.project_directory() / "assets";
        write_file(root / "tree.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "tree.gltf"}}));
        const auto args = core::json::object({{"asset", "tree.gltf"}});
        context.undo().set_size_limit(64);
        CHECK(editor.fail("prefab.create", args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK_FALSE(std::filesystem::exists(root / "tree.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(root / "tree.prefab.json.meta"));
        CHECK_FALSE(
          CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://tree.prefab.json").has_value()
        );
        CHECK(context.undo().size() == 0);
        CHECK(tree_undo_files(editor) == 0);
        context.undo().set_size_limit(64 * KIB);
        (void) editor.ok("prefab.create", args);
        CHECK(std::filesystem::exists(root / "tree.prefab.json"));
    }

    TEST_CASE("asset.import - a model prefab survives the watcher and a formatting-only resave") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(context.engine().context().jobs);
        const auto root = editor.project_directory() / "assets";
        const auto file = root / "tree.prefab.json";
        const auto meta = root / "tree.prefab.json.meta";
        assets::polling_file_watcher watcher(database.vfs(), jobs);
        assets::hot_reload_controller controller(database, manager, watcher, jobs);
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "incoming.gltf"}, {"destination", "tree.gltf"},
        }));
        REQUIRE(std::filesystem::exists(file));
        const auto id = database.find_by_path("assets://tree.prefab.json");
        REQUIRE(id.has_value());
        const auto original = editor_test::read_text_file(file);
        const auto sidecar = editor_test::read_text_file(meta);
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        manager.flush();
        CHECK(controller.last_report().sourcesReimported == 0);
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor_test::read_text_file(meta) == sidecar);

        const auto parsed = core::json::document::parse(original);
        CONJURE_REQUIRE_OK(parsed);
        const std::string resaved = "\r\n" + parsed.value().to_string(true) + "\r\n";
        REQUIRE(resaved != original);
        write_file(file, resaved);
        SUBCASE("unchanged output is a silent no-op") {
            const auto count = context.undo().size();
            const testing::log_capture logs = {};
            (void) editor.ok("asset.reimport", core::json::object({{"asset", "tree.gltf"}}));
            CHECK(context.undo().size() == count);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "tree.prefab.json"));
            CHECK(editor_test::read_text_file(file) == resaved);
            CHECK(editor_test::read_text_file(meta) == sidecar);
        }
        SUBCASE("an in-place settings edit renews and rolls back both files together") {
            const auto settings = root / "tree.gltf.meta";
            const auto before = editor_test::read_text_file(settings);
            const auto count = context.undo().size();
            (void) editor.ok("asset.import", core::json::object({
              {"source", "tree.gltf"}, {"options", core::json::object({{"scale", 2.0}})},
            }));
            REQUIRE(context.undo().size() == count + 1);
            const auto after = editor_test::read_text_file(settings);
            const auto renewed = editor_test::read_text_file(file);
            CHECK(before != after);
            CHECK(database.find_by_path("assets://tree.prefab.json") == id);
            REQUIRE(renewed != resaved);
            REQUIRE(renewed != original);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == resaved);
            CHECK(editor_test::read_text_file(meta) == sidecar);
            CHECK(editor_test::read_text_file(settings) == before);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == renewed);
            CHECK(editor_test::read_text_file(settings) == after);
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("asset.import - one local collision mesh per original survives switching to None") {
        using testing::gltf_builder::gltf_test_builder;
        gltf_test_builder builder = {};
        auto first = gltf_test_builder::quad(1.0f, builder.add_material({}));
        first.positions.push_back(math::vec3(500.0f));
        first.normals.push_back(math::vec3(0.0f, 0.0f, 1.0f));
        first.uv0.push_back(math::vec2(0.0f));
        first.indices.insert(first.indices.end(), {4, 4, 4});
        const auto mesh = builder.add_mesh(first);
        for (u32 index = 1; index < 9; ++index) {
            builder.add_primitive(mesh, gltf_test_builder::quad(1.0f, builder.add_material({})));
        }
        builder.add_node({.mesh = mesh});
        builder.add_node({.mesh = mesh});
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        write_file(editor.project_directory() / "assets/part.gltf", builder.build_embedded());
        const auto import = [&](std::string_view mode) {
            (void) editor.ok("asset.import", core::json::object({
              {"source", "part.gltf"}, {"options", core::json::object({{"collision", mode}, {"scale", 3.0}})}
            }));
        };
        (void) editor.ok("asset.import", core::json::object({{"source", "part.gltf"}}));
        constexpr std::string_view PATH = "assets://part.gltf#collision/0";
        CHECK_FALSE(database.find_by_path(PATH).has_value());
        import("exact");
        const auto id = database.find_by_path(PATH);
        REQUIRE(id.has_value());
        CHECK(database.find_by_path("assets://part.gltf#mesh/0/part/2").has_value());
        CHECK_FALSE(database.find_by_path("assets://part.gltf#collision/1").has_value());
        auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        const auto blob = cache.read(*id);
        CONJURE_REQUIRE_OK(blob);
        const auto cooked = physics::collision_mesh_asset::from_payload(blob->payload);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked->indices().size() == 9 * 6);
        for (const auto &position : cooked->positions()) {
            CHECK(position.z == 0.0f);
            CHECK(std::abs(position.x) == 1.0f);
        }
        for (const auto mode : {"simplified", "none"}) {
            import(mode);
            CHECK(database.find_by_path(PATH) == id);
            const auto again = cache.read(*id);
            CONJURE_REQUIRE_OK(again);
            CHECK(again->payload == blob->payload);
        }
    }
    #endif

    TEST_CASE("asset.import - a binary GLB model prefab carries a mesh, its material and a light") {
        using testing::gltf_builder::gltf_test_builder;
        gltf_test_builder builder = {};
        testing::gltf_builder::node_input lamp = {};
        lamp.name = "Lamp";
        const auto material = builder.add_material({});
        lamp.mesh = builder.add_mesh(gltf_test_builder::quad(1.0f, material));
        lamp.light = builder.add_light({});
        builder.add_node(lamp);
        const auto glb = builder.build_glb();
        REQUIRE_FALSE(glb.empty());
        editor_test::headless_editor editor = {};
        const auto src = editor.project_directory() / "outside.glb";
        const std::string_view bytes(reinterpret_cast<const char *>(glb.data()), glb.size());
        write_file(src, bytes);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "outside.glb"}, {"destination", "lights/desk.lamp.glb"},
        }));
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path("assets://lights/desk.lamp.prefab.json");
        const auto mesh = database.find_by_path("assets://lights/desk.lamp.glb#mesh/0");
        const auto surface = database.find_by_path("assets://lights/desk.lamp.glb#material/0");
        REQUIRE(id.has_value());
        REQUIRE(mesh.has_value());
        REQUIRE(surface.has_value());
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*id));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(editor.project_directory() / "assets/lights/desk.lamp.glb") == bytes);
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", id->to_string()}}));
        REQUIRE(placed.root()["guids"].size() == 1);
        const auto guid = placed.root()["guids"][0].as_string();
        const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        const auto components = info.root()["components"];
        const auto renderer = components["conjure.renderer.mesh_renderer"];
        CHECK(renderer["mesh"].as_string() == mesh->to_string());
        CHECK(renderer["materials"][0].as_string() == surface->to_string());
        CHECK(components["conjure.renderer.light"].is_object());
    }

#endif

    TEST_CASE("asset.import - a model prefab keeps the camera node but imports its camera only on request") {
        for (const bool enable : {false, true}) {
            CAPTURE(enable);
            editor_test::headless_editor editor = {};
            std::string document(TRIANGLE_GLTF);
            const auto node = document.find(R"("mesh": 0)");
            REQUIRE(node != std::string::npos);
            document.insert(node, R"("camera": 0, )");
            document.insert(1, R"("cameras":[{"type":"perspective","perspective":{"yfov":0.8,"znear":0.1}}],)");
            write_file(editor.project_directory() / "incoming.gltf", document);
            auto args = tree_import_args();
            if (enable) {
                args.set("options", core::json::object({{"importCameras", true}}));
            }
            (void) editor.ok("asset.import", args);
            const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", TREE_PREFAB}}));
            REQUIRE(placed.root()["guids"].size() == 1);
            const auto guid = placed.root()["guids"][0].as_string();
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            const auto components = info.root()["components"];
            CHECK(components["conjure.renderer.mesh_renderer"].is_object());
            CHECK(components["conjure.renderer.camera"].is_object() == enable);
        }
    }

    TEST_CASE("asset.import - a deleted half of a model prefab pair can still be undone and redone") {
        for (const auto path : {TREE_PREFAB, TREE_MODEL}) {
            for (const bool removeMeta : {false, true}) {
                CAPTURE(path);
                CAPTURE(removeMeta);
                editor_test::headless_editor editor = {};
                auto &files = editor.context().filesystem();
                const auto folder = editor.project_directory() / "assets/props";
                import_tree(editor);
                const auto original = read_tree(folder);
                CONJURE_REQUIRE_OK(files.remove(path));
                if (removeMeta) {
                    CONJURE_REQUIRE_OK(files.remove(assets::meta_path_of(path)));
                }
                usize walks = 0;
                const sidecar_lookup lookup(editor.context(), false, &walks);
                (void) editor.ok("history.undo");
                check_tree_absent(editor);
                (void) editor.ok("history.redo");
                CHECK(read_tree(folder) == original);
                CHECK(walks == 0);
            }
        }
    }

    TEST_CASE("asset.import - model prefab redo checks the second path after the first file's event") {
        editor_test::headless_editor editor = {};
        auto &events = editor.context().events();
        const auto folder = editor.project_directory() / "assets/props";
        const auto second = folder / "tree.prefab.json";
        import_tree(editor);
        (void) editor.ok("history.undo");
        check_tree_absent(editor);
        bool wrote = false;
        const u32 listener = events.register_client([&](const protocol_event &event) {
            if (!wrote && event.name == "asset.imported" && event.data.root()["path"].as_string() == TREE_MODEL) {
                wrote = true;
                write_file(second, "outside");
            }
        });
        const auto response = editor.send("history.redo");
        events.unregister_client(listener);
        REQUIRE(wrote);
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INTERNAL);
        // A change between the two writes leaves a different pair. History reports the interrupted replay.
        const auto &log = editor.log();
        REQUIRE(log.count(core::log_level::ERR) == 1);
        REQUIRE(log.count(core::log_level::FATAL) == 0);
        REQUIRE(log.contains(core::log_level::ERR, "Kept 'assets://props/tree.prefab.json'. It changed"));
        editor.log().allow_errors();
        CHECK(editor_test::read_text_file(second) == "outside");
        CHECK_FALSE(std::filesystem::exists(folder / "tree.prefab.json.meta"));
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf"));
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf.meta"));
    }

    TEST_CASE("asset.import - a dangling link occupies a model prefab path before the first write and on redo") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/props";
        const auto file = folder / "tree.prefab.json";
        bool redo = false;
        // Reach every sibling SUBCASE so doctest can schedule it, even when this path has its own checks.
        bool checkDanglingLink = true;
        SUBCASE("copy") {
            write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
        }
        SUBCASE("a directory occupies the source path") {
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directories(file, error));
            write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
            const testing::log_capture logs = {};
            (void) editor.ok("asset.import", tree_import_args());
            CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
            CHECK(std::filesystem::is_directory(file));
            CHECK(std::filesystem::exists(folder / "tree.gltf"));
            checkDanglingLink = false;
        }
        SUBCASE("redo") {
            redo = true;
            import_tree(editor);
            (void) editor.ok("history.undo");
            check_tree_absent(editor);
        }
        if (!checkDanglingLink) {
            return;
        }
        std::error_code error = {};
        std::filesystem::create_directories(folder, error);
        REQUIRE_FALSE(error);
        const auto path = redo ? folder / "tree.prefab.json.meta" : file;
        std::filesystem::create_symlink(folder / "unavailable", path, error);
        if (error) {
            MESSAGE("The operating system refused to create a dangling file link: " << error.message());
            return;
        }
        const testing::log_capture logs = {};
        if (redo) {
            (void) editor.ok("history.redo");
        } else {
            (void) editor.ok("asset.import", tree_import_args());
        }
        CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
        CHECK(std::filesystem::is_symlink(path, error));
        CHECK_FALSE(error);
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(std::filesystem::exists(folder / "tree.gltf") == !redo);
    }

    TEST_CASE("asset.reimport - model prefab renewal distinguishes a source marker from a sidecar marker") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/props";
        import_tree(editor);
        const auto original = read_tree(folder);
        write_file(folder / "tree.gltf", renamed_triangle());
        const auto file = folder / "tree.prefab.json";
        const auto meta = folder / "tree.prefab.json.meta";
        const auto args = core::json::object({{"asset", TREE_MODEL}});
        const auto steps = editor.context().undo().size();
        SUBCASE("the metadata reader accepts a UTF-8 marker and undo retains its bytes") {
            const auto marked = "\xEF\xBB\xBF" + original.prefabMeta;
            write_file(meta, marked);
            (void) editor.ok("asset.reimport", args);
            REQUIRE(editor.context().undo().size() == steps + 1);
            const auto renewed = read_tree(folder);
            CHECK(renewed.prefab != original.prefab);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original.prefab);
            CHECK(editor_test::read_text_file(meta) == marked);
            (void) editor.ok("history.redo");
            CHECK(read_tree(folder) == renewed);
        }
        SUBCASE("the prefab importer rejects a marked source so leave it alone") {
            const auto marked = "\xEF\xBB\xBF" + original.prefab;
            write_file(file, marked);
            const testing::log_capture logs = {};
            (void) editor.ok("asset.reimport", args);
            CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
            CHECK(editor.context().undo().size() == steps);
            CHECK(editor_test::read_text_file(file) == marked);
            CHECK(editor_test::read_text_file(meta) == original.prefabMeta);
        }
    }

    TEST_CASE("regression - #379 undo and redo leave moved, edited and adopted assets alone") {
        for (std::string_view command : {"asset.import", "asset.create_material", "asset.restore"}) {
            for (std::string_view change : {"move", "edit", "copy"}) {
                CAPTURE(command);
                CAPTURE(change);
                editor_test::headless_editor editor = {};
                auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
                const auto root = editor.project_directory() / "assets";
                const std::string leaf = command == "asset.create_material" ? "sample.cmat" : "sample.gltf";
                const std::string name = "older/" + leaf;
                const auto original = root / name;
                const auto originalMeta = root / (name + ".meta");
                const auto sibling = root / "older" / "sample.prefab.json";
                (void) editor.ok("asset.create_folder", core::json::object({{"path", "older"}}));
                auto args = core::json::object({{"path", name}});
                if (command == "asset.import") {
                    write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
                    args = core::json::object({{"source", "incoming.gltf"}, {"destination", name}});
                } else if (command == "asset.restore") {
                    args.set("contentBase64", support::base64_encode(std::as_bytes(std::span(TRIANGLE_GLTF))));
                }
                const auto created = editor.ok(command, args);
                const auto id = core::uuid::parse(created.root()["uuid"].as_string());
                REQUIRE(id.has_value());
                const bool paired = command == "asset.import";
                const auto prefab = paired ? editor_test::read_text_file(sibling) : std::string();
                const std::string path = change == "edit" ? name : "elsewhere/" + leaf;
                const auto file = root / path;
                const auto meta = root / (path + ".meta");
                if (change == "edit") {
                    // Same length. The database has not seen the change yet.
                    std::string bytes = editor_test::read_text_file(file);
                    REQUIRE_FALSE(bytes.empty());
                    bytes.back() = bytes.back() == ' ' ? '\n' : ' ';
                    write_file(file, bytes);
                } else {
                    write_file(meta, editor_test::read_text_file(originalMeta));
                    const std::string extra = change == "copy" ? "\n" : "";
                    write_file(file, editor_test::read_text_file(original) + extra);
                    std::error_code error = {};
                    REQUIRE(std::filesystem::remove(original, error));
                    REQUIRE(std::filesystem::remove(originalMeta, error));
                    const auto adopted = database.add_file("assets://" + path);
                    CONJURE_REQUIRE_OK(adopted);
                    REQUIRE(adopted.value() == *id);
                }
                const std::string before = editor_test::read_text_file(file);
                const std::string sidecar = editor_test::read_text_file(meta);
                const auto check = [&]() {
                    CHECK(database.find_by_path("assets://" + path) == id);
                    if (paired) {
                        CHECK(editor_test::read_text_file(sibling) == prefab);
                    }
                    CHECK(std::filesystem::exists(file));
                    CHECK(std::filesystem::exists(meta));
                    if (std::filesystem::exists(file) && std::filesystem::exists(meta)) {
                        CHECK(editor_test::read_text_file(file) == before);
                        CHECK(editor_test::read_text_file(meta) == sidecar);
                    }
                    if (change != "edit") {
                        CHECK_FALSE(std::filesystem::exists(original));
                        CHECK_FALSE(std::filesystem::exists(originalMeta));
                    }
                };
                testing::log_capture logs = {};
                const auto two = core::json::object({{"count", 2}});
                CHECK(editor.ok("history.undo", two).root()["applied"].as_u64() == 2);
                CHECK(std::filesystem::exists(root / "older") == (paired || change == "edit"));
                check();
                CHECK(logs.contains(core::log_level::WARN, name));
                CHECK(editor.ok("history.redo", two).root()["applied"].as_u64() == 2);
                check();
                CHECK(logs.count(core::log_level::WARN) == (paired || change == "edit" ? 2 : 1));
            }
        }
    }

    TEST_CASE("regression - #379 undo cannot delete an asset that took a folder's name") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "lake.cmat"}}));
        const auto file = editor.project_directory() / "assets" / "lake.cmat";
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        write_file(file, R"({"name":"lake"})");
        const auto id = database.add_file("assets://lake.cmat");
        CONJURE_REQUIRE_OK(id);
        testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        CHECK(logs.contains(core::log_level::WARN, "lake.cmat"));
        (void) editor.ok("history.redo");
        CHECK(database.contains(id.value()));
        REQUIRE(std::filesystem::is_regular_file(file));
        CHECK(editor_test::read_text_file(file) == R"({"name":"lake"})");
    }

    TEST_CASE("regression - #379 prefab creation unpacks the entity and protects the file on undo") {
        for (std::string_view change : {
               "edit", "move", "move unseen", "delete", "delete after saving", "delete pair"}) {
            CAPTURE(change);
            editor_test::headless_editor editor = {};
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto root = editor.project_directory() / "assets";
            const auto guid = editor.create_entity("Hero");
            const auto result = editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "hero"}}));
            const auto id = core::uuid::parse(result.root()["uuid"].as_string());
            REQUIRE(id.has_value());
            REQUIRE(is_instance(editor, guid));
            if (change == "delete after saving") {
                (void) editor.ok("scene.save");
            }
            const auto original = root / "hero.prefab.json";
            const auto originalMeta = root / "hero.prefab.json.meta";
            const bool moved = change.starts_with("move");
            const auto file = moved ? root / "moved.prefab.json" : original;
            const auto meta = moved ? root / "moved.prefab.json.meta" : originalMeta;
            const auto bytes = editor_test::read_text_file(original) + (change == "edit" ? "\n" : "");
            const auto sidecar = editor_test::read_text_file(originalMeta);
            std::error_code error = {};
            if (moved) {
                std::filesystem::rename(original, file, error);
                REQUIRE_FALSE(error);
                std::filesystem::rename(originalMeta, meta, error);
                REQUIRE_FALSE(error);
                if (change == "move") {
                    CONJURE_REQUIRE_OK(database.add_file("assets://moved.prefab.json"));
                }
            } else if (change == "delete pair") {
                CONJURE_REQUIRE_OK(database.delete_asset(*id));
            } else if (change == "edit") {
                write_file(file, bytes);
            } else {
                REQUIRE(std::filesystem::remove(file, error));
            }
            testing::log_capture logs = {};
            CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            CHECK_FALSE(is_instance(editor, guid));
            if (change.starts_with("delete") || change == "move unseen") {
                CHECK_FALSE(database.contains(*id));
                CHECK_FALSE(std::filesystem::exists(originalMeta));
                CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
                CHECK(is_instance(editor, guid));
                CHECK(database.find_by_path("assets://hero.prefab.json") == id);
                if (change == "move unseen") {
                    CHECK(editor_test::read_text_file(original) == bytes);
                    CHECK(editor_test::read_text_file(originalMeta) == sidecar);
                    logs.clear();
                    const auto scanned = database.scan();
                    CONJURE_REQUIRE_OK(scanned);
                    CHECK(scanned->duplicateUuids == 1);
                    CHECK(logs.contains(core::log_level::WARN, "moved.prefab.json"));
                    CHECK(database.find_by_path("assets://hero.prefab.json") == id);
                    CHECK(editor_test::read_text_file(file) == bytes);
                    CHECK(editor_test::read_text_file(meta) == sidecar);
                }
            } else {
                CHECK(logs.contains(core::log_level::WARN, "hero.prefab.json"));
                CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
                CHECK(is_instance(editor, guid));
                const auto entityId = core::uuid::parse(guid);
                REQUIRE(entityId.has_value());
                const auto entity = editor.scene().find_guid(*entityId);
                const auto *marker = editor.context().world().get<const scene::prefab_instance>(entity);
                CHECK(CONJURE_REQUIRE_NOT_NULL(marker).prefab.id() == *id);
                CHECK(database.contains(*id));
                REQUIRE(std::filesystem::exists(file));
                CHECK(editor_test::read_text_file(file) == bytes);
                CHECK(editor_test::read_text_file(meta) == sidecar);
                CHECK(std::filesystem::exists(original) == (change == "edit"));
            }
        }
    }

    TEST_CASE("regression - #379 kept prefab replay verifies ownership even before the next scan") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Hero");
        const auto result = editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "hero"}}));
        const auto id = core::uuid::parse(result.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        const auto files = editor.project_directory() / "assets";
        const auto file = files / "hero.prefab.json";
        const auto meta = files / "hero.prefab.json.meta";
        const auto bytes = editor_test::read_text_file(file);
        const auto settings = editor_test::read_text_file(meta);

        write_file(file, bytes + "\n");
        (void) editor.ok("history.undo");
        REQUIRE_FALSE(is_instance(editor, guid));
        bool reconnect = true;
        bool moved = false;
        bool bypassedPermissions = false;
        SUBCASE("a locked sidecar keeps redo for retry") {
            const source_read_blocker denied(meta);
            const bool readable = std::ifstream(meta, std::ios::binary).is_open();
            if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                bypassedPermissions = readable;
            }
            if (bypassedPermissions) {
                MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
            } else {
                REQUIRE_FALSE(readable);
                const auto response = editor.send("history.redo");
                CHECK_FALSE(response.ok);
                CHECK(response.errorCode == protocol_error_code::IO_ERROR);
                CHECK(response.errorDetails.root()["willSkip"].as_bool());
                CHECK_FALSE(is_instance(editor, guid));
            }
        }
        SUBCASE("another prefab has taken the path") {
            auto replacement = assets::parse_asset_meta(settings);
            CONJURE_REQUIRE_OK(replacement);
            replacement->id = core::uuid::generate();
            write_file(meta, assets::serialize_asset_meta(replacement.value()));
            reconnect = false;
            SUBCASE("the original moved") {
                moved = true;
                write_file(files / "elsewhere.prefab.json", bytes);
                write_file(files / "elsewhere.prefab.json.meta", settings);
            }
            SUBCASE("the original is gone") {
                CHECK_FALSE(std::filesystem::exists(files / "elsewhere.prefab.json"));
            }
        }
        if (bypassedPermissions) {
            return;
        }
        const auto foreign = editor_test::read_text_file(meta);
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(is_instance(editor, guid) == reconnect);
        if (reconnect) {
            const auto entityId = core::uuid::parse(guid);
            REQUIRE(entityId.has_value());
            const auto entity = editor.scene().find_guid(*entityId);
            const auto *marker = editor.context().world().get<const scene::prefab_instance>(entity);
            CHECK(CONJURE_REQUIRE_NOT_NULL(marker).prefab.id() == *id);
        }
        CHECK(editor_test::read_text_file(file) == bytes + "\n");
        CHECK(editor_test::read_text_file(meta) == foreign);
        (void) editor.ok("history.undo");
        CHECK_FALSE(is_instance(editor, guid));
        CHECK(editor_test::read_text_file(meta) == foreign);
        if (moved) {
            // The watcher reports removal of the original and registers the pair at its new name.
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
            const auto adopted = database.add_file("assets://elsewhere.prefab.json");
            CONJURE_REQUIRE_OK(adopted);
            CHECK(adopted.value() == *id);
            (void) editor.ok("history.redo");
            CHECK(is_instance(editor, guid));
            CHECK(editor_test::read_text_file(meta) == foreign);
            CHECK(editor_test::read_text_file(files / "elsewhere.prefab.json") == bytes);
            CHECK(editor_test::read_text_file(files / "elsewhere.prefab.json.meta") == settings);
            (void) editor.ok("history.undo");
            CHECK_FALSE(is_instance(editor, guid));
        }
    }

    TEST_CASE("regression - #379 undo of a missing drop crosses saved references and keeps redo") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        (void) editor_test::write_tiny_png(editor.project_directory() / "incoming.png");
        const auto args = core::json::object({{"source", "incoming.png"}, {"destination", "sky.png"}});
        undo_entry drop = {};
        drop.independent = true;
        drop.clientId = editor.client_id();
        CONJURE_REQUIRE_OK(context.dispatcher().run_step({"asset.import", args}, drop));
        context.undo().push(std::move(drop));
        const auto texture = database.find_by_path("assets://sky.png");
        REQUIRE(texture.has_value());
        const auto sprite = core::json::object({{"texture", texture->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", components}}));
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory() / "assets";
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(root / "sky.png", error));
        const auto two = core::json::object({{"count", 2}});
        CHECK(editor.ok("history.undo", two).root()["applied"].as_u64() == 2);
        CHECK_FALSE(database.contains(*texture));
        CHECK_FALSE(std::filesystem::exists(root / "sky.png.meta"));
        CHECK(editor.ok("history.redo", two).root()["applied"].as_u64() == 2);
        CHECK(database.find_by_path("assets://sky.png") == texture);
        CHECK(std::filesystem::exists(root / "sky.png"));
    }

    TEST_CASE("regression - #379 a nonempty folder does not stop the rest of a history entry") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const auto old = core::json::object({{"path", "old"}});
        const auto folder = core::json::object({{"path", "models"}});
        const auto asset = core::json::object({{"path", "models/new"}});
        SUBCASE("batch") {
            const auto commands = core::json::array({
              core::json::object({{"cmd", "asset.create_material"}, {"args", old}}),
              core::json::object({{"cmd", "asset.create_folder"}, {"args", folder}}),
              core::json::object({{"cmd", "asset.create_material"}, {"args", asset}}),
            });
            (void) editor.ok("editor.batch", core::json::object({{"commands", commands}}));
        }
        SUBCASE("transaction") {
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Create"}}));
            (void) editor.ok("asset.create_material", old);
            (void) editor.ok("asset.create_folder", folder);
            (void) editor.ok("asset.create_material", asset);
            (void) editor.ok("editor.end_transaction");
        }
        SUBCASE("play") {
            (void) editor.ok("play.start");
            (void) editor.ok("asset.create_material", old);
            (void) editor.ok("asset.create_folder", folder);
            (void) editor.ok("asset.create_material", asset);
            (void) editor.ok("play.stop");
        }
        const auto edited = root / "models" / "new.cmat";
        write_file(edited, "outside");
        testing::log_capture logs = {};
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK_FALSE(std::filesystem::exists(root / "old.cmat"));
        CHECK(logs.contains(core::log_level::WARN, "not empty"));
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(std::filesystem::exists(root / "old.cmat"));
        CHECK(editor_test::read_text_file(edited) == "outside");
    }

    TEST_CASE("regression - #379 outside importer or settings changes protect a copied asset") {
        for (const bool overwrite : {false, true}) {
            for (const bool changeImporter : {false, true}) {
                CAPTURE(overwrite);
                CAPTURE(changeImporter);
                editor_test::headless_editor editor = {};
                const auto file = editor.project_directory() / "assets" / "rock.cmat";
                const auto meta = file.parent_path() / "rock.cmat.meta";
                if (overwrite) {
                    (void) editor.ok("asset.create_material", core::json::object({{"path", "rock"}}));
                }
                write_file(editor.project_directory() / "incoming.cmat", R"({"name":"rock","metallicFactor":0.5})");
                (void) editor.ok("asset.import", core::json::object({
                  {"source", "incoming.cmat"}, {"destination", "rock.cmat"}, {"overwrite", overwrite},
                }));
                const auto content = editor_test::read_text_file(file);
                auto changed = assets::parse_asset_meta(editor_test::read_text_file(meta));
                CONJURE_REQUIRE_OK(changed);
                if (changeImporter) {
                    changed.value().importerId = "other";
                } else {
                    changed.value().settings.set("outside", true);
                }
                const auto edited = assets::serialize_asset_meta(changed.value());
                write_file(meta, edited);
                testing::log_capture logs = {};
                (void) editor.ok("history.undo");
                REQUIRE(std::filesystem::exists(file));
                CHECK(editor_test::read_text_file(file) == content);
                (void) editor.ok("history.redo");
                CHECK(editor_test::read_text_file(meta) == edited);
                CHECK(logs.contains(core::log_level::WARN, "rock.cmat"));
                CHECK(logs.contains(core::log_level::WARN, "rock.cmat.meta"));
                CHECK(logs.count(core::log_level::WARN) == 1);
            }
        }
    }

    TEST_CASE("regression - #379 asset.set restores the source alone unless the sidecar is gone") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets" / "rock.cmat";
        const auto meta = file.parent_path() / "rock.cmat.meta";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "rock"}}));
        const auto before = editor_test::read_text_file(file);
        auto settings = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(settings);
        (void) editor.ok("asset.set", core::json::object({
          {"asset", "rock.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
        }));
        const auto after = editor_test::read_text_file(file);
        REQUIRE(before != after);
        SUBCASE("outside settings") {
            settings.value().settings.set("outside", true);
            write_file(meta, assets::serialize_asset_meta(settings.value()));
        }
        SUBCASE("missing sidecar") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(meta, error));
        }
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor_test::read_text_file(meta) == assets::serialize_asset_meta(settings.value()));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == after);
        CHECK(editor_test::read_text_file(meta) == assets::serialize_asset_meta(settings.value()));
    }

    TEST_CASE("regression - #379 F299 undo restores a deleted asset beside a refused copy") {
        const auto exercise = [](bool group, bool scanned) {
            editor_test::headless_editor editor = {};
            auto &context = editor.context();
            auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
            const auto root = editor.project_directory() / "assets";
            constexpr std::string_view COPY = "assets://backup/prop.cmat";
            (void) editor.ok("asset.create_material", core::json::object({{"path", "prop"}}));
            (void) editor.ok("asset.create_material", core::json::object({{"path", "other"}}));
            const auto prop = database.find_by_path("assets://prop.cmat");
            const auto other = database.find_by_path("assets://other.cmat");
            REQUIRE(prop.has_value());
            REQUIRE(other.has_value());
            const auto bytes = editor_test::read_text_file(root / "prop.cmat");
            const auto sidecar = editor_test::read_text_file(root / "prop.cmat.meta");
            const auto sibling = editor_test::read_text_file(root / "other.cmat");
            write_file(root / "backup/prop.cmat", bytes);
            write_file(root / "backup/prop.cmat.meta", sidecar);

            // A watcher refusal leaves no record. A scan assigns a transient id to the same copy.
            CONJURE_CHECK_ERROR(database.add_file(COPY), assets::assets_error::DUPLICATE_UUID);
            CHECK_FALSE(database.find_by_path(COPY).has_value());
            if (scanned) {
                CONJURE_REQUIRE_OK(database.scan());
            }
            const auto refused = database.find_by_path(COPY);
            if (scanned) {
                REQUIRE(refused.has_value());
                CHECK(*refused != *prop);
                CHECK(database.status_of(*refused) == assets::asset_record_status::DUPLICATE_UUID);
            }
            const auto check = [&](bool restored) {
                CHECK(database.find_by_path(COPY) == refused);
                CHECK(editor_test::read_text_file(root / "backup/prop.cmat") == bytes);
                CHECK(editor_test::read_text_file(root / "backup/prop.cmat.meta") == sidecar);
                CHECK(database.contains(*prop) == restored);
                CHECK(database.contains(*other) == (restored || !group));
                CHECK(std::filesystem::exists(root / "prop.cmat") == restored);
                CHECK(std::filesystem::exists(root / "prop.cmat.meta") == restored);
                CHECK(std::filesystem::exists(root / "other.cmat") == (restored || !group));
                if (restored) {
                    CHECK(database.find_by_path("assets://prop.cmat") == prop);
                    CHECK(database.find_by_path("assets://other.cmat") == other);
                    CHECK(editor_test::read_text_file(root / "prop.cmat") == bytes);
                    CHECK(editor_test::read_text_file(root / "prop.cmat.meta") == sidecar);
                    CHECK(editor_test::read_text_file(root / "other.cmat") == sibling);
                }
            };
            const auto names = core::json::array({"other.cmat", "prop.cmat"});
            const auto args = group ? core::json::object({{"assets", names}}) :
              core::json::object({{"asset", "prop.cmat"}});
            usize mountWalks = 0;
            const sidecar_lookup lookup(context, false, &mountWalks);
            const testing::log_capture logs = {};
            (void) editor.ok("asset.delete", args);
            check(false);
            for (std::string_view step : {"history.undo", "history.redo", "history.undo"}) {
                CAPTURE(step);
                CHECK(editor.ok(step).root()["applied"].as_u64() == 1);
                check(step == "history.undo");
            }
            CHECK(mountWalks == 0);
            CHECK(logs.count(core::log_level::WARN) == 0);
        };
        SUBCASE("one asset after a watcher refusal") {
            exercise(false, false);
        }
        SUBCASE("a selection after a watcher refusal") {
            exercise(true, false);
        }
        SUBCASE("one asset after a scan") {
            exercise(false, true);
        }
        SUBCASE("a selection after a scan") {
            exercise(true, true);
        }
    }

    TEST_CASE("regression - #379 undo of a delete ignores unrelated sidecars without walking the mount") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto root = editor.project_directory() / "assets";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "other"}}));
        (void) editor.ok("asset.create_material", core::json::object({{"path", "prop"}}));
        const auto prop = database.find_by_path("assets://prop.cmat");
        REQUIRE(prop.has_value());
        const auto bytes = editor_test::read_text_file(root / "prop.cmat");
        const auto sidecar = editor_test::read_text_file(root / "prop.cmat.meta");
        const auto other = root / "other.cmat.meta";
        const auto original = editor_test::read_text_file(other);
        usize mountWalks = 0;
        const sidecar_lookup lookup(context, false, &mountWalks);
        const testing::log_capture logs = {};
        (void) editor.ok("asset.delete", core::json::object({{"asset", "prop.cmat"}}));
        CHECK_FALSE(database.contains(*prop));
        SUBCASE("both paths are free") {
            (void) editor.ok("history.undo");
        }
        SUBCASE("the same uuid in an orphan sidecar") {
            write_file(root / "orphan.cmat.meta", sidecar);
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(root / "orphan.cmat"));
            CHECK(editor_test::read_text_file(root / "orphan.cmat.meta") == sidecar);
        }
        SUBCASE("a different asset has a locked sidecar") {
            const source_read_blocker blocked(other);
            const bool readable = std::ifstream(other, std::ios::binary).is_open();
            if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                if (readable) {
                    MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
                    return;
                }
            }
            REQUIRE_FALSE(readable);
            (void) editor.ok("history.undo");
        }
        CHECK(mountWalks == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(database.find_by_path("assets://prop.cmat") == prop);
        CHECK(editor_test::read_text_file(root / "prop.cmat") == bytes);
        CHECK(editor_test::read_text_file(root / "prop.cmat.meta") == sidecar);
        CHECK(editor_test::read_text_file(other) == original);
    }

    TEST_CASE("regression - #379 a blocked selection can still be restored after the obstruction goes") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "one"}}));
        (void) editor.ok("asset.create_material", core::json::object({{"path", "two"}}));
        const auto first = editor_test::read_text_file(root / "one.cmat");
        const auto second = editor_test::read_text_file(root / "two.cmat");
        const auto names = core::json::array({"one.cmat", "two.cmat"});
        (void) editor.ok("asset.delete", core::json::object({{"assets", names}}));
        write_file(root / "two.cmat", "outside");
        testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        CHECK(logs.contains(core::log_level::WARN, "2 assets stay deleted"));
        CHECK(logs.contains(core::log_level::WARN, "Free the path, then Redo, then Undo"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "two.cmat"));
        CHECK_FALSE(std::filesystem::exists(root / "one.cmat"));
        std::error_code error = {};
        std::filesystem::rename(root / "two.cmat", root / "kept.cmat", error);
        REQUIRE_FALSE(error);
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::exists(root / "one.cmat"));
        CHECK(editor_test::read_text_file(root / "one.cmat") == first);
        CHECK(editor_test::read_text_file(root / "two.cmat") == second);
        CHECK(editor_test::read_text_file(root / "kept.cmat") == "outside");
    }

    TEST_CASE("regression - #379 undo of a deletion names the new home of a restored asset") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "stone"}}));
        const auto id = database.find_by_path("assets://stone.cmat");
        REQUIRE(id.has_value());
        const auto bytes = editor_test::read_text_file(root / "stone.cmat");
        const auto sidecar = editor_test::read_text_file(root / "stone.cmat.meta");
        (void) editor.ok("asset.delete", core::json::object({{"asset", "stone.cmat"}}));

        // A checkout brought the asset and its uuid back elsewhere. The old path is already free.
        write_file(root / "moved/stone.cmat", bytes);
        write_file(root / "moved/stone.cmat.meta", sidecar);
        SUBCASE("the watcher has seen the new path") {
            CONJURE_REQUIRE_OK(database.add_file("assets://moved/stone.cmat"));
            REQUIRE(database.find_by_path("assets://moved/stone.cmat") == id);
        }
        SUBCASE("the watcher has not seen the new path") {
            CHECK_FALSE(database.contains(*id));
        }
        const auto previous = database.asset_path_of(*id);
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        if (previous.has_value()) {
            CHECK_FALSE(std::filesystem::exists(root / "stone.cmat"));
            CHECK_FALSE(std::filesystem::exists(root / "stone.cmat.meta"));
            CHECK(database.asset_path_of(*id) == previous);
            CHECK(logs.contains(core::log_level::WARN, "Move it back to 'assets://stone.cmat'"));
            CHECK_FALSE(logs.contains(core::log_level::WARN, "until the path is free"));
        } else {
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(editor_test::read_text_file(root / "stone.cmat") == bytes);
            CHECK(editor_test::read_text_file(root / "stone.cmat.meta") == sidecar);
            const auto scanned = database.scan();
            CONJURE_REQUIRE_OK(scanned);
            CHECK(scanned->duplicateUuids == 1);
            CHECK(database.find_by_path("assets://stone.cmat") == id);
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "moved/stone.cmat"));
        CHECK(editor_test::read_text_file(root / "moved/stone.cmat") == bytes);
        CHECK(editor_test::read_text_file(root / "moved/stone.cmat.meta") == sidecar);
    }

    TEST_CASE("regression - #379 a missing record cannot block recovery of a different asset at its path") {
        const auto exercise = [](bool group, bool missing) {
            CAPTURE(missing);
            CAPTURE(group);
            editor_test::headless_editor editor = {};
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto root = editor.project_directory() / "assets";
            (void) editor.ok("asset.create_material", core::json::object({{"path", "rock"}}));
            (void) editor.ok("asset.create_material", core::json::object({{"path", "sand"}}));
            const auto old = database.find_by_path("assets://rock.cmat");
            REQUIRE(old.has_value());
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(root / "rock.cmat.meta", error));
            CONJURE_REQUIRE_OK(database.scan());
            const auto current = database.find_by_path("assets://rock.cmat");
            REQUIRE(current.has_value());
            REQUIRE(old != current);
            REQUIRE(database.status_of(*old) == assets::asset_record_status::MISSING_SOURCE);
            const auto source = editor_test::read_text_file(root / "rock.cmat");
            const auto sidecar = editor_test::read_text_file(root / "rock.cmat.meta");
            if (missing) {
                REQUIRE(std::filesystem::remove(root / "rock.cmat", error));
            }
            const auto names = core::json::array({"rock.cmat", "sand.cmat"});
            const auto args = group ? core::json::object({{"assets", names}}) :
              core::json::object({{"asset", "rock.cmat"}});
            (void) editor.ok("asset.delete", args);
            REQUIRE(database.find_by_path("assets://rock.cmat") == old);
            (void) editor.ok("history.undo");
            REQUIRE(database.find_by_path("assets://rock.cmat") == current);
            CHECK(database.status_of(*old) == assets::asset_record_status::MISSING_SOURCE);
            if (missing) {
                CHECK_FALSE(std::filesystem::exists(root / "rock.cmat"));
                CHECK(database.status_of(*current) == assets::asset_record_status::MISSING_SOURCE);
            } else {
                CHECK(editor_test::read_text_file(root / "rock.cmat") == source);
            }
            CHECK(editor_test::read_text_file(root / "rock.cmat.meta") == sidecar);
            CHECK(std::filesystem::exists(root / "sand.cmat"));
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(root / "rock.cmat"));
            CHECK_FALSE(std::filesystem::exists(root / "rock.cmat.meta"));
            CHECK(std::filesystem::exists(root / "sand.cmat") == !group);
            CHECK(database.find_by_path("assets://rock.cmat") == old);
        };
        for (const bool group : {true, false}) {
            exercise(group, false);
            exercise(group, true);
        }
    }

    TEST_CASE("regression - #379 redo can retry a locked orphan sidecar") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "glass"}}));
        const auto meta = root / "glass.cmat.meta";
        const auto saved = editor_test::read_text_file(meta);
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(root / "glass.cmat", error));
        (void) editor.ok("asset.delete", core::json::object({{"asset", "glass.cmat"}}));
        (void) editor.ok("history.undo");
        REQUIRE(editor_test::read_text_file(meta) == saved);
        const auto cursor = editor.context().undo().cursor();
        {
            const source_read_blocker blocked(meta);
            const bool readable = std::ifstream(meta, std::ios::binary).is_open();
            if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                if (readable) {
                    MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
                    return;
                }
            }
            REQUIRE_FALSE(readable);
            const auto reply = editor.send("history.redo");
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::IO_ERROR);
            CHECK(reply.errorDetails.root()["willSkip"].as_bool());
            CHECK(editor.context().undo().cursor() == cursor);
        }
        CHECK(editor_test::read_text_file(meta) == saved);
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(meta));
    }

    TEST_CASE("regression - #379 settings drags keep their own command and asset") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view FIRST = "models/first.gltf";
        constexpr std::string_view SECOND = "models/last.gltf";
        const auto first = import_triangle_with_settings(editor, FIRST);
        const auto second = import_triangle_with_settings(editor, SECOND);
        auto original = editor_test::read_text_file(first);
        const auto other = editor_test::read_text_file(second);
        const auto adjust = [&](std::string_view path, double distance) {
            protocol_request request = {};
            request.id = make_id(8);
            request.clientId = editor.client_id();
            request.command = "asset.import";
            request.args = core::json::object({
              {"source", path}, {"options", core::json::object({{"weld_distance", distance}})},
            });
            request.coalesceKey = 8;
            const auto response = editor.context().dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            REQUIRE(response->ok);
        };
        adjust(FIRST, 0.02);
        adjust(FIRST, 0.03);
        auto edited = editor_test::read_text_file(first);
        REQUIRE(edited != original);
        REQUIRE(editor.context().undo().size() == 1);
        SUBCASE("another file") {
            adjust(SECOND, 0.04);
            REQUIRE(editor_test::read_text_file(second) != other);
        }
        SUBCASE("another command normalized to the same replay") {
            protocol_request request = {};
            request.id = make_id(9);
            request.clientId = editor.client_id();
            request.command = "asset.reimport";
            request.args = core::json::object({{"asset", FIRST}, {"importer", "conjure.renderer.gltf"}});
            request.coalesceKey = 8;
            const auto response = editor.context().dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            REQUIRE(response->ok);
            // Switching to the renderer added a mesh. Both undos and the redo keep its uuid (#341, #353).
            const auto current = assets::parse_asset_meta(editor_test::read_text_file(first));
            CONJURE_REQUIRE_OK(current);
            REQUIRE(current.value().subAssets.size() == 1);
            REQUIRE(current.value().find_sub_asset("mesh/0") != nullptr);
            const auto keepMesh = [&](std::string &bytes) {
                auto expected = assets::parse_asset_meta(bytes);
                CONJURE_REQUIRE_OK(expected);
                REQUIRE(expected.value().subAssets.empty());
                expected.value().subAssets = current.value().subAssets;
                bytes = assets::serialize_asset_meta(expected.value());
            };
            keepMesh(original);
            keepMesh(edited);
            REQUIRE(editor_test::read_text_file(first) != edited);
        }
        REQUIRE(editor.context().undo().size() == 2);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(second) == other);
        CHECK(editor_test::read_text_file(first) == edited);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(first) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(first) == edited);
    }

    TEST_CASE("regression - #379 a temporarily unreadable file keeps the undo or redo for retry") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets" / "glass.cmat";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "glass"}}));
        bool grouped = false;
        SUBCASE("the edit alone") {
        }
        SUBCASE("a later inverse was skipped before the read failed") {
            grouped = true;
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Materials"}}));
        }
        const auto original = editor_test::read_text_file(file);
        (void) editor.ok("asset.set", core::json::object({
          {"asset", "glass.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
        }));
        const auto edited = editor_test::read_text_file(file);
        REQUIRE(edited != original);
        if (grouped) {
            (void) editor.ok("asset.create_material", core::json::object({{"path", "other"}}));
            (void) editor.ok("editor.end_transaction");
            write_file(file.parent_path() / "other.cmat", "outside");
        }
        for (std::string_view command : {"history.undo", "history.redo"}) {
            const auto cursor = editor.context().undo().cursor();
            {
                const source_read_blocker blocked(file);
                const bool readable = std::ifstream(file, std::ios::binary).is_open();
                if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                    if (readable) {
                        MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
                        return;
                    }
                }
                REQUIRE_FALSE(readable);
                const auto reply = editor.send(command);
                REQUIRE_FALSE(reply.ok);
                CHECK(reply.errorCode == protocol_error_code::IO_ERROR);
                CHECK(reply.errorDetails.root()["willSkip"].as_bool());
                CHECK(reply.errorMessage.find("glass.cmat") != std::string::npos);
                CHECK(editor.context().undo().cursor() == cursor);
            }
            CHECK(editor.ok(command).root()["applied"].as_u64() == 1);
            CHECK(editor_test::read_text_file(file) == (command == "history.undo" ? original : edited));
        }
    }

    TEST_CASE("regression - #379 a read failure midway through a transaction skips only that member for good") {
        const auto exercise = [](bool redo) {
            editor_test::headless_editor editor = {};
            const auto root = editor.project_directory() / "assets";
            const auto file = root / "glass.cmat";
            const auto glass = core::json::object({{"path", "glass"}});
            if (redo) {
                // Redo an edit so there is still a file to lock after the first undo.
                (void) editor.ok("asset.create_material", glass);
            }
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Materials"}}));
            (void) editor.ok("asset.create_material", core::json::object({{"path", "first"}}));
            if (redo) {
                (void) editor.ok("asset.set", core::json::object({
                  {"asset", "glass.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
                }));
            } else {
                (void) editor.ok("asset.create_material", glass);
            }
            (void) editor.ok("asset.create_material", core::json::object({{"path", "last"}}));
            (void) editor.ok("editor.end_transaction");
            if (redo) {
                (void) editor.ok("history.undo");
            }
            const auto bytes = editor_test::read_text_file(file);
            const auto sidecar = editor_test::read_text_file(root / "glass.cmat.meta");
            const auto check = [&](bool present) {
                CHECK(std::filesystem::exists(root / "first.cmat") == present);
                CHECK(std::filesystem::exists(root / "last.cmat") == present);
                CHECK(editor_test::read_text_file(file) == bytes);
                CHECK(editor_test::read_text_file(root / "glass.cmat.meta") == sidecar);
            };
            const std::string_view command = redo ? "history.redo" : "history.undo";
            const testing::log_capture logs = {};
            {
                const source_read_blocker blocked(file);
                const bool readable = std::ifstream(file, std::ios::binary).is_open();
                if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                    if (readable) {
                        MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
                        return;
                    }
                }
                REQUIRE_FALSE(readable);
                CHECK(editor.ok(command).root()["applied"].as_u64() == 1);
            }
            check(redo);
            CHECK(logs.contains(core::log_level::WARN, "glass.cmat"));
            CHECK(editor.ok(redo ? "history.undo" : "history.redo").root()["applied"].as_u64() == 1);
            check(!redo);
            CHECK(editor.ok(command).root()["applied"].as_u64() == 1);
            check(redo);
            CHECK(logs.count(core::log_level::WARN) == 1);
        };
        SUBCASE("undo a creation") {
            exercise(false);
        }
        SUBCASE("redo an edit") {
            exercise(true);
        }
    }

    TEST_CASE("regression - F756 a large file a step skipped because of a read failure can still be brought back") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const auto file = root / "large.cmat";
        const auto import_material = [&editor](f32 metallic, usize size) {
            std::string text = std::format(R"({{"name": "large", "metallicFactor": {}}})", metallic);
            text.resize(size, ' ');
            const auto source = editor.project_directory() / "incoming" / "large.cmat";
            write_file(source, text);
            (void) editor.ok("asset.import", core::json::object({
              {"source", source.generic_string()}, {"destination", "large.cmat"}, {"overwrite", true},
            }));
            return text;
        };
        const std::string before = import_material(0.25f, 1 * MIB + 1);
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Files"}}));
        const std::string after = import_material(0.75f, 64);
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "later"}}));
        (void) editor.ok("editor.end_transaction");
        // Another write time: the undo has to read the file to know it.
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(2));
        const testing::log_capture logs = {};
        {
            const source_read_blocker blocked(file);
            const bool readable = std::ifstream(file, std::ios::binary).is_open();
            if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                if (readable) {
                    MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
                    return;
                }
            }
            REQUIRE_FALSE(readable);
            CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        }
        CHECK_FALSE(std::filesystem::exists(root / "later"));
        CHECK(editor_test::read_text_file(file) == after);
        CHECK(logs.contains(core::log_level::WARN, "Redo, then Undo to try again"));
        usize undos = 1;
        SUBCASE("after a redo, as the message says") {
            (void) editor.ok("history.redo");
        }
        SUBCASE("after a new edit") {
            (void) editor.ok("asset.create_folder", core::json::object({{"path", "new"}}));
            undos = 2;
        }
        for (usize step = 0; step < undos; ++step) {
            (void) editor.ok("history.undo");
        }
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("regression - #379 unreadable importer or prefab steps do not discard their transaction") {
        const auto exercise = [](bool prefab, bool sidecar) {
            editor_test::headless_editor editor = {};
            const auto root = editor.project_directory() / "assets";
            constexpr std::string_view MODEL = "models/locked.gltf";
            const auto file = root / (prefab ? "locked.prefab.json" : MODEL);
            std::string entity = {};
            if (prefab) {
                entity = editor.create_entity("Locked");
            } else {
                (void) import_triangle_with_settings(editor, MODEL);
            }
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "File edits"}}));
            if (prefab) {
                (void) editor.ok("prefab.create", core::json::object({{"entity", entity}, {"path", "locked"}}));
            } else {
                (void) editor.ok("asset.import", core::json::object({
                  {"source", MODEL}, {"options", core::json::object({{"weld_distance", 0.02}})},
                }));
            }
            (void) editor.ok("asset.create_material", core::json::object({{"path", "other"}}));
            (void) editor.ok("editor.end_transaction");
            auto meta = file;
            meta += ".meta";
            const auto before = editor_test::read_text_file(file);
            const auto settings = editor_test::read_text_file(meta);
            const auto &locked = sidecar ? meta : file;
            const testing::log_capture logs = {};
            {
                const source_read_blocker denied(locked);
                const bool readable = std::ifstream(locked, std::ios::binary).is_open();
                if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                    if (readable) {
                        MESSAGE("This account bypasses read permissions. The unreadable case did not run.");
                        return;
                    }
                }
                REQUIRE_FALSE(readable);
                CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            }
            CHECK_FALSE(std::filesystem::exists(root / "other.cmat"));
            CHECK(logs.contains(core::log_level::WARN, "locked."));
            CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
            CHECK(std::filesystem::exists(root / "other.cmat"));
            CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            CHECK_FALSE(std::filesystem::exists(root / "other.cmat"));
            CHECK(editor_test::read_text_file(file) == before);
            CHECK(editor_test::read_text_file(meta) == settings);
            CHECK(logs.count(core::log_level::WARN) == 1);
            if (prefab) {
                CHECK(is_instance(editor, entity));
            }
        };
        SUBCASE("locked source of an importer change") {
            exercise(false, false);
        }
        SUBCASE("locked settings of an importer change") {
            exercise(false, true);
        }
        SUBCASE("locked prefab leaves its instance intact across subsequent undo and redo") {
            exercise(true, false);
        }
    }

    TEST_CASE("regression - #379 asset.set redo recognizes the restored UTF-8 marker") {
        editor_test::headless_editor editor = {};
        // A material's importer rejects a BOM. Let the binary importer keep this otherwise unclaimed
        // JSON file byte for byte while asset.set reads and writes its text.
        const auto file = editor.project_directory() / "assets" / "glass.json";
        const std::string original = "\xEF\xBB\xBF" R"({"metallicFactor":0.25})";
        write_file(file, original);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "glass.json"}, {"importer", "conjure.assets.binary"},
        }));
        (void) editor.ok("asset.set", core::json::object({
          {"asset", "glass.json"}, {"path", "metallicFactor"}, {"value", 0.75},
        }));
        const auto edited = editor_test::read_text_file(file);
        REQUIRE(original != edited);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == edited);
    }

    TEST_CASE("regression - #379 a continuous asset.set drag retains the first undo and last redo") {
        for (const bool transaction : {false, true}) {
            CAPTURE(transaction);
            editor_test::headless_editor editor = {};
            const auto file = editor.project_directory() / "assets" / "glass.cmat";
            (void) editor.ok("asset.create_material", core::json::object({{"path", "glass"}}));
            const auto original = editor_test::read_text_file(file);
            if (transaction) {
                (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Drag"}}));
            }
            for (i64 index = 1; index <= 5; ++index) {
                protocol_request request = {};
                request.id = make_id(index);
                request.clientId = editor.client_id();
                request.command = "asset.set";
                request.args = core::json::object({
                  {"asset", "glass.cmat"}, {"path", "metallicFactor"}, {"value", static_cast<double>(index) / 8.0},
                });
                request.coalesceKey = 8;
                const auto response = editor.context().dispatcher().dispatch(request);
                REQUIRE(response.has_value());
                REQUIRE(response->ok);
            }
            if (transaction) {
                (void) editor.ok("editor.end_transaction");
            }
            const auto edited = editor_test::read_text_file(file);
            REQUIRE(edited != original);
            REQUIRE(editor.context().undo().size() == 2);
            CHECK(editor.context().undo().entries().back()->undo.size() == 1);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == edited);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
        }
    }

    TEST_CASE("regression - #379 asset.restore keeps a registered source's spelling") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets" / "props";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "props/rock"}}));
        constexpr std::string_view OTHER = "assets://Props/ROCK.cmat";
        const bool alias = editor.context().filesystem().exists(OTHER);
        constexpr std::string_view BYTES = R"({"name":"rock","metallicFactor":0.5})";
        const auto restored = editor.ok("asset.restore", core::json::object({
          {"path", OTHER}, {"contentBase64", support::base64_encode(std::as_bytes(std::span(BYTES)))},
        }));
        CHECK(restored.root()["path"].as_string() == (alias ? "assets://props/rock.cmat" : OTHER));
        const auto names = project_root_entries(root);
        CHECK(std::ranges::find(names, "rock.cmat") != names.end());
        CHECK(std::ranges::find(names, "rock.cmat.meta") != names.end());
    }

    TEST_CASE("prefab.create - model prefab checks its source and destination before the next watcher scan") {
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto source = root / "oak.gltf";
        write_file(source, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "oak.gltf"}}));
        const auto args = core::json::object({{"asset", "oak.gltf"}});
        const auto count = editor.context().undo().size();
        SUBCASE("a deletion leaves only the model's sidecar") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(source, error));
            CHECK(editor.fail("prefab.create", args) == protocol_error_code::PATH_NOT_FOUND);
        }
        SUBCASE("an outside export is newer than the cached model") {
            write_file(source, std::string(TRIANGLE_GLTF) + "\n");
            const auto reply = editor.send("prefab.create", args);
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorMessage.find("Reimport") != std::string::npos);
        }
        SUBCASE("the destination is read-only") {
            CONJURE_REQUIRE_OK(database.add_mount("vendor", "", vendor, true));
            CHECK(editor.fail("prefab.create", core::json::object({
              {"asset", "oak.gltf"}, {"path", "vendor://oak"},
            })) == protocol_error_code::READ_ONLY_MOUNT);
            CHECK_FALSE(vendor.exists("oak.prefab.json"));
        }
        SUBCASE("the requested path names a sub-asset") {
            CHECK(editor.fail("prefab.create", core::json::object({
              {"asset", "oak.gltf"}, {"path", "oak.prefab.json#other"},
            })) == protocol_error_code::INVALID_ARGS);
        }
        SUBCASE("even the file-only form remains editing only") {
            (void) editor.ok("play.start");
            CHECK(editor.fail("prefab.create", args) == protocol_error_code::WRONG_PLAY_STATE);
            (void) editor.ok("play.stop");
        }
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json.meta"));
        CHECK(editor.context().undo().size() == count);
    }

    TEST_CASE("prefab.create - model prefab rejects a deferred model until its first import completes") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        write_file(editor.project_directory() / "assets" / "oak.gltf", TRIANGLE_GLTF);
        editor_test::put_off_pictures(editor, 0);
        const auto model = database.find_by_path("assets://oak.gltf");
        REQUIRE(model.has_value());
        REQUIRE(database.is_import_deferred(*model));
        const auto args = core::json::object({{"asset", model->to_string()}});
        const auto steps = context.undo().size();
        // A direct dispatch bypasses the queue that holds protocol clients' requests during imports.
        CHECK(editor.fail("prefab.create", args) == protocol_error_code::BUSY);
        CHECK(database.is_import_deferred(*model));
        CHECK_FALSE(context.filesystem().exists("assets://oak.prefab.json"));
        CHECK_FALSE(context.filesystem().exists("assets://oak.prefab.json.meta"));
        CHECK(context.undo().size() == steps);
        editor.pump(1);
        CHECK_FALSE(database.is_import_deferred(*model));
        (void) editor.ok("prefab.create", args);
        CHECK(context.filesystem().exists("assets://oak.prefab.json"));
        CHECK(context.undo().size() == steps + 1);
    }

    TEST_CASE("prefab.create - model prefab survives a scene change while a held entity request is stale") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        write_file(editor.project_directory() / "assets" / "oak.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "oak.gltf"}}));
        (void) editor.create_entity("Tree");
        const auto meant = context.moment();
        (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        // The same path would resolve in both scenes, but only the first Tree was meant to become an instance.
        (void) editor.create_entity("Tree");
        const auto steps = context.undo().size();
        bool batch = false;
        SUBCASE("direct request") {
        }
        SUBCASE("request inside a batch") {
            batch = true;
        }
        const auto held = [&](i64 id, const core::json::document &args) {
            protocol_request request = {};
            request.id = make_id(id);
            request.clientId = editor.client_id();
            request.heldSince = meant;
            request.command = "prefab.create";
            request.args = args;
            if (batch) {
                const auto child = core::json::object({{"cmd", request.command}, {"args", args}});
                request.command = "editor.batch";
                request.args = core::json::object({{"commands", core::json::array({child})}});
            }
            return request;
        };
        const auto entity = held(1, core::json::object({{"entity", "Tree"}, {"path", "tree"}}));
        CHECK(context.dispatcher().changes_scene_or_play(entity));
        const auto refused = context.dispatcher().dispatch(entity);
        REQUIRE(refused.has_value());
        CHECK(refused->errorCode == protocol_error_code::STALE_STATE);
        CHECK_FALSE(context.filesystem().exists("assets://tree.prefab.json"));
        CHECK_FALSE(context.filesystem().exists("assets://tree.prefab.json.meta"));
        CHECK(context.undo().size() == steps);
        const auto model = held(2, core::json::object({{"asset", "oak.gltf"}}));
        CHECK_FALSE(context.dispatcher().changes_scene_or_play(model));
        const auto created = context.dispatcher().dispatch(model);
        REQUIRE(created.has_value());
        CHECK_MESSAGE(created->ok, created->errorMessage);
        CHECK(context.filesystem().exists("assets://oak.prefab.json"));
        CHECK(context.undo().size() == steps + 1);
    }

    TEST_CASE("prefab.create - model prefab reuses a missing record across undo and redo") {
        editor_test::headless_editor editor = {};
        import_tree(editor);
        auto &files = editor.context().filesystem();
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto prefab = database.find_by_path(TREE_PREFAB);
        REQUIRE(prefab.has_value());
        CONJURE_REQUIRE_OK(files.remove(TREE_PREFAB));
        CONJURE_REQUIRE_OK(files.remove(assets::meta_path_of(TREE_PREFAB)));
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.status_of(*prefab) == assets::asset_record_status::MISSING_SOURCE);
        const auto created = editor.ok("prefab.create", core::json::object({{"asset", TREE_MODEL}}));
        CHECK(created.root()["uuid"].as_string() == prefab->to_string());
        CHECK(database.status_of(*prefab) == assets::asset_record_status::OK);
        (void) editor.ok("history.undo");
        CHECK_FALSE(files.exists(TREE_PREFAB));
        CHECK_FALSE(files.exists(assets::meta_path_of(TREE_PREFAB)));
        CHECK(database.status_of(*prefab) == assets::asset_record_status::MISSING_SOURCE);
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
        CHECK(database.status_of(*prefab) == assets::asset_record_status::OK);
        CHECK(files.exists(TREE_PREFAB));
        CHECK(files.exists(assets::meta_path_of(TREE_PREFAB)));
    }

    TEST_CASE("prefab.create - model prefab refuses stale mesh ids before the next watcher scan") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        write_file(root / "oak.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "oak.gltf"}}));
        const auto meta = root / "oak.gltf.meta";
        auto outside = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(outside);
        const auto live = core::uuid::generate();
        for (auto &entry : outside.value().subAssets) {
            if (entry.subPath == "mesh/0") {
                entry.id = live;
            }
        }
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(outside.value().find_sub_asset("mesh/0")).id == live);
        write_file(meta, assets::serialize_asset_meta(outside.value()));

        const auto args = core::json::object({{"asset", "oak.gltf"}});
        const auto result = editor.send("prefab.create", args);
        REQUIRE_FALSE(result.ok);
        CHECK(result.errorMessage.find("Reimport") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json.meta"));
        (void) editor.ok("asset.reimport", args);
        (void) editor.ok("prefab.create", args);
        CHECK(editor_test::read_text_file(root / "oak.prefab.json").find(live.to_string()) != std::string::npos);
    }

    TEST_CASE("prefab.create - model prefab rejects a stale family until its missing mesh is recooked") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        const auto root = editor.project_directory() / "assets";
        write_file(root / "oak.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "oak.gltf"}}));
        const auto model = database.find_by_path("assets://oak.gltf");
        const auto mesh = database.find_by_path("assets://oak.gltf#mesh/0");
        REQUIRE(model.has_value());
        REQUIRE(mesh.has_value());
        CONJURE_REQUIRE_OK(cache.vfs().remove(cache.blob_path(*mesh)));
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.is_stale(*model));
        const auto args = core::json::object({{"asset", "oak.gltf"}});
        const auto reply = editor.send("prefab.create", args);
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorMessage.find("Reimport") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json.meta"));
        (void) editor.ok("asset.reimport", args);
        CHECK_FALSE(database.is_stale(*model));
        (void) editor.ok("prefab.create", args);
        CHECK(std::filesystem::exists(root / "oak.prefab.json"));
    }

    TEST_CASE("prefab.create - model prefab redo rolls back a failed cook and stays retryable") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        const auto root = editor.project_directory() / "assets";
        write_file(root / "oak.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "oak.gltf"}}));
        (void) editor.ok("prefab.create", core::json::object({{"asset", "oak.gltf"}}));
        const auto id = database.find_by_path("assets://oak.prefab.json");
        REQUIRE(id.has_value());
        (void) editor.ok("history.undo");
        const auto blocked = cache.blob_path(*id);
        CONJURE_REQUIRE_OK(cache.vfs().create_directories(blocked));
        editor.log().allow_errors();
        const auto refused = editor.send("history.redo");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["willSkip"].as_bool());
        CHECK_FALSE(database.contains(*id));
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(root / "oak.prefab.json.meta"));
        if (cache.vfs().exists(blocked)) {
            CONJURE_REQUIRE_OK(cache.vfs().remove(blocked));
        }
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(database.find_by_path("assets://oak.prefab.json") == id);
        CHECK(editor_test::read_text_file(root / "oak.gltf") == TRIANGLE_GLTF);
    }

    TEST_CASE("prefab.create - model prefab for a registered glTF needs no scene and makes one undoable file") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto root = editor.project_directory() / "assets";
        write_file(root / "tree.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "tree.gltf"}}));
        const auto model = database.find_by_path("assets://tree.gltf");
        REQUIRE(model.has_value());
        REQUIRE_FALSE(context.has_scene());
        REQUIRE_FALSE(std::filesystem::exists(root / "tree.prefab.json"));
        auto args = core::json::object({{"asset", "tree.gltf"}});
        std::string name = "tree.prefab.json";
        SUBCASE("default sibling") {
        }
        SUBCASE("custom path and model uuid") {
            args.set("asset", model->to_string());
            args.set("path", "prefabs/Forest");
            name = "prefabs/Forest.prefab.json";
        }
        const auto count = context.undo().size();
        const auto created = editor.ok("prefab.create", args);
        const auto id = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        CHECK(created.root()["path"].as_string() == "assets://" + name);
        CHECK(database.find_by_path("assets://" + name) == id);
        CHECK_FALSE(created.root().contains("guid"));
        CHECK_FALSE(context.scene_dirty());
        CHECK(context.undo().size() == count + 1);
        const auto original = editor_test::read_text_file(root / name);
        const auto sidecar = editor_test::read_text_file(root / (name + ".meta"));
        CHECK(sidecar.find(model->to_string()) != std::string::npos);
        CHECK(editor.fail("prefab.create", args) == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(root / name) == original);
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*id));
        CHECK_FALSE(std::filesystem::exists(root / name));
        CHECK_FALSE(std::filesystem::exists(root / (name + ".meta")));
        CHECK(database.contains(*model));
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path("assets://" + name) == id);
        CHECK(editor_test::read_text_file(root / name) == original);
        CHECK(editor_test::read_text_file(root / (name + ".meta")) == sidecar);
        CHECK(editor_test::read_text_file(root / "tree.gltf") == TRIANGLE_GLTF);
        CHECK_FALSE(context.scene_dirty());
    }

    TEST_CASE("prefab.create - model prefab refuses a non-model or an occupied path and preserves later edits") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const auto file = root / "tree.prefab.json";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "rock"}}));
        write_file(root / "tree.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "tree.gltf"}}));
        (void) editor.ok("scene.save");
        const auto count = editor.context().undo().size();
        CHECK(editor.fail("prefab.create", core::json::object({{"asset", "rock.cmat"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("prefab.create", core::json::object({
          {"asset", "tree.gltf"}, {"entity", "Tree"}, {"path", "tree"},
        })) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("prefab.create", core::json::object({{"asset", "tree.gltf"}, {"path", "../tree"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().undo().size() == count);
        const auto missing = editor.send("prefab.create", core::json::document::object());
        CHECK(missing.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(missing.errorMessage.find("asset") != std::string::npos);
        CHECK(missing.errorMessage.find("entity") != std::string::npos);
        const auto noPath = editor.send("prefab.create", core::json::object({{"entity", "Tree"}}));
        CHECK(noPath.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(noPath.errorMessage.find("path") != std::string::npos);
        const auto args = core::json::object({{"asset", "tree.gltf"}});
        SUBCASE("no unregistered source or orphan sidecar is overwritten") {
            const auto meta = root / "tree.prefab.json.meta";
            write_file(meta, "keep");
            CHECK(editor.fail("prefab.create", args) == protocol_error_code::INVALID_ARGS);
            CHECK(editor_test::read_text_file(meta) == "keep");
            CHECK_FALSE(std::filesystem::exists(file));
            write_file(file, "also keep");
            CHECK(editor.fail("prefab.create", args) == protocol_error_code::INVALID_ARGS);
            CHECK(editor_test::read_text_file(file) == "also keep");
            CHECK(editor.context().undo().size() == count);
        }
        SUBCASE("an edited result keeps the scene clean through undo and redo") {
            (void) editor.ok("prefab.create", args);
            CHECK_FALSE(editor.context().scene_dirty());
            write_file(file, "edited");
            const testing::log_capture logs = {};
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
            CHECK(editor_test::read_text_file(file) == "edited");
            CHECK_FALSE(editor.context().scene_dirty());
        }
    }

    TEST_CASE("regression - #379 one coalescing key cannot split the undo and redo of two files") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        i64 index = 0;
        for (std::string_view name : {"first.cmat", "last.cmat"}) {
            protocol_request request = {};
            request.id = make_id(++index);
            request.clientId = editor.client_id();
            request.command = "asset.create_material";
            request.args = core::json::object({{"path", name}});
            request.coalesceKey = 7;
            const auto response = editor.context().dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            REQUIRE(response->ok);
        }
        CHECK(editor.context().undo().size() == 2);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(root / "first.cmat"));
        CHECK_FALSE(std::filesystem::exists(root / "last.cmat"));
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::exists(root / "first.cmat"));
        CHECK(std::filesystem::exists(root / "last.cmat"));
    }

    TEST_CASE("regression - #379 a large external edit with the same length and timestamp survives undo") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets/padded.gltf";
        std::string source = std::string(TRIANGLE_GLTF) + std::string(1024 * 1024, ' ');
        write_file(editor.project_directory() / "source.gltf", source);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "source.gltf"}, {"destination", "padded.gltf"}
        }));
        std::error_code error = {};
        const auto time = std::filesystem::last_write_time(file, error);
        REQUIRE_FALSE(error);
        source[source.size() / 2] = '\n';
        write_file(file, source);
        std::filesystem::last_write_time(file, time, error);
        REQUIRE_FALSE(error);
        testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::exists(file));
        CHECK(editor_test::read_text_file(file) == source);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == source);
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #379 redo of a new asset leaves a new occupant untouched") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("asset.create_material", core::json::object({{"path", "item.cmat"}}));
        (void) editor.ok("history.undo");
        const auto file = editor.project_directory() / "assets/item.cmat";
        write_file(file, "other work");
        testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == "other work");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets/item.cmat.meta"));
        CHECK(logs.contains(core::log_level::WARN, "item.cmat"));
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::exists(file));
        CHECK(editor_test::read_text_file(file) == "other work");
    }

    TEST_CASE("asset.import - a UTF-8 file name survives import undo and redo") {
        editor_test::headless_editor editor = {};
        const auto source = editor_test::write_tiny_png(editor.project_directory() / "incoming" / u8"\u6771\u4eac.png");
        const auto text = source.generic_u8string();
        const auto imported = editor.ok("asset.import", core::json::object({
          {"source", std::string(text.begin(), text.end())}
        }));
        constexpr std::string_view path = "assets://\xE6\x9D\xB1\xE4\xBA\xAC.png";
        CHECK(imported.root()["path"].as_string() == path);
        const auto file = editor.project_directory() / "assets" / source.filename();
        REQUIRE(std::filesystem::is_regular_file(file));
        (void)editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        REQUIRE(std::filesystem::is_regular_file(source));
        (void)editor.ok("history.redo");
        const auto info = editor.ok("asset.info", core::json::object({{"asset", path}}));
        CHECK(info.root()["uuid"].as_string() == imported.root()["uuid"].as_string());
        CHECK(std::filesystem::is_regular_file(file));
    }

    TEST_CASE("asset.import - copies a file into assets://, imports it and undo deletes it with the same uuid") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path source = editor_test::write_tiny_png(
          editor.project_directory() / "incoming" / "cell.png"
        );
        editor.clear_events();
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", source.generic_string()}, {"destination", "textures/cell.png"}})
        );
        const std::string uuid = std::string(imported.root()["uuid"].as_string());
        CHECK(core::uuid::parse(uuid).has_value());
        CHECK(imported.root()["path"].as_string() == "assets://textures/cell.png");
        CHECK(imported.root()["type"].as_string() == "conjure.renderer.texture");
        CHECK(imported.root()["status"].as_string() == "OK");
        CHECK(imported.root()["subAssets"].is_array());
        CHECK(editor.saw_event("asset.imported"));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "textures" / "cell.png"));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "textures" / "cell.png.meta"));
        const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", uuid}}));
        CHECK(info.root()["path"].as_string() == "assets://textures/cell.png");
        CHECK(info.root()["dependencies"].is_array());
        const core::json::document byPath = editor.ok(
          "asset.info",
          core::json::object({{"asset", "textures/cell.png"}})
        );
        CHECK(byPath.root()["uuid"].as_string() == uuid);
        const editor_test::editor_snapshot withAsset = editor_test::capture_snapshot(editor);

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "textures" / "cell.png"));
        CHECK(editor.fail("asset.info", core::json::object({{"asset", uuid}})) == protocol_error_code::ASSET_NOT_FOUND);
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(withAsset == redone, editor_test::describe_difference(withAsset, redone));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["uuid"].as_string() == uuid);
        CHECK(editor.fail(
          "asset.import",
          core::json::object({{"source", (editor.project_directory() / "nope.png").generic_string()}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(imported.root()["copied"].as_bool());
    }

    TEST_CASE("regression - code sweep F190 asset.import a file past MAX_PATH into a project past it, with undo") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        const testing::temp_directory incoming("editor_import_deep");
        const std::string relative = incoming.deep().lexically_relative(incoming.path()).generic_string();
        const std::filesystem::path source = incoming.write_file(relative + "/notes.bytes", "gold:10");

        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", source.generic_string()}, {"destination", "data/notes.bytes"}})
        );
        CHECK(imported.root()["path"].as_string() == "assets://data/notes.bytes");
        CHECK(imported.root()["copied"].as_bool());
        const std::filesystem::path copy = editor.project_directory() / "assets" / "data" / "notes.bytes";
        CHECK(editor_test::read_text_file(copy) == "gold:10");
        (void) editor.ok("asset.info", core::json::object({{"asset", "assets://data/notes.bytes"}}));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(testing::extended_length_path(copy)));
        (void) editor.ok("scene.save");
        CHECK(editor_test::read_text_file(test_scene_file(editor)).find("test_scene") != std::string::npos);
    }

    TEST_CASE("asset.import - keepUnclaimed keeps a copied file no importer reads, and undo removes only the copy") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path incoming = editor.project_directory() / "incoming";
        std::filesystem::create_directories(incoming);
        {
            std::ofstream notes(incoming / "notes.txt", std::ios::binary);
            notes << "not an asset any importer reads";
        }
        const std::filesystem::path copy = editor.project_directory() / "assets" / "docs" / "notes.txt";
        const std::string source = (incoming / "notes.txt").generic_string();
        // Without the argument the copy is refused and taken back, as before.
        CHECK(editor.fail(
          "asset.import",
          core::json::object({{"source", source}, {"destination", "docs/notes.txt"}})
        ) != protocol_error_code::INTERNAL);
        CHECK_FALSE(std::filesystem::exists(copy));
        CHECK_FALSE(editor.context().undo().can_undo());

        const core::json::document kept = editor.ok(
          "asset.import",
          core::json::object({{"source", source}, {"destination", "docs/notes.txt"}, {"keepUnclaimed", true}})
        );
        CHECK(kept.root()["copied"].as_bool());
        CHECK(kept.root()["status"].as_string() == "NO_IMPORTER");
        CHECK(kept.root()["path"].as_string() == "assets://docs/notes.txt");
        const std::string uuid = std::string(kept.root()["uuid"].as_string());
        CHECK(std::filesystem::is_regular_file(copy));
        CHECK(std::filesystem::is_regular_file(copy.string() + ".meta"));
        CHECK(std::filesystem::is_regular_file(incoming / "notes.txt"));
        REQUIRE(editor.context().undo().size() == 1);

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(copy));
        CHECK_FALSE(std::filesystem::exists(copy.string() + ".meta"));
        CHECK(std::filesystem::is_regular_file(incoming / "notes.txt"));
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_regular_file(copy));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["path"].as_string() ==
              "assets://docs/notes.txt");

        // A file an importer reads imports as it would without the argument.
        const std::filesystem::path png = editor_test::write_tiny_png(incoming / "cell.png");
        const core::json::document texture = editor.ok(
          "asset.import",
          core::json::object({{"source", png.generic_string()}, {"keepUnclaimed", true}})
        );
        CHECK(texture.root()["type"].as_string() == "conjure.renderer.texture");
        CHECK(texture.root()["status"].as_string() == "OK");
    }

    TEST_CASE("regression - asset.import of a file already inside the project records nothing to undo") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "textures" / "here.png");
        const usize entries = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", "textures/here.png"}})
        );
        CHECK_FALSE(imported.root()["copied"].as_bool(true));
        CHECK(imported.root()["path"].as_string() == "assets://textures/here.png");
        CHECK(editor.context().revision() == revision + 1);
        CHECK(editor.context().undo().size() == entries);
        CHECK_FALSE(editor.context().undo().can_undo());
        // Importing again (a re-cook) is the same: the user's file never disappears through undo.
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/here.png"}}));
        CHECK(editor.context().undo().size() == entries);
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "textures" / "here.png"));
        // A copied import still records its inverse.
        const std::filesystem::path outside = editor_test::write_tiny_png(
          editor.project_directory() / "incoming" / "far.png"
        );
        const core::json::document copied = editor.ok(
          "asset.import",
          core::json::object({{"source", outside.generic_string()}})
        );
        CHECK(copied.root()["copied"].as_bool());
        CHECK(editor.context().undo().size() == entries + 1);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("entity.bounds - wait for the whole mesh subtree without changing the scene or keeping handles") {
        editor_test::headless_editor editor = {};
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        write_file(editor.project_directory() / "assets/panel.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "panel.gltf"}}));
        const auto mesh = database.find_by_path("assets://panel.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const std::string root = editor.create_entity("Root");
        const std::string left = editor.create_entity("Left", root);
        const std::string right = editor.create_entity("Right", root);
        const auto bare = core::json::object({{"entity", root}});
        const auto wait = core::json::object({{"entity", root}, {"waitForMesh", true}});
        CHECK(editor.ok("entity.bounds", wait) == editor.ok("entity.bounds", bare));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", right}, {"position", core::json::array({4, 0, 0})},
        }));
        // Unbound references isolate the request's holds from those an editor mesh assignment takes.
        renderer::mesh_renderer_component model = {};
        model.mesh = assets::asset_ref<renderer::mesh_asset>(*mesh);
        auto &scene = editor.scene();
        const auto add = [&](const std::string &guid) {
            const auto entity = scene.find_guid(core::uuid::parse(guid).value());
            CONJURE_REQUIRE_OK(scene.world().add<renderer::mesh_renderer_component>(entity, model));
        };
        add(left);
        add(right);
        editor_test::parked_client client(editor);
        const auto immediate = client.dispatch("entity.bounds", bare);
        REQUIRE(immediate.has_value());
        REQUIRE(immediate->ok);
        CHECK_FALSE(immediate->result.root()["fromRenderBounds"].as_bool(true));
        REQUIRE(manager.state_of(*mesh) != assets::asset_state::LOADED);
        const auto revision = editor.context().revision();
        const auto steps = editor.context().undo().size();
        const auto check = [](const core::json::value &bounds) {
            CHECK(bounds["fromRenderBounds"].as_bool());
            CHECK(bounds["min"][0].as_f32(-1.0f) == doctest::Approx(0.0f));
            CHECK(bounds["max"][0].as_f32() == doctest::Approx(5.0f));
            CHECK(bounds["max"][1].as_f32() == doctest::Approx(1.0f));
        };
        SUBCASE("a cold query parks, then a warm one uses the new payload before render sync") {
            testing::log_capture logs = {};
            {
                const asset_frame_scope frame(manager);
                REQUIRE_FALSE(client.dispatch("entity.bounds", wait).has_value());
            }
            const auto reply = client.wait();
            REQUIRE_MESSAGE(reply.ok, reply.errorMessage);
            check(reply.result.root());
            CHECK_FALSE(logs.contains(core::log_level::WARN, "load_blocking"));
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == steps);
            CHECK(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(*mesh)).strongRefs.load() == 0);
            const auto warm = client.dispatch("entity.bounds", wait);
            REQUIRE(warm.has_value());
            REQUIRE(warm->ok);
            check(warm->result.root());
        }
        SUBCASE("a batch answers inside the handler even with a cold mesh") {
            const auto request = core::json::object({{"cmd", "entity.bounds"}, {"args", wait}});
            const auto batch = editor.ok("editor.batch", core::json::object({
              {"commands", core::json::array({request})},
            }));
            check(batch.root()["results"][0]["result"]);
        }
        SUBCASE("a mesh disappears while the query is parked") {
            REQUIRE_FALSE(client.dispatch("entity.bounds", wait).has_value());
            (void) editor.ok("component.remove", core::json::object({{"entity", right}, {"type", "mesh_renderer"}}));
            CHECK(client.wait().errorCode == protocol_error_code::STALE_STATE);
        }
        SUBCASE("cancelling the client drops its temporary hold") {
            REQUIRE_FALSE(client.dispatch("entity.bounds", wait).has_value());
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(*mesh)).strongRefs.load() == 1);
            editor.context().dispatcher().cancel_client(client.client_id());
            editor.pump(1);
            CHECK(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(*mesh)).strongRefs.load() == 0);
        }
        SUBCASE("a Play transition invalidates the edit query") {
            REQUIRE_FALSE(client.dispatch("entity.bounds", wait).has_value());
            (void) editor.ok("play.start");
            CHECK(client.wait().errorCode == protocol_error_code::STALE_STATE);
            (void) editor.ok("play.stop");
        }
        SUBCASE("a bad mesh cannot leave a plausible partial answer") {
            editor.log().allow_errors();   // The asset manager reports the mesh that no source has.
            model.mesh = assets::asset_ref<renderer::mesh_asset>(core::uuid::generate());
            add(root);
            const auto before = editor.context().frame_index();
            const auto reply = editor.send("entity.bounds", wait);
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode != protocol_error_code::TIMEOUT);
            CHECK(editor.context().frame_index() > before); // The cold request parked.
            const auto &failure = CONJURE_REQUIRE_NOT_NULL(manager.last_error(model.mesh.id()));
            CHECK(reply.errorCode == classify_error(failure));
            CHECK(reply.errorMessage == failure.to_string());
            CHECK(editor.log().contains(core::log_level::ERR, model.mesh.id().to_string()));

            const auto terminal = client.dispatch("entity.bounds", wait);
            REQUIRE(terminal.has_value());
            CHECK_FALSE(terminal->ok);
            CHECK(terminal->errorCode == reply.errorCode);
            CHECK(terminal->errorMessage == reply.errorMessage);

            const auto request = core::json::object({{"cmd", "entity.bounds"}, {"args", wait}});
            const auto batch = editor.send("editor.batch", core::json::object({
              {"commands", core::json::array({request})},
            }));
            REQUIRE_FALSE(batch.ok);
            CHECK(batch.errorDetails.root()["failedIndex"].as_i64(-1) == 0);
            CHECK(batch.errorCode == reply.errorCode);
            CHECK(batch.errorMessage == reply.errorMessage);
        }
        SUBCASE("a refused wait still allows the immediate answer at the pending cap") {
            editor.context().dispatcher().set_max_pending_per_client(0);
            CHECK(editor.fail("entity.bounds", wait) == protocol_error_code::BUSY);
            CHECK_FALSE(editor.ok("entity.bounds", bare).root()["fromRenderBounds"].as_bool(true));
        }
    }

    TEST_CASE("regression - code sweep F178 a mesh keeps its second material and that material's texture") {
        editor_test::headless_editor editor = {};
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto folder = editor.project_directory() / "assets";

        // The second primitive uses slot 1. No asset handle for the whole model is kept.
        auto model = core::json::document::parse(TRIANGLE_GLTF);
        CONJURE_REQUIRE_OK(model);
        const auto primitive = core::json::document::from_value(model.value().root()["meshes"][0]["primitives"][0]);
        const auto parts = core::json::array({primitive, primitive});
        REQUIRE(model.value().set_pointer("/meshes/0/primitives", parts));
        write_file(folder / "rack.gltf", model.value().to_string());
        (void) editor.ok("asset.import", core::json::object({{"source", "rack.gltf"}}));
        const auto mesh = database.find_by_path("assets://rack.gltf#mesh/0");
        REQUIRE(mesh.has_value());

        (void) editor_test::write_tiny_png(folder / "fabric.png");
        const auto image = editor.ok("asset.import", core::json::object({{"source", "fabric.png"}}));
        const auto texture = core::uuid::parse(image.root()["uuid"].as_string());
        REQUIRE(texture.has_value());
        const auto created = editor.ok("asset.create_material", core::json::object({
          {"path", "fabric"},
          {"textures", core::json::object({{"albedo", texture->to_string()}})},
        }));
        const auto material = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(material.has_value());
        const std::string entity = editor.create_entity("Rack");
        (void) editor.ok("component.add", core::json::object({
          {"entity", entity},
          {"type", "mesh_renderer"},
          {"value", core::json::object({{"mesh", mesh->to_string()}})},
        }));
        (void) editor.ok("component.set", core::json::object({
          {"entity", entity},
          {"path", "mesh_renderer.materials[1]"},
          {"value", material->to_string()},
        }));
        {
            const auto modelHold = manager.load(*mesh);
            const auto materialHold = manager.load(*material);
            manager.flush();
            REQUIRE(modelHold.state() == assets::asset_state::LOADED);
            REQUIRE(materialHold.state() == assets::asset_state::LOADED);
        }
        // One handle each: the editor's, for what an edit gave to the scene (#390).
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(*mesh)).strongRefs.load() == 1);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(*material)).strongRefs.load() == 1);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(*texture)).strongRefs.load() > 0);
        REQUIRE(manager.state_of(*texture) == assets::asset_state::LOADED);

        (void) editor.ok("asset.unload_unused");
        CHECK(manager.state_of(*mesh) == assets::asset_state::LOADED);
        CHECK(manager.state_of(*material) == assets::asset_state::LOADED);
        CHECK(manager.state_of(*texture) == assets::asset_state::LOADED);

        (void) editor.ok("component.remove", core::json::object({{"entity", entity}, {"type", "mesh_renderer"}}));
        (void) editor.ok("asset.unload_unused");
        CHECK(manager.state_of(*mesh) == assets::asset_state::UNLOADED);
        CHECK(manager.state_of(*material) == assets::asset_state::UNLOADED);
        CHECK(manager.state_of(*texture) == assets::asset_state::UNLOADED);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #382 a script asset field protects a missing texture in a scene or prefab") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets" / "stamp.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "stamp.png"}}));
        const auto texture = database.find_by_path("assets://stamp.png");
        REQUIRE(texture.has_value());

        scripting::script_class_info type = {};
        type.fullName = "Game.Stamp";
        type.hash = scripting::script_name_hash(type.fullName);
        scripting::script_field_info image = {};
        image.name = "image";
        image.hash = scripting::script_name_hash(image.name);
        image.kind = scripting::script_field_kind::ASSET;
        type.fields.push_back(std::move(image));
        auto &classes = runtime.classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();

        (void) editor.ok("scene.save");
        const auto entity = editor.create_entity("Stamp");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", entity},
          {"className", "Game.Stamp"},
          {"fields", core::json::object({{"image", texture->to_string()}})},
        }));
        u64 expected = 1;
        SUBCASE("only an unsaved edit") {
            REQUIRE(editor.context().scene_dirty());
        }
        SUBCASE("a registered prefab and a closed scene") {
            (void) editor.ok("prefab.create", core::json::object({{"entity", entity}, {"path", "stamp"}}));
            (void) editor.ok("scene.save");
            (void) editor.ok("scene.close");
            expected = 2;
        }
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*texture));
        const auto reply = editor.send("asset.delete", core::json::object({{"asset", "stamp.png"}}));
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorDetails.root()["count"].as_u64() == expected);
        CHECK(database.find_by_path("assets://stamp.png") == texture);
    }

    TEST_CASE("regression - code sweep F178 script asset fields and lists remain resident while attached") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto load = [&](std::string_view path) {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / path);
            const auto imported = editor.ok("asset.import", core::json::object({{"source", path}}));
            const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
            REQUIRE(id.has_value());
            const auto held = manager.load(*id);
            manager.flush();
            REQUIRE(held.state() == assets::asset_state::LOADED);
            return *id;
        };
        const auto single = load("banner.png");
        const auto listed = load("alternate.png");
        const auto fallback = load("default.png");
        const auto untyped = load("missing-class.png");
        const auto label = load("text.png");

        scripting::script_class_info type = {};
        type.fullName = "Game.Banner";
        type.hash = scripting::script_name_hash(type.fullName);
        const auto add = [&](std::string_view name, kind fieldKind) {
            scripting::script_field_info field = {};
            field.name = std::string(name);
            field.hash = scripting::script_name_hash(name);
            field.kind = fieldKind;
            type.fields.push_back(std::move(field));
        };
        add("image", kind::ASSET);
        add("alternates", kind::LIST);
        type.fields.back().elementKind = kind::ASSET;
        add("background", kind::ASSET);
        type.fields.back().defaultValue = core::json::init_value(fallback.to_string()).to_document();
        add("label", kind::STRING);
        auto &classes = runtime.classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();

        const std::string entity = editor.create_entity("Banner");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", entity},
          {"className", "Game.Banner"},
          {"fields", core::json::object({
            {"image", single.to_string()},
            {"alternates", core::json::array({"", listed.to_string()})},
            {"label", label.to_string()},
          })},
        }));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", entity},
          {"className", "Game.Unavailable"},
          {"fields", core::json::object({{"images", core::json::array({untyped.to_string()})}})},
        }));

        const std::array referenced = {single, listed, fallback, untyped};
        for (const auto &id : referenced) {
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(id)).strongRefs.load() == 0);
        }
        (void) editor.ok("asset.unload_unused");
        CHECK(manager.state_of(label) == assets::asset_state::UNLOADED);
        for (const auto &id : referenced) {
            CHECK(manager.state_of(id) == assets::asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(manager.find_slot(id)).strongRefs.load() == 0);
        }

        (void) editor.ok("entity.destroy", core::json::object({{"entity", entity}}));
        (void) editor.ok("asset.unload_unused");
        for (const auto &id : referenced) {
            CHECK(manager.state_of(id) == assets::asset_state::UNLOADED);
        }
    }
#endif
#endif

    TEST_CASE("regression - code sweep F178 asset.unload_unused protects live sprite and prefab references") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto loadTexture = [&](std::string_view path) {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / path);
            const auto imported = editor.ok("asset.import", core::json::object({{"source", path}}));
            const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
            REQUIRE(id.has_value());
            const auto held = manager.load(*id);
            manager.flush();
            REQUIRE(held.state() == assets::asset_state::LOADED);
            return held.ref<renderer::texture_asset>();
        };

        // Both are edits made since the scene opened. No scene load batch owns either payload.
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.create_entity("Override", root);
        const auto guid = core::uuid::parse(root);
        REQUIRE(guid.has_value());
        const ecs::entity entity = editor.scene().find_guid(*guid);
        const auto *instance = editor.context().world().get<const scene::prefab_instance>(entity);
        const auto prefab = CONJURE_REQUIRE_NOT_NULL(instance).prefab;

        const auto visible = loadTexture("textures/visible.png");
        const std::string parent = editor.create_entity("Scenery");
        const std::string child = editor.create_entity("Sprite", parent);
        (void) editor.ok("component.add", core::json::object({
          {"entity", child},
          {"type", "sprite"},
          {"value", core::json::object({{"texture", visible.id().to_string()}})},
        }));
        (void) editor.ok("scene.save");
        const auto unused = loadTexture("textures/unused.png");
        const auto pinned = loadTexture("textures/pinned.png");
        const auto held = manager.make_handle(loadTexture("textures/held.png").id());
        manager.pin(pinned.id(), true);
        const auto *spriteBefore = visible.get();
        const auto *prefabBefore = prefab.get();
        REQUIRE(spriteBefore != nullptr);
        REQUIRE(prefabBefore != nullptr);
        // One handle each: the editor's, for what an edit gave to the scene (#390).
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(visible.slot()).strongRefs.load() == 1);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(prefab.slot()).strongRefs.load() == 1);
        REQUIRE(unused.get() != nullptr);
        REQUIRE_FALSE(editor.context().scene_dirty());
        const auto revision = editor.context().undo().revision();
        const u32 loaded = manager.stats().loaded;

        const auto result = editor.ok("asset.unload_unused");
        CHECK(result.root()["unloaded"].as_u64() == loaded - manager.stats().loaded);
        CHECK(unused.state() == assets::asset_state::UNLOADED);
        CHECK(pinned.get() != nullptr);
        CHECK(held.state() == assets::asset_state::LOADED);
        CHECK(visible.get() == spriteBefore);
        CHECK(prefab.get() == prefabBefore);
        CHECK(CONJURE_REQUIRE_NOT_NULL(visible.slot()).strongRefs.load() == 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(prefab.slot()).strongRefs.load() == 1);
        CHECK(editor.context().undo().revision() == revision);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.ok("asset.unload_unused").root()["unloaded"].as_i64(-1) == 0);

        manager.pin(pinned.id(), false);
        CHECK(editor.ok("asset.unload_unused").root()["unloaded"].as_i64() == 1);
        CHECK(pinned.state() == assets::asset_state::UNLOADED);
        CHECK(visible.get() == spriteBefore);
        CHECK(prefab.get() == prefabBefore);
        const auto reverted = editor.ok("prefab.revert", core::json::object({{"entity", root}}));
        CHECK(reverted.root()["overrides"].as_i64() == 1);
        CHECK(member_guids(editor, root).empty());

        // A copied asset_ref is not an owner once the last scene reference goes away.
        (void) editor.ok("entity.destroy", core::json::object({{"entity", root}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", parent}}));
        (void) editor.ok("asset.unload_unused");
        CHECK(visible.state() == assets::asset_state::UNLOADED);
        CHECK(prefab.state() == assets::asset_state::UNLOADED);
        CHECK(held.state() == assets::asset_state::LOADED);
    }

    TEST_CASE("regression - code sweep F178 asset.unload_unused refuses Play, paused Play, imports and batches") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        (void) editor.ok("play.start");
        CHECK(editor.fail("asset.unload_unused") == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.pause");
        CHECK(editor.fail("asset.unload_unused") == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.stop");

        // A dropped folder keeps the hold open between files, even when no importer is on the stack.
        database.hold_snapshot();
        const auto refused = editor.send("asset.unload_unused");
        CONJURE_REQUIRE_OK(database.release_snapshot());
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::BUSY);
        const auto request = core::json::object({{"cmd", "asset.unload_unused"}});
        const auto batch = core::json::object({{"commands", core::json::array({request})}});
        CHECK(editor.fail("editor.batch", batch) == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("asset.unload_unused");
    }

    TEST_CASE("regression - code sweep F178 asset.unload_unused needs a project but can run without a scene") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        SUBCASE("no project") {
            options.withProject = false;
            editor_test::headless_editor editor(options);
            CHECK(editor.fail("asset.unload_unused") == protocol_error_code::PROJECT_NOT_OPEN);
        }
        SUBCASE("project with no scene open") {
            editor_test::headless_editor editor(options);
            (void) editor.ok("asset.unload_unused");
            CHECK_FALSE(editor.context().has_scene());
        }
    }

    TEST_CASE("asset.list - lists imported assets and filters by path and type") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "a.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "a.png"}}));
        (void) editor.ok("scene.save");
        const core::json::document all = editor.ok("asset.list");
        CHECK(all.root()["count"].as_i64() >= 2);
        const core::json::document textures = editor.ok(
          "asset.list",
          core::json::object({{"type", "conjure.renderer.texture"}})
        );
        REQUIRE(textures.root()["count"].as_i64() == 1);
        CHECK(textures.root()["assets"][0]["path"].as_string() == "assets://a.png");
        const core::json::document filtered = editor.ok("asset.list", core::json::object({{"filter", "scenes/"}}));
        CHECK(filtered.root()["count"].as_i64() == 1);
    }

    TEST_CASE("regression - #379 history never searches the mount for missing assets") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &files = context.filesystem();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        (void) editor_test::write_tiny_png(editor.project_directory() / "incoming.png");
        undo_entry drop = {};
        drop.independent = true;
        drop.clientId = editor.client_id();
        std::array<core::uuid, 8> ids = {};
        auto names = core::json::document::array();
        for (usize index = 0; index < ids.size(); ++index) {
            CAPTURE(index);
            const auto name = std::format("tile{}.png", index);
            const auto args = core::json::object({{"source", "incoming.png"}, {"destination", name}});
            CONJURE_REQUIRE_OK(context.dispatcher().run_step({"asset.import", args}, drop));
            const auto id = database.find_by_path("assets://" + name);
            REQUIRE(id.has_value());
            ids[index] = *id;
            names.push_back(name);
        }
        context.undo().push(std::move(drop));

        bool redo = false;
        bool moved = false;
        SUBCASE("undo an independent drop after the files were deleted outside") {
            redo = false;
        }
        SUBCASE("undo leaves a moved pair for the next scan") {
            moved = true;
        }
        SUBCASE("redo a grouped delete after the restored files were deleted outside") {
            (void) editor.ok("asset.delete", core::json::object({{"assets", names}}));
            (void) editor.ok("history.undo");
            redo = true;
        }

        // Leave the database at the old paths until the next watcher scan.
        const auto bytes = files.read_file("assets://tile0.png");
        const auto settings = files.read_file("assets://tile0.png.meta");
        CONJURE_REQUIRE_OK(bytes);
        CONJURE_REQUIRE_OK(settings);
        for (usize index = 0; index < ids.size(); ++index) {
            CAPTURE(index);
            const auto path = database.asset_path_of(ids[index]);
            REQUIRE(path.has_value());
            if (moved && index == 0) {
                CONJURE_REQUIRE_OK(files.rename(*path, "assets://kept.png"));
                CONJURE_REQUIRE_OK(files.rename(*path + ".meta", "assets://kept.png.meta"));
            } else {
                CONJURE_REQUIRE_OK(files.remove(*path));
                CONJURE_REQUIRE_OK(files.remove(*path + ".meta"));
            }
        }

        usize mountWalks = 0;
        const sidecar_lookup lookup(context, false, &mountWalks);
        CHECK(editor.ok(redo ? "history.redo" : "history.undo").root()["applied"].as_u64() == 1);
        CHECK(mountWalks == 0);
        for (const auto &id : ids) {
            CHECK_FALSE(database.contains(id));
        }
        if (moved) {
            CONJURE_REQUIRE_OK(database.scan());
            CHECK(database.find_by_path("assets://kept.png") == ids[0]);
            const auto kept = files.read_file("assets://kept.png");
            const auto sidecar = files.read_file("assets://kept.png.meta");
            CONJURE_REQUIRE_OK(kept);
            CONJURE_REQUIRE_OK(sidecar);
            CHECK(kept.value() == bytes.value());
            CHECK(sidecar.value() == settings.value());
        }
    }

    TEST_CASE("regression - F191 a scene saved under another spelling keeps its real file and uuid") {
        editor_test::headless_editor editor = {};
        core::vfs::file_system &files = editor.context().filesystem();
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        (void) editor.create_entity("First");
        (void) editor.ok("scene.save");
        const auto original = database.find_by_path(TEST_SCENE);
        REQUIRE(original.has_value());
        constexpr std::string_view OTHER = "assets://Scenes/TEST.scene.json";
        const bool sameFile = files.exists(OTHER);
        const std::string_view expected = sameFile ? TEST_SCENE : OTHER;
        (void) editor.create_entity("Second");
        const testing::log_capture logs = {};
        const auto saved = editor.ok("scene.save_as", core::json::object({{"path", OTHER}}));
        CHECK(saved.root()["path"].as_string() == expected);
        CHECK(editor.context().scene_path() == expected);
        CHECK(editor.ok("scene.save").root()["path"].as_string() == expected);
        const auto lines = logs.messages(core::log_level::WARN);
        const auto correction = [](const std::string &line) {
            return line.find("Scenes/TEST.scene.json") != std::string::npos &&
              line.find(TEST_SCENE) != std::string::npos;
        };
        CHECK(std::count_if(lines.begin(), lines.end(), correction) == (sameFile ? 1 : 0));

        // An existence check on the old name would miss a case-only rename. Rebuild from the directory entries.
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(database.find_by_path(TEST_SCENE) == original);
        const auto other = database.find_by_path(OTHER);
        CHECK(other.has_value() == !sameFile);
        CHECK(other != original);
        (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}}));
        CHECK(editor.scene().world().entity_count() == (sameFile ? 2u : 1u));
        (void) editor.ok("scene.open", core::json::object({{"path", OTHER}}));
        CHECK(editor.scene().world().entity_count() == 2);
        // A plain Save after opening by the alternate spelling must make the same decision.
        CHECK(editor.ok("scene.save").root()["path"].as_string() == expected);
        CHECK(editor.context().scene_path() == expected);
    }

    TEST_CASE("regression - F191 copy-in resolves the destination before checking overwrite or recording history") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets" / "materials" / "stone.cmat";
        constexpr std::string_view FIRST = R"({"name":"stone","metallicFactor":0.25})";
        constexpr std::string_view SECOND = R"({"name":"stone","metallicFactor":0.75})";
        write_file(file, FIRST);
        constexpr std::string_view PATH = "assets://materials/stone.cmat";
        constexpr std::string_view OTHER = "assets://Materials/STONE.cmat";
        const auto original = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto incoming = editor.project_directory() / "incoming" / "stone.cmat";
        write_file(incoming, SECOND);
        core::vfs::file_system &files = editor.context().filesystem();
        const bool sameFile = files.exists(OTHER);
        if (sameFile) {
            const auto refused = editor.send(
              "asset.import",
              core::json::object({{"source", incoming.generic_string()}, {"destination", OTHER}})
            );
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage.find(PATH) != std::string::npos);
            CHECK(editor_test::read_text_file(file) == FIRST);
        }
        const auto copy = editor.ok("asset.import", core::json::object({
          {"source", incoming.generic_string()},
          {"destination", OTHER},
          {"overwrite", true},
        }));
        CHECK(copy.root()["path"].as_string() == (sameFile ? PATH : OTHER));
        CHECK(copy.root()["replaced"].as_bool() == sameFile);
        CHECK((copy.root()["uuid"].as_string() == original.root()["uuid"].as_string()) == sameFile);
        CHECK(editor_test::read_text_file(file) == (sameFile ? SECOND : FIRST));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == FIRST);
        CHECK(files.exists(OTHER) == sameFile);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == (sameFile ? SECOND : FIRST));
        const auto restored = files.read_text_file(OTHER);
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == SECOND);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", PATH}})).root()["uuid"].as_string() ==
          original.root()["uuid"].as_string());
    }

    TEST_CASE("regression - F191 asset creation uses the spelling of existing folders and refuses aliases") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "Props"}}));
        core::vfs::file_system &files = editor.context().filesystem();
        const bool sameFolder = files.exists("assets://props");
        const std::string parent = sameFolder ? "assets://Props/" : "assets://props/";
        const auto folder = editor.ok("asset.create_folder", core::json::object({{"path", "props/Art"}}));
        CHECK(folder.root()["path"].as_string() == parent + "Art");
        const auto material = editor.ok("asset.create_material", core::json::object({{"path", "props/Mat"}}));
        CHECK(material.root()["path"].as_string() == parent + "Mat.cmat");
        const std::string root = editor.create_entity("One");
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "props/Unit"}}));
        CHECK(prefab.root()["path"].as_string() == parent + "Unit.prefab.json");
        const std::string another = editor.create_entity("Two");
        const auto before = editor_test::capture_snapshot(editor);
        const auto secondFolder = editor.send("asset.create_folder", core::json::object({{"path", "props/art"}}));
        const auto secondMaterial = editor.send(
          "asset.create_material",
          core::json::object({{"path", sameFolder ? "props/mat.CMAT" : "props/mat"}})
        );
        const auto secondPrefab = editor.send(
          "prefab.create",
          core::json::object({{"entity", another}, {"path", sameFolder ? "props/unit.PREFAB.JSON" : "props/unit"}})
        );
        if (sameFolder) {
            const auto refused = [](const protocol_response &response, const std::string &name) {
                CHECK_FALSE(response.ok);
                CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
                CHECK(response.errorMessage.find(name) != std::string::npos);
            };
            refused(secondFolder, parent + "Art");
            refused(secondMaterial, parent + "Mat.cmat");
            refused(secondPrefab, parent + "Unit.prefab.json");
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            return;
        }
        REQUIRE(secondFolder.ok);
        REQUIRE(secondMaterial.ok);
        REQUIRE(secondPrefab.ok);
        CHECK(secondMaterial.result.root()["uuid"].as_string() != material.root()["uuid"].as_string());
        CHECK(secondPrefab.result.root()["uuid"].as_string() != prefab.root()["uuid"].as_string());
        CHECK(files.exists("assets://props/Mat.cmat"));
        CHECK(files.exists("assets://props/Unit.prefab.json"));
    }

    TEST_CASE("regression - F191 prefab.create leaves an unregistered file alone even before the next scan") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("One");
        const auto file = editor.project_directory() / "assets" / "pending.prefab.json";
        const auto meta = file.parent_path() / "pending.prefab.json.meta";
        bool source = false;
        SUBCASE("source") {
            source = true;
            write_file(file, "external work");
        }
        SUBCASE("sidecar only") {
            write_file(meta, "external work");
        }
        const auto response = editor.send(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "pending"}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(source ? file : meta) == "external work");
        CHECK_FALSE(std::filesystem::exists(source ? meta : file));
    }

    TEST_CASE("asset.create_material - only omitted factors take the editor preset, also after Redo") {
        editor_test::headless_editor editor = {};
        core::json::document args = {};
        f32 metal = 0.0f;
        f32 roughness = 0.5f;
        f32 greenAndBlue = 1.0f;
        SUBCASE("path alone") {
            args = core::json::object({{"path", "paint"}});
        }
        SUBCASE("a colour alone makes red paint") {
            args = core::json::object({{"path", "paint"}, {"baseColor", core::json::array({1, 0, 0})}});
            greenAndBlue = 0.0f;
        }
        SUBCASE("metal alone") {
            args = core::json::object({{"path", "paint"}, {"metallic", 0.75f}});
            metal = 0.75f;
        }
        SUBCASE("roughness alone") {
            args = core::json::object({{"path", "paint"}, {"roughness", 0.25f}});
            roughness = 0.25f;
        }
        SUBCASE("both factors supplied") {
            args = core::json::object({{"path", "paint"}, {"metallic", 1.0f}, {"roughness", 0.0f}});
            metal = 1.0f;
            roughness = 0.0f;
        }
        const auto created = editor.ok("asset.create_material", std::move(args));
        const auto file = editor.project_directory() / "assets" / "paint.cmat";
        const std::string bytes = editor_test::read_text_file(file);
        const auto parsed = core::json::document::parse(bytes);
        CONJURE_REQUIRE_OK(parsed);
        const auto root = parsed.value().root();
        CHECK(root["metallicFactor"].as_f32(-1.0f) == metal);
        CHECK(root["roughnessFactor"].as_f32(-1.0f) == roughness);
        CHECK(root["baseColourFactor"][0].as_f32(-1.0f) == 1.0f);
        CHECK(root["baseColourFactor"][1].as_f32(-1.0f) == greenAndBlue);
        CHECK(root["baseColourFactor"][2].as_f32(-1.0f) == greenAndBlue);
        CHECK(root["baseColourFactor"][3].as_f32(-1.0f) == 1.0f);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == bytes);
        const auto info = editor.ok("asset.info", core::json::object({{"asset", "paint.cmat"}}));
        CHECK(info.root()["uuid"].as_string() == created.root()["uuid"].as_string());
    }

    TEST_CASE("asset.create_material and asset.set - advertise both colour names and share one material factor") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets" / "paint.cmat";
        const auto red = core::json::array({1, 0, 0});
        const auto green = core::json::array({0, 1, 0, 1});
        const auto names = core::json::array({"baseColor", "baseColourFactor"});
        CHECK(editor.fail("asset.create_material", core::json::object({
          {"path", "paint"}, {"baseColor", red}, {"baseColourFactor", green},
        })) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(file));
        const auto made = editor.ok("asset.create_material", core::json::object({
          {"path", "paint"}, {"baseColourFactor", red},
        }));
        CHECK(made.root()["baseColorNames"] == names.root());
        const auto before = editor_test::read_text_file(file);
        const auto source = core::json::document::parse(before);
        CONJURE_REQUIRE_OK(source);
        CHECK(source->root()["baseColourFactor"][1].as_f32(-1.0f) == 0.0f);
        CHECK(source->root()["baseColourFactor"][3].as_f32() == 1.0f);
        const auto edit = editor.ok("asset.set", core::json::object({
          {"asset", made.root()["uuid"]}, {"path", "baseColor"}, {"value", green},
        }));
        CHECK(edit.root()["baseColorNames"] == names.root());
        CHECK(edit.root()["path"].as_string() == "baseColor");
        CHECK(edit.root()["previous"] == source->root()["baseColourFactor"]);
        const auto index = editor.ok("asset.set", core::json::object({
          {"asset", made.root()["uuid"]}, {"path", "baseColor[1]"}, {"value", 0.5},
        }));
        CHECK(index.root()["previous"].as_f32() == 1.0f);
        const auto after = editor_test::read_text_file(file);
        const auto updated = core::json::document::parse(after);
        CONJURE_REQUIRE_OK(updated);
        CHECK_FALSE(updated->root().contains("baseColor"));
        CHECK(updated->root()["baseColourFactor"][1].as_f32() == 0.5f);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        (void) editor.ok("history.redo");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == after);
    }

    TEST_CASE("asset.set - an existing literal baseColor is still its own JSON member") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets" / "paint.cmat";
        write_file(file, R"({"baseColor":"red","baseColourFactor":[1,0,0,1]})");
        const auto asset = editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        const auto edit = editor.ok("asset.set", core::json::object({
          {"asset", asset.root()["uuid"]}, {"path", "baseColor"}, {"value", "blue"},
        }));
        CHECK(edit.root()["previous"].as_string() == "red");
        const auto updated = core::json::document::parse(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(updated);
        CHECK(updated->root()["baseColor"].as_string() == "blue");
        CHECK(updated->root()["baseColourFactor"][0].as_f32() == 1.0f);
    }

    TEST_CASE("asset.create_material / asset.set - a material is written, edited by path and undone") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok(
          "asset.create_material",
          core::json::object({
            {"path", "materials/cell"},
            {"baseColor", core::json::array({0.2f, 0.4f, 0.6f, 1.0f})},
            {"metallic", 0.0f},
            {"roughness", 0.5f},
          })
        );
        const std::string uuid = std::string(created.root()["uuid"].as_string());
        CHECK(created.root()["path"].as_string() == "assets://materials/cell.cmat");
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "materials" / "cell.cmat"));
        const std::string before = editor_test::read_text_file(
          editor.project_directory() / "assets" / "materials" / "cell.cmat"
        );
        const core::json::document materialJson = core::json::document::parse(before).value();
        REQUIRE(materialJson.root().is_object());
        // Pick the first numeric member of the material document as the edit target: the format belongs to
        // the renderer, the command only needs a path that exists.
        std::string key = "";
        for (const core::json::member entry : materialJson.root().members()) {
            if (entry.item.is_number()) {
                key = std::string(entry.key);
                break;
            }
        }
        REQUIRE_FALSE(key.empty());
        const core::json::document set = editor.ok(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", key}, {"value", 0.25}})
        );
        CHECK(set.root()["previous"].is_number());
        const std::string after = editor_test::read_text_file(
          editor.project_directory() / "assets" / "materials" / "cell.cmat"
        );
        CHECK(core::json::document::parse(after).value().root()[key].as_f64() == doctest::Approx(0.25));
        (void) editor.ok("history.undo");
        CHECK(
          core::json::document::parse(
            editor_test::read_text_file(editor.project_directory() / "assets" / "materials" / "cell.cmat")
          ).value() == materialJson
        );
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "materials" / "cell.cmat"));
        (void) editor.ok("history.redo");
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["uuid"].as_string() == uuid);
        CHECK(editor.fail(
          "asset.create_material",
          core::json::object({{"path", "materials/cell"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", "no.such.member"}, {"value", 1}})
        ) == protocol_error_code::PATH_NOT_FOUND);
    }

    TEST_CASE("asset.delete_folder - an external assets root never moves a namesake inside the project") {
        const testing::temp_directory temp("external_assets");
        const auto project = temp.path() / "project";
        const auto shared = temp.path() / "shared";
        write_file(project / "tools/private.txt", "not an asset");
        write_file(shared / "tools/file.txt", "outside");
        write_file(
          project / "project.cnjr",
          R"({"schema_version":1,"name":"External","assets_root":"../shared"})"
        );
        {
            editor_test::headless_editor editor = {};
            editor.trust_project(project);
            const auto where = core::json::object({{"path", project.generic_string()}, {"discard", true}});
            (void) editor.ok("project.open", where);
            editor.pump(2);
            REQUIRE(editor.ok("project.info").root()["name"].as_string() == "External");
            const auto preview = editor.ok(
              "asset.delete_folder", core::json::object({{"path", "tools"}, {"dryRun", true}})
            );
            REQUIRE(preview.root()["permanent"].as_bool());
            CHECK(preview.root()["reason"].as_string() ==
              "The assets folder is outside the project, so Undo can't keep this folder.");
            const auto args = core::json::object({{"path", "tools"}, {"expected", preview.root()["expected"]}});
            CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::UNDO_TOO_LARGE);
            CHECK(editor_test::read_text_file(shared / "tools/file.txt") == "outside");
            CHECK(editor_test::read_text_file(project / "tools/private.txt") == "not an asset");
            protocol_request allowed = {};
            allowed.id = make_id(1);
            allowed.command = "asset.delete_folder";
            allowed.args = args;
            allowed.clientId = editor.client_id();
            allowed.allowUnrecorded = true;
            const auto answer = editor.context().dispatcher().dispatch(allowed);
            REQUIRE(answer.has_value());
            REQUIRE(answer->ok);
            CHECK(answer->result.root()["unrecorded"].as_bool());
            CHECK_FALSE(std::filesystem::exists(shared / "tools"));
            CHECK_FALSE(std::filesystem::exists(project / ".conjure/undo"));
        }
        CHECK(editor_test::read_text_file(project / "tools/private.txt") == "not an asset");
    }

    TEST_CASE("asset.delete_folder - preview and one history step include loose files, sidecars and empty folders") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto folder = editor.project_directory() / "assets/box";
        const auto file = editor_test::write_tiny_png(folder / "nested/a.png");
        const auto installed = editor.ok("asset.import", core::json::object({{"source", "box/nested/a.png"}}));
        const auto id = database.find_by_path("assets://box/nested/a.png");
        REQUIRE(id.has_value());
        CHECK(installed.root()["uuid"].as_string() == id->to_string());
        const auto metadata = editor_test::read_text_file(folder / "nested/a.png.meta");
        write_file(folder / ".hidden", "hidden");
        write_file(folder / "loose.bin", "not imported");
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(folder / "empty", error));
        const auto before = context.revision();
        const auto count = context.undo().size();
        const auto revision = database.revision();
        auto args = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", args);
        CHECK(preview.root()["fileCount"].as_u64() == 3);
        CHECK(preview.root()["fileCountWithMeta"].as_u64() == 4);
        CHECK(preview.root()["bytes"].as_u64() > metadata.size());
        CHECK(preview.root()["usedCount"].as_u64(9) == 0);
        CHECK_FALSE(preview.root()["permanent"].as_bool(true));
        CHECK(preview.root()["assets"][0]["uuid"].as_string() == id->to_string());
        REQUIRE_FALSE(preview.root()["expected"].as_string().empty());
        CHECK(context.revision() == before);
        CHECK(database.revision() == revision);
        CHECK(context.undo().size() == count);
        CHECK(std::filesystem::exists(file));
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        const auto result = editor.ok("asset.delete_folder", args);
        CHECK(result.root()["folder"].as_bool());
        CHECK(result.root()["path"].as_string() == "assets://box");
        CHECK(result.root()["count"].as_u64() == 1);
        CHECK_FALSE(std::filesystem::exists(folder));
        CHECK_FALSE(database.contains(*id));
        CHECK(context.undo().size() == count + 1);
        CHECK(context.undo().entries().back()->diskBytes == preview.root()["bytes"].as_u64());
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_directory(folder / "empty"));
        CHECK(editor_test::read_text_file(folder / ".hidden") == "hidden");
        CHECK(editor_test::read_text_file(folder / "loose.bin") == "not imported");
        CHECK_FALSE(std::filesystem::exists(folder / "loose.bin.meta"));
        CHECK(editor_test::read_text_file(folder / "nested/a.png.meta") == metadata);
        CHECK(database.find_by_path("assets://box/nested/a.png") == id);
        CHECK_FALSE(database.is_stale(*id));
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(folder));
        CHECK_FALSE(database.contains(*id));
    }

    TEST_CASE("asset.delete_folder - watcher records give way only after their source goes") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto assetsFolder = editor.project_directory() / "assets";
        const auto box = assetsFolder / "box";
        const auto file = editor_test::write_tiny_png(box / "a.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "box/a.png"}}));
        const auto saved = database.find_by_path("assets://box/a.png");
        REQUIRE(saved.has_value());
        const auto metadata = editor_test::read_text_file(box / "a.png.meta");
        write_file(box / "only-in-undo", "kept");
        (void) editor.ok("asset.delete_folder", core::json::object({{"path", "box"}}));

        bool same = false;
        bool elsewhere = false;
        SUBCASE("a new file at the old place") {}
        SUBCASE("the old metadata at the old place") {
            same = true;
        }
        SUBCASE("the old metadata at a different place") {
            same = true;
            elsewhere = true;
        }
        const auto other = elsewhere ? assetsFolder / "backup" : box;
        const auto occupant = editor_test::write_tiny_png(other / "a.png");
        if (same) {
            write_file(other / "a.png.meta", metadata);
        }
        const std::string path = elsewhere ? "assets://backup/a.png" : "assets://box/a.png";
        const auto added = database.add_file(path);
        CONJURE_REQUIRE_OK(added);
        CHECK((added.value() == *saved) == same);
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        CHECK(logs.contains(core::log_level::WARN, "Free the path, then Redo, then Undo"));
        if (elsewhere) {
            CHECK(logs.contains(core::log_level::WARN, path));
        }
        CHECK_FALSE(std::filesystem::exists(box / "only-in-undo"));
        CHECK(std::filesystem::is_regular_file(occupant));
        REQUIRE(std::filesystem::remove(occupant));
        REQUIRE(std::filesystem::remove(other / "a.png.meta"));
        REQUIRE(std::filesystem::remove(other));
        CONJURE_REQUIRE_OK(database.mark_source_missing(added.value()));
        (void) editor.ok("history.redo");
        CHECK(database.contains(added.value()));
        (void) editor.ok("history.undo");
        CHECK(database.find_by_path("assets://box/a.png") == saved);
        const auto restored = database.find(*saved);
        REQUIRE(restored.has_value());
        CHECK(restored->status != assets::asset_record_status::MISSING_SOURCE);
        CHECK(editor_test::read_text_file(file.parent_path() / "a.png.meta") == metadata);
        CHECK(editor_test::read_text_file(box / "only-in-undo") == "kept");
        if (!same) {
            CHECK_FALSE(database.contains(added.value()));
        }
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(box));
        CHECK_FALSE(database.contains(*saved));
    }

    TEST_CASE("asset.delete_folder - repeated Undo waits for a free path and can rebuild real parents") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "earlier"}}));
        const auto earlier = editor.project_directory() / "assets/earlier";
        const auto parent = editor.project_directory() / "assets/box";
        const auto folder = parent / "inner";
        write_file(folder / "plain", "saved");
        (void) editor.ok("asset.delete_folder", core::json::object({{"path", "box/inner"}}));
        const auto &history = editor.context().undo();
        const auto after = history.cursor();
        SUBCASE("a new occupant") {
            write_file(folder, "outside");
            (void) editor.ok("history.undo");
            CHECK(history.cursor() + 1 == after);
            CHECK(editor_test::read_text_file(folder) == "outside");
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(earlier));
            CHECK(history.cursor() + 2 == after);
            REQUIRE(std::filesystem::remove(folder));
            (void) editor.ok("history.redo");
            CHECK(std::filesystem::is_directory(earlier));
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(folder));
        }
        SUBCASE("a missing parent") {
            REQUIRE(std::filesystem::remove(parent));
        }
        SUBCASE("a redirected parent") {
            const testing::temp_directory outside("folder_outside");
            REQUIRE(std::filesystem::remove(parent));
            const auto made = testing::link_folder(outside.path(), parent);
            REQUIRE_MESSAGE(made.empty(), made);
            CHECK_FALSE(editor.send("history.undo").ok);
            CHECK_FALSE(std::filesystem::exists(outside.file("inner")));
            CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(parent));
        }
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(folder / "plain") == "saved");
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(folder));
    }

    TEST_CASE("asset.delete_folder - a changed listing cancels confirmation and an occupied undo stays retryable") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/box";
        write_file(folder / "plain", "before");
        const auto dry = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", dry);
        auto args = core::json::object({
          {"path", "box"}, {"force", true}, {"expected", preview.root()["expected"]}
        });
        write_file(folder / "plain", "changed length");
        CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::STALE_STATE);
        CHECK(editor_test::read_text_file(folder / "plain") == "changed length");
        (void) editor.ok("asset.delete_folder", core::json::object({{"path", "box"}}));
        const auto &history = editor.context().undo();
        const auto after = history.cursor();
        write_file(folder, "occupied");
        (void) editor.ok("history.undo");
        CHECK(history.cursor() + 1 == after);
        CHECK(editor_test::read_text_file(folder) == "occupied");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(folder, error));
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(folder));
        (void) editor.ok("history.undo");
        const auto undone = history.cursor();
        write_file(folder / "plain", "outside edit");
        CHECK_FALSE(editor.send("history.redo").ok);
        CHECK(history.cursor() == undone);
        CHECK(editor_test::read_text_file(folder / "plain") == "outside edit");
    }

    TEST_CASE("asset.delete_folder - confirmation checks each file date but ignores a directory date") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/box";
        const auto path = folder / "plain";
        write_file(path, "same size");
        auto args = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", args);
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        const auto original = std::filesystem::last_write_time(path);
        std::filesystem::last_write_time(path, original - std::chrono::seconds(10));
        CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::STALE_STATE);
        REQUIRE(editor_test::read_text_file(path) == "same size");
        std::filesystem::last_write_time(path, original);
        std::filesystem::last_write_time(folder, original - std::chrono::seconds(20));
        (void) editor.ok("asset.delete_folder", args);
        CHECK_FALSE(std::filesystem::exists(folder));
    }

    TEST_CASE("asset.delete_folder - two Undos and Redos after an earlier step in the folder") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/box";
        const auto args = core::json::object({{"path", "box"}});
        std::filesystem::path original = {};
        std::string contents = "";
        std::string changed = "";
        SUBCASE("file deletion") {
            original = editor_test::write_tiny_png(folder / "a.png");
            contents = editor_test::read_text_file(original);
            (void) editor.ok("asset.import", core::json::object({{"source", "box/a.png"}}));
            write_file(folder / "other", "kept");
            (void) editor.ok("asset.delete", core::json::object({{"asset", "box/a.png"}}));
        }
        SUBCASE("import settings") {
            original = import_triangle_with_settings(editor, "box/mesh.gltf");
            contents = editor_test::read_text_file(original);
            (void) editor.ok("asset.import", core::json::object({
              {"source", "box/mesh.gltf"}, {"options", core::json::object({{"weld_distance", 0.02}})}
            }));
            changed = editor_test::read_text_file(original);
            REQUIRE(changed != contents);
        }
        SUBCASE("folder creation") {
            (void) editor.ok("asset.create_folder", args);
        }
        (void) editor.ok("asset.delete_folder", args);
        CHECK_FALSE(std::filesystem::exists(folder));
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::is_directory(folder));
        (void) editor.ok("history.undo");
        if (original.empty()) {
            CHECK_FALSE(std::filesystem::exists(folder));
        } else {
            CHECK(editor_test::read_text_file(original) == contents);
        }
        (void) editor.ok("history.redo");
        REQUIRE(std::filesystem::is_directory(folder));
        if (!changed.empty()) {
            CHECK(editor_test::read_text_file(original) == changed);
        } else if (!original.empty()) {
            CHECK_FALSE(std::filesystem::exists(original));
        }
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(folder));
    }

    TEST_CASE("asset.delete_folder - a loose tree uses one step and only file list changes block redo") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/box";
        constexpr usize COUNT = 2000;
        for (usize index = 0; index < COUNT; ++index) {
            write_file(folder / std::to_string(index), "a");
        }
        const auto &history = editor.context().undo();
        const auto before = history.size();
        const auto deleted = editor.ok("asset.delete_folder", core::json::object({{"path", "box"}}));
        CHECK(deleted.root()["fileCount"].as_u64() == COUNT);
        CHECK(deleted.root()["bytes"].as_u64() == COUNT);
        CHECK(history.size() == before + 1);
        (void) editor.ok("history.undo");
        const auto file = folder / "1999";
        REQUIRE(editor_test::read_text_file(file) == "a");
        const auto original = std::filesystem::last_write_time(file);
        SUBCASE("a changed size") {
            write_file(file, "longer");
            CHECK_FALSE(editor.send("history.redo").ok);
            CHECK(editor_test::read_text_file(file) == "longer");
        }
        SUBCASE("an added file") {
            write_file(folder / "extra", "added");
            CHECK_FALSE(editor.send("history.redo").ok);
            CHECK(editor_test::read_text_file(folder / "extra") == "added");
        }
        SUBCASE("a missing file") {
            REQUIRE(std::filesystem::remove(file));
            CHECK_FALSE(editor.send("history.redo").ok);
            CHECK(std::filesystem::exists(folder / "0"));
        }
        SUBCASE("only the date changed") {
            std::filesystem::last_write_time(file, original - std::chrono::seconds(10));
            const auto changed = std::filesystem::last_write_time(file);
            REQUIRE(changed != original);
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(folder));
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == "a");
            CHECK(std::filesystem::last_write_time(file) == changed);
            std::filesystem::last_write_time(file, original);
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(folder));
        }
    }

    TEST_CASE("asset.delete_folder - the opened assets root may differ in case but children must match") {
        const testing::temp_directory temp("asset_case");
        const auto project = temp.path();
        write_file(project / "assets/Props/file.txt", "keep");
        const bool insensitive = std::filesystem::is_directory(project / "ASSETS");
        const auto name = insensitive ? "ASSETS" : "assets";
        write_file(project / "project.cnjr", std::format(
          R"({{"schema_version":1,"name":"Spelling","assets_root":"{}"}})", name
        ));
        editor_test::headless_editor editor = {};
        editor.trust_project(project);
        const auto where = core::json::object({{"path", project.generic_string()}, {"discard", true}});
        (void) editor.ok("project.open", where);
        editor.pump(2);
        REQUIRE(editor.ok("project.info").root()["name"].as_string() == "Spelling");
        const auto alias = core::json::object({{"path", "props"}});
        CHECK_FALSE(editor.send("asset.delete_folder", alias).ok);
        const auto path = core::json::object({{"path", "Props"}});
        (void) editor.ok("asset.delete_folder", path);
        CHECK_FALSE(std::filesystem::exists(project / "assets/Props"));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(project / "assets/Props/file.txt") == "keep");
    }

    TEST_CASE("asset.delete_folder - a trailing slash identifies the same folder") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/box";
        write_file(folder / "plain", "saved");
        const auto dry = core::json::object({{"path", "box/"}, {"dryRun", true}});
        const auto answer = editor.ok("asset.delete_folder", dry);
        const auto args = core::json::object({{"path", "assets://box/"}, {"expected", answer.root()["expected"]}});
        (void) editor.ok("asset.delete_folder", args);
        CHECK_FALSE(std::filesystem::exists(folder));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(folder / "plain") == "saved");
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("asset.delete_folder - a dotted Windows name cannot delete its neighbour") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        write_file(root / "box/logs/keep", "safe");
        const auto dotted = core::native_walk_root(root) / "box" / "logs.";
        REQUIRE(std::filesystem::create_directory(dotted));
        std::string path = "box";
        SUBCASE("selected") {
            path = "box/logs.";
        }
        SUBCASE("nested") {}
        const auto refused = editor.send("asset.delete_folder", core::json::object({{"path", path}}));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("logs.") != std::string::npos);
        CHECK(editor_test::read_text_file(root / "box/logs/keep") == "safe");
        CHECK(std::filesystem::is_directory(dotted));
        REQUIRE(std::filesystem::remove(dotted));
    }
#endif

    TEST_CASE("asset.delete_folder - an unopened startup scene needs force and a warning") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"startup_scene", TEST_SCENE}})}
        }));
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        auto args = core::json::object({{"path", "scenes"}});
        const auto refused = editor.send("asset.delete_folder", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["usedCount"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["used"][0].as_string() == TEST_SCENE);
        CHECK(std::filesystem::exists(test_scene_file(editor)));
        args.set("force", true);
        testing::log_capture warnings;
        const auto removed = editor.ok("asset.delete_folder", args);
        CHECK(removed.root()["assets"][0]["startupScene"].as_bool());
        CHECK(warnings.contains(core::log_level::WARN, "startup scene"));
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(test_scene_file(editor)));
    }

    TEST_CASE("asset.delete_folder - a missing startup scene still needs consent to forget its record") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"startup_scene", TEST_SCENE}})}
        }));
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path(TEST_SCENE);
        REQUIRE(id.has_value());
        const auto file = test_scene_file(editor);
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        REQUIRE(std::filesystem::remove(file));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
        const auto refused = editor.send("asset.delete_folder", core::json::object({{"path", "scenes"}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["startupScene"].as_bool());
        CHECK(refused.errorDetails.root()["used"][0].as_string() == TEST_SCENE);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == "project.cnjr");
        CHECK(database.contains(*id));
        CHECK(std::filesystem::is_directory(file.parent_path()));
    }

    TEST_CASE("asset.delete_folder - missing sources and parts keep their users through confirmation and redo") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto box = editor.project_directory() / "assets/box";
        const auto image = editor_test::write_tiny_png(box / "gone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "box/gone.png"}}));
        const auto id = database.find_by_path("assets://box/gone.png");
        REQUIRE(id.has_value());
        REQUIRE(std::filesystem::remove(image));
        REQUIRE(std::filesystem::remove(box / "gone.png.meta"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
        std::optional<assets::asset_id> mesh = {};
        std::optional<assets::asset_id> live = {};
        SUBCASE("empty on disk") {}
        SUBCASE("a missing model with its sidecar beside a live texture") {
            write_file(box / "lost.gltf", TRIANGLE_GLTF);
            (void) editor.ok("asset.import", core::json::object({{"source", "box/lost.gltf"}}));
            const auto model = database.find_by_path("assets://box/lost.gltf");
            mesh = database.find_by_path("assets://box/lost.gltf#mesh/0");
            REQUIRE(model.has_value());
            REQUIRE(mesh.has_value());
            REQUIRE(std::filesystem::remove(box / "lost.gltf"));
            CONJURE_REQUIRE_OK(database.mark_source_missing(*model));
            (void) editor_test::write_tiny_png(box / "live.png");
            (void) editor.ok("asset.import", core::json::object({{"source", "box/live.png"}}));
            live = database.find_by_path("assets://box/live.png");
            REQUIRE(live.has_value());
        }
        (void) editor.create_entity("Outside");
        (void) editor.ok("scene.save");
        const auto file = test_scene_file(editor);
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        const auto original = editor_test::read_text_file(file);
        auto saved = core::json::document::parse(original);
        CONJURE_REQUIRE_OK(saved);
        auto fields = core::json::object({{"image", id->to_string()}});
        if (mesh) {
            fields.set("part", mesh->to_string());
            fields.set("live", live->to_string());
        }
        const auto script = core::json::object({{"class", "Game.Keep"}, {"fields", fields}});
        REQUIRE(saved.value().set_pointer(
          "/archive/entities/0/components/conjure.scripting.script_component",
          core::json::object({{"scripts", core::json::array({script})}})
        ));
        auto args = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto before = editor.ok("asset.delete_folder", args);
        CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
        const auto preview = editor.ok("asset.delete_folder", args);
        CHECK(preview.root()["fileCount"].as_u64(9) == (mesh ? 1u : 0u));
        CHECK(preview.root()["usedCount"].as_u64() == (mesh ? 3u : 1u));
        CHECK(preview.root()["used"][0].as_string() == "assets://box/gone.png");
        CHECK(preview.root()["references"][0].as_string() == TEST_SCENE);
        if (mesh) {
            CHECK(preview.root()["used"][2].as_string() == "assets://box/lost.gltf");
        }
        CHECK(preview.root()["expected"] != before.root()["expected"]);
        args.set("dryRun", false);
        REQUIRE_FALSE(editor.send("asset.delete_folder", args).ok);
        CHECK(database.contains(*id));
        CHECK(std::filesystem::is_directory(box));
        args.set("force", true);
        args.set("expected", before.root()["expected"]);
        CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::STALE_STATE);
        args.set("expected", preview.root()["expected"]);
        (void) editor.ok("asset.delete_folder", args);
        CHECK_FALSE(database.contains(*id));
        if (mesh) {
            CHECK_FALSE(database.contains(*mesh));
        }
        (void) editor.ok("history.undo");
        CHECK(database.status_of(*id) == assets::asset_record_status::MISSING_SOURCE);
        CHECK_FALSE(std::filesystem::exists(image));
        if (mesh) {
            CHECK(database.find_by_path("assets://box/lost.gltf#mesh/0") == mesh);
            CHECK(database.find_by_path("assets://box/live.png") == live);
            CHECK(std::filesystem::exists(box / "lost.gltf.meta"));
        }
        write_file(file, original);
        CHECK_FALSE(editor.send("history.redo").ok);
        CHECK(std::filesystem::is_directory(box));
        CHECK(database.contains(*id));
        CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
        (void) editor.ok("history.redo");
        CHECK_FALSE(database.contains(*id));
        CHECK_FALSE(std::filesystem::exists(box));
    }

    TEST_CASE("asset.delete_folder - a registered file link travels with its sidecar only within its folder") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto target = editor_test::write_tiny_png(root / "outside/original.png");
        const auto link = root / "assets/box/image.png";
        const auto meta = root / "assets/box/image.png.meta";
        std::error_code error = {};
        std::filesystem::create_directories(link.parent_path(), error);
        REQUIRE_FALSE(error);
        std::filesystem::create_symlink(target, link, error);
        if (error && CONJURE_PLATFORM_WINDOWS != 0) {
            MESSAGE("A file symlink requires Windows developer mode or privilege.");
            return;
        }
        REQUIRE_FALSE(error);
        const auto image = editor.ok("asset.import", core::json::object({{"source", "box/image.png"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path("assets://box/image.png");
        REQUIRE(id.has_value());
        const auto metadata = editor_test::read_text_file(meta);
        REQUIRE_FALSE(metadata.empty());
        (void) editor.ok("scene.save");
        const auto sprite = core::json::object({{"texture", image.root()["uuid"]}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", components}}));
        // No target to read between preview and confirmation.
        std::filesystem::rename(target, root / "outside/held.png", error);
        REQUIRE_FALSE(error);
        for (const bool dry : {true, false}) {
            const auto exact = core::json::object({{"path", "box/image.png"}, {"force", true}, {"dryRun", dry}});
            CHECK(editor.fail("asset.delete_folder", exact) == protocol_error_code::INVALID_ARGS);
            CHECK(std::filesystem::is_symlink(link));
            CHECK(editor_test::read_text_file(meta) == metadata);
            CHECK(database.contains(*id));
        }
        auto args = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", args);
        CHECK(preview.root()["fileCount"].as_u64(9) == 0);
        CHECK(preview.root()["fileCountWithMeta"].as_u64() == 1);
        CHECK(preview.root()["links"].as_u64() == 1);
        CHECK(preview.root()["used"][0].as_string() == "assets://box/image.png");
        CHECK(preview.root()["references"][0].as_string() == TEST_SCENE);
        args.set("dryRun", false);
        CHECK_FALSE(editor.send("asset.delete_folder", args).ok);
        args.set("expected", preview.root()["expected"]);
        args.set("force", true);
        std::filesystem::rename(root / "outside/held.png", target, error);
        REQUIRE_FALSE(error);
        (void) editor.ok("asset.delete_folder", args);
        CHECK_FALSE(database.contains(*id));
        CHECK_FALSE(std::filesystem::exists(meta));
        CHECK(std::filesystem::is_regular_file(target));
        (void) editor.ok("history.undo");
        CHECK(database.find_by_path("assets://box/image.png") == id);
        CHECK(std::filesystem::is_symlink(link));
        CHECK(editor_test::read_text_file(meta) == metadata);
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_regular_file(target));
        CHECK_FALSE(std::filesystem::exists(link.parent_path()));
    }

    TEST_CASE("asset.delete_folder - a changed parent stops preview and confirmation at that boundary") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto vendor = root / "assets/vendor";
        write_file(vendor / "nested/box/private", "safe");
        const auto args = core::json::object({{"path", "vendor/nested/box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", args);
        const auto elsewhere = root / "original";
        std::error_code error = {};
        std::filesystem::rename(vendor, elsewhere, error);
        REQUIRE_FALSE(error);
        const auto made = testing::link_folder(elsewhere, vendor);
        REQUIRE_MESSAGE(made.empty(), made);
        for (const bool dry : {true, false}) {
            CAPTURE(dry);
            protocol_request request = {};
            request.id = make_id(dry ? 1 : 2);
            request.clientId = editor.client_id();
            request.command = "asset.delete_folder";
            request.args = core::json::object({
              {"path", "vendor/nested/box"}, {"dryRun", dry}, {"force", true}, {"expected", preview.root()["expected"]}
            });
            request.allowUnrecorded = true;
            const auto refused = editor.context().dispatcher().dispatch(request);
            REQUIRE(refused.has_value());
            REQUIRE_FALSE(refused->ok);
            CHECK(refused->errorMessage.find("vendor") != std::string::npos);
            CHECK(refused->errorMessage.find("link") != std::string::npos);
            CHECK(editor_test::read_text_file(elsewhere / "nested/box/private") == "safe");
            CHECK_FALSE(std::filesystem::exists(root / ".conjure/undo"));
        }
    }

#if CONJURE_PLATFORM_LINUX
    TEST_CASE("asset.delete_folder - the menu and command name a mounted assets root") {
        struct stat parent = {};
        struct stat child = {};
        if (::stat("/dev", &parent) != 0 || ::stat("/dev/shm", &child) != 0 || parent.st_dev == child.st_dev) {
            MESSAGE("/dev/shm is not available as a separate device here");
            return;
        }
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &project = CONJURE_REQUIRE_NOT_NULL(context.project());
        const auto previous = project.description().assetsRoot;
        // Ask the menu's read-only guard. Never remount the database or enumerate the device.
        project.description().assetsRoot = "/dev/shm";
        const auto reason = editor::support::folder_delete_restriction(context, "assets://box");
        project.description().assetsRoot = previous;
        CHECK(reason.find("/dev/shm") != std::string::npos);
        CHECK(reason.find("mounted") != std::string::npos);
        CHECK(editor::support::folder_delete_restriction(context, "assets://box").empty());
    }
#endif

    TEST_CASE("asset.delete_folder - a linked folder preview explains the drive requirement without a move") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        write_file(root / "outside/item", "unchanged");
        const auto link = root / "assets/shortcut";
        const auto made = testing::link_folder(root / "outside", link);
        REQUIRE_MESSAGE(made.empty(), made);
        const auto preview = editor.ok(
          "asset.delete_folder", core::json::object({{"path", "shortcut"}, {"dryRun", true}})
        );
        CHECK_FALSE(preview.root()["permanent"].as_bool(true));
        CHECK(preview.root()["reason"].as_string().find("move links safely") != std::string_view::npos);
        CHECK(std::filesystem::is_directory(link));
        CHECK(editor_test::read_text_file(root / "outside/item") == "unchanged");
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(link));
    }

    TEST_CASE("asset.delete_folder - redirect ancestors are refused and only the link moves") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        write_file(root / "outside/sub/private", "safe");
        const auto link = root / "assets/shortcut";
        const auto made = testing::link_folder(root / "outside", link);
        REQUIRE_MESSAGE(made.empty(), made);
        CHECK_FALSE(editor.send("asset.delete_folder", core::json::object({{"path", "shortcut/sub"}})).ok);
        const auto removed = editor.ok("asset.delete_folder", core::json::object({{"path", "shortcut"}}));
        CHECK(removed.root()["links"].as_u64() == 1);
        CHECK(removed.root()["fileCountWithMeta"].as_u64(1) == 0);
        CHECK_FALSE(std::filesystem::exists(link));
        CHECK(editor_test::read_text_file(root / "outside/sub/private") == "safe");
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_directory(link));
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(link));
        CHECK(editor_test::read_text_file(root / "outside/sub/private") == "safe");
    }

    TEST_CASE("asset.delete_folder - pending edits in Properties block preview, confirmation and redo") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/box/A, File.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "box/A, File.png"}}));
        std::string pending = "assets://boxes/other.png";
        const auto query = std::make_shared<editor_context::pending_import_query>(
            [&](editor_context &) { return pending; }
        );
        editor.context().set_pending_import_query(query);
        const auto dry = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", dry);
        const auto args = core::json::object({
            {"path", "box"}, {"force", true}, {"expected", preview.root()["expected"]}
        });
        SUBCASE("one of several files when the user answers") {
            pending += ", assets://box/A, File.png";
            const auto refused = editor.send("asset.delete_folder", args);
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("assets://box/A, File.png") != std::string::npos);
            CHECK_FALSE(editor.send("asset.delete_folder", dry).ok);
        }
        SUBCASE("the first file, on redo") {
            (void) editor.ok("asset.delete_folder", args);
            (void) editor.ok("history.undo");
            pending = "assets://box/A, File.png";
            CHECK_FALSE(editor.send("history.redo").ok);
            REQUIRE(std::filesystem::exists(file));
            pending.clear();
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(file));
            (void) editor.ok("history.undo");
        }
        CHECK(std::filesystem::exists(file));
    }

    TEST_CASE("asset.delete_folder - roots, files, an open scene and batches are refused even with force") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory() / "assets";
        write_file(root / "box/file", "keep");
        for (const auto *path : {"assets://", ".", "box/../scenes", "../assets", "engine://x", "box/file", "scenes"}) {
            CAPTURE(path);
            const auto refused = editor.send("asset.delete_folder", core::json::object({
              {"path", path}, {"force", true}
            }));
            CHECK_FALSE(refused.ok);
            if (std::string_view(path) == "scenes") {
                CHECK(refused.errorMessage.find("test.scene.json") != std::string::npos);
            }
        }
        const auto child = core::json::object({
          {"cmd", "asset.delete_folder"}, {"args", core::json::object({{"path", "box"}, {"dryRun", true}})}
        });
        CHECK_FALSE(editor.send("editor.batch", core::json::object({
          {"commands", core::json::array({child})}
        })).ok);
        CHECK(std::filesystem::exists(root / "scenes/test.scene.json"));
        CHECK(editor_test::read_text_file(root / "box/file") == "keep");
    }

    TEST_CASE("asset.delete_folder - the unsaved scene and the scene Stop restores count its texture once") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/box/image.png");
        const auto image = editor.ok("asset.import", core::json::object({{"source", "box/image.png"}}));
        (void) editor.ok("scene.save");
        const auto sprite = core::json::object({{"texture", image.root()["uuid"]}});
        const auto value = core::json::object({{"conjure.renderer.sprite", sprite}});
        const auto sky = editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", value}}));
        REQUIRE(editor.context().scene_dirty());
        SUBCASE("editing") {}
        SUBCASE("gone only in Play") {
            (void) editor.ok("play.start");
            (void) editor.ok("entity.destroy", core::json::object({{"entity", sky.root()["guid"]}}));
        }
        const auto refused = editor.send("asset.delete_folder", core::json::object({{"path", "box"}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["usedCount"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == TEST_SCENE);
        CHECK(std::filesystem::exists(file));
        if (!editor.context().play().is_editing()) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("asset.delete_folder - an outside script user and its asset field count once without a runtime") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        const auto root = editor.project_directory() / "assets";
        write_file(root / "box/Stamp.cs", "namespace Game { public class Stamp : Behaviour {} }");
        (void) editor_test::write_tiny_png(root / "box/image.png");
        const auto image = editor.ok("asset.import", core::json::object({{"source", "box/image.png"}}));
        (void) editor.create_entity("Stamp");
        (void) editor.ok("scene.save");
        const auto file = test_scene_file(editor);
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        auto saved = core::json::document::parse_file(file);
        CONJURE_REQUIRE_OK(saved);
        auto script = core::json::object({
          {"fields", core::json::object({{"image", image.root()["uuid"]}})}
        });
        SUBCASE("name") {
            script.set("class", "Game.Stamp");
        }
        SUBCASE("hash only") {
            script.set("hash", core::hash::fnv1a64("Game.Stamp"));
        }
        REQUIRE(saved.value().set_pointer(
          "/archive/entities/0/components/conjure.scripting.script_component",
          core::json::object({{"scripts", core::json::array({script, script})}})
        ));
        const auto before = editor.ok("asset.delete_folder", core::json::object({{"path", "box"}, {"dryRun", true}}));
        CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
        const auto preview = editor.ok("asset.delete_folder", core::json::object({{"path", "box"}, {"dryRun", true}}));
        CHECK(preview.root()["fileCount"].as_u64() == 2);
        CHECK(preview.root()["usedCount"].as_u64() == 2);
        CHECK(preview.root()["missingScripts"][0].as_string() == "assets://box/Stamp.cs");
        CHECK(preview.root()["references"][0].as_string() == TEST_SCENE);
        REQUIRE(before.root()["expected"] != preview.root()["expected"]);
        auto args = core::json::object({{"path", "box"}});
        const auto refused = editor.send("asset.delete_folder", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["usedCount"].as_u64() == 2);
        args.set("force", true);
        args.set("expected", before.root()["expected"]);
        CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::STALE_STATE);
        args.set("expected", preview.root()["expected"]);
        (void) editor.ok("asset.delete_folder", args);
        CHECK_FALSE(std::filesystem::exists(root / "box"));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(root / "box/Stamp.cs"));
    }

    TEST_CASE("asset.create_folder / asset.delete - folders and assets are removed and restored") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "props"}}));
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "props"));
        CHECK(editor.fail(
          "asset.create_folder",
          core::json::object({{"path", "props"}})
        ) == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "props"));
        // The catalogue's file snapshot cannot see an empty folder (asset_create_folder.json and
        // asset_delete_folder.json opt out of its change check), so the folder round trip is checked here.
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "props"));
        const core::json::document deleted = editor.ok("asset.delete", core::json::object({{"asset", "props"}}));
        CHECK(deleted.root()["folder"].as_bool());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "props"));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "props"));
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "props"));
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "del.png");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "del.png"}})
        ).root()["uuid"].as_string());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid}}));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "del.png"));
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot restored = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == restored, editor_test::describe_difference(before, restored));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["uuid"].as_string() == uuid);
        CHECK(editor.fail(
          "asset.delete",
          core::json::object({{"asset", "nothing/here.png"}})
        ) == protocol_error_code::ASSET_NOT_FOUND);
    }

    TEST_CASE("regression - #391 import commands refuse bad metadata and cook a repair without a scan") {
        using status = assets::asset_record_status;
        for (const bool duplicate : {false, true}) {
            for (const bool reimport : {false, true}) {
                CAPTURE(duplicate);
                CAPTURE(reimport);
                editor_test::headless_editor editor = {};
                auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
                const auto root = editor.project_directory() / "assets";
                (void) editor_test::write_tiny_png(root / "owner.png");
                (void) editor.ok("asset.import", core::json::object({{"source", "owner.png"}}));
                const auto owner = database.find_by_path("assets://owner.png");
                REQUIRE(owner.has_value());
                const auto original = editor_test::read_text_file(root / "owner.png.meta");
                const auto file = editor_test::write_tiny_png(root / "copy.png");
                const auto before = editor_test::read_text_file(file);
                const auto sidecar = root / "copy.png.meta";
                const std::string refused = duplicate ? original + "  \n" : "<<<<<<< ours\n";
                write_file(sidecar, refused);
                editor.log().allow_errors();
                CONJURE_REQUIRE_OK(database.scan());
                const auto transient = database.find_by_path("assets://copy.png");
                REQUIRE(transient.has_value());
                const auto expected = duplicate ? status::DUPLICATE_UUID : status::META_INVALID;
                REQUIRE(database.status_of(*transient) == expected);
                const usize entries = editor.context().undo().size();
                editor.clear_events();
                const std::string_view command = reimport ? "asset.reimport" : "asset.import";
                const std::string_view key = reimport ? "asset" : "source";
                const auto check_refusal = [&](const protocol_response &reply) {
                    CHECK_FALSE(reply.ok);
                    CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
                    CHECK(reply.errorMessage.find("copy.png") != std::string::npos);
                    CHECK(reply.errorMessage.find(assets::to_string(expected)) != std::string::npos);
                    CHECK_FALSE(editor.saw_event("asset.imported"));
                    CHECK(editor_test::read_text_file(sidecar) == refused);
                    CHECK(editor_test::read_text_file(file) == before);
                    CHECK(database.find_by_path("assets://copy.png") == transient);
                    CHECK(editor.context().undo().size() == entries);
                };
                check_refusal(editor.send(command, core::json::object({{key, "copy.png"}})));
                auto settings = core::json::object({{key, "copy.png"}, {"importer", "conjure.renderer.texture"}});
                if (!reimport) {
                    settings.set("options", core::json::object({{"generateMips", false}}));
                }
                check_refusal(editor.send(command, std::move(settings)));
                if (!reimport) {
                    const auto source = editor.project_directory() / "incoming" / "other.png";
                    write_file(source, "refuse before replacing the destination");
                    // Rollback can hide an overwrite by restoring the same bytes. A distinct file
                    // timestamp proves that even the destination was never replaced.
                    std::error_code error = {};
                    const auto previous = std::filesystem::last_write_time(file, error);
                    REQUIRE_FALSE(error);
                    const auto stamp = previous - std::chrono::hours(24);
                    std::filesystem::last_write_time(file, stamp, error);
                    REQUIRE_FALSE(error);
                    check_refusal(editor.send("asset.import", core::json::object({
                      {"source", source.generic_string()}, {"destination", "copy.png"}, {"overwrite", true},
                    })));
                    CHECK(std::filesystem::last_write_time(file, error) == stamp);
                    CHECK_FALSE(error);
                }

                auto repaired = assets::parse_asset_meta(original);
                CONJURE_REQUIRE_OK(repaired);
                const auto id = core::uuid::generate();
                repaired.value().id = id;
                write_file(sidecar, assets::serialize_asset_meta(repaired.value()));
                const std::string reference = reimport ? transient->to_string() : "copy.png";
                const auto result = editor.ok(command, core::json::object({{key, reference}}));
                CHECK(result.root()["uuid"].as_string() == id.to_string());
                CHECK(result.root()["status"].as_string() == "OK");
                CHECK(editor.saw_event("asset.imported") == !reimport);
                CHECK_FALSE(database.contains(*transient));
                CHECK(database.find_by_path("assets://copy.png") == id);
                CHECK(database.find_by_path("assets://owner.png") == owner);
                CHECK(editor_test::read_text_file(root / "owner.png.meta") == original);
                CHECK(editor.context().undo().size() == entries);
                CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(database.cache()).read(id));
            }
        }
    }

    TEST_CASE("regression - #391 reimport by a retained uuid retries only that identity") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(root / "held.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "held.png"}}));
        const auto id = database.find_by_path("assets://held.png");
        REQUIRE(id.has_value());
        const auto sidecar = root / "held.png.meta";
        const auto original = editor_test::read_text_file(sidecar);
        write_file(sidecar, "{");
        editor.log().allow_errors();
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.status_of(*id) == assets::asset_record_status::MISSING_SOURCE);
        const auto args = core::json::object({{"asset", id->to_string()}});
        const auto refused = editor.send("asset.reimport", args);
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("held.png") != std::string::npos);
        SUBCASE("the old owner is back") {
            write_file(sidecar, original);
            const auto answer = editor.ok("asset.reimport", args);
            CHECK(answer.root()["uuid"].as_string() == id->to_string());
            CHECK(answer.root()["status"].as_string() == "OK");
            CHECK(database.find_by_path("assets://held.png") == id);
        }
        SUBCASE("the repaired file names a replacement") {
            auto repaired = assets::parse_asset_meta(original);
            CONJURE_REQUIRE_OK(repaired);
            repaired.value().id = core::uuid::generate();
            const auto text = assets::serialize_asset_meta(repaired.value());
            write_file(sidecar, text);
            CHECK_FALSE(editor.send("asset.reimport", args).ok);
            CHECK(database.status_of(*id) == assets::asset_record_status::MISSING_SOURCE);
            CHECK(editor_test::read_text_file(sidecar) == text);
        }
    }

    TEST_CASE("regression - #391 a missing sidecar needs an explicit import to create a new identity") {
        using status = assets::asset_record_status;
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(root / "owner.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "owner.png"}}));
        (void) editor_test::write_tiny_png(root / "copy.png");
        const auto sidecar = root / "copy.png.meta";
        SUBCASE("invalid") {
            write_file(sidecar, "{");
        }
        SUBCASE("duplicate") {
            write_file(sidecar, editor_test::read_text_file(root / "owner.png.meta"));
        }
        editor.log().allow_errors();
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = database.find_by_path("assets://copy.png");
        REQUIRE(transient.has_value());
        REQUIRE((database.status_of(*transient) == status::META_INVALID ||
          database.status_of(*transient) == status::DUPLICATE_UUID));
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(sidecar, error));
        const auto failed = editor.send("asset.reimport", core::json::object({{"asset", "copy.png"}}));
        CHECK_FALSE(failed.ok);
        CHECK(failed.errorMessage.find("copy.png.meta") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(sidecar));
        CHECK(database.find_by_path("assets://copy.png") == transient);
        const auto answer = editor.ok("asset.import", core::json::object({{"source", "copy.png"}}));
        const auto created = assets::parse_asset_meta(editor_test::read_text_file(sidecar));
        CONJURE_REQUIRE_OK(created);
        CHECK(answer.root()["uuid"].as_string() == created.value().id.to_string());
        CHECK(answer.root()["status"].as_string() == "OK");
        CHECK_FALSE(database.contains(*transient));
        CHECK(database.find_by_path("assets://owner.png") != created.value().id);
    }

    TEST_CASE("asset.reimport - cooks again and answers the record") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "re.png");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "re.png"}})
        ).root()["uuid"].as_string());
        const usize entries = editor.context().undo().size();
        REQUIRE_FALSE(editor.context().scene_dirty());
        const core::json::document result = editor.ok("asset.reimport", core::json::object({{"asset", uuid}}));
        CHECK(result.root()["uuid"].as_string() == uuid);
        CHECK(result.root()["status"].as_string() == "OK");
        CHECK(editor.context().undo().size() == entries);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("asset.import - the model prefab and its mesh return together across repeated undo and redo") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto folder = editor.project_directory() / "assets/props";
        const usize steps = context.undo().size();
        import_tree(editor);
        REQUIRE(context.undo().size() == steps + 1);
        const auto before = read_tree(folder);
        CHECK(before.model == TRIANGLE_GLTF);
        const auto model = database.find_by_path(TREE_MODEL);
        const auto prefab = database.find_by_path(TREE_PREFAB);
        const auto mesh = database.find_by_path("assets://props/tree.gltf#mesh/0");
        REQUIRE(model.has_value());
        REQUIRE(prefab.has_value());
        REQUIRE(mesh.has_value());
        CHECK(model != prefab);
        // Redo must use the files captured by the import, even if the original no longer exists.
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(editor.project_directory() / "incoming.gltf", error));
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            (void) editor.ok("history.undo");
            check_tree_absent(editor);
            (void) editor.ok("history.redo");
            CHECK(read_tree(folder) == before);
            CHECK(database.find_by_path(TREE_MODEL) == model);
            CHECK(database.find_by_path(TREE_PREFAB) == prefab);
            CHECK(database.find_by_path("assets://props/tree.gltf#mesh/0") == mesh);
        }
        CHECK_FALSE(context.scene_dirty());
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab->to_string()}}));
        REQUIRE(placed.root()["guids"].size() == 1);
        const auto root = placed.root()["guids"][0].as_string();
        const auto info = editor.ok("entity.get", core::json::object({{"entity", root}}));
        const auto component = info.root()["components"]["conjure.renderer.mesh_renderer"];
        CHECK(component["mesh"].as_string() == mesh->to_string());
    }

    TEST_CASE("asset.import - only a copy of a render model creates a new model prefab") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        SUBCASE("a file appearing on disk, registration and later reimports") {
            write_file(editor.project_directory() / "assets/props/tree.gltf", TRIANGLE_GLTF);
            CONJURE_REQUIRE_OK(database.scan());
            (void) editor.ok("asset.import", core::json::object({{"source", TREE_MODEL}}));
            (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
            CHECK(context.undo().size() == 0);
            (void) editor.ok("asset.import", core::json::object({
              {"source", TREE_MODEL}, {"options", core::json::object({{"scale", 2.0}})},
            }));
            CHECK(context.undo().size() == 1);
        }
        SUBCASE("a collision import") {
            write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
            auto args = tree_import_args();
            args.set("importer", physics::COLLISION_MESH_IMPORTER_ID);
            (void) editor.ok("asset.import", args);
        }
        SUBCASE("a deliberately deleted sibling") {
            import_tree(editor);
            (void) editor.ok("asset.delete", core::json::object({{"asset", TREE_PREFAB}}));
            const usize steps = context.undo().size();
            write_file(editor.project_directory() / "assets/props/tree.gltf", renamed_triangle());
            (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
            (void) editor.ok("asset.import", core::json::object({{"source", TREE_MODEL}}));
            CHECK(context.undo().size() == steps);
        }
        CHECK(database.find_by_path(TREE_MODEL).has_value());
        CHECK_FALSE(database.find_by_path(TREE_PREFAB).has_value());
        CHECK_FALSE(context.filesystem().exists(TREE_PREFAB));
        CHECK_FALSE(context.filesystem().exists(assets::meta_path_of(TREE_PREFAB)));
    }

    TEST_CASE("asset.reimport - the model prefab uses the fresh cook even with an older model held") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto folder = editor.project_directory() / "assets/props";
        import_tree(editor);
        const auto before = read_tree(folder);
        const auto model = database.find_by_path(TREE_MODEL);
        const auto prefab = database.find_by_path(TREE_PREFAB);
        REQUIRE(model.has_value());
        REQUIRE(prefab.has_value());
        const auto held = manager.load(*model);
        manager.flush();
        const auto nodes = CONJURE_REQUIRE_NOT_NULL(held.get<renderer::model_asset>()).nodes();
        REQUIRE_FALSE(nodes.empty());
        REQUIRE(nodes.front().name == "triangle");

        // A load can still see the old payload while the editor is refreshing it. Check the generated file
        // before flushing again. An in-place import must never undo the external export itself.
        const auto changed = renamed_triangle();
        const auto again = core::json::object({{"asset", model->to_string()}});
        const usize steps = context.undo().size();
        tree_files expected = before;
        SUBCASE("Reimport by uuid") {
            write_file(folder / "tree.gltf", changed);
            expected.model = changed;
            (void) editor.ok("asset.reimport", again);
        }
        SUBCASE("import in place") {
            write_file(folder / "tree.gltf", changed);
            expected.model = changed;
            (void) editor.ok("asset.import", core::json::object({{"source", TREE_MODEL}}));
        }
        SUBCASE("copy over an earlier import") {
            write_file(editor.project_directory() / "incoming.gltf", changed);
            (void) editor.ok("asset.import", tree_import_args(true));
        }
        const auto renewed = read_tree(folder);
        CHECK(renewed.model == changed);
        CHECK(renewed.prefab.find("FreshFromExporter") != std::string::npos);
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
        REQUIRE(context.undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(read_tree(folder) == expected);
        (void) editor.ok("history.redo");
        CHECK(read_tree(folder) == renewed);
        CHECK(database.find_by_path(TREE_PREFAB) == prefab);
    }

    TEST_CASE("asset.import - settings and the renewed model prefab undo as one without replacing an outside export") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/props";
        import_tree(editor);
        const auto before = read_tree(folder);
        const usize steps = editor.context().undo().size();
        (void) editor.ok("asset.import", core::json::object({
          {"source", TREE_MODEL}, {"options", core::json::object({{"scale", 3.0}})},
        }));
        const auto after = read_tree(folder);
        REQUIRE(before.modelMeta != after.modelMeta);
        REQUIRE(before.prefab != after.prefab);
        REQUIRE(editor.context().undo().size() == steps + 1);
        const auto outside = renamed_triangle();
        write_file(folder / "tree.gltf", outside);
        for (const bool undo : {true, false}) {
            (void) editor.ok(undo ? "history.undo" : "history.redo");
            auto expected = undo ? before : after;
            expected.model = outside;
            CHECK(read_tree(folder) == expected);
        }
    }

    TEST_CASE("asset.import - a taken model prefab name leaves the model undoable and the other file untouched") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/props";
        const auto prefab = folder / "tree.prefab.json";
        const auto meta = folder / "tree.prefab.json.meta";
        bool orphan = false;
        SUBCASE("someone else's prefab") {
            write_file(prefab, "user file");
        }
        SUBCASE("an orphan sidecar") {
            orphan = true;
            write_file(meta, "user file");
        }
        write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
        const testing::log_capture logs = {};
        (void) editor.ok("asset.import", tree_import_args());
        CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
        CHECK(editor_test::read_text_file(folder / "tree.gltf") == TRIANGLE_GLTF);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf"));
        CHECK(editor_test::read_text_file(orphan ? meta : prefab) == "user file");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(folder / "tree.gltf") == TRIANGLE_GLTF);
        CHECK(editor_test::read_text_file(orphan ? meta : prefab) == "user file");
        CHECK_FALSE(std::filesystem::exists(orphan ? prefab : meta));
    }

    TEST_CASE("asset.import - an outside edit or move of the model prefab protects the pair") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        auto &files = context.filesystem();
        const auto folder = editor.project_directory() / "assets/props";
        import_tree(editor);
        const auto before = read_tree(folder);
        const auto id = database.find_by_path(TREE_PREFAB);
        REQUIRE(id.has_value());
        auto bytes = before.prefab;
        std::string kept(TREE_PREFAB);
        SUBCASE("the author edited the generated node") {
            constexpr std::string_view NAME = "triangle";
            REQUIRE(bytes.find(NAME) != std::string::npos);
            bytes.replace(bytes.find(NAME), NAME.size(), "HandEdited");
            CONJURE_REQUIRE_OK(files.write_text_file(kept, bytes));
            const usize steps = context.undo().size();
            write_file(folder / "tree.gltf", renamed_triangle());
            const testing::log_capture logs = {};
            (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
            CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
            CHECK(context.undo().size() == steps);
            CHECK(editor_test::read_text_file(folder / "tree.prefab.json") == bytes);
            // Isolate the prefab conflict on undo. The model bytes again match what the import wrote.
            write_file(folder / "tree.gltf", before.model);
        }
        SUBCASE("the prefab moved with its sidecar") {
            kept = "assets://props/moved.prefab.json";
            CONJURE_REQUIRE_OK(files.rename(TREE_PREFAB, kept));
            CONJURE_REQUIRE_OK(files.rename(assets::meta_path_of(TREE_PREFAB), kept + ".meta"));
            CONJURE_REQUIRE_OK(database.add_file(kept));
            REQUIRE(database.find_by_path(kept) == id);
        }
        const testing::log_capture logs = {};
        for (const auto *command : {"history.undo", "history.redo"}) {
            (void) editor.ok(command);
            CHECK(editor_test::read_text_file(folder / "tree.gltf") == before.model);
            CHECK(editor_test::read_text_file(folder / "tree.gltf.meta") == before.modelMeta);
            if (kept != TREE_PREFAB) {
                CHECK_FALSE(files.exists(TREE_PREFAB));
                CHECK_FALSE(files.exists(assets::meta_path_of(TREE_PREFAB)));
            }
            const auto content = files.read_text_file(kept);
            const auto meta = files.read_text_file(kept + ".meta");
            CONJURE_REQUIRE_OK(content);
            CONJURE_REQUIRE_OK(meta);
            CHECK(content.value() == bytes);
            CHECK(meta.value() == before.prefabMeta);
        }
        CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
    }

    TEST_CASE("asset.import - a new occupant at the model prefab path blocks both halves of redo") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/props";
        import_tree(editor);
        (void) editor.ok("history.undo");
        check_tree_absent(editor);
        write_file(folder / "tree.prefab.json", "someone else's work");
        const testing::log_capture logs = {};
        for (const auto *command : {"history.redo", "history.undo"}) {
            (void) editor.ok(command);
            CHECK(editor_test::read_text_file(folder / "tree.prefab.json") == "someone else's work");
            CHECK_FALSE(std::filesystem::exists(folder / "tree.prefab.json.meta"));
            CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf"));
            CHECK_FALSE(std::filesystem::exists(folder / "tree.gltf.meta"));
        }
        CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
    }

    TEST_CASE("asset.reimport - a failed model prefab replacement keeps the old pair and the freshly cooked model") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto folder = editor.project_directory() / "assets/props";
        import_tree(editor);
        auto expected = read_tree(folder);
        expected.model = renamed_triangle();
        write_file(folder / "tree.gltf", expected.model);
        const auto args = core::json::object({{"asset", TREE_MODEL}});
        const usize steps = context.undo().size();
        {
            // On Windows the source can be replaced but the new stamp cannot. On POSIX neither can be replaced.
            const editor_test::replace_blocker blocked(folder / "tree.prefab.json.meta");
            if (blocked.active()) {
                const testing::log_capture logs = {};
                (void) editor.ok("asset.reimport", args);
                CHECK(logs.contains(core::log_level::WARN, "tree.prefab.json"));
                CHECK(read_tree(folder) == expected);
                CHECK(context.undo().size() == steps);
                const auto id = database.find_by_path(TREE_MODEL);
                REQUIRE(id.has_value());
                const auto held = manager.load(*id);
                manager.flush();
                const auto nodes = CONJURE_REQUIRE_NOT_NULL(held.get<renderer::model_asset>()).nodes();
                REQUIRE_FALSE(nodes.empty());
                CHECK(nodes.front().name == "FreshFromExporter");
            }
        }
        (void) editor.ok("asset.reimport", args);
        CHECK(read_tree(folder).prefab.find("FreshFromExporter") != std::string::npos);
        CHECK(context.undo().size() == steps + 1);
    }

    TEST_CASE("asset.import - a model prefab joins Play, batches and transactions and rolls back on batch failure") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto folder = editor.project_directory() / "assets/props";
        const auto marker = editor.project_directory() / "assets/marker.cmat";
        const auto material = core::json::object({{"path", "marker"}});
        const auto copy = core::json::object({{"cmd", "asset.import"}, {"args", tree_import_args()}});
        write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
        const usize steps = context.undo().size();
        SUBCASE("Play records two commands") {
            (void) editor.ok("play.start");
            (void) editor.ok("asset.create_material", material);
            (void) editor.ok("asset.import", tree_import_args());
            CHECK(context.undo().size() == steps);
            CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 2);
        }
        SUBCASE("one batch") {
            const auto create = core::json::object({{"cmd", "asset.create_material"}, {"args", material}});
            const auto commands = core::json::array({copy, create});
            (void) editor.ok("editor.batch", core::json::object({{"commands", commands}}));
        }
        SUBCASE("a failed atomic batch inside a transaction, then a successful retry") {
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Tree"}}));
            (void) editor.ok("asset.create_material", material);
            const auto missing = core::json::object({{"asset", "absent.cmat"}});
            const auto fail = core::json::object({{"cmd", "asset.info"}, {"args", missing}});
            const auto commands = core::json::array({copy, fail});
            const auto response = editor.send("editor.batch", core::json::object({{"commands", commands}}));
            REQUIRE_FALSE(response.ok);
            REQUIRE(response.errorDetails.root()["failedIndex"].as_i64() == 1);
            check_tree_absent(editor);
            REQUIRE(std::filesystem::exists(marker));
            (void) editor.ok("asset.import", tree_import_args());
            (void) editor.ok("editor.end_transaction");
        }
        REQUIRE(context.undo().size() == steps + 1);
        const auto before = read_tree(folder);
        REQUIRE(std::filesystem::exists(marker));
        (void) editor.ok("history.undo");
        check_tree_absent(editor);
        CHECK_FALSE(std::filesystem::exists(marker));
        (void) editor.ok("history.redo");
        CHECK(read_tree(folder) == before);
        CHECK(std::filesystem::exists(marker));
    }

    TEST_CASE("regression - #340 reimport of an unchanged glTF retries a held mesh after cache repair") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const assets::asset_cache &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        constexpr std::string_view PATH = "models/crate.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        const core::json::document imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const std::string_view uuid = imported.root()["uuid"].as_string();

        // Leave the model unloaded so only the command can trigger the mesh retry.
        std::optional<assets::asset_id> meshId = {};
        for (const core::json::value child : imported.root()["subAssets"]) {
            if (child["type"].as_string() == renderer::MESH_ASSET_TYPE_NAME) {
                meshId = core::uuid::parse(child["uuid"].as_string());
                break;
            }
        }
        REQUIRE(meshId.has_value());
        const core::result<assets::cooked_blob> original = cache.read(*meshId);
        CONJURE_REQUIRE_OK(original);
        assets::assets_error expected = assets::assets_error::CACHE_MISS;
        SUBCASE("missing mesh blob") {
            CONJURE_REQUIRE_OK(cache.remove(*meshId));
        }
        SUBCASE("corrupt mesh payload with a readable header") {
            const std::string path = cache.blob_path(*meshId);
            core::result<std::vector<std::byte>> bytes = cache.vfs().read_file(path);
            CONJURE_REQUIRE_OK(bytes);
            REQUIRE_FALSE(bytes.value().empty());
            bytes.value().back() ^= std::byte{1};
            CONJURE_REQUIRE_OK(cache.vfs().write_file(path, bytes.value()));
            CONJURE_REQUIRE_OK(cache.read_header(*meshId));
            expected = assets::assets_error::CACHE_CORRUPT;
        }
        CONJURE_CHECK_ERROR(cache.read(*meshId), expected);
        const assets::asset_handle held = manager.load(*meshId);
        manager.flush();
        REQUIRE(held.state() == assets::asset_state::FAILED);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.last_error(*meshId)).is(expected));
        REQUIRE(held.get<renderer::mesh_asset>() == nullptr);

        const core::json::document result = editor.ok("asset.reimport", core::json::object({{"asset", uuid}}));
        REQUIRE(result.root()["status"].as_string() == "OK");
        const core::result<assets::cooked_blob> repaired = cache.read(*meshId);
        CONJURE_REQUIRE_OK(repaired);
        REQUIRE(repaired.value().header.payloadHash == original.value().header.payloadHash);
        manager.flush();
        REQUIRE(held.state() == assets::asset_state::LOADED);
        CHECK(manager.last_error(*meshId) == nullptr);
        const renderer::mesh_asset &mesh = CONJURE_REQUIRE_NOT_NULL(held.get<renderer::mesh_asset>());
        CHECK(mesh.triangle_count() == 1);
        CHECK(mesh.write_blob() == original.value().payload);
    }

    TEST_CASE("regression - #340 a successful editor import retries a failed load without a watcher") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/missing.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        write_file(file, TRIANGLE_GLTF);
        const auto imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(database.cache()).remove(*id));
        const auto held = manager.load(*id);
        manager.flush();
        REQUIRE(held.state() == assets::asset_state::FAILED);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.last_error(*id)).is(assets::assets_error::CACHE_MISS));

        std::string repaired(TRIANGLE_GLTF);
        constexpr std::string_view NAME = "triangle";
        static_assert(TRIANGLE_GLTF.find(NAME) != std::string_view::npos);
        repaired.replace(repaired.find(NAME), NAME.size(), "repaired");
        SUBCASE("reimport") {
            write_file(file, repaired);
            (void) editor.ok("asset.reimport", core::json::object({{"asset", id->to_string()}}));
        }
        SUBCASE("overwrite") {
            write_file(editor.project_directory() / "incoming.gltf", repaired);
            (void) editor.ok(
              "asset.import",
              core::json::object({{"source", "incoming.gltf"}, {"destination", PATH}, {"overwrite", true}})
            );
        }
        SUBCASE("restore") {
            const auto bytes = std::as_bytes(std::span(repaired));
            (void) editor.ok(
              "asset.restore",
              core::json::object({{"path", PATH}, {"contentBase64", support::base64_encode(bytes)}})
            );
        }
        manager.flush();
        CHECK(held.state() == assets::asset_state::LOADED);
        CHECK(manager.last_error(*id) == nullptr);
        const auto nodes = CONJURE_REQUIRE_NOT_NULL(held.get<renderer::model_asset>()).nodes();
        REQUIRE_FALSE(nodes.empty());
        CHECK(nodes.front().name == "repaired");
    }

    TEST_CASE("regression - #347 a mesh shows the second restore during a reload [parallel]") {
        editor_test::headless_editor_options options = {};
        options.engineArguments = {"--jobs", "1"};
        editor_test::headless_editor editor(options);
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/quick.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto mesh = database.find_by_path("assets://models/quick.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto held = manager.load(*mesh);
        manager.flush();
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(held.get<renderer::mesh_asset>()).triangle_count() == 1);

        // Each restore adds one primitive to the same mesh. Only the mesh is loaded, not the parent model.
        constexpr std::string_view PRIMITIVE = R"({"attributes": {"POSITION": 1}, "indices": 0})";
        constexpr usize FIRST = TRIANGLE_GLTF.find(PRIMITIVE);
        static_assert(FIRST != std::string_view::npos);
        std::string source(TRIANGLE_GLTF);
        const auto addTriangle = [&] {
            source.insert(FIRST, std::format("{}, ", PRIMITIVE));
            const auto encoded = support::base64_encode(std::as_bytes(std::span(source)));
            (void) editor.ok("asset.restore", core::json::object({{"path", PATH}, {"contentBase64", encoded}}));
        };
        addTriangle();
        editor_test::stage_asset_load(editor);
        REQUIRE(held.state() == assets::asset_state::RELOADING);
        addTriangle();
        manager.flush();
        CHECK(held.state() == assets::asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<renderer::mesh_asset>()).triangle_count() == 3);
    }

    TEST_CASE("regression - #347 a failed model shows the next reimport during a retry [parallel]") {
        editor_test::headless_editor_options options = {};
        options.engineArguments = {"--jobs", "1"};
        editor_test::headless_editor editor(options);
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/retry.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        write_file(file, TRIANGLE_GLTF);
        const auto imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(database.cache()).remove(*id));
        const auto held = manager.load(*id);
        manager.flush();
        REQUIRE(held.state() == assets::asset_state::FAILED);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.last_error(*id)).is(assets::assets_error::CACHE_MISS));

        const auto reimport = [&](std::string_view name) {
            constexpr std::string_view NAME = "triangle";
            static_assert(TRIANGLE_GLTF.find(NAME) != std::string_view::npos);
            std::string source(TRIANGLE_GLTF);
            source.replace(source.find(NAME), NAME.size(), name);
            write_file(file, source);
            (void) editor.ok("asset.reimport", core::json::object({{"asset", PATH}}));
        };
        reimport("first");
        editor_test::stage_asset_load(editor);
        REQUIRE(held.state() == assets::asset_state::LOADING);
        reimport("second");
        manager.flush();
        CHECK(held.state() == assets::asset_state::LOADED);
        CHECK(manager.last_error(*id) == nullptr);
        const auto nodes = CONJURE_REQUIRE_NOT_NULL(held.get<renderer::model_asset>()).nodes();
        REQUIRE_FALSE(nodes.empty());
        CHECK(nodes.front().name == "second");
    }

    TEST_CASE("regression - #341 switching an existing importer in place restores exact metadata on undo and redo") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        constexpr std::string_view PATH = "models/switch.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = editor.project_directory() / "assets/models/switch.gltf.meta";
        write_file(file, TRIANGLE_GLTF);
        const auto imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        const auto held = manager.load(*id);
        manager.flush();
        const auto model = held.ref<renderer::model_asset>();
        REQUIRE(model.get() != nullptr);
        const usize entries = editor.context().undo().size();
        const auto importAs = [&](std::string_view importer) {
            (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"importer", importer}}));
            manager.flush();
        };
        importAs(imported.root()["importer"].as_string());
        CHECK(editor.context().undo().size() == entries);

        // Keep legal extra whitespace so reserialising the old settings cannot pass a byte comparison.
        const std::string before = editor_test::read_text_file(meta) + "  \n";
        write_file(meta, before);
        importAs(physics::COLLISION_MESH_IMPORTER_ID);
        const std::string after = editor_test::read_text_file(meta);
        REQUIRE(after != before);
        const auto collision = held.ref<physics::collision_mesh_asset>();
        const auto checkCollision = [&]() {
            CHECK(manager.find_slot(*id) == held.slot());
            CHECK(held.type() == assets::asset_type_traits<physics::collision_mesh_asset>::id());
            CHECK(model.get() == nullptr);
            CHECK(CONJURE_REQUIRE_NOT_NULL(collision.get()).triangle_count() == 1);
            CHECK(editor_test::read_text_file(meta) == after);
        };
        checkCollision();
        REQUIRE(editor.context().undo().size() == entries + 1);
        const std::string reexported = std::string(TRIANGLE_GLTF) + "\n";
        write_file(file, reexported);
        (void) editor.ok("history.undo");
        manager.flush();
        CHECK(manager.find_slot(*id) == held.slot());
        CHECK(held.type() == assets::asset_type_traits<renderer::model_asset>::id());
        CHECK(collision.get() == nullptr);
        const auto nodes = CONJURE_REQUIRE_NOT_NULL(model.get()).nodes();
        REQUIRE_FALSE(nodes.empty());
        CHECK(nodes.front().name == "triangle");
        CHECK(editor_test::read_text_file(meta) == before);
        (void) editor.ok("history.redo");
        manager.flush();
        checkCollision();
        CHECK(editor_test::read_text_file(file) == reexported);
    }

    TEST_CASE("regression - #341 importer history recooks the current source and survives a missing file") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        constexpr std::string_view PATH = "models/current.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = editor.project_directory() / "assets/models/current.gltf.meta";
        write_file(file, TRIANGLE_GLTF);
        const auto imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        const auto held = manager.load(*id);
        manager.flush();
        const auto model = held.ref<renderer::model_asset>();
        REQUIRE(model.get() != nullptr);
        (void) editor.ok(
          "asset.import",
          core::json::object({{"source", PATH}, {"importer", physics::COLLISION_MESH_IMPORTER_ID}})
        );
        manager.flush();
        const auto collision = held.ref<physics::collision_mesh_asset>();
        CHECK(CONJURE_REQUIRE_NOT_NULL(collision.get()).bounds().min.x == doctest::Approx(0.0f));
        const std::string switched = editor_test::read_text_file(meta);
        const undo_stack &history = editor.context().undo();
        REQUIRE(history.cursor() == 1);
        const undo_entry &entry = *history.entries().front();
        REQUIRE(entry.undo.size() == 1);
        REQUIRE(entry.redo.size() == 1);
        CHECK_FALSE(entry.undo.front().args.root().contains("contentBase64"));
        CHECK_FALSE(entry.redo.front().args.root().contains("contentBase64"));

        const auto checkMissing = [&](bool undo) {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(file, error));
            // The watcher saw the deletion. A user can put the file back and retry before the next scan.
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
            const u64 revision = editor.context().revision();
            const std::string before = editor_test::read_text_file(meta);
            const auto reply = editor.send(undo ? "history.undo" : "history.redo");
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::PATH_NOT_FOUND);
            CHECK(reply.errorMessage.find(PATH) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(file, error));
            CHECK(editor_test::read_text_file(meta) == before);
            CHECK(editor.context().revision() == revision);
            CHECK(history.cursor() == (undo ? 1u : 0u));
            CHECK(history.can_undo() == undo);
            CHECK(history.can_redo() != undo);
        };
        SUBCASE("source edited in place") {
            CHECK(editor_test::read_text_file(file) == TRIANGLE_GLTF);
        }
        SUBCASE("missing before undo") {
            checkMissing(true);
        }

        std::string edited(TRIANGLE_GLTF);
        constexpr std::string_view NAME = "triangle";
        edited.replace(edited.find(NAME), NAME.size(), "edited");
        write_file(file, edited);
        const auto undone = editor.ok("history.undo");
        REQUIRE(undone.root()["applied"].as_u64() == 1);
        manager.flush();
        CHECK(editor_test::read_text_file(file) == edited);
        CHECK(collision.get() == nullptr);
        const auto nodes = CONJURE_REQUIRE_NOT_NULL(model.get()).nodes();
        REQUIRE_FALSE(nodes.empty());
        CHECK(nodes.front().name == "edited");

        SUBCASE("missing before redo") {
            checkMissing(false);
        }
        constexpr std::string_view MESH = R"("mesh": 0)";
        edited.replace(edited.find(MESH), MESH.size(), R"("mesh": 0, "translation": [4, 0, 0])");
        write_file(file, edited);
        const auto redone = editor.ok("history.redo");
        REQUIRE(redone.root()["applied"].as_u64() == 1);
        manager.flush();
        CHECK(editor_test::read_text_file(file) == edited);
        CHECK(editor_test::read_text_file(meta) == switched);
        CHECK(manager.find_slot(*id) == held.slot());
        CHECK(model.get() == nullptr);
        const auto &bounds = CONJURE_REQUIRE_NOT_NULL(collision.get()).bounds();
        CHECK(bounds.min.x == doctest::Approx(4.0f));
        CHECK(bounds.max.x == doctest::Approx(5.0f));
    }

    TEST_CASE("regression - #341 asset.restore accepts metadata alone and requires at least one payload") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/restore.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = editor.project_directory() / "assets/models/restore.gltf.meta";
        write_file(file, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const std::string original = editor_test::read_text_file(meta);
        const auto restore = [&](const std::string &bytes) {
            const std::string encoded = support::base64_encode(std::as_bytes(std::span(bytes)));
            return core::json::object({{"path", PATH}, {"metaBase64", encoded}});
        };
        CHECK(editor.fail("asset.restore", core::json::object({{"path", PATH}})) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("asset.restore", restore("not JSON")) == protocol_error_code::INVALID_ARGS);
        auto other = assets::parse_asset_meta(original);
        CONJURE_REQUIRE_OK(other);
        REQUIRE_FALSE(other.value().subAssets.empty());
        const auto child = other.value().subAssets.front().id;
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto childPath = database.asset_path_of(child);
        REQUIRE(childPath.has_value());
        other.value().id = child;
        auto childArgs = restore(assets::serialize_asset_meta(other.value()));
        childArgs.set("path", *childPath);
        CHECK(editor.fail("asset.restore", std::move(childArgs)) == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(meta) == original);
        other.value().id = core::uuid::generate();
        CHECK(editor.fail("asset.restore", restore(assets::serialize_asset_meta(other.value()))) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(meta) == original);
        const std::string changed = original + " \n";
        (void) editor.ok("asset.restore", restore(changed));
        CHECK(editor_test::read_text_file(meta) == changed);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(meta) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(meta) == changed);
        CHECK(editor_test::read_text_file(file) == TRIANGLE_GLTF);

        // A valid sidecar can still select an importer that is unavailable. Only the sidecar needs rollback.
        auto unavailable = assets::parse_asset_meta(changed);
        CONJURE_REQUIRE_OK(unavailable);
        unavailable.value().importerId = "unavailable.importer";
        editor.log().allow_errors();
        const auto refused = editor.send("asset.restore", restore(assets::serialize_asset_meta(unavailable.value())));
        CHECK_FALSE(refused.ok);
        CHECK(editor_test::read_text_file(meta) == changed);
        CHECK(editor_test::read_text_file(file) == TRIANGLE_GLTF);
        CHECK(editor.context().undo().size() == 1);
    }

    TEST_CASE("regression - #341 a failed importer switch restores the original settings and model") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        constexpr std::string_view PATH = "models/failed_switch.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = editor.project_directory() / "assets/models/failed_switch.gltf.meta";
        write_file(file, TRIANGLE_GLTF);
        const auto imported = editor.ok(
          "asset.import",
          core::json::object({{"source", PATH}, {"options", core::json::object({{"scale", 2.5}})}})
        );
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        const auto held = manager.load(*id);
        manager.flush();
        const auto model = held.ref<renderer::model_asset>();
        REQUIRE(model.get() != nullptr);
        const std::string before = editor_test::read_text_file(meta) + "  \n";
        write_file(meta, before);
        // Recooking the source with its original importer must replace the old, still loaded model.
        std::string edited(TRIANGLE_GLTF);
        constexpr std::string_view NAME = "triangle";
        edited.replace(edited.find(NAME), NAME.size(), "updated");
        write_file(file, edited);

        editor.log().allow_errors();
        const auto failSwitch = [&](std::string_view command, bool batch) {
            const std::string_view key = command == "asset.import" ? "source" : "asset";
            auto args = core::json::object({{key, PATH}, {"importer", "conjure.renderer.texture"}});
            if (!batch) {
                return editor.send(command, std::move(args));
            }
            const auto child = core::json::object({{"cmd", command}, {"args", args}});
            return editor.send("editor.batch", core::json::object({{"commands", core::json::array({child})}}));
        };
        protocol_response reply = {};
        SUBCASE("asset.import") {
            reply = failSwitch("asset.import", false);
        }
        SUBCASE("asset.reimport") {
            reply = failSwitch("asset.reimport", false);
        }
        SUBCASE("asset.import in an atomic batch") {
            reply = failSwitch("asset.import", true);
            CHECK(reply.errorDetails.root()["failedIndex"].as_i64(-1) == 0);
        }
        SUBCASE("asset.reimport in an atomic batch") {
            reply = failSwitch("asset.reimport", true);
            CHECK(reply.errorDetails.root()["failedIndex"].as_i64(-1) == 0);
        }
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("stb_image:") != std::string::npos);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor_test::read_text_file(file) == edited);
        CHECK(editor_test::read_text_file(meta) == before);
        const auto info = editor.ok("asset.info", core::json::object({{"asset", id->to_string()}}));
        CHECK(info.root()["status"].as_string() == "OK");
        CHECK(info.root()["importer"].as_string() == "conjure.renderer.gltf");
        CHECK(info.root()["settings"]["scale"].as_f64() == doctest::Approx(2.5));
        manager.flush();
        CHECK(manager.find_slot(*id) == held.slot());
        const auto nodes = CONJURE_REQUIRE_NOT_NULL(model.get()).nodes();
        REQUIRE_FALSE(nodes.empty());
        CHECK(nodes.front().name == "updated");
        CHECK(nodes.front().localTransform.scale.x == doctest::Approx(2.5f));
    }

    TEST_CASE("regression - #341 importer history follows the sidecar on disk and is independent of source size") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/outside.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = editor.project_directory() / "assets/models/outside.gltf.meta";
        write_file(file, TRIANGLE_GLTF);
        const auto options = core::json::object({{"scale", 4.0}});
        const auto imported = editor.ok("asset.import", core::json::object({{"source", PATH}, {"options", options}}));
        const std::string original = editor_test::read_text_file(meta);
        const auto importAs = [&](std::string_view importer) {
            (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"importer", importer}}));
        };
        importAs(physics::COLLISION_MESH_IMPORTER_ID);
        const undo_stack &history = editor.context().undo();
        REQUIRE(history.size() == 1);
        const usize bytes = history.entries().back()->byteSize;
        const std::string switched = editor_test::read_text_file(meta);
        REQUIRE(switched != original);
        // An external tool restored the settings before the watcher ran. The database still says collision.
        write_file(meta, original);
        SUBCASE("already the requested importer on disk") {
            importAs(imported.root()["importer"].as_string());
            CHECK(history.size() == 1);
            CHECK(editor_test::read_text_file(meta) == original);
        }
        SUBCASE("a second switch over a larger source") {
            const std::string padded = std::string(TRIANGLE_GLTF) + std::string(65536, ' ');
            write_file(file, padded);
            importAs(physics::COLLISION_MESH_IMPORTER_ID);
            REQUIRE(history.size() == 2);
            CHECK(history.entries().back()->byteSize == bytes);
            CHECK(editor_test::read_text_file(meta) == switched);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(meta) == original);
            CHECK(editor_test::read_text_file(file) == padded);
        }
    }

    TEST_CASE("regression - F734 a group refuses a sidecar that undo cannot register") {
        using status = assets::asset_record_status;
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto first = editor.ok("asset.create_material", core::json::object({{"path", "first"}}));
        (void) editor.ok("asset.create_material", core::json::object({{"path", "owner"}}));
        const auto source = editor_test::read_text_file(root / "owner.cmat");
        write_file(root / "copy.cmat", source);
        status expected = status::META_INVALID;
        std::string sidecar = {};
        SUBCASE("invalid metadata") {
            sidecar = "{";
        }
        SUBCASE("duplicate uuid") {
            sidecar = editor_test::read_text_file(root / "owner.cmat.meta");
            expected = status::DUPLICATE_UUID;
        }
        write_file(root / "copy.cmat.meta", sidecar);
        editor.log().allow_errors();   // The scan diagnoses the damaged or duplicate sidecar.
        CONJURE_REQUIRE_OK(database.scan());
        const auto copy = database.find_by_path("assets://copy.cmat");
        REQUIRE(copy.has_value());
        REQUIRE(database.status_of(*copy) == expected);
        const auto before = editor_test::capture_snapshot(editor);
        const auto revision = database.revision();
        const auto cursor = editor.context().undo().cursor();
        const auto selection = core::json::array({first.root()["uuid"].as_string(), "copy.cmat"});
        const auto reply = editor.send("asset.delete", core::json::object({{"assets", selection}}));
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("copy.cmat") != std::string::npos);
        CHECK(database.revision() == revision);
        CHECK(editor.context().undo().cursor() == cursor);
        const auto after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
    }

    TEST_CASE("regression - #341 a refused full restore keeps its only copy for retry") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets" / "materials";
        const auto file = root / "locked.cmat";
        const auto meta = root / "locked.cmat.meta";
        (void) editor.ok("asset.create_material", core::json::object({{"path", "materials/locked"}}));
        const auto original = editor_test::read_text_file(file);
        const auto sidecar = editor_test::read_text_file(meta);
        std::filesystem::path blocked = {};
        SUBCASE("the source write fails") {
            blocked = file;
            (void) editor.ok("asset.set", core::json::object({
              {"asset", "materials/locked.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
            }));
        }
        SUBCASE("the sidecar cannot be replaced") {
            blocked = meta;
            constexpr std::string_view CONTENT = R"({"name":"locked","metallicFactor":0.75})";
            (void) editor.ok("asset.restore", core::json::object({
              {"path", "materials/locked.cmat"},
              {"contentBase64", support::base64_encode(std::as_bytes(std::span(CONTENT)))},
              {"metaBase64", support::base64_encode(std::as_bytes(std::span(sidecar)))},
            }));
        }
        const auto changed = editor_test::read_text_file(file);
        REQUIRE(changed != original);
        const auto cursor = editor.context().undo().cursor();
        {
            const editor_test::replace_blocker blocker(blocked);
            if (!blocker.active()) {
                return;
            }
            const auto reply = editor.send("history.undo");
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::IO_ERROR);
            CHECK(reply.errorDetails.root()["willSkip"].as_bool());
            CHECK(editor_test::read_text_file(file) == changed);
            CHECK(editor_test::read_text_file(meta) == sidecar);
            REQUIRE(editor.context().undo().cursor() == cursor);
        }
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor_test::read_text_file(meta) == sidecar);
    }

    TEST_CASE("regression - F497 F729 an unrecorded asset step makes no inverse or replay") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        // Inspect the actual command outcome. An empty stack would not prove the payloads were never built,
        // because the dispatcher drops the whole pair when replaying a step.
        const auto takeBack = [&](std::string_view name, const core::json::document &args) {
            CAPTURE(name);
            const auto &descriptor = CONJURE_REQUIRE_NOT_NULL(context.registry().find(name));
            const auto values = args.root();
            command_invocation invocation{context, values, 0, {}, core::json::document::object(), true};
            const auto result = descriptor.handler(invocation);
            CONJURE_REQUIRE_OK(result);
            CHECK(result.value().skipRecording);
            CHECK_FALSE(result.value().inverse.has_value());
            CHECK_FALSE(result.value().replay.has_value());
        };

        const auto assetsRoot = editor.project_directory() / "assets";
        write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
        takeBack("asset.import", core::json::object({{"source", "incoming.gltf"}, {"destination", "model.gltf"}}));
        CHECK(editor_test::read_text_file(assetsRoot / "model.gltf") == TRIANGLE_GLTF);
        takeBack("asset.import", core::json::object({{"source", "model.gltf"}}));
        takeBack("asset.import", core::json::object({
          {"source", "model.gltf"},
          {"options", core::json::object({{"scale", 2.5}})},
        }));
        const auto meta = editor_test::read_text_file(assetsRoot / "model.gltf.meta");
        takeBack("asset.reimport", core::json::object({
          {"asset", "model.gltf"},
          {"importer", physics::COLLISION_MESH_IMPORTER_ID},
        }));
        REQUIRE(editor_test::read_text_file(assetsRoot / "model.gltf.meta") != meta);
        takeBack("asset.restore", core::json::object({
          {"path", "model.gltf"},
          {"metaBase64", support::base64_encode(std::as_bytes(std::span(meta)))},
        }));
        const auto info = editor.ok("asset.info", core::json::object({{"asset", "model.gltf"}}));
        CHECK(info.root()["settings"]["scale"].as_f64() == doctest::Approx(2.5));

        constexpr std::string_view MATERIAL = R"({"name":"stone","metallicFactor":0.25})";
        takeBack("asset.restore", core::json::object({
          {"path", "stone.cmat"},
          {"contentBase64", support::base64_encode(std::as_bytes(std::span(MATERIAL)))},
        }));
        CHECK(editor_test::read_text_file(assetsRoot / "stone.cmat") == MATERIAL);
        takeBack(
          "asset.set",
          core::json::object({{"asset", "stone.cmat"}, {"path", "metallicFactor"}, {"value", 0.75}})
        );
        CHECK(editor_test::read_text_file(assetsRoot / "stone.cmat").find("0.75") != std::string::npos);
        takeBack("asset.create_material", core::json::object({{"path", "new.cmat"}}));
        CHECK(std::filesystem::exists(assetsRoot / "new.cmat"));
    }

    TEST_CASE("regression - F497 F729 a batch replay still rolls back its completed asset steps") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view MATERIAL = R"({"name":"stone","metallicFactor":0.25})";
        const auto before = editor_test::capture_snapshot(editor);
        const auto restore = core::json::object({
          {"path", "stone.cmat"},
          {"contentBase64", support::base64_encode(std::as_bytes(std::span(MATERIAL)))},
        });
        const auto change = core::json::object({{"asset", "stone.cmat"}, {"path", "metallicFactor"}, {"value", 0.75}});
        const auto commands = core::json::array({
          core::json::object({{"cmd", "asset.restore"}, {"args", restore}}),
          core::json::object({{"cmd", "asset.set"}, {"args", change}}),
          core::json::object({{"cmd", "asset.info"}, {"args", core::json::object({{"asset", "missing.png"}})}}),
        });
        const command_request batch{"editor.batch", core::json::object({{"commands", commands}})};
        const auto replay = editor.context().dispatcher().dispatch_replays(std::span(&batch, 1), 0);
        REQUIRE_FALSE(replay.has_value());
        CHECK(replay.get_error().message().find("missing.png") != std::string_view::npos);
        const auto after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK_FALSE(database.find_by_path("assets://stone.cmat").has_value());
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("regression - F639 an invalid import setting reports the error and preserves the replaced asset") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        write_file(root / "assets" / "model.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "model.gltf"},
          {"options", core::json::object({{"scale", 2.5}})},
        }));
        write_file(root / "incoming.gltf", std::string(TRIANGLE_GLTF) + "\n");
        const auto before = editor_test::capture_snapshot(editor);
        editor.log().allow_errors();   // The importer diagnoses the invalid scale.
        const auto args = core::json::object({
          {"source", "incoming.gltf"},
          {"destination", "model.gltf"},
          {"overwrite", true},
          {"options", core::json::object({{"scale", 0.0}})},
        });
        SUBCASE("a command") {
            const auto reply = editor.send("asset.import", args);
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find("scale must be a positive number") != std::string::npos);
        }
        SUBCASE("a replay that needs a rollback copy but no history pair") {
            const command_request copy{"asset.import", args};
            const auto replay = editor.context().dispatcher().dispatch_replays(std::span(&copy, 1), 0);
            REQUIRE_FALSE(replay.has_value());
            CHECK(replay.get_error().message().find("scale must be a positive number") != std::string_view::npos);
        }
        const auto after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == 0);
        const auto info = editor.ok("asset.info", core::json::object({{"asset", "model.gltf"}}));
        CHECK(info.root()["status"].as_string() == "OK");
        CHECK(info.root()["settings"]["scale"].as_f64() == doctest::Approx(2.5));
    }

    TEST_CASE("regression - #341 in-place options record only real file changes") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/settings.gltf";
        const auto meta = import_triangle_with_settings(editor, PATH);
        const auto asset = core::json::object({{"asset", PATH}});
        const auto before = editor_test::read_text_file(meta);
        const undo_stack &history = editor.context().undo();
        (void) editor.ok("asset.reimport", asset);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(history.size() == 0);
        CHECK(editor_test::read_text_file(meta) == before);

        const auto args = core::json::object({
          {"source", PATH},
          {"options", core::json::object({{"weld_distance", 0.02}})},
        });
        (void) editor.ok("asset.import", args);
        REQUIRE(history.size() == 1);
        (void) editor.ok("asset.import", args);
        CHECK(history.size() == 1);
        const auto info = editor.ok("asset.info", asset);
        CHECK(info.root()["settings"]["weld_distance"].as_f64() == doctest::Approx(0.02));
        check_settings_round_trip(editor, meta, before);
    }

    TEST_CASE("regression - #341 a checked-out mesh id never returns under a second path") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/moved.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = editor.project_directory() / "assets/models/moved.gltf.meta";
        auto source = core::json::document::parse(TRIANGLE_GLTF);
        CONJURE_REQUIRE_OK(source);
        const auto triangle = core::json::document::from_value(source.value().root()["meshes"][0]);
        source.value().set("meshes", core::json::array({triangle, triangle, triangle}));
        write_file(file, source.value().to_string());
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto moved = database.find_by_path("assets://models/moved.gltf#mesh/1");
        const auto spare = database.find_by_path("assets://models/moved.gltf#mesh/2");
        REQUIRE(moved.has_value());
        REQUIRE(spare.has_value());
        const auto rendererValue = core::json::object({{"mesh", moved->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.mesh_renderer", rendererValue}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Tracked"}, {"components", components}}));
        (void) editor.ok("scene.save");
        (void) editor.ok("history.clear");
        const auto options = core::json::object({{"scale", 2.0}});
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"options", options}}));

        // A checkout moved the second mesh into the first slot and removed the other two.
        auto checkout = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(checkout);
        checkout.value().subAssets = {{"mesh/0", *moved}};
        write_file(file, TRIANGLE_GLTF);
        write_file(meta, assets::serialize_asset_meta(checkout.value()));
        (void) editor.ok("asset.reimport", core::json::object({{"asset", PATH}}));
        REQUIRE(database.find_by_path("assets://models/moved.gltf#mesh/0") == *moved);
        REQUIRE(editor.context().undo().size() == 1);

        const auto step = [&](std::string_view command) {
            const testing::log_capture logs = {};
            REQUIRE(editor.ok(command).root()["applied"].as_u64() == 1);
            CHECK(logs.count(core::log_level::WARN) == 0);
            const auto current = assets::parse_asset_meta(editor_test::read_text_file(meta));
            CONJURE_REQUIRE_OK(current);
            CHECK(CONJURE_REQUIRE_NOT_NULL(current.value().find_sub_asset("mesh/0")).id == *moved);
            CHECK(current.value().find_sub_asset("mesh/1") == nullptr);
            CHECK(CONJURE_REQUIRE_NOT_NULL(current.value().find_sub_asset("mesh/2")).id == *spare);
            const auto tracked = editor.ok("entity.get", core::json::object({{"entity", "Tracked"}}));
            const auto mesh = tracked.root()["components"]["conjure.renderer.mesh_renderer"]["mesh"];
            const auto referenced = core::uuid::parse(mesh.as_string());
            REQUIRE(referenced == moved);
            CHECK(database.find_by_path("assets://models/moved.gltf#mesh/0") == referenced);
            assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
            const auto held = manager.load(*referenced);
            manager.flush();
            CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<renderer::mesh_asset>()).triangle_count() == 1);
            return current.value().subAssets;
        };
        const auto undone = step("history.undo");
        const auto redone = step("history.redo");
        CHECK(undone == redone);
    }

    TEST_CASE("regression - #341 importer history keeps a checked-out mesh uuid and restores the saved settings") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/checkout.gltf";
        constexpr std::string_view MESH = "assets://models/checkout.gltf#mesh/0";
        const auto meta = editor.project_directory() / "assets/models/checkout.gltf.meta";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        const auto importAtScale = [&](f64 scale) {
            const auto options = core::json::object({{"scale", scale}, {"generateTangents", true}});
            (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"options", options}}));
        };
        importAtScale(1.5);
        importAtScale(2.0);

        // A checkout replaced both the settings and the uuid of a mesh present in both snapshots.
        auto outside = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(outside);
        const auto live = core::uuid::generate();
        for (auto &entry : outside.value().subAssets) {
            if (entry.subPath == "mesh/0") {
                entry.id = live;
            }
        }
        outside.value().settings.set("scale", 7.0);
        outside.value().settings.set("generateTangents", false);
        write_file(meta, assets::serialize_asset_meta(outside.value()));
        (void) editor.ok("asset.reimport", core::json::object({{"asset", PATH}}));
        REQUIRE(database.find_by_path(MESH) == live);
        REQUIRE(editor.context().undo().size() == 1);

        const auto checkStep = [&](std::string_view command, f64 scale) {
            REQUIRE(editor.ok(command).root()["applied"].as_u64() == 1);
            CHECK(database.find_by_path(MESH) == live);
            const auto current = assets::parse_asset_meta(editor_test::read_text_file(meta));
            CONJURE_REQUIRE_OK(current);
            CHECK(CONJURE_REQUIRE_NOT_NULL(current.value().find_sub_asset("mesh/0")).id == live);
            CHECK(current.value().settings.root()["scale"].as_f64() == doctest::Approx(scale));
            CHECK(current.value().settings.root()["generateTangents"].as_bool());
        };
        testing::log_capture logs = {};
        checkStep("history.undo", 1.5);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "models/checkout.gltf.meta"));
        logs.clear();
        checkStep("history.redo", 2.0);
        checkStep("history.undo", 1.5);
        CHECK(logs.count(core::log_level::WARN) == 0);

        // Another checkout before redo must also be reported, even before a reimport.
        write_file(meta, assets::serialize_asset_meta(outside.value()));
        checkStep("history.redo", 2.0);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "models/checkout.gltf.meta"));
    }

    TEST_CASE("regression - #341 undo and redo keep a saved scene's reference to a mesh added after an options edit") {
        editor_test::headless_editor editor = {};
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/expanded.gltf";
        constexpr std::string_view SECOND = "assets://models/expanded.gltf#mesh/1";
        const auto file = editor.project_directory() / "assets" / PATH;
        write_file(file, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto options = core::json::object({{"scale", 2.0}});
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"options", options}}));
        REQUIRE_FALSE(database.find_by_path(SECOND).has_value());

        // Neither side of the options edit knew the second mesh. A later export gives it a new uuid.
        auto source = core::json::document::parse(TRIANGLE_GLTF);
        CONJURE_REQUIRE_OK(source);
        const auto triangle = core::json::document::from_value(source.value().root()["meshes"][0]);
        source.value().set("meshes", core::json::array({triangle, triangle}));
        write_file(file, source.value().to_string());
        (void) editor.ok("asset.reimport", core::json::object({{"asset", PATH}}));
        const auto second = database.find_by_path(SECOND);
        REQUIRE(second.has_value());
        const auto rendererValue = core::json::object({{"mesh", second->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.mesh_renderer", rendererValue}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Extra"}, {"components", components}}));
        (void) editor.ok("scene.save");

        // Opening a scene clears history. Reopen the same saved file at each end of the round trip.
        const auto checkSavedMesh = [&] {
            (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}, {"discard", true}}));
            const auto entity = editor.ok("entity.get", core::json::object({{"entity", "Extra"}}));
            const auto mesh = entity.root()["components"]["conjure.renderer.mesh_renderer"]["mesh"];
            const auto saved = core::uuid::parse(mesh.as_string());
            REQUIRE(saved.has_value());
            CHECK(*saved == *second);
            REQUIRE(database.contains(*saved));
            assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
            const auto held = manager.load(*saved);
            manager.flush();
            CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<renderer::mesh_asset>()).triangle_count() == 1);
        };
        const auto both = core::json::object({{"count", 2}});
        REQUIRE(editor.ok("history.undo", both).root()["applied"].as_u64() == 2);
        CHECK(database.find_by_path(SECOND) == second);
        SUBCASE("saved scene after undo") {
            checkSavedMesh();
        }
        SUBCASE("saved scene after redo") {
            REQUIRE(editor.ok("history.redo", both).root()["applied"].as_u64() == 2);
            CHECK(database.find_by_path(SECOND) == second);
            checkSavedMesh();
        }
    }

    TEST_CASE("regression - #353 undo of an asset edit leaves no copy behind after an outside move") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto dir = editor.project_directory() / "assets";
        std::string name = {};
        SUBCASE("material") {
            name = "stone.cmat";
            write_file(dir / name, R"({"name": "stone", "metallicFactor": 0.25})");
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
            (void) editor.ok("asset.set", core::json::object({
              {"asset", name}, {"path", "metallicFactor"}, {"value", 0.5}
            }));
        }
        SUBCASE("prefab") {
            name = "stone.prefab.json";
            std::string uuid = {};
            const auto root = unloaded_prefab(editor, "stone", uuid);
            (void) editor.ok("component.set", sprite_size_args(root, 2.0f));
            (void) editor.ok("prefab.apply", core::json::object({{"entity", root}}));
        }
        const auto id = database.find_by_path("assets://" + name);
        REQUIRE(id.has_value());
        const std::string moved = "moved-" + name;
        const std::string bytes = editor_test::read_text_file(dir / name);
        const std::string sidecar = editor_test::read_text_file(dir / (name + ".meta"));
        std::error_code error = {};
        std::filesystem::rename(dir / name, dir / moved, error);
        REQUIRE_FALSE(error);
        std::filesystem::rename(dir / (name + ".meta"), dir / (moved + ".meta"), error);
        REQUIRE_FALSE(error);
        const auto adopted = database.add_file("assets://" + moved);
        CONJURE_REQUIRE_OK(adopted);
        REQUIRE(adopted.value() == *id);
        testing::log_capture logs = {};
        for (std::string_view command : {"history.undo", "history.redo"}) {
            CHECK(editor.ok(command).root()["applied"].as_u64() == 1);
            CHECK_FALSE(std::filesystem::exists(dir / name));
            CHECK_FALSE(std::filesystem::exists(dir / (name + ".meta")));
            CHECK(editor_test::read_text_file(dir / moved) == bytes);
            CHECK(editor_test::read_text_file(dir / (moved + ".meta")) == sidecar);
            CHECK(database.find_by_path("assets://" + moved) == id);
        }
        CHECK(logs.contains(core::log_level::WARN, moved));
    }

    TEST_CASE("regression - #353 a saved scene keeps its mesh across import replacement undo and redo") {
        const auto check = [](bool exported, bool redo) {
            CAPTURE(redo);
            CAPTURE(exported);
            editor_test::headless_editor editor = {};
            const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            constexpr std::string_view PATH = "models/expanded.gltf";
            constexpr std::string_view SECOND = "assets://models/expanded.gltf#mesh/1";
            const auto file = editor.project_directory() / "assets" / PATH;
            auto source = core::json::document::parse(TRIANGLE_GLTF);
            CONJURE_REQUIRE_OK(source);
            const auto triangle = core::json::document::from_value(source.value().root()["meshes"][0]);
            source.value().set("meshes", core::json::array({triangle, triangle}));
            const std::string expanded = source.value().to_string();
            const std::string original = exported ? std::string(TRIANGLE_GLTF) : expanded;
            const std::string replacement = original + "\n";
            write_file(file, original);
            (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
            write_file(editor.project_directory() / "replacement.gltf", replacement);
            (void) editor.ok("asset.import", core::json::object({
              {"source", "replacement.gltf"}, {"destination", PATH}, {"overwrite", true}
            }));
            if (exported) {
                // The extra mesh was written by another tool after the replacement.
                REQUIRE_FALSE(database.find_by_path(SECOND).has_value());
                write_file(file, expanded);
            } else {
                // Both versions have mesh/1. Neither saved sidecar knows its current id.
                const auto meta = editor.project_directory() / "assets/models/expanded.gltf.meta";
                auto live = assets::parse_asset_meta(editor_test::read_text_file(meta));
                CONJURE_REQUIRE_OK(live);
                for (auto &entry : live.value().subAssets) {
                    if (entry.subPath == "mesh/1") {
                        entry.id = core::uuid::generate();
                    }
                }
                write_file(meta, assets::serialize_asset_meta(live.value()));
            }
            (void) editor.ok("asset.reimport", core::json::object({{"asset", PATH}}));
            const auto second = database.find_by_path(SECOND);
            REQUIRE(second.has_value());
            const auto rendererValue = core::json::object({{"mesh", second->to_string()}});
            const auto components = core::json::object({{"conjure.renderer.mesh_renderer", rendererValue}});
            (void) editor.ok("entity.create", core::json::object({{"name", "Extra"}, {"components", components}}));
            (void) editor.ok("scene.save");

            // Opening a scene clears history. Reopen the same saved file at each end of the round trip.
            const auto checkSavedMesh = [&] {
                (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}, {"discard", true}}));
                const auto entity = editor.ok("entity.get", core::json::object({{"entity", "Extra"}}));
                const auto mesh = entity.root()["components"]["conjure.renderer.mesh_renderer"]["mesh"];
                const auto saved = core::uuid::parse(mesh.as_string());
                REQUIRE(saved.has_value());
                CHECK(*saved == *second);
                REQUIRE(database.contains(*saved));
                assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
                const auto held = manager.load(*saved);
                manager.flush();
                CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<renderer::mesh_asset>()).triangle_count() == 1);
            };
            const auto both = core::json::object({{"count", 2}});
            testing::log_capture logs = {};
            REQUIRE(editor.ok("history.undo", both).root()["applied"].as_u64() == 2);
            CHECK(editor_test::read_text_file(file) == (exported ? expanded : original));
            CHECK(database.find_by_path(SECOND) == second);
            if (redo) {
                REQUIRE(editor.ok("history.redo", both).root()["applied"].as_u64() == 2);
                CHECK(editor_test::read_text_file(file) == (exported ? expanded : replacement));
                CHECK(database.find_by_path(SECOND) == second);
            }
            if (exported) {
                CHECK(logs.contains(core::log_level::WARN, PATH));
                CHECK(logs.count(core::log_level::WARN) == 1);
            }
            checkSavedMesh();
        };
        check(false, false);
        check(false, true);
        check(true, false);
        check(true, true);
    }

    TEST_CASE("regression - #341 reimport by uuid uses the asset path in the undo label") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/label.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        const auto imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        (void) editor.ok("asset.reimport", core::json::object({
          {"asset", imported.root()["uuid"].as_string()},
          {"importer", physics::COLLISION_MESH_IMPORTER_ID},
        }));
        const undo_stack &history = editor.context().undo();
        REQUIRE(history.size() == 1);
        CHECK(history.entries().back()->label == "Reimport 'assets://models/label.gltf'");
    }

    TEST_CASE("regression - #341 a registered source can return to having no importer") {
        editor_test::headless_editor editor = {};
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "data/blob.bin";
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets" / PATH);
        const auto meta = editor.project_directory() / "assets/data/blob.bin.meta";
        // Registration and the first assignment are separate. The bytes are a PNG, but no importer claims .bin.
        const auto added = database.add_file("assets://data/blob.bin");
        CONJURE_REQUIRE_OK(added);
        const auto original = database.read_meta(added.value());
        CONJURE_REQUIRE_OK(original);
        REQUIRE(original.value().importerId.empty());
        const auto before = editor_test::read_text_file(meta) + "  \n";
        write_file(meta, before);
        const auto asset = core::json::object({{"asset", PATH}});
        const auto checkUnassigned = [&]() {
            CHECK(editor_test::read_text_file(meta) == before);
            const auto info = editor.ok("asset.info", asset);
            CHECK(info.root()["uuid"].as_string() == added.value().to_string());
            CHECK(info.root()["importer"].as_string().empty());
            CHECK(info.root()["status"].as_string() == "NO_IMPORTER");
        };
        const undo_stack &history = editor.context().undo();
        REQUIRE(history.size() == 0);
        constexpr std::string_view IMPORTER = "conjure.renderer.texture";
        const auto reimport = core::json::object({{"asset", PATH}, {"importer", IMPORTER}});
        SUBCASE("asset.import") {
            (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"importer", IMPORTER}}));
        }
        SUBCASE("asset.reimport") {
            (void) editor.ok("asset.reimport", reimport);
        }
        SUBCASE("failed first cook") {
            write_file(file, "invalid image");
            editor.log().allow_errors();
            const auto reply = editor.send("asset.reimport", reimport);
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find("stb_image:") != std::string::npos);
            CHECK(history.size() == 0);
            CHECK_FALSE(editor.context().scene_dirty());
            checkUnassigned();
            return;
        }
        REQUIRE(history.size() == 1);
        const auto assigned = editor_test::read_text_file(meta);
        REQUIRE(assigned != before);
        (void) editor.ok("history.undo");
        checkUnassigned();
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(meta) == assigned);
        const auto info = editor.ok("asset.info", asset);
        CHECK(info.root()["importer"].as_string() == IMPORTER);
        CHECK(info.root()["status"].as_string() == "OK");
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #341 a sub-asset can recook but cannot switch its primary's importer") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        constexpr std::string_view PATH = "models/shared.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto mesh = database.find_by_path("assets://models/shared.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto meta = editor.project_directory() / "assets/models/shared.gltf.meta";
        const auto before = editor_test::read_text_file(meta);
        SUBCASE("same importer rebuilds the mesh") {
            CONJURE_REQUIRE_OK(cache.remove(*mesh));
            CHECK_FALSE(cache.contains(*mesh));
            (void) editor.ok("asset.reimport", core::json::object({
              {"asset", mesh->to_string()}, {"importer", "conjure.renderer.gltf"},
            }));
            CONJURE_REQUIRE_OK(cache.read(*mesh));
        }
        SUBCASE("different importer explains the shared metadata") {
            const auto reply = editor.send("asset.reimport", core::json::object({
              {"asset", mesh->to_string()}, {"importer", physics::COLLISION_MESH_IMPORTER_ID},
            }));
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find("sub-assets share their primary's meta") != std::string::npos);
        }
        CHECK(editor_test::read_text_file(meta) == before);
        CHECK(editor.context().undo().size() == 0);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #341 a failed options-only cook restores the previous settings") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/scale.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        const auto importAtScale = [&](f64 scale) {
            return editor.send("asset.import", core::json::object({
              {"source", PATH}, {"options", core::json::object({{"scale", scale}})},
            }));
        };
        REQUIRE(importAtScale(2.5).ok);
        const auto meta = editor.project_directory() / "assets/models/scale.gltf.meta";
        const auto before = editor_test::read_text_file(meta);
        editor.log().allow_errors();
        const auto reply = importAtScale(0.0);
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("scale must be a positive number") != std::string::npos);
        CHECK(editor_test::read_text_file(meta) == before);
        CHECK(editor.context().undo().size() == 0);
        CHECK_FALSE(editor.context().scene_dirty());
        const auto info = editor.ok("asset.info", core::json::object({{"asset", PATH}}));
        CHECK(info.root()["status"].as_string() == "OK");
        CHECK(info.root()["settings"]["scale"].as_f64() == doctest::Approx(2.5));
    }

    TEST_CASE("regression - #341 reimporting a mesh reports a failed cook of its primary") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "models/shared.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto mesh = database.find_by_path("assets://models/shared.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto meta = editor.project_directory() / "assets/models/shared.gltf.meta";
        const auto before = editor_test::read_text_file(meta);
        write_file(editor.project_directory() / "assets" / PATH, "incomplete export");
        editor.log().allow_errors();
        auto args = core::json::object({{"asset", mesh->to_string()}});
        SUBCASE("same importer") {
            args.set("importer", "conjure.renderer.gltf");
        }
        SUBCASE("implicit importer") {
            REQUIRE_FALSE(args.root().contains("importer"));
        }
        const auto reply = editor.send("asset.reimport", args);
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("shared.gltf") != std::string::npos);
        CHECK(reply.errorMessage.find("failed") != std::string::npos);
        CHECK(editor_test::read_text_file(meta) == before);
        CHECK(editor.context().undo().size() == 0);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #341 adjacent blocked steps name each retry and skip in both directions") {
        const auto exercise = [](bool undo, bool countSkipped) {
            editor_test::headless_editor editor = {};
            constexpr std::string_view FIRST = "models/first.gltf";
            constexpr std::string_view SECOND = "models/second.gltf";
            (void) import_triangle_with_settings(editor, FIRST);
            (void) import_triangle_with_settings(editor, SECOND);
            for (const std::string_view path : {FIRST, SECOND}) {
                (void) editor.ok("asset.reimport", core::json::object({
                  {"asset", path}, {"importer", "conjure.renderer.gltf"},
                }));
            }
            const undo_stack &history = editor.context().undo();
            REQUIRE(history.size() == 2);
            const std::string first = history.entries()[undo ? 1u : 0u]->label;
            const std::string second = history.entries()[undo ? 0u : 1u]->label;
            REQUIRE(first != second);
            if (!undo) {
                const auto reset = editor.ok("history.undo", core::json::object({{"count", 2}}));
                REQUIRE(reset.root()["applied"].as_u64() == 2);
            }
            const std::string_view command = undo ? "history.undo" : "history.redo";
            std::error_code error = {};
            const auto assets = editor.project_directory() / "assets";
            REQUIRE(std::filesystem::remove(assets / FIRST, error));
            REQUIRE(std::filesystem::remove(assets / SECOND, error));
            const u64 revision = editor.context().revision();
            editor.clear_events();

            const auto blocked = editor.send(command);
            REQUIRE_FALSE(blocked.ok);
            CHECK(blocked.errorCode == protocol_error_code::PATH_NOT_FOUND);
            CHECK(blocked.errorDetails.root()["willSkip"].as_bool());
            CHECK(blocked.errorDetails.root()["blockedLabel"].as_string() == first);
            CHECK(history.size() == 2);

            const auto next = countSkipped
              ? editor.send(command, core::json::object({{"countSkipped", true}}))
              : editor.send(command);
            if (countSkipped) {
                REQUIRE(next.ok);
                CHECK(next.result.root()["applied"].as_u64(1) == 0);
                CHECK(next.result.root()["labels"].size() == 0);
                CHECK(next.result.root()["skipped"].size() == 1);
                CHECK(next.result.root()["skipped"][0].as_string() == first);
            } else {
                REQUIRE_FALSE(next.ok);
                CHECK(next.errorCode == protocol_error_code::PATH_NOT_FOUND);
                CHECK(next.errorDetails.root()["skipped"].size() == 1);
                CHECK(next.errorDetails.root()["skipped"][0].as_string() == first);
                CHECK(next.errorDetails.root()["willSkip"].as_bool());
                CHECK(next.errorDetails.root()["blockedLabel"].as_string() == second);
            }
            CHECK(editor.log().contains(core::log_level::WARN, first));
            CHECK(history.size() == 1);
            if (countSkipped) {
                const auto again = editor.send(command);
                REQUIRE_FALSE(again.ok);
                CHECK(again.errorDetails.root()["blockedLabel"].as_string() == second);
            }
            const auto last = editor.ok(command);
            CHECK(last.root()["applied"].as_u64(1) == 0);
            CHECK(last.root()["skipped"].size() == 1);
            CHECK(last.root()["skipped"][0].as_string() == second);
            CHECK(editor.log().contains(core::log_level::WARN, second));
            CHECK(history.size() == 0);
            CHECK(editor.context().revision() == revision);
            CHECK_FALSE(editor.context().scene_dirty());
            CHECK_FALSE(editor.saw_event("scene.changed"));
        };
        SUBCASE("undo continues to the second blocked step") {
            exercise(true, false);
        }
        SUBCASE("redo continues to the second blocked step") {
            exercise(false, false);
        }
        SUBCASE("undo one row ends after the skip") {
            exercise(true, true);
        }
        SUBCASE("redo one row ends after the skip") {
            exercise(false, true);
        }
    }

    TEST_CASE("regression - #341 a failed importer restore reports completed steps and leaves history usable") {
        enum class restore_failure {
            FIRST_COMMAND,
            AFTER_HISTORY_MOVE,
            LATER_COMMAND
        };
        const auto exercise = [](bool undo, restore_failure where) {
            editor_test::headless_editor editor = {};
            constexpr std::string_view PATH = "models/history.gltf";
            const auto meta = import_triangle_with_settings(editor, PATH);
            const auto file = editor.project_directory() / "assets" / PATH;
            const std::string older = editor.create_entity("Older");
            const std::string marker = editor.create_entity("Before");
            (void) editor.ok("history.clear");

            // Undo starts at Create and redo at Destroy. Both remove the selected entity before the missing file.
            (void) editor.ok("entity.destroy", core::json::object({{"entity", older}}));
            const auto change = core::json::object({{"asset", PATH}, {"importer", "conjure.renderer.gltf"}});
            if (where == restore_failure::LATER_COMMAND) {
                const auto reimport = core::json::object({{"cmd", "asset.reimport"}, {"args", change}});
                const auto rename = core::json::object({
                  {"cmd", "entity.rename"},
                  {"args", core::json::object({{"entity", marker}, {"name", "After"}})},
                });
                // Inverses run backwards, replays forwards. The rename must run before the restore in either case.
                const auto commands =
                  undo ? core::json::array({reimport, rename}) : core::json::array({rename, reimport});
                (void) editor.ok("editor.batch", core::json::object({{"commands", commands}}));
            } else {
                (void) editor.ok("asset.reimport", change);
            }
            const std::string newer = editor.create_entity("Newer");
            const undo_stack &history = editor.context().undo();
            REQUIRE(history.size() == 3);
            if (!undo) {
                const auto reset = editor.ok("history.undo", core::json::object({{"count", 3}}));
                REQUIRE(reset.root()["applied"].as_u64() == 3);
            }
            const std::string_view command = undo ? "history.undo" : "history.redo";
            const std::string &selected = undo ? newer : older;
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({selected})}}));
            REQUIRE(editor.ok("selection.get").root()["count"].as_u64() == 1);
            const std::string firstLabel = history.entries()[undo ? 2u : 0u]->label;
            const std::string nextLabel = history.entries()[undo ? 0u : 2u]->label;
            const std::string before = editor_test::read_text_file(meta);
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(file, error));
            if (where == restore_failure::LATER_COMMAND) {
                const auto initial = editor.ok("entity.get", core::json::object({{"entity", marker}}));
                REQUIRE(initial.root()["name"].as_string() == (undo ? "After" : "Before"));
            }
            const protocol_response reply = editor.send(command, core::json::object({{"count", 2}}));
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorDetails.root()["applied"].as_u64() == 1);
            CHECK(reply.errorDetails.root()["labels"].size() == 1);
            CHECK(reply.errorDetails.root()["labels"][0].as_string() == firstLabel);
            CHECK(editor.ok("selection.get").root()["count"].as_u64() == 0);
            const auto missing = editor.fail("entity.get", core::json::object({{"entity", selected}}));
            CHECK(missing == protocol_error_code::ENTITY_NOT_FOUND);
            CHECK(editor_test::read_text_file(meta) == before);

            CHECK(reply.errorCode == protocol_error_code::PATH_NOT_FOUND);
            CHECK(reply.errorMessage.find("skip") != std::string::npos);
            CHECK(history.size() == 3);
            CHECK(history.cursor() == (undo ? 2u : 1u));
            if (where == restore_failure::LATER_COMMAND) {
                // The rename ran and was taken back.
                const auto renamed = editor.ok("entity.get", core::json::object({{"entity", marker}}));
                CHECK(renamed.root()["name"].as_string() == (undo ? "After" : "Before"));
            }
            if (where == restore_failure::AFTER_HISTORY_MOVE) {
                // Return to the same cursor. A failure here is a fresh first attempt.
                (void) editor.ok(undo ? "history.redo" : "history.undo");
                (void) editor.ok(command);
                const auto again = editor.send(command);
                CHECK_FALSE(again.ok);
                CHECK(again.errorCode == protocol_error_code::PATH_NOT_FOUND);
                CHECK(again.errorMessage.find("skip") != std::string::npos);
                CHECK(history.size() == 3);
                CHECK(history.cursor() == (undo ? 2u : 1u));
            }

            // The blocked step is skipped on this consecutive failure.
            const auto next = editor.ok(command);
            CHECK(next.root()["applied"].as_u64() == 1);
            CHECK(next.root()["labels"].size() == 1);
            CHECK(next.root()["labels"][0].as_string() == nextLabel);
            CHECK(history.size() == 2);
            CHECK(history.cursor() == (undo ? 0u : 2u));
            const auto restored = editor.ok("entity.get", core::json::object({{"entity", undo ? older : newer}}));
            CHECK(restored.root()["name"].as_string() == (undo ? "Older" : "Newer"));
            CHECK(editor_test::read_text_file(meta) == before);
        };
        SUBCASE("undo skips the second consecutive failure") {
            exercise(true, restore_failure::FIRST_COMMAND);
        }
        SUBCASE("redo skips the second consecutive failure") {
            exercise(false, restore_failure::FIRST_COMMAND);
        }
        SUBCASE("a history change resets the undo warning") {
            exercise(true, restore_failure::AFTER_HISTORY_MOVE);
        }
        SUBCASE("a history change resets the redo warning") {
            exercise(false, restore_failure::AFTER_HISTORY_MOVE);
        }
        SUBCASE("undo takes back a group that fails at a later command") {
            exercise(true, restore_failure::LATER_COMMAND);
        }
        SUBCASE("redo takes back a group that fails at a later command") {
            exercise(false, restore_failure::LATER_COMMAND);
        }
    }

    TEST_CASE("regression - F756 a group that was taken back runs as a whole once the missing file is there again") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/history.gltf";
        const auto meta = import_triangle_with_settings(editor, PATH);
        const auto file = editor.project_directory() / "assets" / PATH;
        const std::string marker = editor.create_entity("Before");
        const auto name = [&editor, &marker]() {
            const auto entity = editor.ok("entity.get", core::json::object({{"entity", marker}}));
            return std::string(entity.root()["name"].as_string());
        };
        const std::string oldSettings = editor_test::read_text_file(meta);
        bool undo = true;
        SUBCASE("undo") {
        }
        SUBCASE("redo") {
            undo = false;
        }
        const auto reimport = core::json::object({
          {"cmd", "asset.reimport"},
          {"args", core::json::object({{"asset", PATH}, {"importer", "conjure.renderer.gltf"}})},
        });
        const auto rename = core::json::object({
          {"cmd", "entity.rename"},
          {"args", core::json::object({{"entity", marker}, {"name", "After"}})},
        });
        // The rename runs before the restore, which needs the file, in either direction.
        const auto commands = undo ? core::json::array({reimport, rename}) : core::json::array({rename, reimport});
        (void) editor.ok("editor.batch", core::json::object({{"commands", commands}}));
        const std::string newSettings = editor_test::read_text_file(meta);
        REQUIRE(newSettings != oldSettings);
        const undo_stack &history = editor.context().undo();
        const usize steps = history.size();
        const std::string_view command = undo ? "history.undo" : "history.redo";
        if (!undo) {
            (void) editor.ok("history.undo");
        }
        const usize cursor = history.cursor();
        const auto away = editor.project_directory() / "history.gltf";
        std::filesystem::rename(file, away);
        CHECK(editor.fail(command) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(name() == (undo ? "After" : "Before"));
        CHECK(history.size() == steps);
        CHECK(history.cursor() == cursor);

        std::filesystem::rename(away, file);
        const auto done = editor.ok(command);
        CHECK(done.root()["applied"].as_u64() == 1);
        CHECK(done.root()["skipped"].size() == 0);
        CHECK(name() == (undo ? "Before" : "After"));
        // The renderer added a mesh. Undo restores all old settings but keeps the mesh's identity.
        auto expected = assets::parse_asset_meta(undo ? oldSettings : newSettings);
        CONJURE_REQUIRE_OK(expected);
        const auto current = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(current);
        if (undo) {
            REQUIRE(expected.value().subAssets.empty());
            expected.value().subAssets = current.value().subAssets;
        }
        CHECK(editor_test::read_text_file(meta) == assets::serialize_asset_meta(expected.value()));
        CHECK(history.size() == steps);
        CHECK(history.cursor() == (undo ? cursor - 1 : cursor + 1));
    }

    TEST_CASE("regression - #341 a failed metadata cook keeps the step clean and retryable after rollback") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/restore_settings.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = import_triangle_with_settings(editor, PATH);
        const auto asset = core::json::object({{"asset", PATH}, {"importer", "conjure.renderer.gltf"}});
        (void) editor.ok("asset.reimport", asset);
        const undo_stack &history = editor.context().undo();
        REQUIRE(history.cursor() == 1);

        // The source became invalid after the change. Both the restore and the recovery cook will fail.
        const auto before = editor_test::read_text_file(meta);
        const u64 revision = editor.context().revision();
        write_file(file, "incomplete export");
        editor.log().allow_errors();
        editor.clear_events();
        const auto failed = editor.send("history.undo");
        CHECK_FALSE(failed.ok);
        CHECK(failed.errorMessage.find("skip") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == "incomplete export");
        CHECK(editor_test::read_text_file(meta) == before);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK_FALSE(editor.saw_event("scene.changed"));
        CHECK(editor.context().revision() == revision);
        REQUIRE(history.cursor() == 1);
        write_file(file, TRIANGLE_GLTF);
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(history.cursor() == 0);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #341 a present but unreadable source leaves importer undo clean and retryable") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/unreadable.gltf";
        const auto file = editor.project_directory() / "assets" / PATH;
        const auto meta = import_triangle_with_settings(editor, PATH);
        const auto original = editor_test::read_text_file(meta);
        const auto options = core::json::object({{"weld_distance", 0.02}});
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}, {"options", options}}));
        const auto before = editor_test::read_text_file(meta);
        REQUIRE(before != original);
        const undo_stack &history = editor.context().undo();
        const u64 revision = editor.context().revision();
        editor.clear_events();
        {
            const source_read_blocker blocker(file);
            const bool readable = std::ifstream(file, std::ios::binary).is_open();
            if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                if (readable) {
                    MESSAGE("This account can read files without read permission. The unreadable case did not run.");
                    return;
                }
            }
            REQUIRE_FALSE(readable);
            REQUIRE(std::filesystem::is_regular_file(file));
            const auto reply = editor.send("history.undo");
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::IO_ERROR);
            CHECK(reply.errorMessage.find(PATH) != std::string::npos);
            CHECK(editor_test::read_text_file(meta) == before);
            CHECK_FALSE(editor.context().scene_dirty());
            CHECK_FALSE(editor.saw_event("scene.changed"));
            CHECK(editor.context().revision() == revision);
            REQUIRE(history.cursor() == 1);
        }
        CHECK(editor_test::read_text_file(file) == TRIANGLE_GLTF);
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(history.cursor() == 0);
        CHECK(editor_test::read_text_file(meta) == original);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #341 a locked sidecar leaves metadata undo clean and retryable") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/locked.gltf";
        const auto meta = import_triangle_with_settings(editor, PATH);
        const auto original = editor_test::read_text_file(meta);
        (void) editor.ok("asset.reimport", core::json::object({
          {"asset", PATH}, {"importer", "conjure.renderer.gltf"},
        }));
        const auto before = editor_test::read_text_file(meta);
        REQUIRE(before != original);
        const undo_stack &history = editor.context().undo();
        const u64 revision = editor.context().revision();
        editor.clear_events();
        {
            const editor_test::replace_blocker blocker(meta);
            if (!blocker.active()) {
                return;
            }
            const auto reply = editor.send("history.undo");
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::IO_ERROR);
            CHECK(reply.errorMessage.find("skip") != std::string::npos);
            CHECK(editor_test::read_text_file(meta) == before);
            CHECK_FALSE(editor.context().scene_dirty());
            CHECK_FALSE(editor.saw_event("scene.changed"));
            CHECK(editor.context().revision() == revision);
            REQUIRE(history.cursor() == 1);
        }
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(history.cursor() == 0);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #341 a reimport switch in Play becomes a file edit at stop") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view PATH = "models/settings.gltf";
        const auto meta = import_triangle_with_settings(editor, PATH);
        const auto asset = core::json::object({{"asset", PATH}});
        const auto before = editor_test::read_text_file(meta);
        const undo_stack &history = editor.context().undo();
        (void) editor.ok("play.start");
        const auto args = core::json::object({{"asset", PATH}, {"importer", "conjure.renderer.gltf"}});
        SUBCASE("direct command") {
            (void) editor.ok("asset.reimport", args);
        }
        SUBCASE("inside a batch") {
            const auto change = core::json::object({{"cmd", "asset.reimport"}, {"args", args}});
            (void) editor.ok("editor.batch", core::json::object({{"commands", core::json::array({change})}}));
        }
        CHECK(history.size() == 0);
        CHECK(editor.context().play().kept_file_edits() == 1);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        REQUIRE(history.size() == 1);
        CHECK(history.entries().back()->label == "File changes during play");
        CHECK(editor.ok("asset.info", asset).root()["importer"].as_string() == "conjure.renderer.gltf");
        // The renderer added a mesh. Undo restores all old settings but keeps the mesh's identity.
        auto expected = assets::parse_asset_meta(before);
        CONJURE_REQUIRE_OK(expected);
        const auto current = assets::parse_asset_meta(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(current);
        REQUIRE(expected.value().subAssets.empty());
        REQUIRE(current.value().find_sub_asset("mesh/0") != nullptr);
        expected.value().subAssets = current.value().subAssets;
        check_settings_round_trip(editor, meta, assets::serialize_asset_meta(expected.value()));
    }

    TEST_CASE("regression - A9-2 asset.import, undo and redo refresh and re-type a loaded glTF in place") {
        editor_test::headless_editor editor = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        constexpr std::string_view PATH = "models/crate.gltf";
        write_file(editor.project_directory() / "assets" / PATH, TRIANGLE_GLTF);
        const core::json::document imported = editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const std::optional<assets::asset_id> id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        const assets::asset_handle held = manager.load(*id);
        manager.flush();
        const assets::asset_ref<renderer::model_asset> model = held.ref<renderer::model_asset>();
        constexpr std::string_view SOURCE = "incoming/crate.gltf";
        constexpr std::string_view NAME = "triangle";
        static_assert(TRIANGLE_GLTF.find(NAME) != std::string_view::npos);
        std::string renamed(TRIANGLE_GLTF);
        renamed.replace(renamed.find(NAME), NAME.size(), "renamed");
        write_file(editor.project_directory() / SOURCE, renamed);
        const u32 version = held.version();
        const auto checkModel = [&](std::string_view name, u32 reloads) {
            manager.flush();
            const auto nodes = CONJURE_REQUIRE_NOT_NULL(model.get()).nodes();
            REQUIRE_FALSE(nodes.empty());
            CHECK(nodes.front().name == name);
            CHECK(held.version() == version + reloads);
        };
        (void) editor.ok(
          "asset.import",
          core::json::object({{"source", SOURCE}, {"destination", PATH}, {"overwrite", true}})
        );
        checkModel("renamed", 1);
        (void) editor.ok("history.undo");
        checkModel(NAME, 2);
        (void) editor.ok("history.redo");
        checkModel("renamed", 3);

        // A scene binds by UUID, so a field expecting collision geometry can already point at this slot.
        const assets::asset_ref<physics::collision_mesh_asset> collision(*id, manager.bind_slot(*id));
        const renderer::model_asset &loaded = CONJURE_REQUIRE_NOT_NULL(model.get());
        REQUIRE_FALSE(loaded.meshes().empty());
        const assets::asset_handle mesh = manager.load(loaded.meshes().front());
        manager.flush();
        REQUIRE(mesh.state() == assets::asset_state::LOADED);
        const u32 meshVersion = mesh.version();
        CHECK(collision.get() == nullptr);

        const auto checkCollision = [&]() {
            manager.flush();
            CHECK(manager.find_slot(*id) == held.slot());
            CHECK(held.type() == assets::asset_type_traits<physics::collision_mesh_asset>::id());
            CHECK(model.get() == nullptr);
            CHECK(collision.get() != nullptr);
        };
        const core::json::document replaced = editor.ok(
          "asset.import",
          core::json::object({
            {"source", SOURCE},
            {"destination", PATH},
            {"overwrite", true},
            {"importer", physics::COLLISION_MESH_IMPORTER_ID},
          })
        );
        CHECK(replaced.root()["replaced"].as_bool());
        CHECK(replaced.root()["uuid"].as_string() == id->to_string());
        checkCollision();

        (void) editor.ok("history.undo");
        manager.flush();
        CHECK(manager.find_slot(*id) == held.slot());
        CHECK(held.type() == assets::asset_type_traits<renderer::model_asset>::id());
        CHECK(model.get() != nullptr);
        CHECK(collision.get() == nullptr);
        CHECK(mesh.version() == meshVersion + 1);   // the restored importer also recreated its sub-asset

        SUBCASE("redo restores the replacement's importer") {
            (void) editor.ok("history.redo");
        }
        SUBCASE("import as in place changes the restored model's importer") {
            (void) editor.ok(
              "asset.import",
              core::json::object({{"source", PATH}, {"importer", physics::COLLISION_MESH_IMPORTER_ID}})
            );
        }
        checkCollision();
    }

    TEST_CASE("regression - code sweep F137 asset.import makes a glTF a render model, collision only when asked") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path models = editor.project_directory() / "assets" / "models";
        write_file(models / "crate.gltf", TRIANGLE_GLTF);
        write_file(models / "crate_collision.gltf", TRIANGLE_GLTF);

        // By extension a glTF is a render model, whatever else can read it.
        const core::json::document model = editor.ok(
          "asset.import",
          core::json::object({{"source", "models/crate.gltf"}})
        );
        CHECK(model.root()["type"].as_string() == "conjure.renderer.model");
        CHECK(model.root()["importer"].as_string() == "conjure.renderer.gltf");
        CHECK(model.root()["status"].as_string() == "OK");
        CHECK(model.root()["subAssets"].size() >= 1);

        // "Import as": the importer is named, so the same format becomes collision geometry.
        const core::json::document collision = editor.ok(
          "asset.import",
          core::json::object({
            {"source", "models/crate_collision.gltf"},
            {"importer", "conjure.physics.collision_mesh_importer"},
            {"options", core::json::object({{"weld_distance", 0.01}})},
          })
        );
        const std::string collisionUuid = std::string(collision.root()["uuid"].as_string());
        CHECK(collision.root()["type"].as_string() == "conjure.physics.collision_mesh");
        CHECK(collision.root()["importer"].as_string() == "conjure.physics.collision_mesh_importer");
        CHECK(collision.root()["status"].as_string() == "OK");
        // The options are settings of the importer that ran, on top of its defaults.
        const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", collisionUuid}}));
        CHECK(info.root()["settings"]["weld_distance"].as_f64(0.0) == doctest::Approx(0.01));

        // "Reimport as" switches an asset back and keeps its uuid.
        const core::json::document switched = editor.ok(
          "asset.reimport",
          core::json::object({{"asset", collisionUuid}, {"importer", "conjure.renderer.gltf"}})
        );
        CHECK(switched.root()["uuid"].as_string() == collisionUuid);
        CHECK(switched.root()["type"].as_string() == "conjure.renderer.model");
        CHECK(switched.root()["importer"].as_string() == "conjure.renderer.gltf");
        // A plain reimport afterwards keeps the importer the .meta now names.
        const core::json::document again = editor.ok("asset.reimport", core::json::object({{"asset", collisionUuid}}));
        CHECK(again.root()["importer"].as_string() == "conjure.renderer.gltf");

        // An importer that is not registered is the caller's mistake and changes nothing.
        CHECK(editor.fail(
          "asset.reimport",
          core::json::object({{"asset", collisionUuid}, {"importer", "conjure.nope"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.import",
          core::json::object({{"source", "models/crate.gltf"}, {"importer", 7}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.ok(
          "asset.info",
          core::json::object({{"asset", collisionUuid}})
        ).root()["importer"].as_string() == "conjure.renderer.gltf");
    }

    TEST_CASE("regression - prefab.unpack preserves nested instances across undo, redo and batch rollback") {
        editor_test::headless_editor editor = {};
        const std::string outer = editor.create_entity("Outer");
        const std::string tail = editor.create_entity("Tail", outer);
        (void) editor.ok("prefab.create", core::json::object({{"entity", outer}, {"path", "prefabs/outer"}}));

        // Both nested subtrees precede Tail. Stopping at the first nested root would lose Tail's link on undo.
        const std::string first = editor.create_entity("First");
        const std::string left = editor.create_entity("Left", first);
        (void) editor.ok("prefab.create", core::json::object({{"entity", first}, {"path", "prefabs/first"}}));
        const std::string plain = editor.create_entity("Added later", first);
        const std::string second = editor.create_entity("Second");
        const std::string right = editor.create_entity("Right", second);
        (void) editor.ok("prefab.create", core::json::object({{"entity", second}, {"path", "prefabs/second"}}));
        (void) editor.ok(
          "entity.set_parent",
          core::json::object({{"entity", first}, {"parent", outer}, {"index", 0}})
        );
        (void) editor.ok(
          "entity.set_parent",
          core::json::object({{"entity", second}, {"parent", outer}, {"index", 1}})
        );

        const auto linked = [&editor](const std::string &guid) {
            const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            return info.root()["components"].contains("conjure.scene.prefab_link");
        };
        REQUIRE(linked(tail));
        REQUIRE_FALSE(linked(plain));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        SUBCASE("undo and redo a nonrecursive unpack") {
            const core::json::document reply = editor.ok("prefab.unpack", core::json::object({{"entity", outer}}));
            CHECK(reply.root()["entities"].as_i64() == 7);
            CHECK_FALSE(is_instance(editor, outer));
            CHECK_FALSE(linked(outer));
            CHECK_FALSE(linked(tail));
            CHECK(is_instance(editor, first));
            CHECK(is_instance(editor, second));
            CHECK(linked(first));
            CHECK(linked(second));
            CHECK(linked(left));
            CHECK(linked(right));
            CHECK_FALSE(linked(plain));
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            (void) editor.ok("history.undo");
            const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == undone, editor_test::describe_difference(before, undone));
            (void) editor.ok("history.redo");
            const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == redone, editor_test::describe_difference(after, redone));
        }
        SUBCASE("a second unpack fails and the batch rolls the first one back") {
            const core::json::document unpack = core::json::object({
              {"cmd", "prefab.unpack"},
              {"args", core::json::object({{"entity", outer}})},
            });
            const protocol_response batch = editor.send(
              "editor.batch",
              core::json::object({{"commands", core::json::array({unpack, unpack})}})
            );
            REQUIRE_FALSE(batch.ok);
            CHECK(batch.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(batch.errorDetails.root()["failedIndex"].as_i64() == 1);
            const editor_test::editor_snapshot restored = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == restored, editor_test::describe_difference(before, restored));
        }
    }

    TEST_CASE("prefab.create - a whole placed copy belongs to the new prefab after closing and reopening") {
        placed_wheel wheel;
        const auto next = wheel.create(wheel.copy, "wheel_b");
        REQUIRE(next != wheel.original);
        const auto path = prefab_file(wheel.editor, "wheel_b");
        const auto file = core::json::document::parse(editor_test::read_text_file(path));
        CONJURE_REQUIRE_OK(file);
        const auto entries = file->root()["archive"]["entities"];
        REQUIRE(entries.size() == 1);
        CHECK_FALSE(entries[0]["components"].contains("conjure.scene.prefab_instance"));
        const auto fresh = wheel.place(next);
        CHECK(wheel.owner(fresh) == next);
        wheel.reopen();
        CHECK(wheel.owner(fresh) == next);
        CHECK(wheel.owner(wheel.copy) == next);
        CHECK(wheel.owner(wheel.source) == wheel.original);
    }

    TEST_CASE("prefab.create - an inner instance keeps its own marker inside a copied prefab") {
        placed_wheel wheel;
        const auto hub = wheel.create(wheel.editor.create_entity("Hub"), "hub");
        (void) wheel.editor.ok("prefab.instantiate", core::json::object({{"prefab", hub}, {"parent", wheel.copy}}));
        const auto next = wheel.create(wheel.copy, "wheel_b");
        const auto path = prefab_file(wheel.editor, "wheel_b");
        const auto file = core::json::document::parse(editor_test::read_text_file(path));
        CONJURE_REQUIRE_OK(file);
        const auto entries = file->root()["archive"]["entities"];
        REQUIRE(entries.size() == 2);
        CHECK_FALSE(entries[0]["components"].contains("conjure.scene.prefab_instance"));
        CHECK(entries[1]["components"]["conjure.scene.prefab_instance"]["prefab"].as_string() == hub);
        const auto fresh = wheel.place(next);
        const auto members = member_guids(wheel.editor, fresh);
        REQUIRE(members.size() == 1);
        CHECK(wheel.owner(fresh) == next);
        CHECK(wheel.owner(members.front()) == hub);
    }

    TEST_CASE("prefab.apply - a copy made from a placed wheel changes only the new prefab") {
        placed_wheel wheel;
        const auto next = wheel.create(wheel.copy, "wheel_b");
        const auto fresh = wheel.place(next);
        CHECK(prefab_link_of(wheel.editor, fresh) == wheel.copy);
        wheel.check_apply(fresh, next);
    }

    TEST_CASE("prefab.instantiate - an older file with the first wheel's marker owns only its new copies") {
        placed_wheel wheel;
        // Reproduce the old capture. The entry has the placed object's guid, but both marks point back.
        auto legacy = core::json::document::parse(wheel.originalBytes);
        CONJURE_REQUIRE_OK(legacy);
        auto &file = legacy.value();
        const std::string root = "/archive/entities/0/components/conjure.scene.";
        REQUIRE(file.set_pointer(root + "guid/value", wheel.copy));
        REQUIRE(file.set_pointer(root + "prefab_instance", core::json::object({{"prefab", wheel.original}})));
        REQUIRE(file.set_pointer(root + "prefab_link", core::json::object({{"assetGuid", wheel.source}})));
        const auto path = prefab_file(wheel.editor, "wheel_b");
        const auto text = file.to_string();
        write_file(path, text);
        const auto imported = wheel.editor.ok("asset.import", core::json::object({{"source", "wheel_b.prefab.json"}}));
        const std::string next(imported.root()["uuid"].as_string());
        REQUIRE(next != wheel.original);
        const auto placed = wheel.editor.ok("prefab.instantiate", core::json::object({{"prefab", next}, {"count", 2}}));
        const auto guids = placed.root()["guids"];
        REQUIRE(guids.size() == 2);
        wheel.reopen();
        for (const auto guid : guids) {
            CHECK(wheel.owner(guid.as_string()) == next);
            CHECK(prefab_link_of(wheel.editor, guid.as_string()) == wheel.copy);
        }
        CHECK(wheel.owner(wheel.copy) == wheel.original);
        CHECK(editor_test::read_text_file(path) == text);
        wheel.check_apply(std::string(guids[0].as_string()), next);
        CHECK(wheel.owner(wheel.copy) == wheel.original);
    }

    TEST_CASE("prefab.create - Undo and Redo restore both owners and files for a placed copy") {
        placed_wheel wheel;
        auto &editor = wheel.editor;
        const auto cursor = editor.context().undo().cursor();
        const auto next = wheel.create(wheel.copy, "wheel_b");
        const auto file = prefab_file(editor, "wheel_b");
        const auto meta = prefab_meta_file(editor, "wheel_b");
        const auto bytes = editor_test::read_text_file(file);
        const auto sidecar = editor_test::read_text_file(meta);
        REQUIRE(editor.context().undo().cursor() == cursor + 1);
        CHECK(wheel.owner(wheel.copy) == next);
        CHECK(prefab_link_of(editor, wheel.copy) == wheel.copy);
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK_FALSE(std::filesystem::exists(meta));
        CHECK(wheel.owner(wheel.copy) == wheel.original);
        CHECK(prefab_link_of(editor, wheel.copy) == wheel.source);
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(editor_test::read_text_file(file) == bytes);
        CHECK(editor_test::read_text_file(meta) == sidecar);
        CHECK(wheel.owner(wheel.copy) == next);
        CHECK(prefab_link_of(editor, wheel.copy) == wheel.copy);
        CHECK(wheel.owner(wheel.source) == wheel.original);
        CHECK(editor_test::read_text_file(prefab_file(editor, "wheel")) == wheel.originalBytes);
    }

    TEST_CASE("prefab.create - a change of owner alone still cancels pending Create") {
        placed_wheel wheel;
        auto &editor = wheel.editor;
        const auto other = wheel.create(editor.create_entity("Other"), "other");
        const auto guid = core::uuid::parse(wheel.copy);
        const auto id = core::uuid::parse(other);
        REQUIRE(guid.has_value());
        REQUIRE(id.has_value());
        const auto cursor = editor.context().undo().cursor();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch(
          "prefab.create", core::json::object({{"entity", wheel.copy}, {"path", "wheel_b"}})
        ).has_value());
        const auto root = editor.scene().find_guid(*guid);
        auto &marker = CONJURE_REQUIRE_NOT_NULL(editor.context().world().get<scene::prefab_instance>(root));
        auto &assets = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        marker.prefab = assets.bind<scene::prefab_asset>(*id);
        const auto reply = client.wait();
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::STALE_STATE);
        CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "wheel_b")));
        CHECK_FALSE(std::filesystem::exists(prefab_meta_file(editor, "wheel_b")));
        CHECK(wheel.owner(wheel.copy) == other);
        CHECK(editor.context().undo().cursor() == cursor);
    }

    TEST_CASE("prefab.* - create, instantiate, apply and unpack with undo at every step") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string child = editor.create_entity("Marker", root);
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", root},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({0.9f, 0.9f})}})},
          })
        );
        const editor_test::editor_snapshot plain = editor_test::capture_snapshot(editor);

        const core::json::document created = editor.ok(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        );
        const std::string uuid = std::string(created.root()["uuid"].as_string());
        CHECK(created.root()["path"].as_string() == "assets://prefabs/cell.prefab.json");
        CHECK(created.root()["guid"].as_string() == root);
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json"));
        core::json::document info = editor.ok("entity.get", core::json::object({{"entity", root}}));
        CHECK(info.root()["components"].contains("conjure.scene.prefab_instance"));
        const editor_test::editor_snapshot marked = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot unmarked = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(plain == unmarked, editor_test::describe_difference(plain, unmarked));
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot remarked = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(marked == remarked, editor_test::describe_difference(marked, remarked));

        const core::json::document instantiated = editor.ok(
          "prefab.instantiate",
          core::json::object({
            {"prefab", uuid},
            {"count", 3},
            {"name", "Copy"},
            {"transform", core::json::object({{"position", core::json::array({5.0f, 0.0f, 0.0f})}})},
          })
        );
        REQUIRE(instantiated.root()["guids"].size() == 3);
        CHECK(editor.scene().world().entity_count() == 8);
        const std::string copy = std::string(instantiated.root()["guids"][0].as_string());
        info = editor.ok("entity.get", core::json::object({{"entity", copy}}));
        CHECK(info.root()["name"].as_string() == "Copy");
        CHECK(info.root()["children"].size() == 1);
        CHECK(info.root()["components"].contains("conjure.scene.prefab_instance"));
        CHECK(
          info.root()["components"]["conjure.scene.local_transform"]["position"][0].as_f32() == doctest::Approx(5.0f)
        );
        const editor_test::editor_snapshot withCopies = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 2);
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot copiesAgain = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(withCopies == copiesAgain, editor_test::describe_difference(withCopies, copiesAgain));
        (void) editor.ok("entity.get", core::json::object({{"entity", copy}}));

        // Apply: a change to the instance is written into the asset file.
        const std::string fileBefore = editor_test::read_text_file(
          editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json"
        );
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", copy}, {"path", "sprite.size"}, {"value", core::json::array({2.0f, 2.0f})}})
        );
        const core::json::document applied = editor.ok("prefab.apply", core::json::object({{"entity", copy}}));
        CHECK(applied.root()["uuid"].as_string() == uuid);
        const std::string fileAfter = editor_test::read_text_file(
          editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json"
        );
        CHECK(fileAfter != fileBefore);
        CHECK(fileAfter.find("2.0") != std::string::npos);
        (void) editor.ok("history.undo");
        CHECK(
          editor_test::read_text_file(
            editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json"
          ) == fileBefore
        );
        CHECK(editor.fail(
          "prefab.apply",
          core::json::object({{"entity", editor.create_entity("Unlinked")}})
        ) == protocol_error_code::INVALID_ARGS);

        // Unpack: the markers go and come back.
        const editor_test::editor_snapshot packed = editor_test::capture_snapshot(editor);
        const core::json::document unpacked = editor.ok("prefab.unpack", core::json::object({{"entity", copy}}));
        CHECK(unpacked.root()["entities"].as_i64() == 2);
        info = editor.ok("entity.get", core::json::object({{"entity", copy}}));
        CHECK_FALSE(info.root()["components"].contains("conjure.scene.prefab_instance"));
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot repacked = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(packed == repacked, editor_test::describe_difference(packed, repacked));
        CHECK(editor.fail(
          "prefab.unpack",
          core::json::object({{"entity", editor.create_entity("Loose")}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "prefab.instantiate",
          core::json::object({{"prefab", "prefabs/missing"}})
        ) == protocol_error_code::ASSET_NOT_FOUND);
        CHECK(editor.fail(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep F736 prefab commands load their prefab without a blocking load") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        const std::optional<core::uuid> id = core::uuid::parse(uuid);
        REQUIRE(id.has_value());
        assets::asset_manager *manager = editor.context().assets();
        editor_test::parked_client client(editor);
        const testing::log_capture logs = {};

        SUBCASE("a prefab that is not resident is loaded over frames and nothing changes before it is there") {
            const usize entities = editor.scene().world().entity_count();
            const u64 revision = editor.context().revision();
            const usize entries = editor.context().undo().size();
            std::optional<protocol_response> immediate = std::nullopt;
            {
                // Dispatched inside a frame, where a blocking load would log its hitch WARN.
                const asset_frame_scope frame(*manager);
                immediate = client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            }
            CHECK_FALSE(immediate.has_value());
            CHECK(manager->state_of(*id) != assets::asset_state::LOADED);
            CHECK(editor.scene().world().entity_count() == entities);
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == entries);
            const protocol_response answered = client.wait();
            REQUIRE(answered.ok);
            REQUIRE(answered.result.root()["guids"].size() == 1);
            CHECK(answered.result.root()["revision"].as_u64() == revision + 1);
            CHECK(sprite_width(editor, std::string(answered.result.root()["guids"][0].as_string())) ==
              doctest::Approx(0.9f));
            CHECK(editor.scene().world().entity_count() == entities + 1);
            CHECK(editor.context().undo().size() == entries + 1);
            CHECK(manager->state_of(*id) == assets::asset_state::LOADED);
        }
        SUBCASE("a resident prefab answers inside the dispatch") {
            (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            REQUIRE(manager->state_of(*id) == assets::asset_state::LOADED);
            const asset_frame_scope frame(*manager);
            const std::optional<protocol_response> made =
              client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            REQUIRE(made.has_value());
            CHECK(made->ok);
            (void) editor.ok("component.set", sprite_size_args(root, 2.0f));
            const std::optional<protocol_response> applied =
              client.dispatch("prefab.apply", core::json::object({{"entity", root}}));
            REQUIRE(applied.has_value());
            CHECK(applied->ok);
        }
        SUBCASE("a prefab reloading after prefab.apply is waited for, so the next instance holds the applied state") {
            // The prefab is not resident: this apply loads it over frames, writes the file and starts a reload.
            (void) editor.ok("component.set", sprite_size_args(root, 2.0f));
            (void) editor.ok("prefab.apply", core::json::object({{"entity", root}}));
            // That reply arrives a frame after the reload started, and a worker may finish the reload before that
            // frame finalises it, so its state is not known here (code sweep FT2). Once it has finished, an apply
            // of the resident prefab answers inside its dispatch: no frame runs before the check, and only a frame
            // finalises a reload, so the prefab is RELOADING, still holding the payload of the first apply.
            REQUIRE(editor_test::pump_until(editor, [manager, &id]() {
                return assets::is_terminal(manager->state_of(*id));
            }));
            REQUIRE(manager->state_of(*id) == assets::asset_state::LOADED);
            (void) editor.ok("component.set", sprite_size_args(root, 3.0f));
            std::optional<protocol_response> applied = std::nullopt;
            std::optional<protocol_response> immediate = std::nullopt;
            {
                const asset_frame_scope frame(*manager);
                applied = client.dispatch("prefab.apply", core::json::object({{"entity", root}}));
                REQUIRE(applied.has_value());
                REQUIRE_MESSAGE(applied->ok, applied->errorMessage);
                REQUIRE(manager->state_of(*id) == assets::asset_state::RELOADING);
                immediate = client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            }
            CHECK_FALSE(immediate.has_value());
            const protocol_response made = client.wait();
            REQUIRE(made.ok);
            REQUIRE(made.result.root()["guids"].size() == 1);
            const std::string instance = std::string(made.result.root()["guids"][0].as_string());
            CHECK(sprite_width(editor, instance) == doctest::Approx(3.0f));
            CHECK(manager->state_of(*id) == assets::asset_state::LOADED);
        }
        CHECK_FALSE(logs.contains(core::log_level::WARN, "load_blocking"));
    }

    TEST_CASE("regression - #376 prefab commands refuse a stripped copy until a successful reread") {
        editor_test::headless_editor editor = {};
        editor_test::reload_prefab fixture(editor);
        (void) editor.create_entity("Live edit", fixture.root);
        const std::string uuid = fixture.id.to_string();
        std::string_view command = "prefab.instantiate";
        core::json::document args = core::json::object({{"prefab", uuid}, {"count", 2}});
        fixture.strip();

        SUBCASE("instantiate waits for the reread") {
            REQUIRE(editor.context().assets()->state_of(fixture.id) == assets::asset_state::RELOADING);
        }
        SUBCASE("revert of an already failed copy") {
            fixture.fail_read();
            command = "prefab.revert";
            args = core::json::object({{"entity", fixture.root}});
        }
        SUBCASE("apply must not overwrite the original file") {
            fixture.fail_read();
            command = "prefab.apply";
            args = core::json::object({{"entity", fixture.root}});
        }
        SUBCASE("a blocking read inside a batch encounters the missing blob") {
            args = core::json::object({
              {"commands", core::json::array({core::json::object({{"cmd", command}, {"args", args}})})},
            });
            command = "editor.batch";
        }

        const auto occurrences = [](std::string_view text, std::string_view value) {
            REQUIRE_FALSE(value.empty());
            usize count = 0;
            usize position = text.find(value);
            while (position != std::string_view::npos) {
                ++count;
                position = text.find(value, position + value.size());
            }
            return count;
        };
        const auto before = editor_test::capture_snapshot(editor);
        REQUIRE(occurrences(before.scene, "from the prefab") == 1);
        REQUIRE(occurrences(before.scene, "Live edit") == 1);
        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();
        const usize cursor = editor.context().undo().cursor();
        // A repeat can now find the old copy LOADED at its original version.
        for (int attempt = 0; attempt < 2; ++attempt) {
            const protocol_response reply = editor.send(command, args);
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::ASSET_NOT_FOUND);
            CHECK_MESSAGE(reply.errorMessage.find(uuid) != std::string::npos, reply.errorMessage);
            CHECK_MESSAGE(reply.errorMessage.find("code module changed") != std::string::npos, reply.errorMessage);
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == entries);
            CHECK(editor.context().undo().cursor() == cursor);
        }

        fixture.repair();
        (void) editor.ok(command, args);
        CHECK(editor.context().undo().size() == entries + 1);
        // The original instance already has the label. Both requested copies must bring their own.
        const std::string recovered = editor.serialised_scene();
        const bool placed = command == "prefab.instantiate" || command == "editor.batch";
        CHECK(occurrences(recovered, "from the prefab") == (placed ? 3u : 1u));
        CHECK(occurrences(recovered, "Live edit") == (command == "prefab.revert" ? 0u : 1u));
        if (command == "prefab.apply") {
            const std::string applied = editor_test::read_text_file(prefab_file(editor, "prefabs/cell"));
            CHECK(occurrences(applied, "from the prefab") == 1);
            CHECK(occurrences(applied, "Live edit") == 1);
        }
    }

    TEST_CASE("regression - #376 a refused Apply at the start of Redo keeps the entry for retry") {
        editor_test::headless_editor editor = {};
        editor_test::reload_prefab fixture(editor);
        (void) editor.create_entity("Live edit", fixture.root);
        (void) editor.ok("scene.save");
        const auto file = prefab_file(editor, "prefabs/cell");
        const std::string original = editor_test::read_text_file(file);
        (void) editor.ok("prefab.apply", core::json::object({{"entity", fixture.root}}));
        REQUIRE(editor_test::read_text_file(file) != original);
        (void) editor.ok("history.undo");
        REQUIRE(editor_test::read_text_file(file) == original);
        // Undo removed the link Apply gave the added child. Start the refusal with that scene saved.
        (void) editor.ok("scene.save");
        fixture.strip();
        fixture.fail_read();
        const undo_stack &history = editor.context().undo();
        REQUIRE(history.can_redo());
        REQUIRE_FALSE(editor.context().scene_dirty());
        const usize entries = history.size();
        const usize cursor = history.cursor();
        const u64 revision = editor.context().revision();
        const auto before = editor_test::capture_snapshot(editor);
        const auto refused = editor.send("history.redo");
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::ASSET_NOT_FOUND);
        CHECK(refused.errorMessage.find(fixture.id.to_string()) != std::string::npos);
        CHECK(refused.errorDetails.root()["willSkip"].as_bool());
        CHECK(history.size() == entries);
        CHECK(history.cursor() == cursor);
        CHECK(editor.context().revision() == revision);
        CHECK_FALSE(editor.context().scene_dirty());
        const auto after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));

        SUBCASE("a complete reread lets the same Redo apply the edit") {
            fixture.repair();
            const auto retried = editor.ok("history.redo");
            CHECK(retried.root()["applied"].as_u64() == 1);
            CHECK(history.cursor() == cursor + 1);
            CHECK(editor_test::read_text_file(file).find("Live edit") != std::string::npos);
        }
        SUBCASE("a second refusal skips that entry without applying it") {
            const auto skipped = editor.ok("history.redo");
            CHECK(skipped.root()["applied"].as_u64(1) == 0);
            CHECK(skipped.root()["skipped"].size() == 1);
            CHECK(history.size() == entries - 1);
            CHECK_FALSE(editor.context().scene_dirty());
            CHECK(editor_test::read_text_file(file) == original);
        }
    }

    TEST_CASE("prefab.instantiate - a loaded prefab waits for a value drag without timing out") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        (void) unloaded_prefab(editor, "prefabs/cell", uuid);
        const usize count = editor.scene().world().entity_count();
        auto &context = editor.context();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}})).has_value());
        context.set_value_drag(true);
        REQUIRE(editor_test::pump_until(editor, [&] {
            return client.reply().has_value() || context.dispatcher().has_request_without_timeout(client.client_id());
        }));
        REQUIRE_FALSE(client.reply().has_value());
        CHECK(editor.scene().world().entity_count() == count);
        context.set_value_drag(false);
        REQUIRE(client.wait().ok);
        CHECK(editor.scene().world().entity_count() > count);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == count);
    }

    TEST_CASE("prefab.instantiate - a shut-down asset manager refuses the command at once") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        (void) unloaded_prefab(editor, "prefabs/cell", uuid);
        const usize entities = editor.scene().world().entity_count();
        editor.context().assets()->shutdown();
        const protocol_error_code refused = editor.fail("prefab.instantiate", core::json::object({{"prefab", uuid}}));
        CHECK(refused == protocol_error_code::INTERNAL);
        CHECK(editor.scene().world().entity_count() == entities);
        CHECK(editor.context().frame_task_count() == 0);
    }

    TEST_CASE("regression - code sweep F736 prefab.create answers once its prefab loaded and records the change then") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        editor_test::parked_client client(editor);
        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();
        CHECK_FALSE(client.dispatch(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        ).has_value());
        // The file is written and imported at dispatch; the instance is marked when the prefab has loaded.
        CHECK(std::filesystem::is_regular_file(prefab_file(editor, "prefabs/cell")));
        CHECK_FALSE(is_instance(editor, root));
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == entries);
        const protocol_response answered = client.wait();
        REQUIRE(answered.ok);
        CHECK(answered.result.root()["guid"].as_string() == root);
        CHECK(answered.result.root()["revision"].as_u64() == revision + 1);
        CHECK(is_instance(editor, root));
        REQUIRE(editor.context().undo().size() == entries + 1);
        CHECK(editor.context().undo().entries().back()->label == "Create prefab 'assets://prefabs/cell.prefab.json'");
        bool imported = false;
        for (const protocol_event &event : client.events()) {
            imported = imported || event.name == "asset.imported";
        }
        CHECK(imported);
    }

    TEST_CASE("regression - F756 a prefab.create too large to undo is put back, its file and its links with it") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string part = editor.create_entity("Part", root);
        (void) editor.ok("scene.save");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({part})}}));
        editor.context().undo().set_byte_budget(1);
        CHECK(editor.fail(
          "prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        ) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().selection().contains(core::uuid::parse(part).value()));
        CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/cell")));
        CHECK_FALSE(is_instance(editor, root));
        CHECK(prefab_link_of(editor, root).empty());
        CHECK(prefab_link_of(editor, part).empty());
    }

    TEST_CASE("regression - code sweep F736 a prefab.create whose world changed before its prefab loaded answers "
              "STALE_STATE and removes its file") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        editor_test::parked_client client(editor);
        CHECK_FALSE(client.dispatch(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/stale"}})
        ).has_value());
        REQUIRE(std::filesystem::is_regular_file(prefab_file(editor, "prefabs/stale")));
        bool rootRemains = true;

        SUBCASE("the scene was replaced") {
            // discard: the change is dropped on purpose (code sweep F103: a dirty scene needs it).
            (void) editor.ok("scene.new", core::json::object({{"name", "other"}, {"discard", true}}));
            rootRemains = false;
        }
        SUBCASE("the play state changed") {
            (void) editor.ok("play.start");
        }
        SUBCASE("the entity was destroyed") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", root}}));
            rootRemains = false;
        }
        SUBCASE("the entity's subtree changed") {
            (void) editor.create_entity("Added", root);
        }
        const protocol_response answered = client.wait();
        CHECK_FALSE(answered.ok);
        CHECK(answered.errorCode == protocol_error_code::STALE_STATE);
        CHECK(answered.errorMessage.find("nothing was changed") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/stale")));
        CHECK_FALSE(std::filesystem::exists(prefab_meta_file(editor, "prefabs/stale")));
        CHECK_FALSE(editor.context().asset_database()->find_by_path("assets://prefabs/stale.prefab.json").has_value());
        if (rootRemains) {
            CHECK_FALSE(is_instance(editor, root));
        }
        if (!editor.context().play().is_editing()) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("regression - code sweep F736 a prefab.instantiate or prefab.apply whose world changed before its "
              "prefab loaded answers STALE_STATE and changes nothing") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        const std::string parent = editor.create_entity("Parent");
        const std::string wanted = core::uuid::generate().to_string();
        const std::string fileBefore = editor_test::read_text_file(prefab_file(editor, "prefabs/cell"));
        editor_test::parked_client client(editor);
        const auto dispatchInstantiate = [&client, &uuid, &parent, &wanted]() {
            return client.dispatch(
              "prefab.instantiate",
              core::json::object({{"prefab", uuid}, {"parent", parent}, {"guids", core::json::array({wanted})}})
            );
        };

        SUBCASE("prefab.instantiate after the scene was closed") {
            CHECK_FALSE(dispatchInstantiate().has_value());
            (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        }
        SUBCASE("prefab.instantiate after its parent was destroyed") {
            CHECK_FALSE(dispatchInstantiate().has_value());
            (void) editor.ok("entity.destroy", core::json::object({{"entity", parent}}));
        }
        SUBCASE("prefab.instantiate after a requested guid came into use") {
            CHECK_FALSE(dispatchInstantiate().has_value());
            (void) editor.ok("entity.create", core::json::object({{"name", "Taken"}, {"guid", wanted}}));
        }
        SUBCASE("prefab.instantiate after play stopped and started again") {
            (void) editor.ok("play.start");
            CHECK_FALSE(dispatchInstantiate().has_value());
            (void) editor.ok("play.stop");
            (void) editor.ok("play.start");
        }
        SUBCASE("prefab.apply after the entity left the instance") {
            CHECK_FALSE(client.dispatch("prefab.apply", core::json::object({{"entity", root}})).has_value());
            (void) editor.ok("prefab.unpack", core::json::object({{"entity", root}}));
        }
        const usize entities = editor.context().has_scene() ? editor.scene().world().entity_count() : 0;
        const usize entries = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        const protocol_response answered = client.wait();
        CHECK_FALSE(answered.ok);
        CHECK(answered.errorCode == protocol_error_code::STALE_STATE);
        if (editor.context().has_scene()) {
            CHECK(editor.scene().world().entity_count() == entities);
        }
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.context().revision() == revision);
        CHECK(editor_test::read_text_file(prefab_file(editor, "prefabs/cell")) == fileBefore);
        if (!editor.context().play().is_editing()) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("regression - code sweep F736 prefab.apply writes the instance as it is when its prefab has loaded") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        editor_test::parked_client client(editor);
        CHECK_FALSE(client.dispatch("prefab.apply", core::json::object({{"entity", root}})).has_value());
        // Edited after the dispatch, before the prefab has loaded: the edit is part of what is applied.
        (void) editor.ok("component.set", sprite_size_args(root, 3.5f));
        const protocol_response answered = client.wait();
        REQUIRE(answered.ok);
        CHECK(editor_test::read_text_file(prefab_file(editor, "prefabs/cell")).find("3.5") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F736 prefab commands inside editor.batch and undo steps finish at once without "
              "a hitch WARN") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        const std::string other = editor.create_entity("Other");
        const std::string copy = core::uuid::generate().to_string();
        (void) editor.ok("component.set", sprite_size_args(root, 2.0f));
        const std::string fileBefore = editor_test::read_text_file(prefab_file(editor, "prefabs/cell"));
        const usize entries = editor.context().undo().size();
        assets::asset_manager *manager = editor.context().assets();
        const core::json::document batch = core::json::object({
          {"label", "Prefab work"},
          {"commands", core::json::array({
            core::json::object({
              {"cmd", "prefab.instantiate"},
              {"args", core::json::object({{"prefab", uuid}, {"guids", core::json::array({copy})}})},
            }),
            core::json::object({
              {"cmd", "prefab.create"},
              {"args", core::json::object({{"entity", other}, {"path", "prefabs/other"}})},
            }),
            core::json::object({{"cmd", "prefab.apply"}, {"args", core::json::object({{"entity", root}})}}),
          })},
        });
        const testing::log_capture logs = {};
        {
            const asset_frame_scope frame(*manager);
            editor_test::parked_client client(editor);
            const std::optional<protocol_response> answered =
              client.dispatch("editor.batch", core::json::document::from_value(batch.root()));
            REQUIRE(answered.has_value());
            REQUIRE_MESSAGE(answered->ok, answered->errorMessage);
            CHECK(answered->result.root()["count"].as_u64() == 3);
        }
        CHECK(is_instance(editor, copy));
        CHECK(is_instance(editor, other));
        CHECK(std::filesystem::is_regular_file(prefab_file(editor, "prefabs/other")));
        CHECK(editor_test::read_text_file(prefab_file(editor, "prefabs/cell")) != fileBefore);
        REQUIRE(editor.context().undo().size() == entries + 1);
        CHECK(editor.context().undo().entries().back()->label == "Prefab work");

        // The undo and redo steps replay the prefab commands inside the step, also when the prefab is not resident.
        (void) manager->collect();
        {
            const asset_frame_scope frame(*manager);
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/other")));
            CHECK(editor_test::read_text_file(prefab_file(editor, "prefabs/cell")) == fileBefore);
            const protocol_error_code missing = editor.fail("entity.get", core::json::object({{"entity", copy}}));
            CHECK(missing == protocol_error_code::ENTITY_NOT_FOUND);
            (void) editor.ok("history.redo");
            CHECK(std::filesystem::is_regular_file(prefab_file(editor, "prefabs/other")));
            CHECK(is_instance(editor, other));
            CHECK(is_instance(editor, copy));
        }
        CHECK_FALSE(logs.contains(core::log_level::WARN, "load_blocking"));
    }

    TEST_CASE("regression - code sweep F736 a prefab.create whose reply is gone before its prefab loaded leaves no "
              "file behind") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        // The subtree holds an instance of a prefab that is not resident, so prefabs/gone depends on it. Its load
        // then cannot finish in the frame that runs its worker stage: the dependency is only queued in that frame's
        // asset update and dispatched in the next one, so the restart at the end of the first frame always comes
        // before prefab.create could complete, however fast the workers are (code sweep FT2).
        std::string innerUuid = "";
        const std::string inner = unloaded_prefab(editor, "prefabs/inner", innerUuid);
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", inner}, {"parent", root}}));
        const std::optional<core::uuid> innerId = core::uuid::parse(innerUuid);
        REQUIRE(innerId.has_value());
        assets::asset_manager *manager = editor.context().assets();
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        editor_test::parked_client client(editor);
        const usize entries = editor.context().undo().size();
        protocol_error_code expected = protocol_error_code::NONE;
        const auto dispatchCreate = [&client, &root, manager, database, &innerId]() {
            CHECK_FALSE(client.dispatch(
              "prefab.create",
              core::json::object({{"entity", root}, {"path", "prefabs/gone"}})
            ).has_value());
            const std::optional<assets::asset_id> goneId = database->find_by_path("assets://prefabs/gone.prefab.json");
            REQUIRE(goneId.has_value());
            const std::vector<assets::asset_id> dependencies = database->dependencies_of(*goneId);
            REQUIRE(std::find(dependencies.begin(), dependencies.end(), *innerId) != dependencies.end());
            REQUIRE(manager->state_of(*innerId) == assets::asset_state::UNLOADED);
        };

        SUBCASE("the request timed out") {
            editor.context().dispatcher().set_async_timeout_seconds(0.0);
            expected = protocol_error_code::TIMEOUT;
            dispatchCreate();
        }
        SUBCASE("the engine restarted over another project") {
            expected = protocol_error_code::CANCELLED;
            dispatchCreate();
            const std::filesystem::path second = editor.project_directory() / "second";
            editor_test::write_project(second, "second");
            editor.trust_project(second);
            // discard: the change is dropped on purpose (code sweep F103: a dirty scene needs it).
            (void) editor.ok(
              "project.open",
              core::json::object({{"path", second.generic_string()}, {"discard", true}})
            );
        }
        const std::filesystem::path file = prefab_file(editor, "prefabs/gone");
        const protocol_response answered = client.wait();
        CHECK(answered.errorCode == expected);
        editor.pump(2);
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK_FALSE(std::filesystem::exists(prefab_meta_file(editor, "prefabs/gone")));
        CHECK(editor.context().frame_task_count() == 0);
        if (editor.context().project()->description().name != "second") {
            CHECK_FALSE(is_instance(editor, root));
            CHECK(editor.context().undo().size() == entries);
        }
    }

    TEST_CASE("regression - code sweep F736 a parked prefab command whose prefab fails to load answers the load "
              "error and changes nothing") {
        editor_test::headless_editor editor = {};
        editor_test::parked_client client(editor);
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);

        SUBCASE("prefab.instantiate") {
            std::string uuid = "";
            (void) unloaded_prefab(editor, "prefabs/cell", uuid);
            const std::optional<core::uuid> id = core::uuid::parse(uuid);
            REQUIRE(id.has_value());
            const usize entities = editor.scene().world().entity_count();
            const u64 revision = editor.context().revision();
            const usize entries = editor.context().undo().size();
            CHECK_FALSE(client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}})).has_value());
            // The load is only queued until the next frame: without its cooked blob it ends FAILED (CACHE_MISS).
            CONJURE_REQUIRE_OK(database->cache()->remove(*id));
            const protocol_response answered = client.wait();
            CHECK_FALSE(answered.ok);
            CHECK(answered.errorCode == protocol_error_code::ASSET_NOT_FOUND);
            CHECK(editor.scene().world().entity_count() == entities);
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == entries);
        }
        SUBCASE("prefab.create") {
            const std::string root = editor.create_entity("Cell");
            const u64 revision = editor.context().revision();
            const usize entries = editor.context().undo().size();
            CHECK_FALSE(client.dispatch(
              "prefab.create",
              core::json::object({{"entity", root}, {"path", "prefabs/failing"}})
            ).has_value());
            const std::optional<assets::asset_id> id = database->find_by_path("assets://prefabs/failing.prefab.json");
            REQUIRE(id.has_value());
            CONJURE_REQUIRE_OK(database->cache()->remove(*id));
            const protocol_response answered = client.wait();
            CHECK_FALSE(answered.ok);
            CHECK(answered.errorCode == protocol_error_code::ASSET_NOT_FOUND);
            CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/failing")));
            CHECK_FALSE(std::filesystem::exists(prefab_meta_file(editor, "prefabs/failing")));
            CHECK_FALSE(database->find_by_path("assets://prefabs/failing.prefab.json").has_value());
            CHECK_FALSE(is_instance(editor, root));
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == entries);
        }
        editor.pump(1);
        CHECK(editor.context().frame_task_count() == 0);
    }

    TEST_CASE("regression - code sweep F736 a client at its pending cap runs the prefab commands that finish at once "
              "and is refused BUSY, with nothing changed, for one that would wait") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        const std::string other = editor.create_entity("Other");
        assets::asset_manager *manager = editor.context().assets();
        editor_test::parked_client client(editor);
        for (u32 index = 0; index < command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT; ++index) {
            CHECK_FALSE(client.dispatch("editor.wait_frames", core::json::object({{"frames", 100000}})).has_value());
        }
        const usize tasks = editor.context().frame_task_count();
        const usize entities = editor.scene().world().entity_count();
        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();

        SUBCASE("a prefab command that would wait for its prefab") {
            const std::optional<protocol_response> instantiated =
              client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            REQUIRE(instantiated.has_value());
            CHECK(instantiated->errorCode == protocol_error_code::BUSY);
            // A chosen uuid names the new prefab's slot after its file and record are gone.
            const assets::asset_id busyId = assets::asset_id::generate();
            CAPTURE(busyId.to_string());
            const std::optional<protocol_response> created = client.dispatch(
              "prefab.create",
              core::json::object({{"entity", other}, {"path", "prefabs/busy"}, {"uuid", busyId.to_string()}})
            );
            REQUIRE(created.has_value());
            CHECK(created->errorCode == protocol_error_code::BUSY);
            // Refused before parking: no load task, and prefab.create's file is gone before the answer.
            CHECK(editor.context().frame_task_count() == tasks);
            CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/busy")));
            CHECK_FALSE(std::filesystem::exists(prefab_meta_file(editor, "prefabs/busy")));
            const assets::asset_database &database = *editor.context().asset_database();
            CHECK_FALSE(database.find_by_path("assets://prefabs/busy.prefab.json").has_value());
            // The load the refused command queued is given up with the file (code sweep FT10): one left in the queue
            // would fail with NOT_FOUND and log an ERROR once the loads run.
            CHECK(manager->state_of(busyId) == assets::asset_state::UNLOADED);
            manager->flush();
            CHECK(manager->state_of(busyId) == assets::asset_state::UNLOADED);
            CHECK(manager->last_error(busyId) == nullptr);
            CHECK_FALSE(editor.log().contains(core::log_level::ERR, "failed to load"));
            CHECK_FALSE(is_instance(editor, other));
            CHECK(editor.scene().world().entity_count() == entities);
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == entries);
        }
        SUBCASE("a resident prefab answers at once") {
            (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            const std::optional<protocol_response> instantiated =
              client.dispatch("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            REQUIRE(instantiated.has_value());
            CHECK_MESSAGE(instantiated->ok, instantiated->errorMessage);
            const std::optional<protocol_response> applied =
              client.dispatch("prefab.apply", core::json::object({{"entity", root}}));
            REQUIRE(applied.has_value());
            CHECK_MESSAGE(applied->ok, applied->errorMessage);
        }
        SUBCASE("prefab commands inside editor.batch and their redo") {
            const core::json::document batch = core::json::object({
              {"commands", core::json::array({
                core::json::object({
                  {"cmd", "prefab.create"},
                  {"args", core::json::object({{"entity", other}, {"path", "prefabs/other"}})},
                }),
                core::json::object({{"cmd", "prefab.instantiate"}, {"args", core::json::object({{"prefab", uuid}})}}),
              })},
            });
            const std::optional<protocol_response> answered =
              client.dispatch("editor.batch", core::json::document::from_value(batch.root()));
            REQUIRE(answered.has_value());
            REQUIRE_MESSAGE(answered->ok, answered->errorMessage);
            CHECK(is_instance(editor, other));
            (void) manager->collect();
            const std::optional<protocol_response> undone = client.dispatch("history.undo");
            REQUIRE(undone.has_value());
            REQUIRE_MESSAGE(undone->ok, undone->errorMessage);
            CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/other")));
            const std::optional<protocol_response> redone = client.dispatch("history.redo");
            REQUIRE(redone.has_value());
            CHECK_MESSAGE(redone->ok, redone->errorMessage);
            CHECK(is_instance(editor, other));
            CHECK(editor.scene().world().entity_count() == entities + 1);
        }
        CHECK(editor.context().dispatcher().pending_count(client.client_id()) ==
          command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT);
        editor.context().dispatcher().cancel_client(client.client_id());
    }

    TEST_CASE("regression - code sweep FT10 a prefab.create whose request timed out while its prefab's load was "
              "queued gives the load up and logs no error for the prefab it removed") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        assets::asset_manager *manager = editor.context().assets();
        REQUIRE(manager != nullptr);
        editor_test::parked_client client(editor);
        // A chosen uuid names the prefab's slot after its file and record are gone.
        const assets::asset_id id = assets::asset_id::generate();
        CAPTURE(id.to_string());
        editor.context().dispatcher().set_async_timeout_seconds(0.0);
        const usize tasks = editor.context().frame_task_count();
        REQUIRE_FALSE(client.dispatch(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/given_up"}, {"uuid", id.to_string()}})
        ).has_value());
        REQUIRE(manager->state_of(id) == assets::asset_state::QUEUED);
        // The editor's half of a frame without the asset update that begins a frame: the reply times out and the
        // load task abandons the command while the load is still QUEUED. A load left in the queue would be
        // dispatched by the next update and its job would find no file (code sweep FT10).
        editor.context().tick();
        const std::optional<protocol_response> answered = client.reply();
        REQUIRE(answered.has_value());
        CHECK(answered->errorCode == protocol_error_code::TIMEOUT);
        CHECK(editor.context().frame_task_count() == tasks);
        CHECK_FALSE(std::filesystem::exists(prefab_file(editor, "prefabs/given_up")));
        CHECK_FALSE(std::filesystem::exists(prefab_meta_file(editor, "prefabs/given_up")));
        CHECK(manager->state_of(id) == assets::asset_state::UNLOADED);
        // Runs whatever load is left until it ends: one still queued would fail here with NOT_FOUND and log an ERROR.
        manager->flush();
        CHECK(manager->state_of(id) == assets::asset_state::UNLOADED);
        CHECK(manager->last_error(id) == nullptr);
        CHECK_FALSE(editor.log().contains(core::log_level::ERR, "failed to load"));
        CHECK_FALSE(is_instance(editor, root));
        editor.context().dispatcher().cancel_client(client.client_id());
    }

    TEST_CASE("regression - code sweep FT10 asset.delete gives up a load of the deleted asset or its sub-asset that "
              "nothing waits for") {
        editor_test::headless_editor editor = {};
        assets::asset_manager *manager = editor.context().assets();
        REQUIRE(manager != nullptr);
        std::string deleted = "";
        std::string loading = "";
        std::filesystem::path removedFile = {};

        SUBCASE("the asset itself") {
            (void) unloaded_prefab(editor, "prefabs/orphan", deleted);
            loading = deleted;
            removedFile = prefab_file(editor, "prefabs/orphan");
        }
        SUBCASE("a sub-asset of the deleted asset") {
            removedFile = editor.project_directory() / "assets" / "models" / "crate.gltf";
            write_file(removedFile, TRIANGLE_GLTF);
            const core::json::document imported = editor.ok(
              "asset.import",
              core::json::object({{"source", "models/crate.gltf"}})
            );
            deleted = std::string(imported.root()["uuid"].as_string());
            REQUIRE(imported.root()["subAssets"].size() >= 1);
            loading = std::string(imported.root()["subAssets"][0]["uuid"].as_string());
            REQUIRE(loading != deleted);
        }
        CAPTURE(deleted);
        CAPTURE(loading);
        const std::optional<core::uuid> id = core::uuid::parse(loading);
        REQUIRE(id.has_value());
        // A load whose handle is gone at once, as an abandoned command leaves one behind.
        (void) manager->load(*id);
        REQUIRE(manager->state_of(*id) == assets::asset_state::QUEUED);
        (void) editor.ok("asset.delete", core::json::object({{"asset", deleted}}));
        CHECK_FALSE(std::filesystem::exists(removedFile));
        CHECK(manager->state_of(*id) == assets::asset_state::UNLOADED);
        manager->flush();
        CHECK(manager->state_of(*id) == assets::asset_state::UNLOADED);
        CHECK(manager->last_error(*id) == nullptr);
        CHECK_FALSE(editor.log().contains(core::log_level::ERR, "failed to load"));
    }

    TEST_CASE("prefab.unpack - Play marks only members whose prefab markers were removed") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Outer");
        const std::string leaf = editor.create_entity("Leaf", root);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/outer"}}));
        const std::string inner = editor.create_entity("Inner");
        const std::string nested = editor.create_entity("Nested", inner);
        (void) editor.ok("prefab.create", core::json::object({{"entity", inner}, {"path", "prefabs/inner"}}));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", inner}, {"parent", root}}));
        (void) editor.ok("play.start");
        const play_controller &play = editor.context().play();
        (void) editor.ok("prefab.unpack", core::json::object({{"entity", root}}));
        CHECK(play.touched_in_play(core::uuid::parse(root).value()));
        CHECK(play.touched_in_play(core::uuid::parse(leaf).value()));
        CHECK_FALSE(play.touched_in_play(core::uuid::parse(inner).value()));
        CHECK_FALSE(play.touched_in_play(core::uuid::parse(nested).value()));
        (void) editor.ok("play.stop");

        (void) editor.ok("play.start");
        (void) editor.ok("prefab.unpack", core::json::object({{"entity", root}, {"recursive", true}}));
        CHECK(play.touched_entities().size() == 4);
        CHECK(play.touched_in_play(core::uuid::parse(inner).value()));
        CHECK(play.touched_in_play(core::uuid::parse(nested).value()));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - code sweep F759 a shorter f32 spelling neither overrides nor reloads a prefab") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = prefab_file(editor, "prefabs/cell");
        // Spell the old file independently of today's writer. Both decimals round to the same sprite width.
        const auto source = [](std::string_view width) {
            return std::string(R"({
  "format":"conjure.prefab","version":1,"name":"Cell","archive":{"entities":[{"components":{
    "conjure.scene.guid":{"value":"920867b5-9edd-4921-92f3-4453e184bd86"},
    "conjure.scene.name":{"value":"Cell"},
    "conjure.scene.local_transform":{},
    "conjure.renderer.sprite":{"size":[)") + std::string(width) + R"(,1.0]}
  }}]}
})";
        };
        const std::string original = source("0.10000000149011612");
        write_file(file, original);
        const core::json::document imported =
          editor.ok("asset.import", core::json::object({{"source", "prefabs/cell.prefab.json"}}));
        const std::string_view uuid = imported.root()["uuid"].as_string();

        SUBCASE("saving and reopening the scene leaves the long prefab alone") {
            const core::json::document instance =
              editor.ok("prefab.instantiate", core::json::object({{"prefab", uuid}}));
            const std::string_view guid = instance.root()["guids"][0].as_string();
            (void) editor.ok("scene.save");
            const auto saved = core::json::document::parse(editor_test::read_text_file(test_scene_file(editor)));
            CONJURE_REQUIRE_OK(saved);
            const auto components = saved->root()["archive"]["entities"][0]["components"];
            // Read at double precision so the old widened spelling would fail this check.
            CHECK(components["conjure.renderer.sprite"]["size"][0].as_f64() == 0.1);
            (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}, {"discard", true}}));
            CHECK(editor_test::read_text_file(file) == original);
            const auto target = core::json::object({{"entity", guid}});
            CHECK(editor.ok("prefab.revert", target).root()["overrides"].as_i64(-1) == 0);
            (void) editor.ok(
              "component.set",
              core::json::object({
                {"entity", guid},
                {"path", "sprite.size"},
                {"value", core::json::array({0.10000001f, 1.0f})},
              })
            );
            CHECK(editor.ok("prefab.revert", target).root()["overrides"].as_i64(-1) == 1);
        }

        SUBCASE("a source edit reimports both spellings but reloads only a different width") {
            const auto id = core::uuid::parse(uuid);
            REQUIRE(id.has_value());
            assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
            assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const assets::asset_cache &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
            core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine().context().jobs);
            const auto held = manager.load(*id);
            manager.flush();
            REQUIRE(held.state() == assets::asset_state::LOADED);
            const u32 version = held.version();
            const auto before = cache.read(*id);
            CONJURE_REQUIRE_OK(before);
            assets::polling_file_watcher watcher(database.vfs(), jobs);
            assets::hot_reload_controller controller(database, manager, watcher, jobs);
            watcher.add_root("assets/prefabs");
            CONJURE_REQUIRE_OK(watcher.snapshot());
            const auto edit = [&](std::string_view width) {
                // Each edit changes the file size. Two synchronous scans settle the watcher's debounce.
                write_file(file, source(width));
                CONJURE_REQUIRE_OK(watcher.scan_now());
                CONJURE_REQUIRE_OK(watcher.scan_now());
                controller.update();
                manager.flush();
                CHECK(controller.last_report().sourcesReimported == 1);
            };
            edit("0.1");
            const auto shorter = cache.read(*id);
            CONJURE_REQUIRE_OK(shorter);
            CHECK(shorter->payload == before->payload);
            CHECK(controller.reloads_this_frame() == 0);
            CHECK(held.version() == version);

            edit("0.10000001");
            const auto changed = cache.read(*id);
            CONJURE_REQUIRE_OK(changed);
            CHECK(changed->payload != before->payload);
            CHECK(controller.last_report().reloaded == std::vector<assets::asset_id>{*id});
            CHECK(held.version() == version + 1);
        }
    }

    TEST_CASE("prefab.revert - drops the overrides, keeps the root's guid, name and place, and undo puts them back") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.create_entity("Marker", root);
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", root},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({0.9f, 0.9f})}})},
          })
        );
        const core::json::document created =
          editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const core::json::document instantiated = editor.ok(
          "prefab.instantiate",
          core::json::object({
            {"prefab", created.root()["uuid"].as_string()},
            {"name", "Copy"},
            {"transform", core::json::object({{"position", core::json::array({5.0f, 0.0f, 0.0f})}})},
          })
        );
        const std::string copy = std::string(instantiated.root()["guids"][0].as_string());
        const std::string marker = std::string(
          editor.ok("entity.get", core::json::object({{"entity", copy}})).root()["children"][0].as_string()
        );
        // Two overrides: the root's sprite and an entity added to the instance. The root's own name and place are
        // where the instance is, not how it differs: no override.
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", copy}, {"path", "sprite.size"}, {"value", core::json::array({2.0f, 2.0f})}})
        );
        const std::string extra = editor.create_entity("Extra", copy);
        const editor_test::editor_snapshot overridden = editor_test::capture_snapshot(editor);
        const usize undoBefore = editor.context().undo().size();

        // Any entity of the instance names it.
        const core::json::document reverted = editor.ok("prefab.revert", core::json::object({{"entity", marker}}));
        CHECK(reverted.root()["guid"].as_string() == copy);
        CHECK(reverted.root()["overrides"].as_i64() == 2);
        CHECK(reverted.root()["entities"].as_i64() == 2);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", copy}}));
        CHECK(info.root()["name"].as_string() == "Copy");
        CHECK(info.root()["children"].size() == 1);
        CHECK(info.root()["components"]["conjure.scene.local_transform"]["position"][0].as_f32() ==
          doctest::Approx(5.0f));
        CHECK(info.root()["components"]["conjure.renderer.sprite"]["size"][0].as_f32() == doctest::Approx(0.9f));
        CHECK(editor.fail("entity.get", core::json::object({{"entity", extra}})) ==
          protocol_error_code::ENTITY_NOT_FOUND);
        const editor_test::editor_snapshot fresh = editor_test::capture_snapshot(editor);

        // Undo puts the instance back exactly, every guid included; redo lands on the guids the revert gave.
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(overridden == undone, editor_test::describe_difference(overridden, undone));
        (void) editor.ok("entity.get", core::json::object({{"entity", extra}}));
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(fresh == redone, editor_test::describe_difference(fresh, redone));

        // Nothing left to revert: no override.
        CHECK(editor.ok("prefab.revert", core::json::object({{"entity", copy}})).root()["overrides"].as_i64() == 0);
    }

    TEST_CASE("regression - F756 a prefab.revert too large to undo leaves the selection and the saved scene") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.create_entity("Extra", root);
        (void) editor.ok("scene.save");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({root})}}));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        editor.context().undo().set_byte_budget(1);
        CHECK(editor.fail("prefab.revert", core::json::object({{"entity", root}})) ==
          protocol_error_code::UNDO_TOO_LARGE);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().selection().contains(core::uuid::parse(root).value()));
    }

    TEST_CASE("prefab.revert - a deeper original names the instance and leaves it in place") {
        editor_test::headless_editor editor = {};
        const auto source = editor.create_entity("Source");
        (void) editor.create_entity("Child", source);
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "tree"}}));
        const auto instance = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", created.root()["uuid"].as_string()}, {"name", "Twig"}
        }));
        const auto twig = std::string(instance.root()["guids"][0].as_string());
        const auto args = core::json::object({{"entity", twig}});
        const auto info = editor.ok("entity.get", args);
        const auto child = std::string(info.root()["children"][0].as_string());
        (void) editor.ok("entity.destroy", core::json::object({{"entity", child}}));
        auto leaf = editor.create_entity("Root");
        for (u32 depth = 2; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
            leaf = editor.create_entity("Branch", leaf);
        }
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", twig}, {"parent", leaf}}));
        const auto before = editor.context().undo().revision();
        const auto refused = editor.send("prefab.revert", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage == std::format(
          "'Twig' can't be reverted. Its hierarchy would exceed {} levels.", scene::MAX_HIERARCHY_DEPTH
        ));
        const auto after = editor.ok("entity.get", args);
        CHECK(after.root()["parent"].as_string() == leaf);
        CHECK(after.root()["children"].size() == 0);
        CHECK(editor.context().undo().revision() == before);
    }

    TEST_CASE("prefab.revert - an entity of no instance is INVALID_ARGS and changes nothing") {
        editor_test::headless_editor editor = {};
        const std::string loose = editor.create_entity("Loose");
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize undoBefore = editor.context().undo().size();
        const core::json::document plain = core::json::object({{"entity", loose}});
        CHECK(editor.fail("prefab.revert", plain) == protocol_error_code::INVALID_ARGS);
        const core::json::document missing = core::json::object({{"entity", "00000000-0000-0000-0000-000000000009"}});
        CHECK(editor.fail("prefab.revert", missing) == protocol_error_code::ENTITY_NOT_FOUND);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == undoBefore);
    }

    TEST_CASE("prefab.revert - waits for a prefab that is not resident and reverts the instance as it is then") {
        // Asynchronous like the other prefab commands that need the payload (code sweep F736).
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        const std::optional<core::uuid> id = core::uuid::parse(uuid);
        REQUIRE(id.has_value());
        assets::asset_manager *manager = editor.context().assets();
        editor_test::parked_client client(editor);
        const testing::log_capture logs = {};
        std::optional<protocol_response> immediate = std::nullopt;
        {
            // Dispatched inside a frame, where a blocking load would log its hitch WARN.
            const asset_frame_scope frame(*manager);
            immediate = client.dispatch("prefab.revert", core::json::object({{"entity", root}}));
        }
        CHECK_FALSE(immediate.has_value());
        CHECK(manager->state_of(*id) != assets::asset_state::LOADED);
        // Edited after the dispatch, before the prefab has loaded: the override the revert counts and drops.
        (void) editor.ok("component.set", sprite_size_args(root, 3.5f));
        const protocol_response answered = client.wait();
        REQUIRE_MESSAGE(answered.ok, answered.errorMessage);
        CHECK(answered.result.root()["guid"].as_string() == root);
        CHECK(answered.result.root()["overrides"].as_i64() == 1);
        CHECK(sprite_width(editor, root) == doctest::Approx(0.9f));
        REQUIRE_FALSE(editor.context().undo().entries().empty());
        CHECK(editor.context().undo().entries().back()->label == "Revert prefab 'Cell'");
        CHECK(manager->state_of(*id) == assets::asset_state::LOADED);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "load_blocking"));
    }

    TEST_CASE("prefab.revert - an instance that changed before its prefab loaded answers STALE_STATE and changes "
              "nothing") {
        editor_test::headless_editor editor = {};
        std::string uuid = "";
        const std::string root = unloaded_prefab(editor, "prefabs/cell", uuid);
        editor_test::parked_client client(editor);
        CHECK_FALSE(client.dispatch("prefab.revert", core::json::object({{"entity", root}})).has_value());
        SUBCASE("the entity left the instance") {
            (void) editor.ok("prefab.unpack", core::json::object({{"entity", root}}));
        }
        SUBCASE("the entity was destroyed") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", root}}));
        }
        SUBCASE("the scene was closed") {
            (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        }
        const usize entities = editor.context().has_scene() ? editor.scene().world().entity_count() : 0;
        const usize entries = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        const protocol_response answered = client.wait();
        CHECK_FALSE(answered.ok);
        CHECK(answered.errorCode == protocol_error_code::STALE_STATE);
        if (editor.context().has_scene()) {
            CHECK(editor.scene().world().entity_count() == entities);
        }
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.context().revision() == revision);
    }

    TEST_CASE("regression - prefab.instantiate with a guid listed twice fails up front and leaves nothing behind") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string uuid = std::string(editor.ok(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        ).root()["uuid"].as_string());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();
        const std::string twice = core::uuid::generate().to_string();
        CHECK(editor.fail(
          "prefab.instantiate",
          core::json::object({{"prefab", uuid}, {"count", 2}, {"guids", core::json::array({twice, twice})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK(editor.context().undo().size() == entries);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        // A guid that is already live is refused the same way.
        CHECK(editor.fail(
          "prefab.instantiate",
          core::json::object({{"prefab", uuid}, {"guids", core::json::array({root})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.scene().world().entity_count() == 1);
        // And distinct fresh guids are honoured.
        const std::string wanted = core::uuid::generate().to_string();
        const core::json::document made = editor.ok(
          "prefab.instantiate",
          core::json::object({{"prefab", uuid}, {"guids", core::json::array({wanted})}})
        );
        CHECK(made.root()["guids"][0].as_string() == wanted);
    }

    TEST_CASE("regression - F648 prefab.instantiate with a name containing '/' is INVALID_ARGS and instantiates none") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string uuid = std::string(editor.ok(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        ).root()["uuid"].as_string());
        const usize entries = editor.context().undo().size();
        CHECK(editor.fail(
          "prefab.instantiate",
          core::json::object({{"prefab", uuid}, {"name", "Cells/One"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "prefab.instantiate",
          core::json::object({{"prefab", uuid}, {"name", ""}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK(editor.context().undo().size() == entries);
        const core::json::document made = editor.ok(
          "prefab.instantiate",
          core::json::object({{"prefab", uuid}, {"name", "Cell Two"}})
        );
        CHECK(made.root()["guids"].size() == 1);
    }

    TEST_CASE("regression - a prefab.create that fails after writing its file leaves no file behind") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        // The chosen uuid already belongs to another asset: add_file refuses the duplicate after the file and
        // its .meta were written, and both must be removed again.
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "taken.png");
        const std::string taken = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "taken.png"}})
        ).root()["uuid"].as_string());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const protocol_response response = editor.send(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/dup"}, {"uuid", taken}})
        );
        CHECK_FALSE(response.ok);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "prefabs" / "dup.prefab.json"));
        CHECK_FALSE(
          std::filesystem::exists(editor.project_directory() / "assets" / "prefabs" / "dup.prefab.json.meta")
        );
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", taken}})).root()["path"].as_string() ==
          "assets://taken.png");
    }

    TEST_CASE("regression - asset paths with '..' are refused and write nothing") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path project = editor.project_directory();
        const std::string projectJson = editor_test::read_text_file(project / "project.cnjr");
        const std::filesystem::path outside = editor_test::write_tiny_png(project / "incoming" / "far.png");
        const std::vector<std::string> rootBefore = project_root_entries(project);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        CHECK(editor.fail(
          "asset.restore",
          core::json::object({{"path", "assets://../project.json"}, {"contentBase64", "e30="}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.restore",
          core::json::object({{"path", "assets://../project.cnjr"}, {"contentBase64", "e30="}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.restore",
          core::json::object({{"path", "assets://a/../../x.json"}, {"contentBase64", "e30="}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("asset.import", core::json::object({{"source", "../project.json"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("asset.import", core::json::object({{"source", "../project.cnjr"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.import",
          core::json::object({{"source", outside.generic_string()}, {"destination", "../x.png"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.import",
          core::json::object({{"source", outside.generic_string()}, {"destination", "assets://..\\x.png"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("asset.create_folder", core::json::object({{"path", "../escaped"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("asset.create_material", core::json::object({{"path", "../escaped"}})) ==
          protocol_error_code::INVALID_ARGS);

        CHECK(editor_test::read_text_file(project / "project.cnjr") == projectJson);
        CHECK(project_root_entries(project) == rootBefore);
        CHECK(editor.context().undo().size() == entries);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        // Dot segments that stay inside the mount are folded away, not refused.
        const core::json::document folded = editor.ok(
          "asset.create_folder",
          core::json::object({{"path", "props/../kept"}})
        );
        CHECK(folded.root()["path"].as_string() == "assets://kept");
        CHECK(std::filesystem::is_directory(project / "assets" / "kept"));
    }

    TEST_CASE("regression - prefab.create refuses a path that leaves the assets root and writes nothing") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::filesystem::path project = editor.project_directory();
        const std::vector<std::string> rootBefore = project_root_entries(project);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const std::array<std::string_view, 4> escaping = {"../outside", "a/../../b", "assets://..\\outside", "./x"};
        for (const std::string_view path : escaping) {
            CAPTURE(path);
            CHECK(editor.fail(
              "prefab.create",
              core::json::object({{"entity", root}, {"path", path}})
            ) == protocol_error_code::INVALID_ARGS);
        }
        CHECK_FALSE(std::filesystem::exists(project / "outside.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(project / "outside.prefab.json.meta"));
        CHECK_FALSE(std::filesystem::exists(project / "b.prefab.json"));
        CHECK(project_root_entries(project) == rootBefore);
        CHECK(editor.fail(
          "asset.info",
          core::json::object({{"asset", "assets://../outside.prefab.json"}})
        ) == protocol_error_code::ASSET_NOT_FOUND);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
    }

    TEST_CASE("regression - asset.create_material refuses a baseColor component outside the f32 range") {
        editor_test::headless_editor editor = {};
        const core::result<core::json::document> args = core::json::document::parse(
          R"({"path":"materials/huge","baseColor":[1e39,1,1]})"
        );
        CONJURE_REQUIRE_OK(args);
        CHECK(editor.fail("asset.create_material", core::json::document::from_value(args.value().root())) ==
          protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "materials" / "huge.cmat"));
        const core::result<core::json::document> emissive = core::json::document::parse(
          R"({"path":"materials/glow","emissive":[0,1e39,0]})"
        );
        CONJURE_REQUIRE_OK(emissive);
        CHECK(editor.fail("asset.create_material", core::json::document::from_value(emissive.value().root())) ==
          protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "materials" / "glow.cmat"));
    }

    TEST_CASE("regression - asset.import of a directory is refused and writes nothing") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path directory = editor.project_directory() / "incoming" / "folder";
        write_file(directory / "inside.txt", "not imported");
        const usize records = editor.ok("asset.list").root()["count"].as_u64();
        const protocol_response response = editor.send(
          "asset.import",
          core::json::object({{"source", directory.generic_string()}})
        );
        REQUIRE_FALSE(response.ok);
        // The directory exists and cannot be read as a file: IO_ERROR, not a "not found" code (code sweep F656).
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("not a regular file") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "folder"));
        CHECK(editor.ok("asset.list").root()["count"].as_u64() == records);
        // A source that does not exist at all says so rather than calling it "not a regular file".
        const protocol_response missing = editor.send(
          "asset.import",
          core::json::object({{"source", (directory / "absent.png").generic_string()}})
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(missing.errorMessage.find("no such file") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F187 asset.import reads a relative source against the project root") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        (void) editor_test::write_tiny_png(root / "incoming" / "relative.png");
        // Not an asset path (nothing is at assets://incoming/relative.png), so a file outside the assets root:
        // the one under the project root, never one in the editor's working directory.
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", "incoming/relative.png"}})
        );
        CHECK(imported.root()["path"].as_string() == "assets://relative.png");
        CHECK(imported.root()["copied"].as_bool(false));
        CHECK(std::filesystem::is_regular_file(root / "assets" / "relative.png"));

        // A relative source that names nothing is looked for in the project, and the answer says where.
        const protocol_response missing = editor.send(
          "asset.import",
          core::json::object({{"source", "incoming/none.png"}})
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        const std::string expected = (root / "incoming" / "none.png").generic_string();
        CHECK_MESSAGE(missing.errorMessage.find(expected) != std::string::npos, missing.errorMessage);
        CHECK_FALSE(std::filesystem::exists(root / "assets" / "none.png"));

        // An asset path still comes first: a source that names an asset is that asset, not a file to copy.
        const core::json::document again = editor.ok(
          "asset.import",
          core::json::object({{"source", "relative.png"}})
        );
        CHECK(again.root()["uuid"].as_string() == imported.root()["uuid"].as_string());
        CHECK_FALSE(again.root()["copied"].as_bool(true));
    }

    TEST_CASE("asset.import - without a project there is nothing to import into and no file is read") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const protocol_error_code refused = editor.fail(
          "asset.import",
          core::json::object({{"source", "conjure_f187_no_such_folder/none.png"}})
        );
        CHECK(refused == protocol_error_code::PROJECT_NOT_OPEN);
    }

    TEST_CASE("regression - asset.import of an absolute path inside the assets directory registers the file in place") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor_test::write_tiny_png(
          editor.project_directory() / "assets" / "data" / "notes.png"
        );
        const usize entries = editor.context().undo().size();
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", file.generic_string()}})
        );
        CHECK(imported.root()["path"].as_string() == "assets://data/notes.png");
        CHECK_FALSE(imported.root()["copied"].as_bool(true));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "notes.png"));
        CHECK(editor.context().undo().size() == entries);
        // A spelling with redundant segments names the same file.
        const std::filesystem::path redundant = editor.project_directory() / "assets" / "data" / ".." / "data" /
          "notes.png";
        const core::json::document again = editor.ok(
          "asset.import",
          core::json::object({{"source", redundant.generic_string()}})
        );
        CHECK(again.root()["uuid"].as_string() == imported.root()["uuid"].as_string());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "notes.png"));
        // An explicit destination still asks for a copy.
        const core::json::document copied = editor.ok(
          "asset.import",
          core::json::object({{"source", file.generic_string()}, {"destination", "copies/notes.png"}})
        );
        CHECK(copied.root()["path"].as_string() == "assets://copies/notes.png");
        CHECK(copied.root()["copied"].as_bool(false));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "copies" / "notes.png"));
    }

    TEST_CASE("regression - code sweep F656 asset.delete refuses the open scene unless closeOpenScene is passed") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        REQUIRE(editor.context().scene_path() == TEST_SCENE);
        REQUIRE(std::filesystem::is_regular_file(test_scene_file(editor)));
        const std::string uuid = std::string(editor.ok(
          "asset.info",
          core::json::object({{"asset", TEST_SCENE}})
        ).root()["uuid"].as_string());

        // By path, by uuid and with an explicit false: each one names the open scene and is refused.
        const protocol_response refused = editor.send("asset.delete", core::json::object({{"asset", TEST_SCENE}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage.find("closeOpenScene") != std::string::npos);
        CHECK(refused.errorMessage.find(TEST_SCENE) != std::string::npos);
        CHECK(editor.fail("asset.delete", core::json::object({{"asset", uuid}})) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.delete",
          core::json::object({{"asset", "scenes/test.scene.json"}, {"closeOpenScene", false}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "asset.delete",
          core::json::object({{"asset", uuid}, {"closeOpenScene", "yes"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == TEST_SCENE);
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));

        // With the flag the file goes and the scene is closed, unsaved changes included.
        (void) editor.create_entity("Unsaved");
        REQUIRE(editor.context().scene_dirty());
        const core::json::document deleted = editor.ok(
          "asset.delete",
          core::json::object({{"asset", uuid}, {"closeOpenScene", true}})
        );
        CHECK(deleted.root()["uuid"].as_string() == uuid);
        CHECK(deleted.root()["path"].as_string() == TEST_SCENE);
        CHECK(deleted.root()["closedScene"].as_bool());
        // The first save chose this scene for startup.
        CHECK(deleted.root()["startupScene"].as_bool());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
        CHECK(editor.context().scene_path().empty());
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.fail("scene.info") == protocol_error_code::SCENE_NOT_OPEN);
        CHECK(editor.fail("asset.info", core::json::object({{"asset", uuid}})) == protocol_error_code::ASSET_NOT_FOUND);

        // Closing cleared the history, so the delete is its only entry: undo restores the file with its uuid and
        // leaves the scene closed; the restored file opens again.
        REQUIRE(editor.context().undo().size() == 1);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", TEST_SCENE}})).root()["uuid"].as_string() == uuid);
        CHECK_FALSE(editor.context().has_scene());
        const core::json::document reopened = editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(reopened.root()["entityCount"].as_i64() == 1);
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
    }

    TEST_CASE("regression - #382 asset.delete of the open scene whose file is gone says what it costs") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path(TEST_SCENE);
        REQUIRE(id.has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(test_scene_file(editor), error));
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", TEST_SCENE}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("the only copy") != std::string::npos);
        CHECK(refused.errorMessage.find("scene.save") != std::string::npos);
        CHECK(editor.context().has_scene());

        // As told: the scene is closed, and undo lists the asset again without the file or the scene.
        (void) editor.ok("asset.delete", core::json::object({{"asset", TEST_SCENE}, {"closeOpenScene", true}}));
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(database.contains(*id));
        (void) editor.ok("history.undo");
        CHECK(database.contains(*id));
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("regression - #382 asset.delete leaves the scene that took a missing scene's path alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto lost = database.find_by_path(TEST_SCENE);
        REQUIRE(lost.has_value());
        std::error_code error = {};
        const auto file = test_scene_file(editor);
        REQUIRE(std::filesystem::remove(assets::meta_path_of(file.generic_string()), error));
        CONJURE_REQUIRE_OK(database.scan());
        const auto owner = database.find_by_path(TEST_SCENE);
        REQUIRE(owner.has_value());
        REQUIRE(owner != lost);
        REQUIRE(database.is_shadowed(*lost));

        // The open scene is the other asset's: nothing asks for closeOpenScene, and nothing is closed.
        const auto deleted = editor.ok("asset.delete", core::json::object({{"asset", lost->to_string()}}));
        CHECK_FALSE(deleted.root()["closedScene"].as_bool(true));
        CHECK(editor.context().has_scene());
        CHECK(std::filesystem::exists(file));
        CHECK(database.find_by_path(TEST_SCENE) == owner);
    }

    TEST_CASE("asset.delete - closeOpenScene changes nothing for an asset that is not the open scene") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        // The open scene moves to another file, so scenes/test is a scene file like any other asset.
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "plain.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "plain.png"}}));
        const usize entries = editor.context().undo().size();

        const core::json::document scene = editor.ok("asset.delete", core::json::object({{"asset", TEST_SCENE}}));
        CHECK_FALSE(scene.root()["closedScene"].as_bool(true));
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        const core::json::document png = editor.ok(
          "asset.delete",
          core::json::object({{"asset", "plain.png"}, {"closeOpenScene", true}})
        );
        CHECK_FALSE(png.root()["closedScene"].as_bool(true));
        CHECK_FALSE(png.root()["startupScene"].as_bool(true));
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
        // Nothing was closed, so nothing cleared the history: both deletes sit on top of what was there.
        CHECK(editor.context().undo().size() == entries + 2);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));

        // An unsaved scene has no file behind it, so no asset is "the open scene".
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        REQUIRE(editor.context().scene_path().empty());
        const core::json::document other = editor.ok(
          "asset.delete",
          core::json::object({{"asset", "scenes/other.scene.json"}})
        );
        CHECK_FALSE(other.root()["closedScene"].as_bool(true));
        CHECK(editor.context().has_scene());
    }

    TEST_CASE("asset.delete - closing the open scene locally splits an open client group") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Tools"}}));
        protocol_request request = {};
        request.command = "asset.delete";
        request.args = core::json::object({{"asset", TEST_SCENE}, {"closeOpenScene", true}});
        REQUIRE(editor.context().dispatcher().dispatch(request)->ok);
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        (void) editor.ok("editor.end_transaction");
    }

    TEST_CASE("regression - code sweep F656 asset.delete with closeOpenScene is refused in a batch, a transaction "
      "and during play") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const core::json::document request = core::json::object({{"asset", TEST_SCENE}, {"closeOpenScene", true}});

        // Closing clears the undo history a batch is collecting into.
        const protocol_response batched = editor.send(
          "editor.batch",
          core::json::object({
            {"commands", core::json::array({core::json::object({{"cmd", "asset.delete"}, {"args", request}})})},
          })
        );
        REQUIRE_FALSE(batched.ok);
        CHECK(batched.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(batched.errorDetails.root()["failedIndex"].as_i64() == 0);
        CHECK(batched.errorMessage.find("batch") != std::string::npos);

        // And the one an open transaction is recording into.
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Open"}}));
        (void) editor.create_entity("In transaction");
        CHECK(editor.fail("asset.delete", core::json::document::from_value(request.root())) ==
          protocol_error_code::INVALID_ARGS);
        REQUIRE(editor.context().undo().has_open_transaction());
        (void) editor.ok("editor.end_transaction");
        CHECK(editor.context().undo().size() == 2);

        // scene.close is an editing-state command, and so is the delete that needs it.
        (void) editor.ok("play.start");
        CHECK(editor.fail("asset.delete", core::json::object({{"asset", TEST_SCENE}})) ==
          protocol_error_code::INVALID_ARGS);
        const protocol_response playing = editor.send("asset.delete", core::json::document::from_value(request.root()));
        REQUIRE_FALSE(playing.ok);
        CHECK(playing.errorCode == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(playing.errorDetails.root()["state"].as_string() == "playing");
        (void) editor.ok("play.stop");

        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == TEST_SCENE);
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
        // Outside all three the same request goes through.
        CHECK(editor.ok(
          "asset.delete",
          core::json::document::from_value(request.root())
        ).root()["closedScene"].as_bool());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
    }

    TEST_CASE("regression - code sweep F656 an undo that would delete the open scene fails and keeps the file") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        // A scene file copied in from outside: the import's undo is an asset.delete of it.
        (void) editor.ok("scene.save");
        const std::filesystem::path incoming = editor.project_directory() / "incoming" / "copied.scene.json";
        write_file(incoming, editor_test::read_text_file(test_scene_file(editor)));
        (void) editor.ok(
          "asset.import",
          core::json::object({{"source", incoming.generic_string()}, {"destination", "scenes/copied.scene.json"}})
        );
        // scene.save_as keeps the history, so the open scene now sits on the file that import's undo deletes.
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/copied"}}));
        REQUIRE(editor.context().scene_path() == "assets://scenes/copied.scene.json");
        const std::filesystem::path copied = editor.project_directory() / "assets" / "scenes" / "copied.scene.json";
        editor.log().allow_errors();
        const protocol_response undone = editor.send("history.undo");
        REQUIRE_FALSE(undone.ok);
        // The refusal of the delete itself, not some other failure of the step.
        CHECK(undone.errorMessage.find("closeOpenScene") != std::string::npos);
        CHECK(std::filesystem::is_regular_file(copied));
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == "assets://scenes/copied.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
    }

    TEST_CASE("regression - code sweep F656 a redo of asset.delete with closeOpenScene is refused when its file "
      "became the open scene") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::filesystem::path incoming = editor.project_directory() / "incoming" / "copied.scene.json";
        write_file(incoming, editor_test::read_text_file(test_scene_file(editor)));
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", incoming.generic_string()}, {"destination", "scenes/copied.scene.json"}})
        );
        const std::string uuid = std::string(imported.root()["uuid"].as_string());
        const std::filesystem::path copied = editor.project_directory() / "assets" / "scenes" / "copied.scene.json";

        // Not the open scene yet, so the flag changes nothing: a plain delete whose redo carries the flag along.
        const core::json::document deleted = editor.ok(
          "asset.delete",
          core::json::object({{"asset", uuid}, {"closeOpenScene", true}})
        );
        CHECK_FALSE(deleted.root()["closedScene"].as_bool(true));
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::is_regular_file(copied));
        REQUIRE(editor.context().undo().can_redo());
        // scene.save_as records nothing, so the redo tail survives while the open scene moves onto that file.
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/copied"}}));
        REQUIRE(editor.context().scene_path() == "assets://scenes/copied.scene.json");
        REQUIRE(editor.context().undo().can_redo());

        // The redo is the delete with closeOpenScene: closing would clear the history that is being replayed.
        editor.log().allow_errors();
        const protocol_response redone = editor.send("history.redo");
        REQUIRE_FALSE(redone.ok);
        CHECK(redone.errorMessage.find("undo or redo step") != std::string::npos);
        CHECK(std::filesystem::is_regular_file(copied));
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == "assets://scenes/copied.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
        // The failed step is dropped; what lies below it is still there to undo.
        CHECK(editor.context().undo().can_undo());
        CHECK_FALSE(editor.context().undo().can_redo());
        CHECK(editor.context().undo().size() == 2);
    }

    TEST_CASE("regression - code sweep F656 asset.delete that cannot remove the file leaves the open scene as it "
      "was") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        (void) editor.create_entity("Unsaved");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({"Unsaved"})}}));
        REQUIRE(editor.context().scene_dirty());
        const usize entries = editor.context().undo().size();
        REQUIRE(entries == 2);

        // A remove the file system refuses, on every platform: the asset's .meta is a folder that is not empty.
        // Neither the last successful save nor subsequent unsaved edits can be discarded on failure.
        const std::string saved = editor_test::read_text_file(test_scene_file(editor));
        std::filesystem::path meta = test_scene_file(editor);
        meta += ".meta";
        std::error_code ignored = {};
        REQUIRE(std::filesystem::remove(meta, ignored));
        write_file(meta / "blocker.txt", "keeps the folder from being removed");

        const protocol_response refused = editor.send(
          "asset.delete",
          core::json::object({{"asset", TEST_SCENE}, {"closeOpenScene", true}})
        );
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::IO_ERROR);
        REQUIRE(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor_test::read_text_file(test_scene_file(editor)) == saved);
        // The delete failed before the scene was closed: nothing of the session is lost.
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == TEST_SCENE);
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.ok("selection.get").root()["count"].as_u64() == 1);
        CHECK(editor.scene().world().entity_count() == 2);
        (void) editor.ok("entity.get", core::json::object({{"entity", "Unsaved"}}));
        // The unsaved work is still there and can be undone step by step.
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("asset.delete - a scene.close that fails after the delete puts the file back and leaves the scene "
      "open") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = std::string(editor.ok(
          "asset.info",
          core::json::object({{"asset", TEST_SCENE}})
        ).root()["uuid"].as_string());
        const std::string content = editor_test::read_text_file(test_scene_file(editor));
        const usize entries = editor.context().undo().size();
        REQUIRE_FALSE(editor.context().scene_dirty());

        // The guard of asset.delete makes sure scene.close is allowed, so only a stand-in can make it fail.
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("scene.close"));
        command_descriptor refusing = {};
        refusing.name = "scene.close";
        refusing.summary = "A stand-in that never closes the scene.";
        refusing.argsSchema = R"({"type":"object","additionalProperties":true})";
        refusing.resultSchema = R"({"type":"object"})";
        refusing.owner = "test";
        refusing.handler = [](command_invocation &) -> core::result<command_outcome> {
            return core::make_error(protocol_error_code::BUSY, "the stand-in never closes the scene");
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(refusing)));

        editor.clear_events();
        const protocol_response failed = editor.send(
          "asset.delete",
          core::json::object({{"asset", uuid}, {"closeOpenScene", true}})
        );
        REQUIRE_FALSE(failed.ok);
        CHECK(failed.errorCode == protocol_error_code::BUSY);
        // The file is back byte for byte under its uuid, and the session is as it was.
        REQUIRE(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor_test::read_text_file(test_scene_file(editor)) == content);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", TEST_SCENE}})).root()["uuid"].as_string() == uuid);
        CHECK(editor.context().has_scene());
        CHECK(editor.context().scene_path() == TEST_SCENE);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.warnings("STARTUP_SCENE_DELETED").empty());
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
    }

    TEST_CASE("regression - code sweep F656 asset.delete knows the open scene under another spelling of its file") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = std::string(editor.ok(
          "asset.info",
          core::json::object({{"asset", TEST_SCENE}})
        ).root()["uuid"].as_string());

        const protocol_response opened = editor.send("scene.open", core::json::object({{"path", "Scenes/TEST"}}));
        if (!opened.ok) {
            // A volume that tells the two spellings apart: the other one names no file, so the scene cannot be
            // open under it and there is nothing to guard.
            CHECK(opened.errorCode == protocol_error_code::PATH_NOT_FOUND);
            CHECK(editor.context().scene_path() == TEST_SCENE);
            MESSAGE(
              "the volume tells the two spellings apart: the spelling guard is not exercised here (the hard-link "
              "cases cover it)"
            );
            return;
        }
        // The volume ignores case: the scene is open under a spelling the database does not register.
        REQUIRE(editor.context().scene_path() == "assets://Scenes/TEST.scene.json");
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "SCENES/test.scene.json"}})}})
        );

        // The guard decides by file, not by spelling: by path and by uuid the delete is refused.
        const protocol_response refused = editor.send("asset.delete", core::json::object({{"asset", TEST_SCENE}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage.find("closeOpenScene") != std::string::npos);
        CHECK(editor.fail("asset.delete", core::json::object({{"asset", uuid}})) == protocol_error_code::INVALID_ARGS);
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));

        // With the flag it is the open scene and the startup scene, whatever either was spelled like.
        editor.clear_events();
        const core::json::document deleted = editor.ok(
          "asset.delete",
          core::json::object({{"asset", uuid}, {"closeOpenScene", true}})
        );
        CHECK(deleted.root()["closedScene"].as_bool());
        CHECK(deleted.root()["startupScene"].as_bool());
        CHECK(editor.warnings("STARTUP_SCENE_DELETED").size() == 1);
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("regression - code sweep F656 asset.delete of the startup scene succeeds with a warning event") {
        const testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "scenes/test.scene.json"}})}})
        );
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "plain.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "plain.png"}}));

        // An ordinary asset raises no warning.
        editor.clear_events();
        const core::json::document png = editor.ok("asset.delete", core::json::object({{"asset", "plain.png"}}));
        CHECK_FALSE(png.root()["startupScene"].as_bool(true));
        CHECK(editor.warnings("STARTUP_SCENE_DELETED").empty());
        CHECK_FALSE(logs.contains(core::log_level::WARN, "was the project's startup scene"));

        // The startup scene is not the open one here: no flag is needed, the delete succeeds and says so.
        editor.clear_events();
        const core::json::document deleted = editor.ok("asset.delete", core::json::object({{"asset", TEST_SCENE}}));
        CHECK(deleted.root()["startupScene"].as_bool());
        CHECK_FALSE(deleted.root()["closedScene"].as_bool(true));
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        const std::vector<protocol_event> warnings = editor.warnings("STARTUP_SCENE_DELETED");
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().data.root()["path"].as_string() == TEST_SCENE);
        CHECK(warnings.front().data.root()["message"].as_string().find("startup scene") != std::string::npos);
        // The Console says the same, once, for whoever deleted the file in the window: an event reaches protocol
        // clients only.
        const std::string said(warnings.front().data.root()["message"].as_string());
        const std::vector<std::string> lines = logs.messages(core::log_level::WARN);
        const auto says = [&said](const std::string &line) {
            return line.find(said) != std::string::npos;
        };
        CHECK(std::count_if(lines.begin(), lines.end(), says) == 1);
        // project.json still names it: the warning is the only trace, by decision.
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "scenes/test.scene.json");

        // Undo brings the file back; deleting it again (the redo) warns again.
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        editor.clear_events();
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK(editor.warnings("STARTUP_SCENE_DELETED").size() == 1);
    }

    TEST_CASE("asset.delete - a startup scene that is also the open scene needs closeOpenScene and still warns") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        // A scheme-qualified startup scene names the same asset as one relative to the assets root.
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", TEST_SCENE}})}})
        );
        editor.clear_events();
        CHECK(editor.fail("asset.delete", core::json::object({{"asset", TEST_SCENE}})) ==
          protocol_error_code::INVALID_ARGS);
        // A refused delete deleted nothing, so it warns about nothing.
        CHECK(editor.warnings("STARTUP_SCENE_DELETED").empty());
        const core::json::document deleted = editor.ok(
          "asset.delete",
          core::json::object({{"asset", TEST_SCENE}, {"closeOpenScene", true}})
        );
        CHECK(deleted.root()["closedScene"].as_bool());
        CHECK(deleted.root()["startupScene"].as_bool());
        CHECK(editor.warnings("STARTUP_SCENE_DELETED").size() == 1);
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("regression - F734 an unavailable importer cannot lose the other files in a group on undo") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const auto root = editor.project_directory() / "assets";
        std::vector<std::string> ids = {};
        std::vector<std::string> contents = {};
        const std::array<std::string, 3> names = {"first.cmat", "second.cmat", "last.cmat"};
        for (const auto &name : names) {
            const auto material = editor.ok("asset.create_material", core::json::object({{"path", name}}));
            ids.emplace_back(material.root()["uuid"].as_string());
            contents.push_back(editor_test::read_text_file(root / name));
        }
        const auto changed = root / "second.cmat.meta";
        auto meta = core::json::document::parse(editor_test::read_text_file(changed));
        CONJURE_REQUIRE_OK(meta);
        meta.value().set("importer", "conjure.test.not_loaded");
        write_file(changed, meta.value().to_string(true));
        (void) editor.ok("asset.delete", core::json::object({{"assets", support::string_array(ids)}}));
        const auto undone = editor.send("history.undo");
        CHECK_FALSE(undone.ok);
        CHECK(undone.errorMessage.find("conjure.test.not_loaded") != std::string::npos);
        for (usize index = 0; index < names.size(); ++index) {
            CAPTURE(names[index]);
            REQUIRE(std::filesystem::exists(root / names[index]));
            CHECK(editor_test::read_text_file(root / names[index]) == contents[index]);
            const auto before = editor_test::read_text_file(root / (names[index] + ".meta"));
            CHECK(before.find(ids[index]) != std::string::npos);
        }
    }

    TEST_CASE("regression - F734 a refusal names the missing member that has a reference") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        constexpr std::string_view UNUSED = "assets://unused.png";
        constexpr std::string_view USED = "assets://used.png";
        const auto next = editor_test::write_tiny_png(root / "used.png");
        const auto first = editor_test::write_tiny_png(root / "unused.png");
        (void) editor.ok("asset.import", core::json::object({{"source", UNUSED}}));
        (void) editor.ok("asset.import", core::json::object({{"source", USED}}));
        const auto texture = database.find_by_path(USED);
        REQUIRE(texture.has_value());
        const auto sprite = core::json::object({{"texture", texture->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", components}}));
        (void) editor.ok("scene.save");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(first, error));
        REQUIRE(std::filesystem::remove(next, error));
        const auto selection = core::json::array({UNUSED, USED});
        const auto refused = editor.send("asset.delete", core::json::object({{"assets", selection}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorDetails.root()["path"].as_string() == USED);
        CHECK(refused.errorDetails.root()["count"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == TEST_SCENE);
        CHECK(database.find_by_path(UNUSED).has_value());
        CHECK(database.contains(*texture));
    }

    TEST_CASE("regression - F734 a deletion validates every asset before changing any file") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto one = editor.ok("asset.create_material", core::json::object({{"path", "one"}}));
        const auto two = editor.ok("asset.create_material", core::json::object({{"path", "two"}}));
        const auto first = one.root()["uuid"].as_string();
        const auto second = two.root()["uuid"].as_string();
        const auto before = editor.context().undo().size();
        const auto revision = database.revision();
        const auto refused = [&](const core::json::document &args, protocol_error_code error) {
            CHECK(editor.fail("asset.delete", args) == error);
            CHECK(database.revision() == revision);
            CHECK(editor.context().undo().size() == before);
            CHECK(std::filesystem::exists(root / "one.cmat"));
            CHECK(std::filesystem::exists(root / "two.cmat"));
            CHECK(std::filesystem::exists(root / "one.cmat.meta"));
            CHECK(std::filesystem::exists(root / "two.cmat.meta"));
        };
        const auto invalid = protocol_error_code::INVALID_ARGS;
        refused(core::json::object({{"assets", core::json::document::array()}}), invalid);
        refused(core::json::object({{"asset", first}, {"assets", core::json::array({second})}}), invalid);
        refused(core::json::object({{"assets", core::json::array({first, "one.cmat"})}}), invalid);
        refused(core::json::object({{"assets", core::json::array({first, 4})}}), invalid);
        refused(
          core::json::object({{"assets", core::json::array({first, "no.cmat"})}}),
          protocol_error_code::ASSET_NOT_FOUND
        );
        (void) editor.ok("scene.save");
        const auto args = core::json::object({{"assets", core::json::array({first, TEST_SCENE})}});
        CHECK(editor.fail("asset.delete", args) == invalid);
        CHECK(std::filesystem::exists(root / "one.cmat"));
        REQUIRE(editor.context().has_scene());
        auto close = args;
        close.set("closeOpenScene", true);
        (void) editor.ok("asset.delete", close);
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(std::filesystem::exists(root / "one.cmat"));
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(root / "one.cmat"));
        CHECK(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("regression - F734 removing a group is one guarded history entry and one database revision") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto one = editor.ok("asset.create_material", core::json::object({{"path", "one"}}));
        const auto two = editor.ok("asset.create_material", core::json::object({{"path", "two"}}));
        const auto first = core::uuid::parse(one.root()["uuid"].as_string());
        const auto second = core::uuid::parse(two.root()["uuid"].as_string());
        REQUIRE(first.has_value());
        REQUIRE(second.has_value());
        const auto path = root / "two.cmat";
        const auto sidecar = editor_test::read_text_file(root / "two.cmat.meta");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(path, error));
        const auto before = editor.context().undo().size();
        const auto revision = database.revision();
        const auto names = core::json::array({first->to_string(), "two.cmat"});
        const auto removed = editor.ok("asset.delete", core::json::object({{"assets", names}}));
        CHECK(removed.root()["count"].as_u64() == 2);
        CHECK(editor.context().undo().size() == before + 1);
        CHECK(database.revision() == revision + 1);
        CHECK_FALSE(database.contains(*first));
        CHECK_FALSE(database.contains(*second));
        CHECK_FALSE(std::filesystem::exists(root / "one.cmat"));
        CHECK_FALSE(std::filesystem::exists(root / "two.cmat.meta"));
        testing::log_capture logs = {};
        SUBCASE("normal round trip") {
            (void) editor.ok("history.undo");
            CHECK(database.contains(*first));
            CHECK(database.contains(*second));
            CHECK(std::filesystem::exists(root / "one.cmat"));
            CHECK_FALSE(std::filesystem::exists(path));
            CHECK(editor_test::read_text_file(root / "two.cmat.meta") == sidecar);
            const auto restoredRevision = database.revision();
            (void) editor.ok("history.redo");
            CHECK(database.revision() == restoredRevision + 1);
            CHECK_FALSE(database.contains(*first));
            CHECK_FALSE(database.contains(*second));
            CHECK_FALSE(std::filesystem::exists(root / "two.cmat.meta"));
        }
        SUBCASE("an occupied second destination stops both restores") {
            write_file(path, "outside");
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(path) == "outside");
            CHECK_FALSE(std::filesystem::exists(root / "one.cmat"));
            CHECK_FALSE(database.contains(*first));
            CHECK_FALSE(database.contains(*second));
            CHECK(logs.contains(core::log_level::WARN, "two.cmat"));
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        SUBCASE("a changed second member keeps both on redo") {
            (void) editor.ok("history.undo");
            write_file(path, "outside");
            (void) editor.ok("history.redo");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(path) == "outside");
            CHECK(std::filesystem::exists(root / "one.cmat"));
            CHECK(database.contains(*first));
            CHECK(database.contains(*second));
            CHECK(logs.contains(core::log_level::WARN, "two.cmat"));
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
    }

    TEST_CASE("regression - #382 a missing model is still used by a prefab and a resaved scene through its mesh") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "assets://models/robot.gltf";
        const auto file = editor.project_directory() / "assets" / "models" / "robot.gltf";
        write_file(file, TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto id = database.find_by_path(PATH);
        const auto mesh = database.find_by_path("assets://models/robot.gltf#mesh/0");
        REQUIRE(id.has_value());
        REQUIRE(mesh.has_value());

        // First save registers the empty scene. The edit is saved over the same path and closed before
        // a watcher pass. The prefab and both scene entities refer to the child uuid, never the model's.
        (void) editor.ok("scene.save");
        const auto component = core::json::object({{"mesh", mesh->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.mesh_renderer", component}});
        const auto args = core::json::object({{"name", "Robot"}, {"components", components}});
        const auto created = editor.ok("entity.create", args);
        (void) editor.ok("prefab.create", core::json::object({
          {"entity", created.root()["guid"].as_string()},
          {"path", "prefabs/robot"},
        }));
        (void) editor.ok("entity.create", args);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close");

        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
        const auto meta = editor.project_directory() / "assets" / "models" / "robot.gltf.meta";
        const auto before = editor_test::read_text_file(meta);
        const u64 revision = editor.context().undo().revision();
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", id->to_string()}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        const auto details = refused.errorDetails.root();
        CHECK(details["missingSource"].as_bool());
        CHECK(details["path"].as_string() == PATH);
        CHECK(details["count"].as_u64() == 2);
        REQUIRE(details["references"].size() == 2);
        CHECK(details["references"][0].as_string() == "assets://prefabs/robot.prefab.json");
        CHECK(details["references"][1].as_string() == TEST_SCENE);
        CHECK(database.contains(*id));
        CHECK(database.contains(*mesh));
        CHECK(editor_test::read_text_file(meta) == before);
        CHECK(editor.context().undo().revision() == revision);
        (void) editor.ok("asset.delete", core::json::object({{"asset", PATH}, {"force", true}}));
        CHECK_FALSE(database.contains(*id));
        CHECK_FALSE(database.contains(*mesh));
        CHECK_FALSE(std::filesystem::exists(meta));
        for (usize round = 0; round < 2; ++round) {
            REQUIRE(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            CHECK(database.find_by_path(PATH) == id);
            CHECK(database.find_by_path("assets://models/robot.gltf#mesh/0") == mesh);
            CHECK_FALSE(std::filesystem::exists(file));
            CHECK(editor_test::read_text_file(meta) == before);
            REQUIRE(editor.ok("history.redo").root()["applied"].as_u64() == 1);
            CHECK_FALSE(database.contains(*id));
            CHECK_FALSE(database.contains(*mesh));
            CHECK_FALSE(std::filesystem::exists(meta));
        }
    }

    TEST_CASE("asset.delete - the legacy result names every direct user without a twenty file limit") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "sky.png");
        const auto image = editor.ok("asset.import", core::json::object({{"source", "sky.png"}}));
        const std::string id(image.root()["uuid"].as_string());
        const auto sprite = editor.create_entity("Sky");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", id}})}
        }));
        for (u32 i = 0; i < 21; ++i) {
            (void) editor.ok("scene.save_as", core::json::object({{"path", std::format("scenes/day{:02}", i)}}));
        }
        const auto answer = editor.ok("asset.delete", core::json::object({{"asset", id}}));
        const auto users = answer.root()["brokenReferences"];
        REQUIRE(users.size() == 21);
        for (usize i = 0; i < users.size(); ++i) {
            CHECK(users[i].as_string() == std::format("assets://scenes/day{:02}.scene.json", i));
        }
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(editor.project_directory() / "assets/sky.png"));
    }

    TEST_CASE("asset.delete_folder - the legacy result names a dirty scene using a deleted file") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "maps/stone.png");
        const auto image = editor.ok("asset.import", core::json::object({{"source", "maps/stone.png"}}));
        (void) editor.ok("scene.save");
        const auto sprite = editor.create_entity("Stone");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", image.root()["uuid"]}})}
        }));
        const auto answer = editor.ok("asset.delete_folder", core::json::object({{"path", "maps"}, {"force", true}}));
        const auto users = answer.root()["brokenReferences"];
        REQUIRE(users.size() == 1);
        CHECK(users[0].as_string() == editor.context().scene_path());
    }

    TEST_CASE("regression - #382 a missing texture reports the full count and the first twenty paths in order") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "assets://textures/cell.png";
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets" / "textures" / "cell.png");
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto texture = database.find_by_path(PATH);
        REQUIRE(texture.has_value());
        const std::string sprite = editor.create_entity("Cell");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite},
          {"type", "sprite"},
          {"value", core::json::object({{"texture", texture->to_string()}})},
        }));

        // The first alphabetical path drops its reference on a second save. An entity named with
        // the exact uuid is just text and must not bring the scene back into the list.
        for (u32 index = 22; index > 0; --index) {
            CAPTURE(index);
            const auto path = std::format("scenes/ref-{:02}", index);
            (void) editor.ok("scene.save_as", core::json::object({{"path", path}}));
        }
        (void) editor.ok("entity.destroy", core::json::object({{"entity", sprite}}));
        (void) editor.create_entity(texture->to_string());
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*texture));
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", PATH}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        const auto details = refused.errorDetails.root();
        CHECK(details["missingSource"].as_bool());
        CHECK(details["path"].as_string() == PATH);
        CHECK(details["count"].as_u64() == 21);
        const auto names = details["references"];
        REQUIRE(names.size() == 20);
        for (usize index = 0; index < names.size(); ++index) {
            CAPTURE(index);
            CHECK(names[index].as_string() == std::format("assets://scenes/ref-{:02}.scene.json", index + 2));
        }
    }

    TEST_CASE("regression - #382 the edit scene counts once when it has an unsaved reference to a missing asset") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "assets://textures/sky.png";
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets" / "textures" / "sky.png");
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto texture = database.find_by_path(PATH);
        REQUIRE(texture.has_value());
        (void) editor.ok("scene.save");
        const auto sprite = core::json::object({{"texture", texture->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", components}}));
        REQUIRE(editor.context().scene_dirty());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*texture));
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", PATH}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorDetails.root()["count"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == TEST_SCENE);
        CHECK(editor.context().scene_dirty());
    }

    TEST_CASE("regression - #392 a returned source without its sidecar is an incomplete batch rollback") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &original = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        auto *files = &original.vfs();
        sidecar_lookup lookup(files);
        assets::importer_registry importers = {};
        assets::asset_database database(*files, importers, original.types());
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.open(".conjure/test-cache", "test"));
        const auto file = editor.project_directory() / "assets/guard.bin";
        write_file(file, "kept");
        CONJURE_REQUIRE_OK(database.add_file("assets://guard.bin"));
        REQUIRE(files->exists("assets/guard.bin.meta"));
        auto args = core::json::document::object();
        SUBCASE("single source") {
            args = core::json::object({{"asset", "guard.bin"}});
        }
        SUBCASE("selection") {
            args = core::json::object({{"assets", core::json::array({"guard.bin"})}});
        }
        const auto request = core::json::object({{"cmd", "asset.delete"}, {"args", args}});
        const auto create = core::json::object({
          {"cmd", "entity.create"}, {"args", core::json::object({{"name", "Reverted"}})}
        });
        const auto roots = editor.scene().roots().size();
        context.engine_context().assetDatabase = &database;
        const auto response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({create, request})}})
        );
        context.engine_context().assetDatabase = &original;
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorMessage.find("Cannot restore 'assets/guard.bin.meta'") != std::string::npos);
        CHECK_FALSE(response.errorDetails.root()["unchanged"].as_bool(true));
        CHECK_FALSE(response.errorDetails.root()["batchUnchanged"].as_bool(true));
        CHECK(editor.scene().roots().size() == roots);
        CHECK(editor_test::read_text_file(file) == "kept");
        CHECK_FALSE(files->exists("assets/guard.bin.meta"));
    }

    TEST_CASE("regression - #392 a script alone can protect a missing asset without the script runtime") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting() == nullptr);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto image = editor_test::write_tiny_png(root / "stamp.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "stamp.png"}}));
        const auto texture = database.find_by_path("assets://stamp.png");
        REQUIRE(texture.has_value());
        const auto guid = editor.create_entity(texture->to_string());
        auto file = test_scene_file(editor);
        std::string_view path = TEST_SCENE;
        core::json::document fields = core::json::object({{"image", texture->to_string()}});
        SUBCASE("a scalar in a saved scene") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("a list in a prefab") {
            (void) editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "stamp"}}));
            file = root / "stamp.prefab.json";
            path = "assets://stamp.prefab.json";
            fields = core::json::object({{"image", core::json::array({texture->to_string()})}});
        }
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        // Start with the editor's own archive. An editor without scripting preserves this unknown component.
        const auto original = editor_test::read_text_file(file);
        const usize key = original.find("\"components\"");
        REQUIRE(key != std::string::npos);
        const usize start = original.find('{', key);
        REQUIRE(start != std::string::npos);
        const auto write_script = [&](bool entityField) {
            auto script = core::json::object({{"class", "Game.Stamp"}, {"fields", fields}});
            if (entityField) {
                script.set("entityFields", core::json::array({"image"}));
            }
            auto text = original;
            text.insert(start + 1, "\"conjure.scripting.script_component\":{\"scripts\":[" +
              script.to_string() + "]},");
            write_file(file, text);
        };
        write_script(false);
        (void) editor.ok("asset.reimport", core::json::object({{"asset", path}}));
        const auto document = database.find_by_path(path);
        REQUIRE(document.has_value());
        REQUIRE_FALSE(database.is_stale(*document));
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(image, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*texture));
        const auto args = core::json::object({{"asset", "stamp.png"}});
        const auto refused = editor.send("asset.delete", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorDetails.root()["count"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == path);
        CHECK(database.contains(*texture));
        // Neither a saved entity link nor the entity's name is an asset reference, even before a watcher pass.
        write_script(true);
        (void) editor.ok("asset.delete", args);
        CHECK_FALSE(database.contains(*texture));
    }

    TEST_CASE("regression - #392 script fields supplement cooked module dependencies without opening archives") {
        const testing::temp_directory scratch("saved_component");
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        options.projectFolder = [&](const testing::temp_directory &) { return scratch.path(); };
        bool prefab = false;
        SUBCASE("scene") {}
        SUBCASE("prefab") {
            prefab = true;
        }
        const std::string_view path = prefab ? "assets://stamp.prefab.json" : TEST_SCENE;
        const auto root = scratch.path() / "assets";
        const auto first = root / "module.png";
        const auto second = root / "script.png";
        {
            editor_test::headless_editor editor(options);
            auto &registry = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().components);
            CONJURE_REQUIRE_OK(registry.register_described(ecs::describe_component<stamp_component>()));
            const auto image = [&](const std::filesystem::path &source) {
                (void) editor_test::write_tiny_png(source);
                const auto imported = editor.ok(
                  "asset.import", core::json::object({{"source", source.filename().generic_string()}})
                );
                return std::string(imported.root()["uuid"].as_string());
            };
            const auto moduleImage = image(first);
            const auto scriptImage = image(second);
            const auto guid = editor.create_entity("Stamp");
            auto file = test_scene_file(editor);
            if (prefab) {
                (void) editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "stamp"}}));
                file = root / "stamp.prefab.json";
            } else {
                (void) editor.ok("scene.save");
            }
            (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
            auto saved = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(saved);
            REQUIRE(saved.value().set_pointer("/archive/entities/0/components/test.stamp", core::json::object({
              {"texture", moduleImage}
            })));
            const auto script = core::json::object({
              {"class", "Game.Stamp"}, {"fields", core::json::object({{"image", scriptImage}})}
            });
            REQUIRE(saved.value().set_pointer(
              "/archive/entities/0/components/conjure.scripting.script_component",
              core::json::object({{"scripts", core::json::array({script})}})
            ));
            CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
            (void) editor.ok("asset.reimport", core::json::object({{"asset", path}}));
        }

        // Reopen the same project without the module. Its cooked edge survives even though
        // the component is no longer available to an archive reader in this editor.
        options.withScene = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting() == nullptr);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto document = database.find_by_path(path);
        const auto texture = database.find_by_path("assets://module.png");
        REQUIRE(document.has_value());
        REQUIRE(texture.has_value());
        REQUIRE_FALSE(database.is_stale(*document));
        REQUIRE(database.dependencies_of(*document) == std::vector<assets::asset_id>{*texture});
        for (const auto &file : {first, second}) {
            const auto name = file.filename().generic_string();
            CAPTURE(name);
            const auto id = database.find_by_path("assets://" + name);
            REQUIRE(id.has_value());
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(file, error));
            CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
            editor.log().clear();
            const auto refused = editor.send("asset.delete", core::json::object({{"asset", name}}));
            CHECK_FALSE(editor.log().contains(core::log_level::WARN, "unknown component(s)"));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorDetails.root()["count"].as_u64() == 1);
            CHECK(refused.errorDetails.root()["references"][0].as_string() == path);
            CHECK(database.contains(*id));
        }
    }

    TEST_CASE("regression - #392 a later preserved script component protects its assets without a runtime") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting() == nullptr);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto image = editor_test::write_tiny_png(root / "stamp.png");
        const auto other = editor_test::write_tiny_png(root / "other.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "stamp.png"}}));
        (void) editor.ok("asset.import", core::json::object({{"source", "other.png"}}));
        const auto texture = database.find_by_path("assets://stamp.png");
        const auto link = database.find_by_path("assets://other.png");
        REQUIRE(texture.has_value());
        REQUIRE(link.has_value());
        const auto guid = editor.create_entity("Stamp");
        auto file = test_scene_file(editor);
        std::string_view path = TEST_SCENE;
        SUBCASE("scene") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("prefab") {
            (void) editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "stamp"}}));
            file = root / "stamp.prefab.json";
            path = "assets://stamp.prefab.json";
        }
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        auto text = editor_test::read_text_file(file);
        const usize key = text.find("\"components\"");
        REQUIRE(key != std::string::npos);
        const usize start = text.find('{', key);
        REQUIRE(start != std::string::npos);
        const auto script = core::json::object({
          {"class", "Game.Stamp"},
          {"fields", core::json::object({{"image", texture->to_string()}, {"target", link->to_string()}})},
          {"entityFields", core::json::array({"target"})}
        });
        // Two unresolved components survive in the archive, even when they have the same name.
        text.insert(start + 1, R"("conjure.scripting.script_component":{"scripts":[]},)"
          R"("conjure.scripting.script_component":{"scripts":[)" + script.to_string() + "]},");
        write_file(file, text);
        (void) editor.ok("asset.reimport", core::json::object({{"asset", path}}));
        const auto document = database.find_by_path(path);
        REQUIRE(document.has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(image, error));
        REQUIRE(std::filesystem::remove(other, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*texture));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*link));
        REQUIRE_FALSE(database.is_stale(*document));
        const auto cooked = database.dependencies_of(*document);
        REQUIRE(std::find(cooked.begin(), cooked.end(), *texture) == cooked.end());
        editor.log().clear();
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", "stamp.png"}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorDetails.root()["count"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == path);
        CHECK(database.contains(*texture));
        (void) editor.ok("asset.delete", core::json::object({{"asset", "other.png"}}));
        CHECK_FALSE(database.contains(*link));
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "unknown component(s)"));
    }

    TEST_CASE("regression - #392 an escaped script component name still protects a missing asset") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting() == nullptr);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto image = editor_test::write_tiny_png(root / "stamp.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "stamp.png"}}));
        const auto texture = database.find_by_path("assets://stamp.png");
        REQUIRE(texture.has_value());
        const auto guid = editor.create_entity("Stamp");
        auto file = test_scene_file(editor);
        std::string_view path = TEST_SCENE;
        SUBCASE("scene") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("prefab") {
            (void) editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "stamp"}}));
            file = root / "stamp.prefab.json";
            path = "assets://stamp.prefab.json";
        }
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        auto text = editor_test::read_text_file(file);
        const usize key = text.find("\"components\"");
        REQUIRE(key != std::string::npos);
        const usize start = text.find('{', key);
        REQUIRE(start != std::string::npos);
        const auto script = core::json::object({
          {"class", "Game.Stamp"}, {"fields", core::json::object({{"image", texture->to_string()}})},
        });
        text.insert(start + 1, R"("conjure.scripting.script\u005fcomponent":{"scripts":[)" +
          script.to_string() + "]},");
        REQUIRE(text.find("conjure.scripting.script_component") == std::string::npos);
        write_file(file, text);
        (void) editor.ok("asset.reimport", core::json::object({{"asset", path}}));
        const auto document = database.find_by_path(path);
        REQUIRE(document.has_value());
        REQUIRE_FALSE(database.is_stale(*document));
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(image, error));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*texture));
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", "stamp.png"}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorDetails.root()["count"].as_u64() == 1u);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == path);
        CHECK(database.contains(*texture));
    }

    TEST_CASE("regression - #382 an edit made before play counts as a use of a missing asset during play") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "assets://textures/sky.png";
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets" / "textures" / "sky.png");
        (void) editor.ok("asset.import", core::json::object({{"source", PATH}}));
        const auto texture = database.find_by_path(PATH);
        REQUIRE(texture.has_value());
        (void) editor.ok("scene.save");
        const auto sprite = core::json::object({{"texture", texture->to_string()}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        const std::string sky = std::string(editor.ok(
          "entity.create",
          core::json::object({{"name", "Sky"}, {"components", components}})
        ).root()["guid"].as_string());
        (void) editor.ok("play.start");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        SUBCASE("the game still has it") {}
        SUBCASE("the game destroyed it, and play.stop brings it back") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", sky}}));
        }
        const auto refused = editor.send("asset.delete", core::json::object({{"asset", PATH}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["count"].as_u64() == 1);
        CHECK(refused.errorDetails.root()["references"][0].as_string() == TEST_SCENE);
        CHECK(database.contains(*texture));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - #382 a missing asset beside another one at its path goes alone and comes back alone") {
        const auto exercise = [](bool live, bool group) {
            CAPTURE(live);
            CAPTURE(group);
            editor_test::headless_editor editor = {};
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto root = editor.project_directory() / "assets";
            const auto file = editor_test::write_tiny_png(root / "rock.png");
            const auto meta = root / "rock.png.meta";
            (void) editor.ok("asset.import", core::json::object({{"source", "rock.png"}}));
            (void) editor.ok("asset.create_material", core::json::object({{"path", "sand"}}));
            const auto lost = database.find_by_path("assets://rock.png");
            REQUIRE(lost.has_value());
            const auto sprite = core::json::object({{"texture", lost->to_string()}});
            const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
            (void) editor.ok("entity.create", core::json::object({{"name", "Rock"}, {"components", components}}));
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(meta, error));
            CONJURE_REQUIRE_OK(database.scan());
            const auto owner = database.find_by_path("assets://rock.png");
            REQUIRE(owner.has_value());
            REQUIRE(owner != lost);
            if (!live) {
                REQUIRE(std::filesystem::remove(file, error));
                CONJURE_REQUIRE_OK(database.mark_source_missing(*owner));
            }
            const auto sidecar = editor_test::read_text_file(meta);
            const auto untouched = [&]() {
                CHECK(std::filesystem::exists(file) == live);
                CHECK(editor_test::read_text_file(meta) == sidecar);
                CHECK(database.find_by_path("assets://rock.png") == owner);
            };

            // The scene still names the lost one: it is asked about as any missing asset is.
            core::json::document args = core::json::object({{"asset", lost->to_string()}});
            if (group) {
                args = core::json::object({{"assets", core::json::array({lost->to_string(), "sand.cmat"})}});
            }
            const auto refused = editor.send("asset.delete", args);
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorDetails.root()["missingSource"].as_bool());
            CHECK(database.contains(*lost));

            args.set("force", true);
            (void) editor.ok("asset.delete", args);
            CHECK_FALSE(database.contains(*lost));
            untouched();
            for (u32 pass = 0; pass < 2; ++pass) {
                CAPTURE(pass);
                (void) editor.ok("history.undo");
                CHECK(database.is_shadowed(*lost));
                CHECK(std::filesystem::exists(root / "sand.cmat"));
                untouched();
                (void) editor.ok("history.redo");
                CHECK_FALSE(database.contains(*lost));
                CHECK(std::filesystem::exists(root / "sand.cmat") == !group);
                untouched();
            }
        };
        for (const bool live : {true, false}) {
            exercise(live, false);
            exercise(live, true);
        }
    }

    TEST_CASE("regression - #382 a missing file or sidecar that comes back is protected in both directions") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto file = editor.project_directory() / "assets" / "gone.cmat";
        const auto meta = editor.project_directory() / "assets" / "gone.cmat.meta";
        const auto created = editor.ok("asset.create_material", core::json::object({{"path", "gone"}}));
        const auto id = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        REQUIRE(std::filesystem::remove(meta, error));
        (void) editor.ok("asset.delete", core::json::object({{"asset", "gone.cmat"}}));
        REQUIRE_FALSE(database.contains(*id));
        testing::log_capture logs = {};
        SUBCASE("source returned before undo") {
            write_file(file, "outside");
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            CHECK_FALSE(database.contains(*id));
            CHECK_FALSE(std::filesystem::exists(meta));
            CHECK(editor_test::read_text_file(file) == "outside");
        }
        SUBCASE("sidecar returned after undo") {
            (void) editor.ok("history.undo");
            REQUIRE(database.contains(*id));
            CHECK_FALSE(std::filesystem::exists(meta));
            write_file(meta, "another sidecar");
            (void) editor.ok("history.redo");
            (void) editor.ok("history.undo");
            CHECK(database.contains(*id));
            CHECK_FALSE(std::filesystem::exists(file));
            CHECK(editor_test::read_text_file(meta) == "another sidecar");
        }
        CHECK(logs.contains(core::log_level::WARN, "gone.cmat"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #382 a live file without a sidecar comes back with its known ids") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        write_file(root / "rock.gltf", TRIANGLE_GLTF);
        (void) editor.ok("asset.import", core::json::object({{"source", "rock.gltf"}}));
        const auto primary = database.find_by_path("assets://rock.gltf");
        const auto child = database.find_by_path("assets://rock.gltf#mesh/0");
        REQUIRE(primary.has_value());
        REQUIRE(child.has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(root / "rock.gltf.meta", error));
        (void) editor.ok("asset.delete", core::json::object({{"asset", "rock.gltf"}}));
        (void) editor.ok("history.undo");
        CHECK(database.find_by_path("assets://rock.gltf") == primary);
        CHECK(database.find_by_path("assets://rock.gltf#mesh/0") == child);
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(root / "rock.gltf"));
        CHECK_FALSE(database.contains(*child));
    }

    TEST_CASE("regression - #382 outside settings and a client-supplied previous state cannot bypass deletion guards") {
        editor_test::headless_editor editor = {};
        const auto created = editor.ok("asset.create_material", core::json::object({{"path", "paint"}}));
        const auto id = created.root()["uuid"].as_string();
        const auto meta = editor.project_directory() / "assets" / "paint.cmat.meta";
        const auto request = core::json::object({
          {"asset", id}, {"previous", core::json::object({{"registered", true}})}
        });
        CHECK(editor.fail("asset.delete", request) == protocol_error_code::INVALID_ARGS);
        REQUIRE(std::filesystem::is_regular_file(meta));
        (void) editor.ok("asset.delete", core::json::object({{"asset", id}}));
        (void) editor.ok("history.undo");
        auto changed = core::json::document::parse(editor_test::read_text_file(meta));
        CONJURE_REQUIRE_OK(changed);
        changed.value().set("settings", core::json::object({{"external", 1}}));
        const auto text = changed.value().to_string();
        write_file(meta, text);
        testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::is_regular_file(meta));
        CHECK(editor_test::read_text_file(meta) == text);
        CHECK(logs.contains(core::log_level::WARN, "paint.cmat"));
    }

    TEST_CASE("regression - #382 redo of a deletion leaves outside changes in place") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto file = editor.project_directory() / "assets" / "shared.cmat";
        const auto meta = editor.project_directory() / "assets" / "shared.cmat.meta";
        const auto created = editor.ok("asset.create_material", core::json::object({{"path", "shared"}}));
        const auto id = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        (void) editor.ok("asset.delete", core::json::object({{"asset", "shared.cmat"}}));
        REQUIRE_FALSE(database.contains(*id));
        (void) editor.ok("history.undo");
        REQUIRE(database.contains(*id));
        const auto previous = editor_test::read_text_file(meta);
        write_file(file, "outside");
        testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        CHECK(database.contains(*id));
        CHECK(editor_test::read_text_file(file) == "outside");
        CHECK(editor_test::read_text_file(meta) == previous);
        CHECK(logs.contains(core::log_level::WARN, "shared.cmat"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #379 extra Save As uses the orphan sidecar or fails if its spelling cannot be found") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &files = context.filesystem();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        constexpr std::string_view SOURCE = "assets://level.scene.json";
        constexpr std::string_view META = "assets://level.scene.json.meta";
        (void) editor.ok("scene.save_as", core::json::object({{"path", SOURCE}}));
        const auto id = database.find_by_path(SOURCE);
        REQUIRE(id.has_value());
        const auto before = files.read_file(META);
        CONJURE_REQUIRE_OK(before);
        CONJURE_REQUIRE_OK(files.remove(SOURCE));
        (void) editor.create_entity("Second");
        bool omit = false;
        SUBCASE("only the sidecar is present") {
            omit = false;
        }
        SUBCASE("stat found the sidecar but it is gone from the listing") {
            omit = true;
        }
        const testing::log_capture logs = {};
        const sidecar_lookup lookup(context, omit);
        const auto saved = editor.send("scene.save_as", core::json::object({{"path", "LEVEL"}}));
        if (omit) {
            REQUIRE_FALSE(saved.ok);
            CHECK(saved.errorCode == protocol_error_code::IO_ERROR);
            CHECK(saved.errorMessage.find("cannot identify the spelling") != std::string::npos);
            CHECK(saved.errorMessage.find("LEVEL.scene.json.meta") != std::string::npos);
            CHECK_FALSE(files.exists(SOURCE));
            CHECK_FALSE(files.exists("assets://LEVEL.scene.json"));
        } else {
            REQUIRE_MESSAGE(saved.ok, saved.errorMessage);
            CHECK(saved.result.root()["path"].as_string() == SOURCE);
            CHECK(files.exists(SOURCE));
            CHECK(logs.contains(core::log_level::WARN, "LEVEL.scene.json"));
        }
        CHECK(context.scene_path() == SOURCE);
        CHECK(database.find_by_path(SOURCE) == id);
        CHECK_FALSE(database.find_by_path("assets://LEVEL.scene.json").has_value());
        const auto after = files.read_file(META);
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value() == before.value());
    }

    TEST_CASE("regression - #379 extra Play, batch and transaction undo keep a changed member and undo its sibling") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const usize steps = context.undo().size();
        const auto first = core::json::object({{"path", "first"}});
        const auto second = core::json::object({{"path", "second"}});
        SUBCASE("Play") {
            (void) editor.ok("play.start");
            (void) editor.ok("asset.create_material", first);
            (void) editor.ok("asset.create_material", second);
            CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 2);
        }
        SUBCASE("editor.batch") {
            const auto commands = core::json::array({
              core::json::object({{"cmd", "asset.create_material"}, {"args", first}}),
              core::json::object({{"cmd", "asset.create_material"}, {"args", second}}),
            });
            (void) editor.ok("editor.batch", core::json::object({{"commands", commands}}));
        }
        SUBCASE("transaction") {
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Two materials"}}));
            (void) editor.ok("asset.create_material", first);
            (void) editor.ok("asset.create_material", second);
            (void) editor.ok("editor.end_transaction");
        }
        REQUIRE(context.undo().size() == steps + 1);
        const auto root = editor.project_directory() / "assets";
        const auto sibling = database.find_by_path("assets://first.cmat");
        const auto kept = database.find_by_path("assets://second.cmat");
        REQUIRE(sibling.has_value());
        REQUIRE(kept.has_value());
        const auto before = editor_test::read_text_file(root / "first.cmat");
        const auto sidecar = editor_test::read_text_file(root / "second.cmat.meta");
        constexpr std::string_view EDIT = R"({"name":"outside","metallicFactor":0.25})";
        write_file(root / "second.cmat", EDIT);
        const auto check = [&]() {
            CHECK(database.find_by_path("assets://second.cmat") == kept);
            CHECK(editor_test::read_text_file(root / "second.cmat") == EDIT);
            CHECK(editor_test::read_text_file(root / "second.cmat.meta") == sidecar);
        };
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        check();
        CHECK_FALSE(database.contains(*sibling));
        CHECK_FALSE(std::filesystem::exists(root / "first.cmat"));
        CHECK_FALSE(std::filesystem::exists(root / "first.cmat.meta"));
        (void) editor.ok("history.redo");
        check();
        CHECK(database.find_by_path("assets://first.cmat") == sibling);
        CHECK(editor_test::read_text_file(root / "first.cmat") == before);
        CHECK(logs.contains(core::log_level::WARN, "second.cmat"));
    }

    TEST_CASE("regression - #379 extra edited material and applied prefab survive outside changes before a scan") {
        bool move = false;
        SUBCASE("edit the contents") {
            move = false;
        }
        SUBCASE("move both files before the watcher runs") {
            move = true;
        }
        for (const bool prefab : {false, true}) {
            CAPTURE(prefab);
            editor_test::headless_editor editor = {};
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            auto &files = editor.context().filesystem();
            const auto root = editor.project_directory() / "assets";
            std::string name = {};
            if (!prefab) {
                name = "stone.cmat";
                (void) editor.ok("asset.create_material", core::json::object({{"path", name}, {"metallic", 0.25}}));
                (void) editor.ok("asset.set", core::json::object({
                  {"asset", name}, {"path", "metallicFactor"}, {"value", 0.5}
                }));
            } else {
                name = "stone.prefab.json";
                std::string uuid = {};
                const auto entity = unloaded_prefab(editor, "stone", uuid);
                (void) editor.ok("component.set", sprite_size_args(entity, 2.0f));
                (void) editor.ok("prefab.apply", core::json::object({{"entity", entity}}));
            }
            const std::string path = "assets://" + name;
            const auto id = database.find_by_path(path);
            REQUIRE(id.has_value());
            const auto sidecar = editor_test::read_text_file(root / (name + ".meta"));
            std::string bytes = editor_test::read_text_file(root / name);
            std::string kept = name;
            if (!move) {
                bytes += "\n";
                write_file(root / name, bytes);
            } else {
                kept = "moved-" + name;
                CONJURE_REQUIRE_OK(files.rename(path, "assets://" + kept));
                CONJURE_REQUIRE_OK(files.rename(path + ".meta", "assets://" + kept + ".meta"));
                REQUIRE(database.find_by_path(path) == id);
            }
            const auto check = [&]() {
                CHECK(editor_test::read_text_file(root / kept) == bytes);
                CHECK(editor_test::read_text_file(root / (kept + ".meta")) == sidecar);
                if (kept != name) {
                    CHECK_FALSE(files.exists(path));
                    CHECK_FALSE(files.exists(path + ".meta"));
                }
            };
            const testing::log_capture logs = {};
            (void) editor.ok("history.undo");
            check();
            (void) editor.ok("history.redo");
            check();
            CHECK(logs.contains(core::log_level::WARN, name));
            CONJURE_REQUIRE_OK(database.scan());
            CHECK(database.find_by_path("assets://" + kept) == id);
        }
    }

    TEST_CASE("regression - #379 extra shuffled model, prefab and material histories keep outside owners [slow]") {
        enum class change : u8 {
            MOVE_UNSEEN,
            DELETE_PAIR,
            ADOPT_COPY,
            NEW_OCCUPANT
        };
        struct source {
            std::string path = {};
            std::string owner = {};
            std::string bytes = {};
            std::string sidecar = {};
            assets::asset_id id = {};
            std::optional<assets::asset_id> mesh = {};
            change action = change::MOVE_UNSEEN;
            bool present = true;
        };

        // Every block covers the four outside actions for each source type. Vary the stack order, when the
        // files change and the trip back and forth through the resulting three entries independently.
        constexpr std::array<std::string_view, 3> NAMES = {"model.gltf", "cell.prefab.json", "stone.cmat"};
        std::array<change, 4> actions = {
          change::MOVE_UNSEEN, change::DELETE_PAIR, change::ADOPT_COPY, change::NEW_OCCUPANT
        };
        for (usize sequence = 0; sequence < 12; ++sequence) {
            const u64 seed = testing::environment().seed + sequence;
            CAPTURE(sequence);
            CAPTURE(seed);
            std::mt19937_64 random(seed);
            if (sequence % actions.size() == 0) {
                std::shuffle(actions.begin(), actions.end(), random);
            }
            editor_test::headless_editor editor = {};
            auto &files = editor.context().filesystem();
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            auto &history = editor.context().undo();
            const std::string root = editor.create_entity("Cell");
            history.clear();
            write_file(editor.project_directory() / "incoming.gltf", TRIANGLE_GLTF);
            std::array<usize, 3> order = {0, 1, 2};
            std::shuffle(order.begin(), order.end(), random);
            std::vector<source> sources = {};
            for (const usize index : order) {
                const auto name = NAMES[index];
                if (name == "model.gltf") {
                    (void) editor.ok("asset.import", core::json::object({
                      {"source", "incoming.gltf"}, {"destination", name}
                    }));
                } else if (name == "cell.prefab.json") {
                    (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", name}}));
                } else {
                    (void) editor.ok("asset.create_material", core::json::object({{"path", name}}));
                }
                source &item = sources.emplace_back();
                item.path = std::format("assets://{}", name);
                item.owner = item.path;
                item.action = actions[(sequence + index) % actions.size()];
                const auto id = database.find_by_path(item.path);
                REQUIRE(id.has_value());
                item.id = *id;
                if (name == "model.gltf") {
                    item.mesh = database.find_by_path(item.path + "#mesh/0");
                    REQUIRE(item.mesh.has_value());
                }
                const auto bytes = files.read_text_file(item.path);
                const auto meta = files.read_text_file(item.path + ".meta");
                CONJURE_REQUIRE_OK(bytes);
                CONJURE_REQUIRE_OK(meta);
                item.bytes = bytes.value();
                item.sidecar = meta.value();
            }
            REQUIRE(history.size() == sources.size());

            std::shuffle(order.begin(), order.end(), random);
            for (const usize index : order) {
                source &item = sources[index];
                CAPTURE(item.path);
                CAPTURE(static_cast<u32>(item.action));
                const std::string meta = item.path + ".meta";
                if (item.action == change::MOVE_UNSEEN || item.action == change::ADOPT_COPY) {
                    item.owner = "assets://other-" + item.path.substr(std::string_view("assets://").size());
                }
                if (item.action == change::MOVE_UNSEEN) {
                    CONJURE_REQUIRE_OK(files.rename(item.path, item.owner));
                    CONJURE_REQUIRE_OK(files.rename(meta, item.owner + ".meta"));
                    continue;
                }
                if (item.action == change::ADOPT_COPY) {
                    item.bytes += "\n";
                    CONJURE_REQUIRE_OK(files.write_text_file(item.owner, item.bytes));
                    CONJURE_REQUIRE_OK(files.write_text_file(item.owner + ".meta", item.sidecar));
                }
                CONJURE_REQUIRE_OK(files.remove(item.path));
                CONJURE_REQUIRE_OK(files.remove(meta));
                if (item.action == change::ADOPT_COPY) {
                    const auto adopted = database.add_file(item.owner);
                    CONJURE_REQUIRE_OK(adopted);
                    CHECK(adopted.value() == item.id);
                } else if (item.action == change::NEW_OCCUPANT) {
                    // The same contents at the same path now belong to someone else. Only the sidecar differs.
                    auto replacement = assets::parse_asset_meta(item.sidecar);
                    CONJURE_REQUIRE_OK(replacement);
                    // The live record keeps its id when scan diagnoses the sidecar swap.
                    item.mesh.reset();
                    replacement.value().id = core::uuid::generate();
                    replacement.value().subAssets.clear();
                    item.sidecar = assets::serialize_asset_meta(replacement.value());
                    CONJURE_REQUIRE_OK(files.write_text_file(item.path, item.bytes));
                    CONJURE_REQUIRE_OK(files.write_text_file(meta, item.sidecar));
                } else {
                    item.present = false;
                }
            }
            const auto check = [&]() {
                for (const auto &item : sources) {
                    CAPTURE(item.path);
                    CAPTURE(static_cast<u32>(item.action));
                    if (item.owner != item.path || !item.present) {
                        CHECK_FALSE(files.exists(item.path));
                        CHECK_FALSE(files.exists(item.path + ".meta"));
                    }
                    if (item.present) {
                        const auto content = files.read_text_file(item.owner);
                        const auto sidecar = files.read_text_file(item.owner + ".meta");
                        CONJURE_REQUIRE_OK(content);
                        CONJURE_REQUIRE_OK(sidecar);
                        CHECK(content.value() == item.bytes);
                        CHECK(sidecar.value() == item.sidecar);
                    }
                }
            };
            usize cursor = sources.size();
            const auto step = [&](bool undo) {
                source &item = sources[undo ? cursor - 1 : cursor];
                CAPTURE(cursor);
                CAPTURE(undo);
                CAPTURE(item.path);
                const auto result = editor.ok(undo ? "history.undo" : "history.redo");
                REQUIRE(result.root()["applied"].as_u64() == 1);
                cursor = undo ? cursor - 1 : cursor + 1;
                if (item.action == change::DELETE_PAIR) {
                    item.present = !undo;
                    CHECK(database.contains(item.id) == item.present);
                    if (item.mesh.has_value()) {
                        CHECK(database.contains(*item.mesh) == item.present);
                    }
                }
                CHECK(history.can_undo() == (cursor != 0));
                CHECK(history.can_redo() == (cursor < sources.size()));
                check();
            };
            while (cursor > 0) {
                const source &item = sources[cursor - 1];
                if (item.action == change::MOVE_UNSEEN) {
                    REQUIRE(database.find_by_path(item.path) == item.id);
                    REQUIRE_FALSE(database.find_by_path(item.owner).has_value());
                }
                step(true);
                if (item.path == "assets://cell.prefab.json") {
                    CHECK_FALSE(is_instance(editor, root));
                }
                if (item.action == change::MOVE_UNSEEN) {
                    // Catch up only after undo. Redo must not put another copy at the old name.
                    const auto moved = database.add_file(item.owner);
                    CONJURE_REQUIRE_OK(moved);
                    CHECK(moved.value() == item.id);
                }
            }
            for (usize count = 0; count < 10; ++count) {
                const bool undo = cursor == sources.size() || (cursor > 0 && random() % 2 == 0);
                step(undo);
            }
            while (cursor < sources.size()) {
                step(false);
            }
            const auto replaced = std::ranges::find(sources, change::NEW_OCCUPANT, &source::action);
            if (replaced != sources.end()) {
                editor.log().allow_errors();
            }
            CONJURE_REQUIRE_OK(database.scan());
            check();
            if (replaced != sources.end()) {
                const auto other = assets::parse_asset_meta(replaced->sidecar);
                CONJURE_REQUIRE_OK(other);
                const auto line = std::format(
                  "{}: meta uuid changed from {} to {}; keeping {}",
                  replaced->path, replaced->id, other.value().id, replaced->id
                );
                CHECK(editor.log().contains(core::log_level::ERR, line));
                CHECK(editor.log().count(core::log_level::ERR) == 1);
            }
            for (const auto &item : sources) {
                CHECK(database.find_by_path(item.owner) == item.id);
                CHECK(database.asset_path_of(item.id) == item.owner);
                if (item.mesh.has_value()) {
                    CHECK(database.find_by_path(item.owner + "#mesh/0") == item.mesh);
                    CHECK(database.asset_path_of(*item.mesh) == item.owner + "#mesh/0");
                }
            }
        }
    }

    TEST_CASE("regression - #379 asset history preserves outside edits and one file per uuid [slow]") {
        enum class operation : u8 {
            IMPORT_FILE,
            DELETE_FILE,
            STEP_BACK,
            STEP_FORWARD,
            EDIT_FILE,
            MOVE_FILE
        };

        struct source {
            assets::asset_id id = {};
            std::string path = {};
            std::string text = {};
            bool present = true;
            bool external = false;
        };

        struct change {
            usize index = 0;
            bool created = false;
        };

        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        auto &files = editor.context().filesystem();
        auto &history = editor.context().undo();
        const usize initialRecords = database.record_count();
        constexpr std::string_view FOLDER = "assets://history";
        constexpr std::string_view ORIGINAL = "imported";
        CONJURE_REQUIRE_OK(files.create_directories(FOLDER));
        write_file(editor.project_directory() / "incoming.txt", ORIGINAL);
        usize protectedUndos = 0;
        usize protectedRedos = 0;
        for (u64 sequence = 0; sequence < 500; ++sequence) {
            const u64 seed = 0xC025379ULL + sequence;
            CAPTURE(sequence);
            CAPTURE(seed);
            std::mt19937_64 random(seed);
            const auto pick = [&random](const auto &choices) {
                REQUIRE_FALSE(choices.empty());
                return choices[static_cast<usize>(random() % choices.size())];
            };
            std::vector<source> sources = {};
            std::vector<change> changes = {};
            usize cursor = 0;
            // One snapshot for the group. Commands still write the actual source files and sidecars.
            database.hold_snapshot();
            for (usize step = 0; step < 10; ++step) {
                CAPTURE(step);
                std::vector<usize> present = {};
                std::vector<usize> deletable = {};
                for (usize index = 0; index < sources.size(); ++index) {
                    if (sources[index].present) {
                        present.push_back(index);
                        if (!sources[index].external) {
                            deletable.push_back(index);
                        }
                    }
                }
                std::vector<operation> choices = {};
                if (sources.size() < 3) {
                    choices.push_back(operation::IMPORT_FILE);
                }
                if (!deletable.empty()) {
                    choices.push_back(operation::DELETE_FILE);
                }
                if (!present.empty()) {
                    choices.push_back(operation::MOVE_FILE);
                    choices.push_back(operation::EDIT_FILE);
                }
                if (cursor > 0) {
                    choices.push_back(operation::STEP_BACK);
                }
                if (cursor < changes.size()) {
                    choices.push_back(operation::STEP_FORWARD);
                }
                const operation action = pick(choices);
                CAPTURE(static_cast<u32>(action));
                const std::string path = std::format("{}/{}.txt", FOLDER, step);
                if (action == operation::IMPORT_FILE) {
                    const auto imported = editor.ok("asset.import", core::json::object({
                      {"source", "incoming.txt"}, {"destination", path}, {"keepUnclaimed", true}
                    }));
                    const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
                    REQUIRE(id.has_value());
                    changes.resize(cursor);
                    changes.push_back({.index = sources.size(), .created = true});
                    ++cursor;
                    sources.push_back({.id = *id, .path = path, .text = std::string(ORIGINAL)});
                } else if (action == operation::DELETE_FILE) {
                    const usize index = pick(deletable);
                    (void) editor.ok("asset.delete", core::json::object({{"asset", sources[index].id.to_string()}}));
                    changes.resize(cursor);
                    changes.push_back({.index = index, .created = false});
                    ++cursor;
                    sources[index].present = false;
                } else if (action == operation::STEP_BACK || action == operation::STEP_FORWARD) {
                    const bool undo = action == operation::STEP_BACK;
                    const auto result = editor.ok(undo ? "history.undo" : "history.redo");
                    CHECK(result.root()["applied"].as_u64() == 1);
                    const change &entry = changes[undo ? cursor - 1 : cursor];
                    source &item = sources[entry.index];
                    const bool restore = undo != entry.created;
                    if (!item.external) {
                        item.present = restore;
                    } else if (!restore) {
                        // An earlier import or delete no longer owns the file. Both directions leave it alone.
                        if (undo) {
                            ++protectedUndos;
                        } else {
                            ++protectedRedos;
                        }
                    }
                    cursor = undo ? cursor - 1 : cursor + 1;
                } else {
                    source &item = sources[pick(present)];
                    item.external = true;
                    if (action == operation::MOVE_FILE) {
                        CONJURE_REQUIRE_OK(files.rename(item.path, path));
                        CONJURE_REQUIRE_OK(files.rename(assets::meta_path_of(item.path), assets::meta_path_of(path)));
                        const auto moved = database.add_file(path);
                        CONJURE_REQUIRE_OK(moved);
                        CHECK(moved.value() == item.id);
                        item.path = path;
                    } else {
                        item.text = std::format("edit {}", step);
                        CONJURE_REQUIRE_OK(files.write_text_file(item.path, item.text));
                    }
                }
                CHECK(history.can_undo() == (cursor > 0));
                CHECK(history.can_redo() == (cursor < changes.size()));
                usize live = 0;
                for (const source &item : sources) {
                    CAPTURE(item.path);
                    const std::string sidecar = assets::meta_path_of(item.path);
                    if (!item.present) {
                        CHECK_FALSE(files.exists(item.path));
                        CHECK_FALSE(files.exists(sidecar));
                        CHECK_FALSE(database.find(item.id).has_value());
                        continue;
                    }
                    ++live;
                    const auto content = files.read_text_file(item.path);
                    CONJURE_REQUIRE_OK(content);
                    CHECK(content.value() == item.text);
                    const auto meta = assets::read_asset_meta(files, sidecar);
                    CONJURE_REQUIRE_OK(meta);
                    CHECK(meta.value().id == item.id);
                    CHECK(database.find_by_path(item.path) == item.id);
                    CHECK(database.asset_path_of(item.id) == item.path);
                }
                // No extra pair under an old path and no record unaccounted for by the model.
                usize count = 0;
                CONJURE_REQUIRE_OK(files.enumerate(
                  FOLDER,
                  core::vfs::enumerate_flags::FILES,
                  [&](std::string_view, const core::vfs::file_stat &) { ++count; }
                ));
                CHECK(count == 2 * live);
                CHECK(database.record_count() == initialRecords + live);
            }
            history.clear();
            editor.clear_events();
            for (const source &item : sources) {
                if (item.present) {
                    CONJURE_REQUIRE_OK(database.delete_asset(item.id));
                }
            }
            CONJURE_REQUIRE_OK(database.release_snapshot());
            CHECK(database.record_count() == initialRecords);
        }
        CHECK(protectedUndos > 0);
        CHECK(protectedRedos > 0);
    }

    TEST_CASE("regression - code sweep F656 an asset whose source file vanished answers PATH_NOT_FOUND, an unknown "
      "reference ASSET_NOT_FOUND") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok(
          "asset.create_material",
          core::json::object({{"path", "materials/gone"}})
        );
        const std::string uuid = std::string(created.root()["uuid"].as_string());
        // Removed behind the database's back: the record still resolves, the file it names does not exist.
        std::error_code ignored = {};
        REQUIRE(std::filesystem::remove(editor.project_directory() / "assets" / "materials" / "gone.cmat", ignored));
        const protocol_response set = editor.send(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", "anything"}, {"value", 1}})
        );
        REQUIRE_FALSE(set.ok);
        CHECK(set.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(set.errorMessage.find("gone.cmat") != std::string::npos);
        // Removing just the missing record remains undoable, including before a watcher pass.
        const auto meta = editor.project_directory() / "assets" / "materials" / "gone.cmat.meta";
        const std::string sidecar = editor_test::read_text_file(meta);
        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid}}));
        CHECK_FALSE(std::filesystem::exists(meta));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(meta) == sidecar);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "materials" / "gone.cmat"));
        // asset.reimport hands the asset to the importer, whose report of the failed read carries no code: the
        // command looks first, and a reimport that cannot read its source does not switch the importer either.
        const protocol_response reimported = editor.send(
          "asset.reimport",
          core::json::object({{"asset", uuid}, {"importer", "conjure.renderer.gltf"}})
        );
        REQUIRE_FALSE(reimported.ok);
        CHECK(reimported.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(reimported.errorMessage.find("gone.cmat") != std::string::npos);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["importer"].as_string() !=
          "conjure.renderer.gltf");
        // Something is there, but it is not a file that can be read: IO_ERROR.
        REQUIRE(std::filesystem::create_directory(
          editor.project_directory() / "assets" / "materials" / "gone.cmat",
          ignored
        ));
        CHECK(editor.fail(
          "asset.reimport",
          core::json::object({{"asset", uuid}})
        ) == protocol_error_code::IO_ERROR);

        // prefab.apply rewrites the prefab's source file, which has to be there to be kept for the undo.
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const std::filesystem::path prefab = editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json";
        REQUIRE(std::filesystem::remove(prefab, ignored));
        const protocol_response applied = editor.send("prefab.apply", core::json::object({{"entity", root}}));
        REQUIRE_FALSE(applied.ok);
        CHECK(applied.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(applied.errorMessage.find("cell.prefab.json") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(prefab));

        // A reference that names no asset at all keeps its own code, also where a folder would be accepted.
        CHECK(editor.fail(
          "asset.set",
          core::json::object({{"asset", "materials/never.cmat"}, {"path", "anything"}, {"value", 1}})
        ) == protocol_error_code::ASSET_NOT_FOUND);
        CHECK(editor.fail(
          "asset.delete",
          core::json::object({{"asset", "materials/never.cmat"}})
        ) == protocol_error_code::ASSET_NOT_FOUND);
        CHECK(editor.fail(
          "asset.info",
          core::json::object({{"asset", "00000000-0000-4000-8000-000000000001"}})
        ) == protocol_error_code::ASSET_NOT_FOUND);
    }

    TEST_CASE("regression - code sweep F089 asset commands run while playing are undone after play.stop") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path incoming = editor.project_directory() / "incoming";
        const std::filesystem::path textures = editor.project_directory() / "assets" / "textures";
        // An asset of before the session, deleted while playing.
        const core::json::document old = editor.ok(
          "asset.import",
          core::json::object({
            {"source", editor_test::write_tiny_png(incoming / "old.png").generic_string()},
            {"destination", "textures/old.png"},
          })
        );
        const std::string oldUuid = std::string(old.root()["uuid"].as_string());
        const usize historyBefore = editor.context().undo().size();

        (void) editor.ok("play.start");
        const core::json::document live = editor.ok(
          "asset.import",
          core::json::object({
            {"source", editor_test::write_tiny_png(incoming / "live.png").generic_string()},
            {"destination", "textures/live.png"},
          })
        );
        const std::string liveUuid = std::string(live.root()["uuid"].as_string());
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "live_folder"}}));
        (void) editor.ok("asset.delete", core::json::object({{"asset", oldUuid}}));
        CHECK(editor.context().undo().size() == historyBefore);
        CHECK(editor.context().play().kept_file_edits() == 3);

        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 3);
        // The files are as the session left them.
        CHECK(std::filesystem::is_regular_file(textures / "live.png"));
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "live_folder"));
        CHECK_FALSE(std::filesystem::exists(textures / "old.png"));
        REQUIRE(editor.context().undo().size() == historyBefore + 1);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(textures / "live.png"));
        CHECK_FALSE(std::filesystem::exists(textures / "live.png.meta"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "live_folder"));
        CHECK(std::filesystem::is_regular_file(textures / "old.png"));
        CHECK(editor.ok(
          "asset.info",
          core::json::object({{"asset", "textures/old.png"}})
        ).root()["uuid"].as_string() == oldUuid);
        CHECK(editor.fail("asset.info", core::json::object({{"asset", liveUuid}})) ==
          protocol_error_code::ASSET_NOT_FOUND);

        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(textures / "old.png"));
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "live_folder"));
        // The redo restores the import with the uuid it had while playing.
        CHECK(editor.ok(
          "asset.info",
          core::json::object({{"asset", "textures/live.png"}})
        ).root()["uuid"].as_string() == liveUuid);
    }

    TEST_CASE("regression - code sweep F089 prefab.apply while playing is kept and its redo writes the applied bytes") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", root},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({0.9f, 0.9f})}})},
          })
        );
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/live"}}));
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "live.prefab.json";
        const std::string before = editor_test::read_text_file(file);
        const usize historyBefore = editor.context().undo().size();

        (void) editor.ok("play.start");
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", root}, {"path", "sprite.size"}, {"value", core::json::array({2.0f, 2.0f})}})
        );
        (void) editor.ok("prefab.apply", core::json::object({{"entity", root}}));
        const std::string applied = editor_test::read_text_file(file);
        REQUIRE(applied != before);
        CHECK(applied.find("2.0") != std::string::npos);
        CHECK(editor.context().undo().size() == historyBefore);
        CHECK(editor.context().play().kept_file_edits() == 1);

        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        // The scene is back at the snapshot, the prefab file is not.
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", root}, {"path", "sprite.size"}})
        ).root()["value"][0].as_f32() == doctest::Approx(0.9f));
        CHECK(editor_test::read_text_file(file) == applied);
        REQUIRE(editor.context().undo().size() == historyBefore + 1);

        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        // The redo cannot apply again: the instance holds the snapshot's 0.9 now. It writes the applied bytes.
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == applied);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("prefab.apply - while editing the redo applies the instance again") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("component.add", core::json::object({{"entity", root}, {"type", "sprite"}}));
        const auto created = editor.ok(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/edited"}})
        );
        const auto id = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        constexpr std::string_view PATH = "assets://prefabs/edited.prefab.json";
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "edited.prefab.json";
        const std::string before = editor_test::read_text_file(file);
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", root}, {"path", "sprite.size"}, {"value", core::json::array({3.0f, 3.0f})}})
        );
        (void) editor.ok("prefab.apply", core::json::object({{"entity", root}}));
        const undo_entry *entry = editor.context().undo().entries().back();
        REQUIRE(entry->redo.size() == 1);
        const std::string applied = editor_test::read_text_file(file);
        CHECK(entry->redo[0].name == "asset.restore");
        CHECK(entry->redo[0].args.root()["path"].as_string() == PATH);
        const auto encoded = support::base64_encode(std::as_bytes(std::span(applied)));
        CHECK(entry->redo[0].args.root()["contentBase64"].as_string() == encoded);
        const auto guids = prefab_entry_guids(applied);
        REQUIRE(guids.size() == 1);
        CHECK(guids.front() == root);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) != applied);
        CHECK(editor_test::read_text_file(file) == before);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == applied);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK(database.find_by_path(PATH) == id);
        CHECK(prefab_link_of(editor, root) == root);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("regression - #410 a batch rollback restores the clean mark after prefab.apply adds a link") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Hero");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "hero"}}));
        const auto file = editor.project_directory() / "assets/hero.prefab.json";
        const auto before = editor_test::read_text_file(file);
        const auto child = editor.create_entity("Arm", root);
        REQUIRE(prefab_link_of(editor, child).empty());
        editor.context().set_scene_dirty(false);
        const auto apply = core::json::object({
          {"cmd", "prefab.apply"}, {"args", core::json::object({{"entity", root}})}
        });
        const auto failing = core::json::object({
          {"cmd", "entity.destroy"}, {"args", core::json::object({{"entity", "Nobody/Here"}})}
        });
        const auto response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({apply, failing})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        CHECK(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(prefab_link_of(editor, child).empty());
    }

    TEST_CASE("regression - #379 prefab.apply keeps the entry guids of added and duplicated children across redo") {
        for (bool duplicate : {false, true}) {
            CAPTURE(duplicate);
            editor_test::headless_editor editor = {};
            const auto root = editor.create_entity("Hero");
            const auto original = editor.create_entity("Hand", root);
            (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "hero"}}));
            const auto file = editor.project_directory() / "assets" / "hero.prefab.json";
            const auto before = editor_test::read_text_file(file);
            std::string child = {};
            if (duplicate) {
                const auto copy = editor.ok("entity.duplicate", core::json::object({{"entity", original}}));
                REQUIRE(copy.root()["guids"].size() == 1);
                child = copy.root()["guids"][0].as_string();
            } else {
                child = editor.create_entity("Arm", root);
            }
            const std::string previousLink = duplicate ? original : "";
            CHECK(prefab_link_of(editor, child) == previousLink);
            const auto target = core::json::object({{"entity", root}});
            (void) editor.ok("prefab.apply", target);
            const auto applied = editor_test::read_text_file(file);
            const auto entries = prefab_entry_guids(applied);
            REQUIRE(entries.size() == 3);
            CHECK(entries[0] == root);
            CHECK(entries[1] == original);
            CHECK(entries[2] != root);
            CHECK(entries[2] != original);
            const auto checkLinks = [&](std::string_view childLink) {
                CHECK(prefab_link_of(editor, root) == root);
                CHECK(prefab_link_of(editor, original) == original);
                CHECK(prefab_link_of(editor, child) == childLink);
            };
            checkLinks(entries[2]);

            testing::log_capture logs = {};
            for (int cycle = 0; cycle < 2; ++cycle) {
                CAPTURE(cycle);
                CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
                CHECK(editor_test::read_text_file(file) == before);
                checkLinks(previousLink);
                CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
                CHECK(editor_test::read_text_file(file) == applied);
                checkLinks(entries[2]);
            }
            CHECK_FALSE(logs.contains(core::log_level::WARN, "hero.prefab.json"));

            // With a missing or repeated link the next Apply would mint another entry guid.
            (void) editor.ok("prefab.apply", target);
            CHECK(prefab_entry_guids(editor_test::read_text_file(file)) == entries);
            checkLinks(entries[2]);
        }
    }

    TEST_CASE("regression - #379 only marker changes dirty a saved scene during prefab history") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Hero");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "hero"}}));
        const auto target = core::json::object({{"entity", root}});
        const auto save = [&]() {
            (void) editor.ok("scene.save");
            REQUIRE_FALSE(editor.context().scene_dirty());
        };
        const auto cycle = [&](bool dirty) {
            for (std::string_view command : {"history.undo", "history.redo"}) {
                CAPTURE(command);
                save();
                CHECK(editor.ok(command).root()["applied"].as_u64() == 1);
                CHECK(editor.context().scene_dirty() == dirty);
            }
        };
        cycle(true);
        const auto child = editor.create_entity("Hand", root);
        save();
        SUBCASE("editing records new links once") {
            (void) editor.ok("prefab.apply", target);
            CHECK(editor.context().scene_dirty());
            CHECK_FALSE(prefab_link_of(editor, child).empty());
            cycle(true);
            save();
            (void) editor.ok("prefab.apply", target);
            CHECK_FALSE(editor.context().scene_dirty());
            cycle(false);
        }
        SUBCASE("Play links belong to the running scene alone") {
            (void) editor.ok("play.start");
            (void) editor.ok("prefab.apply", target);
            CHECK_FALSE(prefab_link_of(editor, child).empty());
            CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
            CHECK_FALSE(editor.context().scene_dirty());
            CHECK(prefab_link_of(editor, child).empty());
            cycle(false);
            CHECK(prefab_link_of(editor, child).empty());
        }
    }

    TEST_CASE("regression - #379 two prefab applies can both be undone and redone after adding a child") {
        for (bool renameChild : {false, true}) {
            CAPTURE(renameChild);
            editor_test::headless_editor editor = {};
            const auto root = editor.create_entity("Hero");
            (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "hero"}}));
            const auto file = editor.project_directory() / "assets" / "hero.prefab.json";
            const auto before = editor_test::read_text_file(file);
            const auto child = editor.create_entity("Hand", root);
            const auto target = core::json::object({{"entity", root}});
            (void) editor.ok("prefab.apply", target);
            const auto first = editor_test::read_text_file(file);
            if (renameChild) {
                (void) editor.ok("entity.rename", core::json::object({{"entity", child}, {"name", "Glove"}}));
            }
            (void) editor.ok("prefab.apply", target);
            const auto second = editor_test::read_text_file(file);
            CHECK(first != before);
            if (renameChild) {
                CHECK(second != first);
                CHECK(second.find("Glove") != std::string::npos);
            } else {
                CHECK(second == first);
            }
            const auto entries = prefab_entry_guids(first);
            REQUIRE(entries.size() == 2);
            CHECK(prefab_entry_guids(second) == entries);

            testing::log_capture logs = {};
            const u32 count = renameChild ? 2u : 1u;
            const auto steps = core::json::object({{"count", count}});
            CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            CHECK(editor_test::read_text_file(file) == first);
            CHECK(editor.ok("history.undo", steps).root()["applied"].as_u64() == count);
            CHECK(editor_test::read_text_file(file) == before);
            CHECK(prefab_link_of(editor, child).empty());
            CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
            CHECK(editor_test::read_text_file(file) == first);
            CHECK(prefab_link_of(editor, child) == entries[1]);
            CHECK(editor.ok("history.redo", steps).root()["applied"].as_u64() == count);
            CHECK(editor_test::read_text_file(file) == second);
            CHECK(prefab_link_of(editor, child) == entries[1]);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "hero.prefab.json"));
        }
    }

    TEST_CASE("regression - #379 applying a car preserves both nested wheels' links and override counts") {
        editor_test::headless_editor editor = {};
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto source = editor.create_entity("wheel");
        const auto rim = editor.create_entity("rim", source);
        const auto wheel = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "wheel"}}));
        const auto wheelId = wheel.root()["uuid"].as_string();
        const auto files = editor.project_directory() / "assets";
        const auto wheelFile = files / "wheel.prefab.json";
        const auto entries = prefab_entry_guids(editor_test::read_text_file(wheelFile));
        REQUIRE(entries.size() == 2);
        CHECK(entries[0] == source);
        CHECK(entries[1] == rim);

        const auto car = editor.create_entity("car");
        (void) editor.ok("prefab.create", core::json::object({{"entity", car}, {"path", "car"}}));
        const auto carFile = files / "car.prefab.json";
        const auto before = editor_test::read_text_file(carFile);
        (void) editor.ok(
          "prefab.instantiate",
          core::json::object({{"prefab", wheelId}, {"parent", car}, {"count", 2}})
        );
        const auto members = member_guids(editor, car);
        REQUIRE(members.size() == 4);
        // A member of the car after both wheels still needs its own link at the right archive index.
        const auto door = editor.create_entity("door", car);
        const auto checkWheels = [&]() {
            manager.flush();
            CHECK(prefab_entry_guids(editor_test::read_text_file(wheelFile)) == entries);
            for (usize index : {0u, 2u}) {
                CAPTURE(index);
                CHECK(prefab_link_of(editor, members[index]) == source);
                CHECK(prefab_link_of(editor, members[index + 1]) == rim);
                const auto guid = core::uuid::parse(members[index]);
                REQUIRE(guid.has_value());
                const auto count = support::prefab_override_count(editor.scene(), editor.scene().find_guid(*guid));
                CONJURE_REQUIRE_OK(count);
                CHECK(count.value() == 0);
            }
        };
        checkWheels();
        (void) editor.ok("prefab.apply", core::json::object({{"entity", car}}));
        const auto applied = editor_test::read_text_file(carFile);
        const auto carEntries = prefab_entry_guids(applied);
        REQUIRE(carEntries.size() == 6);
        CHECK(prefab_link_of(editor, door) == carEntries.back());
        checkWheels();

        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(editor_test::read_text_file(carFile) == before);
        CHECK(prefab_link_of(editor, door).empty());
        checkWheels();
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(editor_test::read_text_file(carFile) == applied);
        CHECK(prefab_link_of(editor, door) == carEntries.back());
        checkWheels();

        const auto next = editor.ok("prefab.apply", core::json::object({{"entity", members[2]}}));
        CHECK(next.root()["uuid"].as_string() == wheelId);
        CHECK(editor_test::read_text_file(carFile) == applied);
        checkWheels();
    }

    TEST_CASE("regression - #379 applying a wheel linked to a car entry refuses to change the wheel prefab") {
        for (bool fromCopy : {false, true}) {
            CAPTURE(fromCopy);
            editor_test::headless_editor editor = {};
            const auto source = editor.create_entity("wheel");
            (void) editor.create_entity("rim", source);
            const auto wheel = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "wheel"}}));
            const auto wheelId = wheel.root()["uuid"].as_string();
            const auto car = editor.create_entity("car");
            const auto create = core::json::object({{"entity", car}, {"path", "car"}});
            std::string nested = {};
            if (!fromCopy) {
                (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", wheelId}, {"parent", car}}));
                (void) editor.ok("prefab.create", create);
                const auto members = member_guids(editor, car);
                REQUIRE(members.size() == 2);
                nested = members[0];
            } else {
                // In the car file, only the first occurrence can use the wheel's own entry guids.
                const auto created = editor.ok("prefab.create", create);
                (void) editor.ok(
                  "prefab.instantiate",
                  core::json::object({{"prefab", wheelId}, {"parent", car}, {"count", 2}})
                );
                (void) editor.ok("prefab.apply", core::json::object({{"entity", car}}));
                const auto copy = editor.ok(
                  "prefab.instantiate",
                  core::json::object({{"prefab", created.root()["uuid"].as_string()}})
                );
                REQUIRE(copy.root()["guids"].size() == 1);
                const auto members = member_guids(editor, std::string(copy.root()["guids"][0].as_string()));
                REQUIRE(members.size() == 4);
                nested = members[2];
            }
            REQUIRE(is_instance(editor, nested));
            const auto link = prefab_link_of(editor, nested);
            REQUIRE_FALSE(link.empty());
            REQUIRE(link != source);

            (void) editor.ok("scene.save");
            REQUIRE_FALSE(editor.context().scene_dirty());
            const auto before = editor_test::capture_snapshot(editor);
            const auto revision = editor.context().revision();
            const auto size = editor.context().undo().size();
            const auto cursor = editor.context().undo().cursor();
            const auto result = editor.send("prefab.apply", core::json::object({{"entity", nested}}));
            CHECK_FALSE(result.ok);
            CHECK(result.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_MESSAGE(result.errorMessage.find("wheel") != std::string::npos, result.errorMessage);
            CHECK_MESSAGE(result.errorMessage.find("car") != std::string::npos, result.errorMessage);
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == size);
            CHECK(editor.context().undo().cursor() == cursor);
            CHECK_FALSE(editor.context().scene_dirty());
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        }
    }

    TEST_CASE("regression - #395 Apply does not write a prefab into one that it already contains") {
        for (const bool deeper : {false, true}) {
            CAPTURE(deeper);
            editor_test::headless_editor editor = {};
            const auto files = editor.project_directory() / "assets";
            const auto source = editor.create_entity("wheel");
            (void) editor.create_entity("rim", source);
            const auto place = [&](std::string_view prefab, std::string_view parent) {
                auto args = core::json::object({{"prefab", prefab}});
                if (!parent.empty()) {
                    args.set("parent", parent);
                }
                const auto placed = editor.ok("prefab.instantiate", std::move(args));
                REQUIRE(placed.root()["guids"].size() == 1);
                return std::string(placed.root()["guids"][0].as_string());
            };
            const auto create = [&](std::string_view root, std::string_view path) {
                const auto created = editor.ok(
                  "prefab.create",
                  core::json::object({{"entity", root}, {"path", path}})
                );
                return std::string(created.root()["uuid"].as_string());
            };
            const auto wheelId = create(source, "wheel");
            const auto car = editor.create_entity("car");
            (void) place(wheelId, car);
            auto outer = create(car, "car");
            std::string_view name = "car";
            if (deeper) {
                // The garage holds the wheel only through the car.
                const auto garage = editor.create_entity("garage");
                (void) place(outer, garage);
                outer = create(garage, "garage");
                name = "garage";
            }
            const auto holder = place(wheelId, {});
            const auto inside = place(outer, holder);

            const auto text = editor_test::read_text_file(files / "wheel.prefab.json");
            const auto before = editor_test::capture_snapshot(editor);
            const auto size = editor.context().undo().size();
            const auto refused = editor.send("prefab.apply", core::json::object({{"entity", holder}}));
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            const auto expected = std::format("'{0}' already contains 'wheel', so 'wheel' cannot contain '{0}'", name);
            CHECK_MESSAGE(refused.errorMessage.find(expected) != std::string::npos, refused.errorMessage);
            CHECK(editor_test::read_text_file(files / "wheel.prefab.json") == text);
            CHECK(editor.context().undo().size() == size);
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
            // None of the files is marked as a cycle.
            (void) place(wheelId, {});
            (void) place(outer, {});

            // What the message asks for lifts the refusal.
            (void) editor.ok("entity.destroy", core::json::object({{"entity", inside}}));
            (void) editor.create_entity("hub", holder);
            (void) editor.ok("prefab.apply", core::json::object({{"entity", holder}}));
            CHECK(prefab_entry_guids(editor_test::read_text_file(files / "wheel.prefab.json")).size() == 3);
            (void) place(outer, {});
        }
    }

    TEST_CASE("regression - #395 a prefab is not written with itself inside") {
        editor_test::headless_editor editor = {};
        const auto files = editor.project_directory() / "assets";
        const auto source = editor.create_entity("wheel");
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "wheel"}}));
        const auto wheelId = std::string(created.root()["uuid"].as_string());

        SUBCASE("Apply on an instance that holds another one") {
            const auto arm = editor.create_entity("arm", source);
            const auto placed = editor.ok(
              "prefab.instantiate",
              core::json::object({{"prefab", wheelId}, {"parent", arm}})
            );
            const auto inside = std::string(placed.root()["guids"][0].as_string());
            const auto text = editor_test::read_text_file(files / "wheel.prefab.json");
            const auto before = editor_test::capture_snapshot(editor);
            const auto refused = editor.send("prefab.apply", core::json::object({{"entity", source}}));
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_MESSAGE(refused.errorMessage.find("'wheel' cannot contain itself") != std::string::npos,
              refused.errorMessage);
            CHECK(editor_test::read_text_file(files / "wheel.prefab.json") == text);
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));

            (void) editor.ok("entity.destroy", core::json::object({{"entity", inside}}));
            (void) editor.ok("prefab.apply", core::json::object({{"entity", source}}));
            CHECK(prefab_entry_guids(editor_test::read_text_file(files / "wheel.prefab.json")).size() == 2);
        }

        SUBCASE("Create with the uuid of a missing prefab that the entity holds") {
            const auto car = editor.create_entity("car");
            (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", wheelId}, {"parent", car}}));
            (void) editor.ok("asset.delete", core::json::object({{"asset", wheelId}}));
            const auto refused = editor.send(
              "prefab.create",
              core::json::object({{"entity", car}, {"path", "car"}, {"uuid", wheelId}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_MESSAGE(refused.errorMessage.find("cannot contain itself") != std::string::npos,
              refused.errorMessage);
            CHECK_FALSE(std::filesystem::exists(files / "car.prefab.json"));
            CHECK_FALSE(std::filesystem::exists(files / "car.prefab.json.meta"));
        }
    }

    TEST_CASE("regression - #379 undo of prefab.create restores the entry guids of a nested wheel") {
        editor_test::headless_editor editor = {};
        const auto source = editor.create_entity("Wheel");
        const auto rim = editor.create_entity("Rim", source);
        const auto wheel = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "wheel"}}));
        const auto wheelId = wheel.root()["uuid"].as_string();
        const auto files = editor.project_directory() / "assets";
        const auto wheelFile = files / "wheel.prefab.json";
        const auto wheelEntries = prefab_entry_guids(editor_test::read_text_file(wheelFile));
        REQUIRE(wheelEntries.size() == 2);
        CHECK(wheelEntries[0] == source);
        CHECK(wheelEntries[1] == rim);

        const auto car = editor.create_entity("Car");
        (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", wheelId}, {"parent", car}}));
        const auto members = member_guids(editor, car);
        REQUIRE(members.size() == 2);
        CHECK(members[0] != source);
        CHECK(members[1] != rim);
        const auto checkWheel = [&]() {
            CHECK(is_instance(editor, members[0]));
            CHECK(prefab_link_of(editor, members[0]) == source);
            CHECK(prefab_link_of(editor, members[1]) == rim);
        };
        checkWheel();
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", car}, {"path", "car"}}));
        const auto carId = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(carId.has_value());
        const auto carFile = files / "car.prefab.json";
        const auto createdBytes = editor_test::read_text_file(carFile);
        const auto nestedLink = prefab_link_of(editor, members[0]);
        const auto rimLink = prefab_link_of(editor, members[1]);

        testing::log_capture logs = {};
        const auto undoCreate = [&]() {
            CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            CHECK_FALSE(std::filesystem::exists(carFile));
            CHECK_FALSE(std::filesystem::exists(files / "car.prefab.json.meta"));
            CHECK_FALSE(is_instance(editor, car));
            CHECK(prefab_link_of(editor, car).empty());
            checkWheel();
        };
        undoCreate();
        CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
        CHECK(editor_test::read_text_file(carFile) == createdBytes);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK(database.find_by_path("assets://car.prefab.json") == carId);
        CHECK(is_instance(editor, car));
        CHECK(is_instance(editor, members[0]));
        CHECK(prefab_link_of(editor, members[0]) == nestedLink);
        CHECK(prefab_link_of(editor, members[1]) == rimLink);
        undoCreate();
        CHECK_FALSE(logs.contains(core::log_level::WARN, "car.prefab.json"));

        // Applying the wheel must still match the entries used by the other instance.
        const auto applied = editor.ok("prefab.apply", core::json::object({{"entity", members[0]}}));
        CHECK(applied.root()["uuid"].as_string() == wheelId);
        CHECK(prefab_entry_guids(editor_test::read_text_file(wheelFile)) == wheelEntries);
        CHECK(prefab_link_of(editor, source) == source);
        CHECK(prefab_link_of(editor, rim) == rim);
        checkWheel();
    }

    TEST_CASE("regression - #379 redo links a kept prefab to its instance before later edits and Apply") {
        for (bool moved : {false, true}) {
            CAPTURE(moved);
            editor_test::headless_editor editor = {};
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto root = editor.create_entity("Hero");
            const auto child = editor.create_entity("Hand", root);
            const auto created = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "hero"}}));
            const auto id = core::uuid::parse(created.root()["uuid"].as_string());
            REQUIRE(id.has_value());
            const auto files = editor.project_directory() / "assets";
            const auto original = files / "hero.prefab.json";
            const auto originalMeta = files / "hero.prefab.json.meta";
            const auto file = moved ? files / "moved.prefab.json" : original;
            const auto meta = moved ? files / "moved.prefab.json.meta" : originalMeta;
            const auto path = moved ? "assets://moved.prefab.json" : "assets://hero.prefab.json";
            if (moved) {
                std::error_code error = {};
                std::filesystem::rename(original, file, error);
                REQUIRE_FALSE(error);
                std::filesystem::rename(originalMeta, meta, error);
                REQUIRE_FALSE(error);
                const auto adopted = database.add_file(path);
                CONJURE_REQUIRE_OK(adopted);
                CHECK(adopted.value() == *id);
            } else {
                write_file(file, editor_test::read_text_file(file) + "\n");
            }
            const auto outside = editor_test::read_text_file(file);
            (void) editor.ok("entity.rename", core::json::object({{"entity", child}, {"name", "Glove"}}));
            const auto target = core::json::object({{"entity", root}});
            (void) editor.ok("prefab.apply", target);
            const auto applied = editor_test::read_text_file(file);
            CHECK(applied != outside);
            CHECK(applied.find("Glove") != std::string::npos);

            const auto two = core::json::object({{"count", 2}});
            CHECK(editor.ok("history.undo", two).root()["applied"].as_u64() == 2);
            const auto sidecar = editor_test::read_text_file(meta);
            const auto checkOutside = [&]() {
                CHECK(database.find_by_path(path) == id);
                CHECK(editor_test::read_text_file(file) == outside);
                CHECK(editor_test::read_text_file(meta) == sidecar);
                CHECK(std::filesystem::exists(original) == !moved);
                CHECK(std::filesystem::exists(originalMeta) == !moved);
            };
            testing::log_capture logs = {};
            CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
            CHECK(logs.contains(core::log_level::WARN, "hero.prefab.json"));
            CHECK_FALSE(is_instance(editor, root));
            CHECK(prefab_link_of(editor, child).empty());
            checkOutside();
            CHECK(editor.ok("history.redo").root()["applied"].as_u64() == 1);
            CHECK(is_instance(editor, root));
            CHECK(prefab_link_of(editor, root) == root);
            CHECK(prefab_link_of(editor, child) == child);
            checkOutside();
            CHECK(editor.ok("history.redo", two).root()["applied"].as_u64() == 2);
            CHECK(editor_test::read_text_file(file) == applied);

            // A file-only replay could succeed even if the instance was still unpacked.
            const auto next = editor.ok("prefab.apply", target);
            CHECK(next.root()["uuid"].as_string() == created.root()["uuid"].as_string());
            CHECK(next.root()["path"].as_string() == path);
            CHECK(editor_test::read_text_file(file) == applied);
        }
    }

    TEST_CASE("regression - code sweep F089 prefab.create answers WRONG_PLAY_STATE while playing and writes nothing") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const core::json::document request = core::json::object({{"entity", root}, {"path", "prefabs/played"}});
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "played.prefab.json";
        (void) editor.ok("play.start");
        const protocol_response playing = editor.send(
          "prefab.create",
          core::json::document::from_value(request.root())
        );
        REQUIRE_FALSE(playing.ok);
        CHECK(playing.errorCode == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(playing.errorDetails.root()["state"].as_string() == "playing");
        (void) editor.ok("play.pause");
        const protocol_response paused = editor.send(
          "prefab.create",
          core::json::document::from_value(request.root())
        );
        REQUIRE_FALSE(paused.ok);
        CHECK(paused.errorCode == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(paused.errorDetails.root()["state"].as_string() == "paused");
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(editor.context().play().kept_file_edits() == 0);
        // The entity carries no prefab marker that play.stop would have to throw away.
        CHECK_FALSE(editor.ok(
          "entity.get",
          core::json::object({{"entity", root}})
        ).root()["components"].contains("conjure.scene.prefab_instance"));
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        (void) editor.ok("prefab.create", core::json::document::from_value(request.root()));
        CHECK(std::filesystem::is_regular_file(file));
    }

    TEST_CASE("regression - B3-ATOMIC-SAVE asset.restore that cannot replace the asset answers IO_ERROR and leaves "
              "the asset as it was") {
        // asset.restore (the undo of asset.set, prefab.apply and asset.delete) wrote the asset and its .meta in
        // place, so a write that failed part way left a short file. Each is now replaced in one step. Where the
        // replace is refused (Windows: a reader that does not share deletion; POSIX: a write-protected folder, where
        // the temporary cannot be created) the command answers IO_ERROR and both files keep every byte; the
        // in-place write went through both and changed the asset. The snapshot also shows that no temporary
        // ('<name>.tmp-<uuid>') is left beside them.
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets" / "textures";
        const std::filesystem::path file = editor_test::write_tiny_png(folder / "kept.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/kept.png"}}));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        protocol_response response = {};
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            response = editor.send(
              "asset.restore",
              core::json::object({
                {"path", "assets://textures/kept.png"},
                {"contentBase64", "b3RoZXI="},
                {"metaBase64", "e30="},
              })
            );
        }

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("kept.png") != std::string::npos);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - B3-ATOMIC-SAVE asset.import over an existing destination that cannot be replaced keeps "
              "the old asset") {
        // asset.import's copy-in wrote args.destination in place, over an asset already there. It now replaces it
        // in one step, so a refused replace answers IO_ERROR and the asset and its .meta keep every byte, with no
        // temporary left beside them. Since code sweep F090 (decision D10) a copy onto an existing asset needs
        // overwrite: true, which this case passes to reach the replace.
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets" / "textures";
        const std::filesystem::path file = editor_test::write_tiny_png(folder / "cell.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/cell.png"}}));
        const std::filesystem::path source = editor.project_directory() / "incoming" / "cell.png";
        write_file(source, "not the asset that is there");
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        protocol_response response = {};
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            response = editor.send(
              "asset.import",
              core::json::object({
                {"source", source.generic_string()},
                {"destination", "textures/cell.png"},
                {"overwrite", true},
              })
            );
        }

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("textures/cell.png") != std::string::npos);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - B3-ATOMIC-SAVE asset.restore whose .meta cannot be replaced puts the asset back") {
        // The asset is replaced before its .meta. When the .meta is refused after that, the command gives the asset
        // its old bytes back, or removes it when there was none, instead of leaving the new asset beside the old
        // .meta. A directory at the .meta path refuses it on every platform; on Windows a program that holds the
        // .meta open without sharing deletion refuses it too.
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets" / "textures";
        std::string name = "";
        std::optional<editor_test::replace_blocker> reader = std::nullopt;
        std::error_code ignored = {};

        SUBCASE("a directory at the .meta: an asset that was there gets its old bytes back") {
            name = "held.png";
            (void) editor_test::write_tiny_png(folder / name);
            (void) editor.ok("asset.import", core::json::object({{"source", "textures/held.png"}}));
            REQUIRE(std::filesystem::remove(folder / "held.png.meta", ignored));
            REQUIRE(std::filesystem::create_directories(folder / "held.png.meta", ignored));
        }
        SUBCASE("a directory at the .meta: an asset that was not there is removed again") {
            name = "gone.png";
            REQUIRE(std::filesystem::create_directories(folder / "gone.png.meta", ignored));
        }
        SUBCASE("a reader of the .meta that does not share deletion: the asset gets its old bytes back") {
            if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
                // POSIX renames over an open file; replace_blocker write-protects the whole folder there instead,
                // which refuses the asset before its .meta. The directory subcases cover the put-back here.
                MESSAGE("only Windows refuses to replace a file another program holds open: this subcase did not run");
                return;
            }
            name = "read.png";
            (void) editor_test::write_tiny_png(folder / name);
            (void) editor.ok("asset.import", core::json::object({{"source", "textures/read.png"}}));
            reader.emplace(folder / "read.png.meta");
            REQUIRE(reader->active());
        }
        CAPTURE(name);
        const std::filesystem::path meta = folder / (name + ".meta");
        const bool metaWasDirectory = std::filesystem::is_directory(meta, ignored);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const protocol_response response = editor.send(
          "asset.restore",
          core::json::object({
            {"path", std::format("assets://textures/{}", name)},
            {"contentBase64", "b3RoZXI="},
            {"metaBase64", "e30K"},
          })
        );
        reader.reset();

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find(std::format("cannot write the .meta of 'assets/textures/{}': ", name))
              != std::string::npos);
        CHECK(response.errorMessage.find("could not be put back") == std::string::npos);
        // Every file keeps its bytes (the asset its old ones, a new asset is gone again) and no temporary is left.
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(std::filesystem::is_directory(meta, ignored) == metaWasDirectory);
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - B3-ATOMIC-SAVE asset.restore refused before its first write changes no file") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets" / "textures";

        SUBCASE("a malformed metaBase64 leaves the asset as it was") {
            // The .meta was decoded only after the asset had been written, so a bad .meta payload answered
            // INVALID_ARGS with the asset already changed.
            (void) editor_test::write_tiny_png(folder / "plain.png");
            (void) editor.ok("asset.import", core::json::object({{"source", "textures/plain.png"}}));
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            const usize entries = editor.context().undo().size();
            CHECK(editor.fail(
              "asset.restore",
              core::json::object({
                {"path", "assets://textures/plain.png"},
                {"contentBase64", "b3RoZXI="},
                {"metaBase64", "!!!!"},
              })
            ) == protocol_error_code::INVALID_ARGS);
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            CHECK(editor.context().undo().size() == entries);
        }
        SUBCASE("a directory at the asset's path is IO_ERROR and no .meta is written") {
            // Not a regression (the in-place write refused a directory too): the edge case of current_contents,
            // which takes an entry that is no regular file for "nothing to put back" instead of reading it, so the
            // answer is the write's refusal ("cannot write"), not a read failure.
            std::error_code ignored = {};
            REQUIRE(std::filesystem::create_directories(folder / "taken.png", ignored));
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            const usize entries = editor.context().undo().size();
            const protocol_response response = editor.send(
              "asset.restore",
              core::json::object({
                {"path", "assets://textures/taken.png"},
                {"contentBase64", "b3RoZXI="},
                {"metaBase64", "e30="},
              })
            );
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::IO_ERROR);
            CHECK(response.errorMessage.find("cannot write 'assets/textures/taken.png'") != std::string::npos);
            CHECK(std::filesystem::is_directory(folder / "taken.png", ignored));
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            CHECK(editor.context().undo().size() == entries);
        }
    }

    TEST_CASE("regression - code sweep F090 asset.import onto an existing asset is refused without overwrite") {
        // The copy-in replaced whatever was at args.destination without a word, and its undo deleted the asset, so
        // the file that had been there was lost twice. It is now refused before anything is read or written.
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets" / "textures";
        (void) editor_test::write_tiny_png(folder / "cell.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/cell.png"}}));
        const std::filesystem::path source = editor.project_directory() / "incoming" / "cell.png";
        write_file(source, "not the asset that is there");
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const protocol_response response = editor.send(
          "asset.import",
          core::json::object({{"source", source.generic_string()}, {"destination", "textures/cell.png"}})
        );

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorMessage.find("'assets://textures/cell.png' already exists") != std::string::npos);
        CHECK(response.errorMessage.find("overwrite: true") != std::string::npos);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
        // overwrite: false is the default spelled out.
        CHECK(editor.fail(
          "asset.import",
          core::json::object({
            {"source", source.generic_string()},
            {"destination", "textures/cell.png"},
            {"overwrite", false},
          })
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep F090 asset.import with overwrite keeps the uuid, and undo writes the old bytes "
              "and .meta back") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "materials" / "stone.cmat";
        write_file(file, R"({"name": "stone", "metallicFactor": 0.25})");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "materials/stone.cmat"}})
        ).root()["uuid"].as_string());
        const std::filesystem::path source = editor.project_directory() / "incoming" / "stone.cmat";
        write_file(source, R"({"name": "stone", "metallicFactor": 0.75})");
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);

        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({
            {"source", source.generic_string()},
            {"destination", "materials/stone.cmat"},
            {"overwrite", true},
          })
        );
        CHECK(imported.root()["copied"].as_bool());
        CHECK(imported.root()["replaced"].as_bool());
        CHECK(imported.root()["uuid"].as_string() == uuid);
        CHECK(imported.root()["status"].as_string() == "OK");
        CHECK(editor_test::read_text_file(file).find("0.75") != std::string::npos);
        const editor_test::editor_snapshot replaced = editor_test::capture_snapshot(editor);

        // The undo writes the replaced file back, not a delete of the asset.
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(undone == before, editor_test::describe_difference(before, undone));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["path"].as_string() ==
          "assets://materials/stone.cmat");
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(redone == replaced, editor_test::describe_difference(replaced, redone));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["status"].as_string() == "OK");

        // A copy onto nothing replaces nothing, and its undo deletes the copy as before.
        const std::filesystem::path fresh = editor.project_directory() / "incoming" / "fresh.cmat";
        write_file(fresh, R"({"name": "fresh"})");
        const core::json::document added = editor.ok(
          "asset.import",
          core::json::object({
            {"source", fresh.generic_string()},
            {"destination", "materials/fresh.cmat"},
            {"overwrite", true},
          })
        );
        CHECK_FALSE(added.root()["replaced"].as_bool(true));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "materials" / "fresh.cmat"));
    }

    TEST_CASE("regression - #410 a failed import that left a sidecar cannot claim a complete batch rollback") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const auto folder = editor.project_directory() / "assets/materials";
        write_file(folder / "broken.cmat", R"({"name":"broken","alphaMode":"sideways"})");
        const auto request = core::json::object({
          {"cmd", "asset.import"}, {"args", core::json::object({{"source", "materials/broken.cmat"}})}
        });
        const auto response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({request})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorMessage.find("import of") != std::string::npos);
        REQUIRE(response.errorDetails.root()["batchUnchanged"].is_bool());
        CHECK_FALSE(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(std::filesystem::is_regular_file(folder / "broken.cmat.meta"));
    }

    TEST_CASE("regression - code sweep F090 an asset.import whose import fails leaves the destination as it was") {
        // The copy was written before the import read it, and an import that refused it left the copy behind: over
        // an existing asset the old bytes were gone, and a new copy stayed as a file the database marked failed.
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path folder = editor.project_directory() / "assets" / "materials";
        const std::filesystem::path broken = editor.project_directory() / "incoming" / "broken.cmat";
        write_file(broken, R"({"name": "broken", "alphaMode": "sideways"})");

        SUBCASE("over an existing asset: the old bytes and .meta stay, and the asset still imports") {
            write_file(folder / "stone.cmat", R"({"name": "stone", "metallicFactor": 0.25})");
            const std::string uuid = std::string(editor.ok(
              "asset.import",
              core::json::object({{"source", "materials/stone.cmat"}})
            ).root()["uuid"].as_string());
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            const usize entries = editor.context().undo().size();
            const protocol_response response = editor.send(
              "asset.import",
              core::json::object({
                {"source", broken.generic_string()},
                {"destination", "materials/stone.cmat"},
                {"overwrite", true},
              })
            );
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(response.errorMessage.find("import of") != std::string::npos);
            CHECK(response.errorMessage.find("could not") == std::string::npos);
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            CHECK(editor.context().undo().size() == entries);
            const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", uuid}}));
            CHECK(info.root()["status"].as_string() == "OK");
            CHECK(info.root()["path"].as_string() == "assets://materials/stone.cmat");
        }
        SUBCASE("onto nothing: the copy and its .meta are removed and no record is left") {
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            const usize entries = editor.context().undo().size();
            const protocol_response response = editor.send(
              "asset.import",
              core::json::object({{"source", broken.generic_string()}, {"destination", "materials/broken.cmat"}})
            );
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_FALSE(std::filesystem::exists(folder / "broken.cmat"));
            CHECK_FALSE(std::filesystem::exists(folder / "broken.cmat.meta"));
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            CHECK(editor.context().undo().size() == entries);
            CHECK(editor.fail(
              "asset.info",
              core::json::object({{"asset", "materials/broken.cmat"}})
            ) == protocol_error_code::ASSET_NOT_FOUND);
        }
    }

    TEST_CASE("regression - code sweep F090 an asset.restore whose import fails leaves the previous file") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path folder = editor.project_directory() / "assets" / "materials";
        // {"alphaMode": "sideways"}: JSON the material importer refuses.
        constexpr std::string_view BROKEN_BASE64 = "eyJhbHBoYU1vZGUiOiAic2lkZXdheXMifQ==";

        SUBCASE("over an existing asset: the asset and its .meta keep their bytes and it still imports") {
            write_file(folder / "stone.cmat", R"({"name": "stone", "metallicFactor": 0.25})");
            const std::string uuid = std::string(editor.ok(
              "asset.import",
              core::json::object({{"source", "materials/stone.cmat"}})
            ).root()["uuid"].as_string());
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            const usize entries = editor.context().undo().size();
            // The content alone is refused: the .meta stays the asset's own.
            const protocol_response refused = editor.send(
              "asset.restore",
              core::json::object({{"path", "assets://materials/stone.cmat"}, {"contentBase64", BROKEN_BASE64}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage.find("alphaMode") != std::string::npos);
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            CHECK(editor.context().undo().size() == entries);
            CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["status"].as_string() == "OK");
            // A .meta the import cannot read ({}: no uuid, no importer) rolls back the same way.
            CHECK(editor.fail(
              "asset.restore",
              core::json::object({
                {"path", "assets://materials/stone.cmat"},
                {"contentBase64", BROKEN_BASE64},
                {"metaBase64", "e30="},
              })
            ) == protocol_error_code::INVALID_ARGS);
            const editor_test::editor_snapshot afterMeta = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(afterMeta == before, editor_test::describe_difference(before, afterMeta));
            CHECK(editor.context().undo().size() == entries);
            CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["status"].as_string() == "OK");
        }
        SUBCASE("onto nothing: the file stays, marked failed, and nothing is recorded") {
            // These bytes may be the asset's only copy (the undo of an asset.delete), so they are not removed.
            const usize entries = editor.context().undo().size();
            CHECK(editor.fail(
              "asset.restore",
              core::json::object({{"path", "assets://materials/gone.cmat"}, {"contentBase64", BROKEN_BASE64}})
            ) == protocol_error_code::INVALID_ARGS);
            CHECK(std::filesystem::is_regular_file(folder / "gone.cmat"));
            CHECK(editor_test::read_text_file(folder / "gone.cmat").find("sideways") != std::string::npos);
            CHECK(editor.context().undo().size() == entries);
            const core::json::document info = editor.ok(
              "asset.info",
              core::json::object({{"asset", "materials/gone.cmat"}})
            );
            CHECK(info.root()["status"].as_string() != "OK");
        }
    }

    TEST_CASE("regression - code sweep F090 an undone asset.delete whose import fails keeps the asset's file") {
        // The undo of asset.delete is an asset.restore that carries the asset's only copy, and history.undo drops an
        // entry whose undo failed. A restore onto nothing whose import failed removed what it wrote, so the asset
        // was lost for good when its importer was missing at undo time (a module not loaded).
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path file = editor.project_directory() / "assets" / "materials" / "stone.cmat";
        write_file(file, R"({"name": "stone", "metallicFactor": 0.25})");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "materials/stone.cmat"}})
        ).root()["uuid"].as_string());
        // The .meta names an importer this editor does not have, as one from a module that is no longer loaded.
        std::filesystem::path metaFile = file;
        metaFile += ".meta";
        core::json::document meta = core::json::document::parse(editor_test::read_text_file(metaFile)).value();
        meta.set("importer", "conjure.test.not_loaded");
        write_file(metaFile, meta.to_string(true));
        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid}}));
        REQUIRE_FALSE(std::filesystem::exists(file));

        const protocol_response undone = editor.send("history.undo");

        CHECK_FALSE(undone.ok);
        CHECK(undone.errorMessage.find("conjure.test.not_loaded") != std::string::npos);
        REQUIRE(std::filesystem::is_regular_file(file));
        CHECK(editor_test::read_text_file(file).find("0.25") != std::string::npos);
        CHECK(std::filesystem::is_regular_file(metaFile));
        CHECK(editor_test::read_text_file(metaFile).find(uuid) != std::string::npos);
    }

    TEST_CASE("regression - code sweep F090 asset.restore over an existing asset is undone by writing it back") {
        // Its inverse was asset.delete whatever was there, so undoing a restore a client sent over an asset deleted
        // the asset.
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "materials" / "stone.cmat";
        write_file(file, R"({"name": "stone", "metallicFactor": 0.25})");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "materials/stone.cmat"}})
        ).root()["uuid"].as_string());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        // {"name": "stone", "metallicFactor": 0.5}
        (void) editor.ok(
          "asset.restore",
          core::json::object({
            {"path", "assets://materials/stone.cmat"},
            {"contentBase64", "eyJuYW1lIjogInN0b25lIiwgIm1ldGFsbGljRmFjdG9yIjogMC41fQ=="},
          })
        );
        CHECK(editor_test::read_text_file(file).find("0.5") != std::string::npos);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(undone == before, editor_test::describe_difference(before, undone));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["status"].as_string() == "OK");
    }

    TEST_CASE("regression - code sweep F507 asset.set whose reimport fails leaves the file and .meta byte for byte") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path file = editor.project_directory() / "assets" / "materials" / "stone.cmat";
        write_file(file, R"({"name": "stone", "alphaMode": "opaque", "metallicFactor": 0.25})");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "materials/stone.cmat"}})
        ).root()["uuid"].as_string());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const protocol_response response = editor.send(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", "alphaMode"}, {"value", "sideways"}})
        );

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorMessage.find("import of") != std::string::npos);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", uuid}})).root()["status"].as_string() == "OK");
    }

    TEST_CASE("asset.set - a path takes the component path syntax: [i] edits one element, a malformed path is "
      "refused") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "materials" / "stone.cmat";
        write_file(file, R"({"name": "stone", "baseColourFactor": [0.1, 0.2, 0.3, 1.0]})");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "materials/stone.cmat"}})
        ).root()["uuid"].as_string());

        const core::json::document set = editor.ok(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", "baseColourFactor[1]"}, {"value", 0.5}})
        );
        CHECK(set.root()["previous"].as_f64() == doctest::Approx(0.2));
        const core::json::document written = core::json::document::parse(editor_test::read_text_file(file)).value();
        const core::json::value colour = written.root()["baseColourFactor"];
        REQUIRE(colour.size() == 4);
        CHECK(colour[0].as_f64() == doctest::Approx(0.1));
        CHECK(colour[1].as_f64() == doctest::Approx(0.5));
        CHECK(colour[2].as_f64() == doctest::Approx(0.3));
        CHECK(editor.fail(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", "baseColourFactor[9]"}, {"value", 0.5}})
        ) == protocol_error_code::PATH_NOT_FOUND);

        // Malformed paths are refused before the file is read or written.
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        for (const std::string_view path : {"", "a..b", "a.", "baseColourFactor[x]", "baseColourFactor[", "a/b"}) {
            CAPTURE(path);
            CHECK(editor.fail(
              "asset.set",
              core::json::object({{"asset", uuid}, {"path", path}, {"value", 1}})
            ) == protocol_error_code::INVALID_ARGS);
        }
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
    }

    TEST_CASE("asset.set - an asset that is not JSON is refused and keeps its bytes") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "textures" / "cell.png");
        const std::string uuid = std::string(editor.ok(
          "asset.import",
          core::json::object({{"source", "textures/cell.png"}})
        ).root()["uuid"].as_string());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const protocol_response response = editor.send(
          "asset.set",
          core::json::object({{"asset", uuid}, {"path", "width"}, {"value", 4}})
        );
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorMessage.find("JSON assets only") != std::string::npos);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
    }

    TEST_CASE("prefab.instantiate - a pinned root guid derives every member guid, the same on each run") {
        // Every id the case creates is pinned, so the derived member guids are fixed values: the committed
        // samples/feature_test scene holds guids derived this way, so a change to the derivation must fail here and
        // not only in the [downloaded] replay. pair: a root with two children. outer: a root holding two instances of
        // pair, so two of its members link the same entry of pair (the ordinal keeps them apart).
        constexpr std::string_view ROOT = "00000000-0000-4000-8000-0000000000a1";
        constexpr std::string_view OTHER_ROOT = "00000000-0000-4000-8000-0000000000a2";
        constexpr std::string_view PAIR = "00000000-0000-4000-8000-0000000000b1";
        constexpr std::string_view OUTER = "00000000-0000-4000-8000-0000000000b4";
        editor_test::headless_editor editor = {};
        create_pinned_entity(editor, "Pair", PAIR, "");
        create_pinned_entity(editor, "Left", "00000000-0000-4000-8000-0000000000b2", PAIR);
        create_pinned_entity(editor, "Right", "00000000-0000-4000-8000-0000000000b3", PAIR);
        const std::string pairUuid = "00000000-0000-4000-8000-0000000000c1";
        (void) editor.ok(
          "prefab.create",
          core::json::object({{"entity", PAIR}, {"path", "prefabs/pair"}, {"uuid", pairUuid}})
        );
        create_pinned_entity(editor, "Outer", OUTER, "");
        const std::array<std::string_view, 2> pairInstances = {
            "00000000-0000-4000-8000-0000000000b5",
            "00000000-0000-4000-8000-0000000000b6",
        };
        for (const std::string_view pairInstance : pairInstances) {
            CAPTURE(pairInstance);
            (void) editor.ok(
              "prefab.instantiate",
              core::json::object({
                {"prefab", pairUuid},
                {"parent", OUTER},
                {"guids", core::json::array({pairInstance})},
              })
            );
        }
        const std::string outerUuid = "00000000-0000-4000-8000-0000000000c2";
        (void) editor.ok(
          "prefab.create",
          core::json::object({{"entity", OUTER}, {"path", "prefabs/outer"}, {"uuid", outerUuid}})
        );
        const auto instantiate = [&editor, &outerUuid](std::string_view guid) {
            (void) editor.ok(
              "prefab.instantiate",
              core::json::object({{"prefab", outerUuid}, {"guids", core::json::array({guid})}})
            );
            return member_guids(editor, std::string(guid));
        };
        const auto destroy = [&editor](std::string_view guid) {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        };

        const std::vector<std::string> first = instantiate(ROOT);
        REQUIRE(first.size() == 6);

        SUBCASE("the member guids are fixed version 8 uuids of the RFC variant, each its own") {
            // Nested members keep their nested link (Pair, Left, Right of pair), so each link appears twice: ordinal 0
            // in the first pair instance, 1 in the second.
            const std::array<std::string_view, 6> expected = {
                "83368dc3-3284-8ed9-bf07-06bb01caa3ed",
                "d234a38b-4599-871a-8fde-d372dcf27ecf",
                "2132b953-58ae-8f5b-96f4-31f82291502d",
                "643bc6ba-2795-84b8-aa22-e4a6046773cb",
                "f12f6a94-5089-813b-87de-ad8647350aad",
                "0237f24a-4dbf-853a-bcae-8500b819f90f",
            };
            for (usize index = 0; index < first.size(); ++index) {
                CAPTURE(index);
                CHECK(first[index] == expected[index]);
                REQUIRE(first[index].size() == 36);
                CHECK(first[index][14] == '8');
                CHECK(std::string_view("89ab").find(first[index][19]) != std::string_view::npos);
            }
            std::vector<std::string> sorted = first;
            std::sort(sorted.begin(), sorted.end());
            CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
        }
        SUBCASE("destroying the instance and instantiating it again gives the same guids") {
            destroy(ROOT);
            CHECK(instantiate(ROOT) == first);
        }
        SUBCASE("another root guid gives other member guids") {
            const std::vector<std::string> other = instantiate(OTHER_ROOT);
            REQUIRE(other.size() == first.size());
            for (usize index = 0; index < other.size(); ++index) {
                CAPTURE(index);
                CHECK(other[index] != first[index]);
            }
        }
        SUBCASE("a derived guid in use moves on to the next one of its chain, the same on every run") {
            // An entity that left an earlier instance keeps its derived guid; here one is pinned on purpose.
            destroy(ROOT);
            create_pinned_entity(editor, "Blocker", first[2], "");
            const std::vector<std::string> moved = instantiate(ROOT);
            REQUIRE(moved.size() == first.size());
            for (usize index = 0; index < moved.size(); ++index) {
                CAPTURE(index);
                CHECK((moved[index] == first[index]) == (index != 2));
            }
            REQUIRE(moved[2].size() == 36);
            CHECK(moved[2][14] == '8');
            const core::json::document blocker = editor.ok("entity.get", core::json::object({{"entity", first[2]}}));
            CHECK(blocker.root()["name"].as_string() == "Blocker");
            destroy(ROOT);
            CHECK(instantiate(ROOT) == moved);
        }
    }

    TEST_CASE("asset commands - a read-only mount's assets are refused before anything is written") {
        // The engine's content is mounted read-only over a file system of its own; this mount stands in for it.
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        const std::filesystem::path own = editor.project_directory() / "assets" / "materials" / "own.cmat";
        write_file(own, R"({"name": "own", "metallicFactor": 0.25})");
        (void) editor.ok("asset.import", core::json::object({{"source", "materials/own.cmat"}}));
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        const std::optional<assets::asset_id> ownId = database->find_by_path("assets://materials/own.cmat");
        REQUIRE(ownId.has_value());
        constexpr std::string_view STONE = R"({"name": "stone", "metallicFactor": 0.25})";
        CONJURE_REQUIRE_OK(vendor.write_file("materials/stone.cmat", std::as_bytes(std::span(STONE))));
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = database->find(*ownId)->importerId;
        CONJURE_REQUIRE_OK(assets::write_asset_meta(vendor, "materials/stone.cmat.meta", meta));
        CONJURE_REQUIRE_OK(database->add_mount("vendor", "", vendor, true));
        CONJURE_REQUIRE_OK(database->add_file("vendor://materials/stone.cmat"));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const auto refused = [&editor](std::string_view command, core::json::document args) {
            const protocol_response response = editor.send(command, std::move(args));
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == support::READ_ONLY_MOUNT_CODE);
            const bool named = response.errorMessage.find("read-only vendor://") != std::string::npos;
            CHECK_MESSAGE(named, response.errorMessage);
        };
        constexpr std::string_view PATH = "vendor://materials/stone.cmat";
        refused("asset.set", core::json::object({{"asset", PATH}, {"path", "metallicFactor"}, {"value", 0.5}}));
        refused("asset.delete", core::json::object({{"asset", PATH}}));
        refused("asset.reimport", core::json::object({{"asset", PATH}, {"importer", meta.importerId}}));
        refused("asset.restore", core::json::object({{"path", PATH}, {"contentBase64", "e30="}}));
        refused("asset.create_material", core::json::object({{"path", "vendor://materials/new"}}));
        refused("asset.create_folder", core::json::object({{"path", "vendor://more"}}));
        refused(
          "asset.import",
          core::json::object({{"source", own.generic_string()}, {"destination", "vendor://materials/copy.cmat"}})
        );

        const core::result<std::string> text = vendor.read_text_file("materials/stone.cmat");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == STONE);
        CHECK_FALSE(vendor.exists("materials/new.cmat"));
        CHECK_FALSE(vendor.exists("more"));
        CHECK_FALSE(vendor.exists("materials/copy.cmat"));
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("asset commands - a mount on another file system is refused, also when it is writable") {
        // The content of a project's module is mounted this way. The commands write through the project's file system,
        // where "materials/stone.cmat" of this mount is another file: a delete took the module's file and its undo
        // wrote into the project folder.
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        const std::filesystem::path project = editor.project_directory();
        const std::filesystem::path own = project / "assets" / "materials" / "own.cmat";
        write_file(own, R"({"name": "own", "metallicFactor": 0.25})");
        (void) editor.ok("asset.import", core::json::object({{"source", "materials/own.cmat"}}));
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        constexpr std::string_view STONE = R"({"name": "stone", "metallicFactor": 0.25})";
        CONJURE_REQUIRE_OK(vendor.write_file("materials/stone.cmat", std::as_bytes(std::span(STONE))));
        CONJURE_REQUIRE_OK(database->add_mount("vendor", "", vendor, false));
        CONJURE_REQUIRE_OK(database->add_file("vendor://materials/stone.cmat"));
        const std::string root = editor.create_entity("Cell");
        const std::vector<std::string> rootBefore = project_root_entries(project);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const auto refused = [&editor](std::string_view command, core::json::document args) {
            CAPTURE(command);
            const protocol_response response = editor.send(command, std::move(args));
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == support::READ_ONLY_MOUNT_CODE);
            const bool named = response.errorMessage.find("lies in the vendor:// mount") != std::string::npos
              && response.errorMessage.find("edit the file in the module's own folder") != std::string::npos;
            CHECK_MESSAGE(named, response.errorMessage);
        };
        constexpr std::string_view PATH = "vendor://materials/stone.cmat";
        refused("asset.set", core::json::object({{"asset", PATH}, {"path", "metallicFactor"}, {"value", 0.5}}));
        refused("asset.delete", core::json::object({{"asset", PATH}}));
        refused("asset.restore", core::json::object({{"path", PATH}, {"contentBase64", "e30="}}));
        refused("asset.create_material", core::json::object({{"path", "vendor://materials/new"}}));
        refused(
          "asset.import",
          core::json::object({{"source", own.generic_string()}, {"destination", "vendor://materials/copy.cmat"}})
        );
        refused("prefab.create", core::json::object({{"entity", root}, {"path", "vendor://prefabs/cell"}}));
        refused("scene.save_as", core::json::object({{"path", "vendor://scenes/level"}}));

        const core::result<std::string> text = vendor.read_text_file("materials/stone.cmat");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == STONE);
        CHECK_FALSE(vendor.exists("materials/new.cmat"));
        CHECK_FALSE(vendor.exists("materials/copy.cmat"));
        CHECK_FALSE(vendor.exists("prefabs"));
        CHECK_FALSE(vendor.exists("scenes"));
        CHECK(project_root_entries(project) == rootBefore);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);

        // Reading it and importing it again stay possible.
        (void) editor.ok("asset.info", core::json::object({{"asset", PATH}}));
        (void) editor.ok("asset.reimport", core::json::object({{"asset", PATH}}));
    }

    TEST_CASE("prefab.create - a path in a read-only mount is refused before anything is written") {
        // The engine's content is mounted read-only over a file system of its own; this mount stands in for it.
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->add_mount("vendor", "", vendor, true));
        const std::string root = editor.create_entity("Cell");
        const usize entries = editor.context().undo().size();

        const protocol_response response =
          editor.send("prefab.create", core::json::object({{"entity", root}, {"path", "vendor://prefabs/cell"}}));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::READ_ONLY_MOUNT);
        CHECK_MESSAGE(response.errorMessage.find("read-only vendor://") != std::string::npos, response.errorMessage);
        CHECK_FALSE(vendor.exists("prefabs/cell.prefab.json"));
        CHECK_FALSE(vendor.exists("prefabs/cell.prefab.json.meta"));
        CHECK_FALSE(database->find_by_path("vendor://prefabs/cell.prefab.json").has_value());
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("prefab.apply - an instance of a prefab in a read-only mount is refused before anything is written") {
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        // The prefab's text comes from one the project made; the read-only mount holds its copy under its own uuid.
        const std::string original = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "prefabs/cell"}}));
        const std::string text = editor_test::read_text_file(
          editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json"
        );
        CONJURE_REQUIRE_OK(vendor.write_file("prefabs/cell.prefab.json", std::as_bytes(std::span(text))));
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(scene::PREFAB_IMPORTER_ID);
        CONJURE_REQUIRE_OK(assets::write_asset_meta(vendor, "prefabs/cell.prefab.json.meta", meta));
        CONJURE_REQUIRE_OK(database->add_mount("vendor", "", vendor, true));
        CONJURE_REQUIRE_OK(database->add_file("vendor://prefabs/cell.prefab.json"));
        // The instance names the read-only prefab, as an instance of the engine's content would.
        const std::optional<core::uuid> guid = core::uuid::parse(original);
        REQUIRE(guid.has_value());
        const ecs::entity entity = editor.context().scene().find_guid(*guid);
        REQUIRE_FALSE(entity.is_null());
        scene::prefab_instance *instance = editor.context().world().get<scene::prefab_instance>(entity);
        REQUIRE(instance != nullptr);
        instance->prefab = assets::asset_ref<scene::prefab_asset>(meta.id);
        const usize entries = editor.context().undo().size();

        const protocol_response response = editor.send("prefab.apply", core::json::object({{"entity", original}}));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::READ_ONLY_MOUNT);
        CHECK_MESSAGE(response.errorMessage.find("read-only vendor://") != std::string::npos, response.errorMessage);
        const core::result<std::string> kept = vendor.read_text_file("prefabs/cell.prefab.json");
        CONJURE_REQUIRE_OK(kept);
        CHECK(kept.value() == text);
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("scene.save_as - a path in a read-only mount is refused and the scene keeps its path") {
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->add_mount("vendor", "", vendor, true));
        (void) editor.create_entity("x");
        const std::string path = editor.context().scene_path();

        const protocol_response response =
          editor.send("scene.save_as", core::json::object({{"path", "vendor://scenes/level"}}));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::READ_ONLY_MOUNT);
        CHECK_MESSAGE(response.errorMessage.find("read-only vendor://") != std::string::npos, response.errorMessage);
        CHECK_FALSE(vendor.exists("scenes/level.scene.json"));
        CHECK_FALSE(database->find_by_path("vendor://scenes/level.scene.json").has_value());
        CHECK(editor.context().scene_path() == path);
        CHECK(editor.context().scene_dirty());
    }

    TEST_CASE("scene.save - a scene whose path lies in a read-only mount is refused and stays dirty") {
        core::vfs::memory_file_system vendor = {};
        editor_test::headless_editor editor = {};
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->add_mount("vendor", "", vendor, true));
        // A scene opened from the read-only mount, as one of the engine's content would be, then edited.
        editor.context().set_scene_state(true, "vendor://scenes/level.scene.json");
        (void) editor.create_entity("x");
        REQUIRE(editor.context().scene_dirty());

        const protocol_response response = editor.send("scene.save");
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::READ_ONLY_MOUNT);
        CHECK_MESSAGE(response.errorMessage.find("read-only vendor://") != std::string::npos, response.errorMessage);
        CHECK_FALSE(vendor.exists("scenes/level.scene.json"));
        CHECK_FALSE(database->find_by_path("vendor://scenes/level.scene.json").has_value());
        CHECK(editor.context().scene_path() == "vendor://scenes/level.scene.json");
        CHECK(editor.context().scene_dirty());
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        void write_match_model(const std::filesystem::path &file, std::string_view nodes) {
            auto model = core::json::document::parse(TRIANGLE_GLTF);
            CONJURE_REQUIRE_OK(model);
            const auto tree = core::json::document::parse(nodes);
            CONJURE_REQUIRE_OK(tree);
            model.value().set("nodes", tree.value());
            write_file(file, model.value().to_string());
        }

        std::filesystem::path import_match_model(editor_test::headless_editor &editor, std::string_view nodes) {
            write_match_model(editor.project_directory() / "incoming.gltf", nodes);
            const auto imported = editor.ok("asset.import", core::json::object({
              {"source", "incoming.gltf"}, {"destination", "models/rig.gltf"}
            }));
            REQUIRE(imported.root()["copied"].as_bool());
            REQUIRE(std::filesystem::is_regular_file(prefab_file(editor, "models/rig")));
            return editor.project_directory() / "assets/models/rig.gltf";
        }

        std::string rig_model(u32 count, bool authoredChild = false) {
            using testing::gltf_builder::gltf_test_builder;
            gltf_test_builder builder = {};
            testing::gltf_builder::node_input node = {};
            node.name = "Rig";
            for (u32 slot = 0; slot < count; ++slot) {
                const auto quad = gltf_test_builder::quad(1.0f, builder.add_material({}));
                if (slot == 0) {
                    node.mesh = builder.add_mesh(quad);
                } else {
                    builder.add_primitive(*node.mesh, quad);
                }
            }
            builder.add_node(node);
            if (authoredChild) {
                testing::gltf_builder::node_input child = {};
                child.parent = 0;
                child.name = "Rig part 2";
                child.mesh = node.mesh;   // Part 1 must leave the authored child in its original kind.
                child.translation.x = 3.0f;
                builder.add_node(child);
            }
            return builder.build_embedded();
        }

        std::vector<std::string> model_prefab_ids(
          const editor_test::headless_editor &editor,
          const std::vector<std::string_view> &names
        ) {
            const auto text = editor_test::read_text_file(prefab_file(editor, "models/rig"));
            const auto document = core::json::document::parse(text);
            CONJURE_REQUIRE_OK(document);
            const auto entries = document.value().root()["archive"]["entities"];
            REQUIRE(entries.size() == names.size());
            std::vector<std::string> ids = {};
            for (usize index = 0; index < names.size(); ++index) {
                const auto components = entries[index]["components"];
                CHECK(components["conjure.scene.name"]["value"].as_string() == names[index]);
                const std::string id(components["conjure.scene.guid"]["value"].as_string());
                const auto parsed = core::uuid::parse(id);
                REQUIRE(parsed.has_value());
                CHECK_FALSE(parsed->is_null());
                CHECK(components["conjure.scene.prefab_link"]["assetGuid"].as_string() == id);
                CHECK(std::find(ids.begin(), ids.end(), id) == ids.end());
                ids.push_back(id);
            }
            return ids;
        }
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("prefab.instantiate - exact model leaves an opening and simplified children share one moving body") {
        using testing::gltf_builder::gltf_test_builder;
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        gltf_test_builder builder = {};
        const auto post = builder.add_mesh(gltf_test_builder::cube(0.5f));
        builder.add_node({.name = "Left", .mesh = post, .translation = math::vec3(-1.0f, 0.0f, 0.0f)});
        builder.add_node({.name = "Right", .mesh = post, .translation = math::vec3(1.0f, 0.0f, 0.0f)});
        write_file(editor.project_directory() / "posts.gltf", builder.build_embedded());
        std::string_view mode = "none";
        SUBCASE("doorway at twice the original scale") {
            mode = "exact";
        }
        SUBCASE("two legs of a falling chair") {
            mode = "simplified";
        }
        SUBCASE("decoration") {}
        (void) editor.ok("asset.import", core::json::object({
          {"source", "posts.gltf"}, {"options", core::json::object({{"collision", mode}, {"scale", 2.0}})}
        }));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", "posts.prefab.json"}}));
        REQUIRE(placed.root()["guids"].size() == 1);
        if (mode == "simplified") {
            (void) editor.ok("component.add", core::json::object({
              {"entity", placed.root()["guids"][0].as_string()}, {"type", "rigid_body"}
            }));
        }
        editor.pump(1);
        CONJURE_REQUIRE_NOT_NULL(context.assets()).flush();
        editor.pump(1);
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(context.physics());
        constexpr f32 DT = 1.0f / 60.0f;
        simulation.push_transforms(DT);
        const auto probe = [&](f32 x) {
            return simulation.raycast({math::vec3(x, 0.25f, 5.0f), math::vec3(0.0f, 0.0f, -1.0f)}, 10.0f);
        };
        CHECK_FALSE(probe(0.0f).has_value());
        CHECK(probe(-2.0f).has_value() == (mode != "none"));
        CHECK(probe(2.0f).has_value() == (mode != "none"));
        CHECK_FALSE(probe(3.5f).has_value());
        if (mode == "simplified") {
            REQUIRE(simulation.body_count() == 1);
            for (u32 frame = 0; frame < 40; ++frame) {
                simulation.step(DT);
                simulation.pull_transforms();
                simulation.collect_contact_events();
                simulation.push_transforms(DT);
            }
            CHECK_FALSE(probe(-2.0f).has_value());
            CHECK_FALSE(probe(2.0f).has_value());
            CHECK(simulation.body_count() == 1);
        }
    }

    TEST_CASE("prefab.instantiate - a box slides straight across split tiles on an Exact floor") {
        using testing::gltf_builder::gltf_test_builder;
        gltf_test_builder builder = {};
        testing::gltf_builder::mesh_input floorTiles = {};
        for (const f32 left : {-4.0f, 0.0f}) {
            const auto base = static_cast<u32>(floorTiles.positions.size());
            floorTiles.positions.insert(floorTiles.positions.end(), {
              {left, 0.0f, -2.0f}, {left, 0.0f, 2.0f}, {left + 4.0f, 0.0f, 2.0f}, {left + 4.0f, 0.0f, -2.0f}
            });
            floorTiles.indices.insert(floorTiles.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        builder.add_node({.mesh = builder.add_mesh(floorTiles)});
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        write_file(editor.project_directory() / "tiles.gltf", builder.build_embedded());
        (void) editor.ok("asset.import", core::json::object({
          {"source", "tiles.gltf"}, {"options", core::json::object({{"collision", "exact"}})}
        }));
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto shape = database.find_by_path("assets://tiles.gltf#collision/0");
        REQUIRE(shape.has_value());
        const auto blob = CONJURE_REQUIRE_NOT_NULL(database.cache()).read(*shape);
        CONJURE_REQUIRE_OK(blob);
        const auto cooked = physics::collision_mesh_asset::from_payload(blob->payload);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked->vertex_count() == 6);
        CHECK(cooked->triangle_count() == 4);
        (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", "tiles.prefab.json"}}));
        const auto box = editor.scene().find_guid(core::uuid::parse(editor.create_entity("Crate")).value());
        auto &world = context.world();
        CONJURE_REQUIRE_NOT_NULL(world.get<scene::local_transform>(box)).position = {-2.0f, 0.5f, 0.125f};
        CONJURE_REQUIRE_OK(world.add<physics::box_collider>(box));
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(box, {.linearDamping = 0.0f}));
        CONJURE_REQUIRE_OK(world.add<physics::physics_material>(box, {.friction = 0.0f}));
        editor.pump(1);
        CONJURE_REQUIRE_NOT_NULL(context.assets()).flush();
        editor.pump(1);
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(context.physics());
        constexpr f32 DT = 1.0f / 60.0f;
        const auto step = [&] {
            simulation.push_transforms(DT);
            simulation.step(DT);
            simulation.pull_transforms();
            simulation.collect_contact_events();
        };
        for (usize frame = 0; frame < 45; ++frame) {
            step();
        }
        const auto position = [&] {
            return CONJURE_REQUIRE_NOT_NULL(world.get<const scene::local_transform>(box)).position;
        };
        const auto settled = position();
        REQUIRE(std::abs(settled.y - 0.5f) < 0.02f);
        CONJURE_REQUIRE_OK(simulation.set_linear_velocity(box, math::vec3(2.0f, 0.0f, 0.0f)));
        for (usize frame = 0; frame < 120; ++frame) {
            step();
            const auto current = position();
            CAPTURE(frame);
            CHECK(std::abs(current.y - settled.y) < 0.01f);
            CHECK(std::abs(current.z - settled.z) < 0.01f);
            CHECK(std::abs(current.x - (settled.x + static_cast<f32>(frame + 1) * 2.0f * DT)) < 0.01f);
        }
    }

    TEST_CASE("prefab.instantiate - small local triangles retain their world size and report remaining losses") {
        using testing::gltf_builder::gltf_test_builder;
        testing::gltf_builder::mesh_input tile = {};
        tile.name = "Miniature";
        tile.positions = {{0.0f, 0.0f, 0.00025f}, {0.0005f, 0.0f, 0.00025f}, {0.0f, 0.0005f, 0.00025f}};
        tile.indices = {0, 1, 2};
        bool mixed = false;
        SUBCASE("only a tiny face") {}
        SUBCASE("tiny and ordinary faces with one duplicate") {
            mixed = true;
            tile.positions.insert(tile.positions.end(), {
              {0.01f, 0.0f, 0.0f}, {0.02f, 0.0f, 0.0f}, {0.01f, 0.01f, 0.0f}
            });
            tile.indices.insert(tile.indices.end(), {3, 4, 5, 3, 4, 5});
        }
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(tile), .scale = math::vec3(100.0f)});
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        write_file(editor.project_directory() / "tile.gltf", builder.build_embedded());
        (void) editor.ok("asset.import", core::json::object({
          {"source", "tile.gltf"}, {"options", core::json::object({{"collision", "exact"}})}
        }));
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto source = database.find_by_path("assets://tile.gltf");
        REQUIRE(source.has_value());
        const auto diagnostics = database.last_import(*source);
        const bool warned = std::ranges::any_of(diagnostics.warnings, [](const auto &message) {
            return message.find("Exact collision") != std::string::npos;
        });
        CHECK_FALSE(warned);
        (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", "tile.prefab.json"}}));
        editor.pump(1);
        CONJURE_REQUIRE_NOT_NULL(context.assets()).flush();
        editor.pump(1);
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(context.physics());
        simulation.push_transforms(1.0f / 60.0f);
        const auto probe = [&](f32 x) {
            return simulation.raycast({math::vec3(x, 0.01f, 1.0f), math::vec3(0.0f, 0.0f, -1.0f)}, 2.0f);
        };
        const auto hit = probe(0.01f);
        REQUIRE(hit.has_value());
        CHECK(std::abs(hit->point.z - 0.025f) < 0.0001f);
        CHECK_FALSE(probe(0.055f).has_value());
        CHECK(probe(1.2f).has_value() == mixed);
    }

    TEST_CASE("asset.import - Exact alone warns about a distinct face lost in collision quantisation") {
        using testing::gltf_builder::gltf_test_builder;
        testing::gltf_builder::mesh_input mesh = {};
        mesh.name = "Panel";
        // The second triangle has positive area but its points quantise together against a 20 m span.
        // A cyclic repeat across a render seam and a zero-area face don't increase the area at risk.
        mesh.positions = {
            {0.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 0.0f}, {0.0f, 20.0f, 0.0f},
            {0.0f, 0.0f, 1.0f}, {1.0e-7f, 0.0f, 1.0f}, {0.0f, 1.0e-7f, 1.0f},
            {0.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 0.0f}, {0.0f, 20.0f, 0.0f}
        };
        mesh.indices = {0, 1, 2, 3, 4, 5, 7, 8, 6, 0, 0, 0};
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(mesh)});
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        write_file(editor.project_directory() / "assets/panel.gltf", builder.build_embedded());
        for (const std::string_view mode : {"exact", "simplified", "none"}) {
            CAPTURE(mode);
            (void) editor.ok("asset.import", core::json::object({
              {"source", "panel.gltf"}, {"options", core::json::object({{"collision", mode}})}
            }));
            const auto source = database.find_by_path("assets://panel.gltf");
            REQUIRE(source.has_value());
            REQUIRE(database.find_by_path("assets://panel.gltf#collision/0").has_value());
            const auto diagnostics = database.last_import(*source);
            usize omissions = 0;
            for (const auto &message : diagnostics.warnings) {
                if (message.find("Exact collision") != std::string::npos) {
                    CHECK(message.find("Panel") != std::string::npos);
                    CHECK(message.find("1 of 2 triangles") != std::string::npos);
                    ++omissions;
                }
            }
            CHECK(omissions == (mode == "exact" ? 1u : 0u));
        }
    }

    TEST_CASE("asset.import - a collapsed mesh warns by name and leaves valid collision on its siblings") {
        using testing::gltf_builder::gltf_test_builder;
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto write = [&](const auto &file, bool collapsed) {
            gltf_test_builder builder = {};
            auto helper = gltf_test_builder::quad();
            helper.name = "Placeholder";
            if (collapsed) {
                helper.indices = {0, 0, 0};
            }
            builder.add_node({.name = "Helper", .mesh = builder.add_mesh(helper)});
            builder.add_node({.name = "Seat", .mesh = builder.add_mesh(gltf_test_builder::cube()), .parent = 0});
            write_file(file, builder.build_embedded());
        };
        write(editor.project_directory() / "incoming.gltf", true);
        auto args = tree_import_args();
        args.set("options", core::json::object({{"collision", "exact"}}));
        (void) editor.ok("asset.import", args);
        const auto model = database.find_by_path(TREE_MODEL);
        REQUIRE(model.has_value());
        const auto verify = [&] {
            const auto diagnostics = database.last_import(*model);
            CHECK(diagnostics.failure.empty());
            CHECK(std::ranges::any_of(diagnostics.warnings, [](const auto &message) {
                return message.find("Placeholder") != std::string::npos &&
                  message.find("collision") != std::string::npos;
            }));
            CHECK_FALSE(database.find_by_path("assets://props/tree.gltf#collision/0").has_value());
            const auto seat = database.find_by_path("assets://props/tree.gltf#collision/1");
            REQUIRE(seat.has_value());
            const auto file = editor.project_directory() / "assets/props/tree.prefab.json";
            const auto doc = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(doc);
            const auto entries = doc->root()["archive"]["entities"];
            REQUIRE(entries.size() == 2);
            constexpr std::string_view KEY = "conjure.physics.mesh_collider";
            CHECK_FALSE(entries[0]["components"].contains(KEY));
            CHECK(entries[1]["components"][KEY]["mesh"].as_string() == seat->to_string());
        };
        verify();
        const auto source = editor.project_directory() / "assets/props/tree.gltf";
        const auto reimport = [&](bool collapsed) {
            write(source, collapsed);
            (void) editor.ok("asset.reimport", core::json::object({{"asset", TREE_MODEL}}));
        };
        reimport(false);
        const auto first = database.find_by_path("assets://props/tree.gltf#collision/0");
        REQUIRE(first.has_value());
        reimport(true);
        verify();
        reimport(false);
        CHECK(database.find_by_path("assets://props/tree.gltf#collision/0") == first);
        (void) editor.ok("asset.import", core::json::object({
          {"source", TREE_MODEL}, {"options", core::json::object({{"collision", "none"}})}
        }));
        reimport(true);
        CHECK_FALSE(database.find_by_path("assets://props/tree.gltf#collision/0").has_value());
        CHECK(database.find_by_path("assets://props/tree.gltf#collision/1").has_value());
        CHECK(database.last_import(*model).failure.empty());
    }

    TEST_CASE("asset.import - neither a flat mesh nor a child of a hidden node gets a solid") {
        using testing::gltf_builder::gltf_test_builder;
        gltf_test_builder builder = {};
        const auto mesh = builder.add_mesh(gltf_test_builder::cube());
        builder.add_node({.name = "Root", .mesh = mesh});
        builder.add_node({.name = "Flat", .mesh = mesh, .parent = 0, .scale = math::vec3(1.0f, 0.0f, 1.0f)});
        builder.add_node({.name = "Hidden", .parent = 0, .scale = math::vec3(0.0f)});
        builder.add_node({.name = "Child", .mesh = mesh, .parent = 2});
        builder.add_node({.name = "Visible", .mesh = mesh, .parent = 0, .scale = math::vec3(-1.0f, 1.0f, 1.0f)});
        for (const std::string_view mode : {"exact", "simplified"}) {
            CAPTURE(mode);
            editor_test::headless_editor editor = {};
            write_file(editor.project_directory() / "incoming.gltf", builder.build_embedded());
            auto args = tree_import_args();
            args.set("options", core::json::object({{"collision", mode}}));
            (void) editor.ok("asset.import", args);
            const auto file = editor.project_directory() / "assets/props/tree.prefab.json";
            const auto doc = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(doc);
            const auto entries = doc->root()["archive"]["entities"];
            REQUIRE(entries.size() == 5);
            const std::string_view kind = mode == "exact" ?
              "conjure.physics.mesh_collider" : "conjure.physics.convex_collider";
            for (usize index = 0; index < entries.size(); ++index) {
                const auto components = entries[index]["components"];
                const auto name = components["conjure.scene.name"]["value"].as_string();
                CAPTURE(name);
                CHECK(components.contains(kind) == (name == "Root" || name == "Visible"));
            }
        }
    }

    TEST_CASE("prefab.create - reject collision ids swapped outside the editor before writing") {
        using testing::gltf_builder::gltf_test_builder;
        editor_test::headless_editor editor = {};
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::cube())});
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::cube(2.0f))});
        const auto root = editor.project_directory() / "assets";
        write_file(root / "room.gltf", builder.build_embedded());
        (void) editor.ok("asset.import", core::json::object({
          {"source", "room.gltf"}, {"options", core::json::object({{"collision", "exact"}})}
        }));
        const auto file = root / "room.gltf.meta";
        auto meta = assets::parse_asset_meta(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(meta);
        auto &entries = meta->subAssets;
        const auto first = std::ranges::find(entries, "collision/0", &assets::sub_asset_entry::subPath);
        const auto second = std::ranges::find(entries, "collision/1", &assets::sub_asset_entry::subPath);
        REQUIRE(first != entries.end());
        REQUIRE(second != entries.end());
        std::swap(first->id, second->id);
        write_file(file, assets::serialize_asset_meta(*meta));
        const auto refused = editor.send("prefab.create", core::json::object({
          {"asset", "room.gltf"}, {"path", "room"}
        }));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("sub-asset ids changed") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(root / "room.prefab.json"));
    }

    TEST_CASE("asset.import - collision alone renews a split prefab once and preserves links through history") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        write_file(editor.project_directory() / "incoming.gltf", rig_model(9));
        (void) editor.ok("asset.import", core::json::object({
          {"source", "incoming.gltf"}, {"destination", "models/rig.gltf"}
        }));
        const auto ids = model_prefab_ids(editor, {"Rig", "Rig part 2"});
        const auto file = prefab_file(editor, "models/rig");
        const auto original = editor_test::read_text_file(file);
        REQUIRE(original.find("collider") == std::string::npos);
        const auto apply = [&](std::string_view mode) {
            (void) editor.ok("asset.import", core::json::object({
              {"source", "models/rig.gltf"}, {"options", core::json::object({{"collision", mode}})}
            }));
        };
        const auto count = context.undo().size();
        apply("exact");
        REQUIRE(context.undo().size() == count + 1);
        const auto shape = database.find_by_path("assets://models/rig.gltf#collision/0");
        REQUIRE(shape.has_value());
        const auto verify = [&](std::string_view kind) {
            CHECK(model_prefab_ids(editor, {"Rig", "Rig part 2"}) == ids);
            const auto document = core::json::document::parse(editor_test::read_text_file(file));
            CONJURE_REQUIRE_OK(document);
            const auto entries = document->root()["archive"]["entities"];
            REQUIRE(entries.size() == 2);
            CHECK(entries[0]["components"][kind]["mesh"].as_string() == shape->to_string());
            CHECK_FALSE(entries[1]["components"].contains(kind));
        };
        constexpr std::string_view EXACT = "conjure.physics.mesh_collider";
        constexpr std::string_view SIMPLE = "conjure.physics.convex_collider";
        verify(EXACT);
        const auto prefab = database.find_by_path("assets://models/rig.prefab.json");
        REQUIRE(prefab.has_value());
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab->to_string()}}));
        const auto guid = placed.root()["guids"][0].as_string();
        apply("simplified");
        verify(SIMPLE);
        CHECK(database.find_by_path("assets://models/rig.prefab.json") == prefab);
        const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        CHECK(info.root()["components"][EXACT]["mesh"].as_string() == shape->to_string());
        CHECK_FALSE(info.root()["components"].contains(SIMPLE));
        (void) editor.ok("history.undo");
        verify(EXACT);
        (void) editor.ok("history.redo");
        verify(SIMPLE);
        apply("none");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.undo");
        verify(SIMPLE);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("asset.import - collision changes do not replace a hand edit or guess between like-named nodes") {
        editor_test::headless_editor editor = {};
        (void) import_match_model(editor, R"([{"name":"Rig","children":[1,2]},
          {"name":"Leg","mesh":0},{"name":"Leg","mesh":0}])");
        const auto ids = model_prefab_ids(editor, {"Rig", "Leg", "Leg"});
        const auto file = prefab_file(editor, "models/rig");
        const auto apply = [&](std::string_view mode) {
            (void) editor.ok("asset.import", core::json::object({
              {"source", "models/rig.gltf"}, {"options", core::json::object({{"collision", mode}})}
            }));
        };
        apply("exact");
        CHECK(model_prefab_ids(editor, {"Rig", "Leg", "Leg"}) == ids);
        auto text = core::json::document::parse(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(text);
        const auto entries = text->root()["archive"]["entities"];
        REQUIRE(entries.size() == 3);
        constexpr std::string_view KEY = "conjure.physics.mesh_collider";
        REQUIRE_FALSE(entries[0]["components"].contains(KEY));
        REQUIRE(entries[1]["components"][KEY]["mesh"].is_string());
        CHECK(entries[1]["components"][KEY] == entries[2]["components"][KEY]);
        text->set("handEdit", true);
        const auto edited = text->to_string();
        write_file(file, edited);
        const testing::log_capture logs = {};
        apply("simplified");
        CHECK(logs.contains(core::log_level::WARN, "edited since it was generated"));
        CHECK(editor_test::read_text_file(file) == edited);
    }
#endif

    TEST_CASE("asset.reimport - one warning explains a split mesh without a prefab and retains the importer advice") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto file = root / "rig.gltf";
        const auto again = core::json::object({{"asset", "rig.gltf"}});
        bool first = false;
        SUBCASE("first import in place") {
            first = true;
        }
        SUBCASE("a reimport adds the extra materials") {
            write_file(file, rig_model(8));
            (void) editor.ok("asset.import", core::json::object({{"source", "rig.gltf"}}));
        }
        auto model = core::json::document::parse(rig_model(17));
        CONJURE_REQUIRE_OK(model);
        model->set("extensionsUsed", core::json::array({"CUSTOM_finish"}));
        write_file(file, model->to_string());
        {
            const testing::log_capture logs = {};
            if (first) {
                (void) editor.ok("asset.import", core::json::object({{"source", "rig.gltf"}}));
            } else {
                (void) editor.ok("asset.reimport", again);
            }
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "CUSTOM_finish"));
            CHECK(logs.contains(core::log_level::WARN, "Create Prefab"));
        }
        CHECK_FALSE(std::filesystem::exists(root / "rig.prefab.json"));
        const auto id = database.find_by_path("assets://rig.gltf");
        REQUIRE(id.has_value());
        const auto messages = database.last_import(*id);
        CHECK(std::ranges::count_if(messages.warnings, [](const auto &line) {
            return line.find("Create Prefab") != std::string::npos;
        }) == 1);
        CHECK(std::ranges::any_of(messages.warnings, [](const auto &line) {
            return line.find("CUSTOM_finish") != std::string::npos;
        }));

        write_file(file, rig_model(8));
        (void) editor.ok("asset.reimport", again);
        const auto clean = database.last_import(*id);
        CHECK(clean.attempt > messages.attempt);
        CHECK(clean.warnings.empty());
    }

    TEST_CASE("regression - #373 prefab creation checks the order of part ids against the sidecar") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        write_file(root / "rig.gltf", rig_model(17));
        (void) editor.ok("asset.import", core::json::object({{"source", "rig.gltf"}}));
        const auto args = core::json::object({{"asset", "rig.gltf"}, {"path", "fresh"}});
        const auto file = root / "rig.gltf.meta";
        const auto original = editor_test::read_text_file(file);
        auto meta = assets::parse_asset_meta(original);
        CONJURE_REQUIRE_OK(meta);
        auto &entries = meta->subAssets;
        const auto find = [&](std::string_view path) {
            return std::ranges::find(entries, path, &assets::sub_asset_entry::subPath);
        };
        const auto second = find("mesh/0/part/2");
        const auto third = find("mesh/0/part/3");
        REQUIRE(second != entries.end());
        REQUIRE(third != entries.end());
        REQUIRE(second->id != third->id);
        std::swap(second->id, third->id);
        const auto swapped = assets::serialize_asset_meta(*meta);
        write_file(file, swapped);
        const auto refused = editor.send("prefab.create", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("sub-asset ids changed") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == swapped);
        CHECK_FALSE(std::filesystem::exists(root / "fresh.prefab.json"));
        CHECK_FALSE(std::filesystem::exists(root / "fresh.prefab.json.meta"));
        write_file(file, original);
        (void) editor.ok("prefab.create", args);
        CHECK(prefab_entry_guids(editor_test::read_text_file(root / "fresh.prefab.json")).size() == 3);
    }

    TEST_CASE("regression - #373 saved overrides distinguish an authored child from its generated namesake") {
        bool splitBefore = false;
        bool keepBoth = false;
        SUBCASE("the authored child stays as the ninth and tenth materials arrive") {
            keepBoth = true;
        }
        SUBCASE("the authored child leaves as part two arrives") {
            splitBefore = false;
        }
        SUBCASE("part two leaves as the authored child arrives") {
            splitBefore = true;
        }
        editor_test::headless_editor editor = {};
        write_file(editor.project_directory() / "incoming.gltf", rig_model(splitBefore ? 9u : 8u, !splitBefore));
        (void) editor.ok("asset.import", core::json::object({
          {"source", "incoming.gltf"}, {"destination", "models/rig.gltf"}
        }));
        const auto before = model_prefab_ids(editor, {"Rig", "Rig part 2"});
        const auto place = [&]() {
            const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", "models/rig"}}));
            return std::string(placed.root()["guids"][0].as_string());
        };
        const auto root = place();
        const auto members = member_guids(editor, root);
        REQUIRE(members.size() == 1);
        CHECK(prefab_link_of(editor, members.front()) == before[1]);
        (void) editor.ok("component.set", core::json::object({
          {"entity", members.front()}, {"path", "transform.position.x"}, {"value", 17.0f}
        }));
        (void) editor.ok("scene.save");
        const auto reexport = [&](u32 count, bool authored) {
            write_file(editor.project_directory() / "assets/models/rig.gltf", rig_model(count, authored));
            (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/rig.gltf"}}));
            CONJURE_REQUIRE_NOT_NULL(editor.context().assets()).flush();
        };
        const testing::log_capture logs = {};
        reexport(splitBefore ? 8u : 9u, keepBoth || splitBefore);
        std::vector<std::string> after = {};
        if (keepBoth) {
            // The authored child shares the mesh and gains a child of its own. Prefab order is depth first.
            const std::vector<std::string_view> names = {"Rig", "Rig part 2", "Rig part 2 part 2", "Rig part 2"};
            after = model_prefab_ids(editor, names);
            CHECK(after[1] == before[1]);
            CHECK(after.back() != before[1]);
            reexport(10, true);
            CHECK(model_prefab_ids(editor, names) == after);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "could not match"));
        } else {
            after = model_prefab_ids(editor, {"Rig", "Rig part 2"});
            CHECK(after[1] != before[1]);
            CHECK(logs.contains(core::log_level::WARN, "could not match 1 node"));
        }
        CHECK(after[0] == before[0]);
        (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}, {"discard", true}}));
        CONJURE_REQUIRE_NOT_NULL(editor.context().assets()).flush();
        const auto position = [&](const std::string &guid) {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            return info.root()["components"]["conjure.scene.local_transform"]["position"][0].as_f32();
        };
        CHECK(prefab_link_of(editor, members.front()) == before[1]);
        CHECK(position(members.front()) == doctest::Approx(17.0f));
        const auto rootId = core::uuid::parse(root);
        REQUIRE(rootId.has_value());
        const auto changes = scene::prefab::diff(editor.scene(), editor.scene().find_guid(*rootId));
        CONJURE_REQUIRE_OK(changes);
        const auto hasChange = [&](const std::string &id, scene::entity_diff_kind kind) {
            return std::ranges::any_of(changes->entries, [&](const auto &change) {
                return change.assetGuid.to_string() == id && change.kind == kind;
            });
        };
        using kind = scene::entity_diff_kind;
        CHECK(hasChange(before[1], keepBoth ? kind::MODIFIED : kind::ADDED));
        CHECK(hasChange(after.back(), kind::REMOVED));
        const auto fresh = member_guids(editor, place());
        REQUIRE(fresh.size() == after.size() - 1);
        CHECK(prefab_link_of(editor, fresh.back()) == after.back());
        CHECK(position(fresh.back()) == doctest::Approx(splitBefore ? 3.0f : 0.0f));
    }

    TEST_CASE("regression - #373 a smaller export retires part two and a hand-edited prefab stays untouched") {
        editor_test::headless_editor editor = {};
        const auto file = import_match_model(editor, R"([{"name":"Rig","mesh":0}])");
        const auto initial = model_prefab_ids(editor, {"Rig"});
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto whole = database.find_by_path("assets://models/rig.gltf#mesh/0");
        REQUIRE(whole.has_value());
        const auto reexport = [&](u32 count) {
            write_file(file, rig_model(count));
            (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/rig.gltf"}}));
        };
        reexport(9);
        const auto split = model_prefab_ids(editor, {"Rig", "Rig part 2"});
        CHECK(split[0] == initial[0]);
        CHECK(database.find_by_path("assets://models/rig.gltf#mesh/0") == whole);
        constexpr std::string_view PART = "assets://models/rig.gltf#mesh/0/part/2";
        const auto part = database.find_by_path(PART);
        REQUIRE(part.has_value());
        reexport(10);
        CHECK(database.find_by_path(PART) == part);
        CHECK(model_prefab_ids(editor, {"Rig", "Rig part 2"}) == split);
        reexport(8);
        CHECK(database.find_by_path("assets://models/rig.gltf#mesh/0") == whole);
        CHECK_FALSE(database.find_by_path(PART).has_value());
        CHECK_FALSE(database.contains(*part));
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(database.cache()).contains(*part));
        CHECK(model_prefab_ids(editor, {"Rig"}) == initial);

        const auto sibling = prefab_file(editor, "models/rig");
        auto edited = core::json::document::parse(editor_test::read_text_file(sibling));
        CONJURE_REQUIRE_OK(edited);
        edited->set("name", "My edited rig");
        const auto text = edited->to_string();
        write_file(sibling, text);
        const testing::log_capture logs = {};
        reexport(9);
        CHECK(database.find_by_path(PART) == part);
        CHECK(editor_test::read_text_file(sibling) == text);
        CHECK(logs.contains(core::log_level::WARN, "the prefab was edited since it was generated"));
    }

    TEST_CASE("regression - a generated model prefab keeps its links when applied independently or inside a car") {
        editor_test::headless_editor editor = {};
        (void) import_match_model(editor, R"([
          {"name":"Rig","children":[1]}, {"name":"Wheel","mesh":0}
        ])");
        const auto entries = model_prefab_ids(editor, {"Rig", "Wheel"});
        const auto car = editor.create_entity("car");
        const auto outer = editor.ok("prefab.create", core::json::object({{"entity", car}, {"path", "car"}}));
        (void) editor.ok("prefab.instantiate", core::json::object({
          {"prefab", "models/rig"}, {"parent", car}, {"count", 2},
        }));
        REQUIRE(entries.size() == 2);
        const auto members = member_guids(editor, car);
        REQUIRE(members.size() == 4);
        (void) editor.ok("prefab.apply", core::json::object({{"entity", car}}));
        for (usize index = 0; index < members.size(); ++index) {
            CHECK(prefab_link_of(editor, members[index]) == entries[index % entries.size()]);
        }
        (void) editor.ok("prefab.apply", core::json::object({{"entity", members[2]}}));
        const auto applied = model_prefab_ids(editor, {"Rig", "Wheel"});
        CHECK(applied == entries);

        const auto copy = editor.ok(
          "prefab.instantiate", core::json::object({{"prefab", outer.root()["uuid"].as_string()}})
        );
        const auto nested = member_guids(editor, std::string(copy.root()["guids"][0].as_string()));
        REQUIRE(nested.size() == 4);
        REQUIRE(prefab_link_of(editor, nested[2]) != entries[0]);
        const auto file = editor.project_directory() / "assets" / "models" / "rig.prefab.json";
        const auto contents = editor_test::read_text_file(file);
        CHECK(editor.fail("prefab.apply", core::json::object({{"entity", nested[2]}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(file) == contents);
    }

    TEST_CASE("regression - model prefab preserves matching branches and replaces a renamed subtree") {
        editor_test::headless_editor editor = {};
        const auto file = import_match_model(editor, R"([
          {"name":"Rig","children":[1,4]},
          {"name":"Left","children":[2]}, {"name":"Blade","mesh":0,"children":[3]}, {"name":"Bolt"},
          {"name":"Right","children":[5]}, {"name":"Blade","mesh":0,"children":[6]}, {"name":"Bolt"}
        ])");
        const auto before = model_prefab_ids(editor, {"Rig", "Left", "Blade", "Bolt", "Right", "Blade", "Bolt"});
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto prefab = database.find_by_path("assets://models/rig.prefab.json");
        const auto mesh = database.find_by_path("assets://models/rig.gltf#mesh/0");
        REQUIRE(prefab.has_value());
        REQUIRE(mesh.has_value());
        const auto checkHeld = [&]() {
            REQUIRE(editor_test::pump_until(editor, [&] {
                return manager.state_of(*prefab) == assets::asset_state::LOADED &&
                  manager.state_of(*mesh) == assets::asset_state::LOADED;
            }));
            (void) manager.collect();
            CHECK(manager.state_of(*prefab) == assets::asset_state::LOADED);
            CHECK(manager.state_of(*mesh) == assets::asset_state::LOADED);
        };
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", "models/rig"}}));
        const std::string root(placed.root()["guids"][0].as_string());
        const auto members = member_guids(editor, root);
        REQUIRE(members.size() == 6);
        checkHeld();
        (void) editor.ok("component.set", core::json::object({
          {"entity", members[1]}, {"path", "transform.position.x"}, {"value", 17.0f}
        }));
        (void) editor.ok("component.set", core::json::object({
          {"entity", members[4]}, {"path", "transform.position.x"}, {"value", 23.0f}
        }));

        // Both sides use the same mesh. The Right branch still matches after reordering. A Bolt under
        // the new Panel cannot inherit an override from the Bolt under the old Blade.
        const testing::log_capture logs = {};
        write_match_model(file, R"([
          {"name":"Rig","children":[1,2,5]}, {"name":"Cap"},
          {"name":"Right","children":[3]}, {"name":"Blade","mesh":0,"children":[4]}, {"name":"Bolt"},
          {"name":"Left","children":[6]}, {"name":"Panel","mesh":0,"children":[7]}, {"name":"Bolt"}
        ])");
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/rig.gltf"}}));
        checkHeld();
        CHECK(database.find_by_path("assets://models/rig.prefab.json") == prefab);
        CHECK(database.find_by_path("assets://models/rig.gltf#mesh/0") == mesh);
        const auto after = model_prefab_ids(editor, {"Rig", "Cap", "Right", "Blade", "Bolt", "Left", "Panel", "Bolt"});
        CHECK(after[0] == before[0]);
        CHECK(std::find(before.begin(), before.end(), after[1]) == before.end());
        for (usize index = 0; index < 3; ++index) {
            CHECK(after[2 + index] == before[4 + index]);
        }
        CHECK(after[5] == before[1]);
        CHECK(std::find(before.begin(), before.end(), after[6]) == before.end());
        CHECK(std::find(before.begin(), before.end(), after[7]) == before.end());
        CHECK(logs.contains(core::log_level::WARN, "could not match 2 node"));
        // LOADED alone could also mean a failed reload retained the old payload.
        const auto another = editor.ok("prefab.instantiate", core::json::object({{"prefab", "models/rig"}}));
        const auto fresh = member_guids(editor, std::string(another.root()["guids"][0].as_string()));
        REQUIRE(fresh.size() == after.size() - 1);
        CHECK(prefab_link_of(editor, fresh[0]) == after[1]);   // Cap
        CHECK(prefab_link_of(editor, fresh[5]) == after[6]);   // Panel
        CHECK(is_instance(editor, root));
        CHECK(member_guids(editor, root) == members);
        const auto info = editor.ok("entity.get", core::json::object({{"entity", members[1]}}));
        const auto components = info.root()["components"];
        CHECK(components["conjure.scene.prefab_link"]["assetGuid"].as_string() == before[2]);
        CHECK(components["conjure.scene.local_transform"]["position"][0].as_f32() == doctest::Approx(17.0f));
        const auto right = editor.ok("entity.get", core::json::object({{"entity", members[4]}}));
        const auto kept = right.root()["components"];
        CHECK(kept["conjure.scene.prefab_link"]["assetGuid"].as_string() == after[3]);
        CHECK(kept["conjure.scene.local_transform"]["position"][0].as_f32() == doctest::Approx(23.0f));
    }

    TEST_CASE("regression - model prefab never gives C the override of A when mesh zero is reused") {
        editor_test::headless_editor editor = {};
        const auto file = import_match_model(editor, R"([{"name":"Rig","children":[1]},{"name":"A","mesh":0}])");
        const auto before = model_prefab_ids(editor, {"Rig", "A"});
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view SLOT = "assets://models/rig.gltf#mesh/0";
        const auto mesh = database.find_by_path(SLOT);
        REQUIRE(mesh.has_value());
        const auto first = database.find(*mesh);
        REQUIRE(first.has_value());
        const auto place = [&]() {
            const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", "models/rig"}}));
            return std::string(placed.root()["guids"][0].as_string());
        };
        const auto root = place();
        const auto members = member_guids(editor, root);
        REQUIRE(members.size() == 1);
        REQUIRE(prefab_link_of(editor, members[0]) == before[1]);
        (void) editor.ok("component.set", core::json::object({
          {"entity", members[0]}, {"path", "transform.position.x"}, {"value", 17.0f}
        }));

        // C has its own geometry and position, but the importer reuses A's mesh slot and mesh uuid.
        write_match_model(file, R"([
          {"name":"Rig","children":[1]}, {"name":"C","mesh":0,"translation":[3,0,0]}
        ])");
        auto model = core::json::document::parse(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(model);
        const auto primitive = core::json::document::from_value(model.value().root()["meshes"][0]["primitives"][0]);
        const auto replacement = core::json::object({{"primitives", core::json::array({primitive, primitive})}});
        model.value().set("meshes", core::json::array({replacement}));
        write_file(file, model.value().to_string());
        const testing::log_capture logs = {};
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/rig.gltf"}}));
        REQUIRE(database.find_by_path(SLOT) == mesh);
        const auto second = database.find(*mesh);
        REQUIRE(second.has_value());
        CHECK(second->payloadHash != first->payloadHash);
        const auto after = model_prefab_ids(editor, {"Rig", "C"});
        CHECK(after[0] == before[0]);
        CHECK(after[1] != before[1]);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "could not match 1 node"));

        CONJURE_REQUIRE_NOT_NULL(editor.context().assets()).flush();
        const auto fresh = member_guids(editor, place());
        REQUIRE(fresh.size() == 1);
        CHECK(prefab_link_of(editor, fresh.front()) == after[1]);
        const auto position = [&](const std::string &guid) {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            return info.root()["components"]["conjure.scene.local_transform"]["position"][0].as_f32();
        };
        CHECK(position(fresh.front()) == doctest::Approx(3.0f));
        CHECK(position(members.front()) == doctest::Approx(17.0f));
        CHECK(prefab_link_of(editor, members.front()) == before[1]);

        // Check the already placed instance against the new asset. C is absent there, never modified by A.
        const auto rootId = core::uuid::parse(root);
        REQUIRE(rootId.has_value());
        const auto changes = scene::prefab::diff(editor.scene(), editor.scene().find_guid(*rootId));
        CONJURE_REQUIRE_OK(changes);
        bool absent = false;
        for (const auto &entry : changes.value().entries) {
            if (entry.assetGuid.to_string() == after[1]) {
                CHECK(entry.kind == scene::entity_diff_kind::REMOVED);
                absent = true;
            }
        }
        CHECK(absent);
    }

    TEST_CASE("asset.reimport - an unnamed or generated model prefab root keeps its id when the pair changes name") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/models";
        const auto mast = folder / "mast.gltf";
        std::vector<std::string> before = {};
        SUBCASE("a single unnamed node") {
            (void) import_match_model(editor, R"([{"children":[1]},{"name":"Post"}])");
            before = model_prefab_ids(editor, {"rig", "Post"});
        }
        SUBCASE("the generated parent of multiple roots") {
            write_file(editor.project_directory() / "incoming.gltf", R"({
              "asset":{"version":"2.0"}, "nodes":[{"name":"Post"},{"name":"Beam"}],
              "scenes":[{"nodes":[0,1]}],"scene":0
            })");
            (void) editor.ok("asset.import", core::json::object({
              {"source", "incoming.gltf"}, {"destination", "models/rig.gltf"}
            }));
            before = model_prefab_ids(editor, {"rig", "Post", "Beam"});
        }
        for (const std::string_view suffix : {".gltf", ".gltf.meta", ".prefab.json", ".prefab.json.meta"}) {
            const auto from = folder / std::format("rig{}", suffix);
            const auto to = folder / std::format("mast{}", suffix);
            std::error_code error = {};
            std::filesystem::rename(core::native_path(from), core::native_path(to), error);
            REQUIRE_FALSE(error);
        }
        CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).scan());
        if (before.size() == 2) {
            write_match_model(mast, R"([{"children":[1,2]},{"name":"Post"},{"name":"Beam"}])");
        } else {
            write_file(mast, R"({
              "asset":{"version":"2.0"}, "nodes":[{"name":"Post"},{"name":"Beam","translation":[0,4,0]}],
              "scenes":[{"nodes":[0,1]}],"scene":0
            })");
        }
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/mast.gltf"}}));
        const auto text = editor_test::read_text_file(prefab_file(editor, "models/mast"));
        const auto ids = prefab_entry_guids(text);
        REQUIRE(ids.size() == 3);
        CHECK(text.find("mast") != std::string::npos);
        CHECK(text.find("Beam") != std::string::npos);
        for (usize index = 0; index < before.size(); ++index) {
            CHECK(ids[index] == before[index]);
        }
    }

    TEST_CASE("regression - model prefab refuses ambiguous siblings and structural guesses") {
        editor_test::headless_editor editor = {};
        const auto file = import_match_model(editor, R"([
          {"name":"Rig","children":[1,2,3,4]},
          {"name":"Wheel","mesh":0}, {"name":"Wheel","mesh":0}, {"name":"Socket"}, {"name":"Post"}
        ])");
        const auto before = model_prefab_ids(editor, {"Rig", "Wheel", "Wheel", "Socket", "Post"});
        write_match_model(file, R"([
          {"name":"Rig","children":[1,2,3,4]},
          {"name":"Wheel","mesh":0}, {"name":"Wheel","mesh":0}, {"name":"Plug"}, {"name":"Post"}
        ])");
        const testing::log_capture logs = {};
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/rig.gltf"}}));
        const auto after = model_prefab_ids(editor, {"Rig", "Wheel", "Wheel", "Plug", "Post"});
        CHECK(after[0] == before[0]);
        CHECK(after[4] == before[4]);
        for (usize index = 1; index <= 3; ++index) {
            CHECK(std::find(before.begin(), before.end(), after[index]) == before.end());
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "rig.prefab.json"));
        CHECK(logs.contains(core::log_level::WARN, "3 node"));
    }

    TEST_CASE("regression - model prefab follows a unique name when the mesh moves to another part") {
        editor_test::headless_editor editor = {};
        const auto file = import_match_model(editor, R"([
          {"name":"Rig","children":[1]}, {"name":"Handle","mesh":0}
        ])");
        const auto before = model_prefab_ids(editor, {"Rig", "Handle"});
        write_match_model(file, R"([
          {"name":"Rig","children":[1,2]}, {"name":"Grip","mesh":0}, {"name":"Handle"}
        ])");
        (void) editor.ok("asset.import", core::json::object({{"source", "models/rig.gltf"}}));
        const auto after = model_prefab_ids(editor, {"Rig", "Grip", "Handle"});
        CHECK(after[0] == before[0]);
        CHECK(after[2] == before[1]);
        CHECK(after[1] != before[1]);
    }

    TEST_CASE("regression - model prefab keeps a renamed root and its matching children") {
        editor_test::headless_editor editor = {};
        const auto file = import_match_model(editor, R"([
          {"name":"Rig","children":[1]}, {"name":"Blade","mesh":0}
        ])");
        const auto prefab = prefab_file(editor, "models/rig");
        const auto meta = prefab_meta_file(editor, "models/rig");
        const auto ids = model_prefab_ids(editor, {"Rig", "Blade"});
        const auto before = editor_test::read_text_file(prefab);
        const auto stamp = editor_test::read_text_file(meta);
        write_match_model(file, R"([
          {"name":"Different","children":[1]}, {"name":"Blade","mesh":0}
        ])");
        const testing::log_capture logs = {};
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "models/rig.gltf"}}));
        CHECK(editor_test::read_text_file(prefab) != before);
        CHECK(editor_test::read_text_file(meta) != stamp);
        CHECK(model_prefab_ids(editor, {"Different", "Blade"}) == ids);
        CHECK(logs.count(core::log_level::WARN) == 0);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(prefab) == before);
        CHECK(editor_test::read_text_file(meta) == stamp);
        (void) editor.ok("history.redo");
        CHECK(model_prefab_ids(editor, {"Different", "Blade"}) == ids);
    }
#endif

    TEST_CASE("history.list - an entry reports the bytes it keeps on disk") {
        editor_test::headless_editor editor = {};
        undo_payload_store &store = editor.context().undo_payloads();
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, "assets://stone.bin");
        CONJURE_REQUIRE_OK(store.store(*payload, std::vector<std::byte>(3000)));
        undo_entry entry = {};
        entry.label = "Keeps a file";
        entry.undo.push_back({"editor.state", core::json::document::object()});
        entry.undo.back().payloads.push_back(payload);
        entry.redo.push_back({"editor.state", core::json::document::object()});
        editor.context().undo().push(std::move(entry));
        const core::json::document listed = editor.ok("history.list");
        const core::json::value last = listed.root()["entries"][listed.root()["entries"].size() - 1];
        CHECK(last["diskBytes"].as_u64() == 3000);
        CHECK(last["bytes"].as_u64() > 0);
        CHECK(last["bytes"].as_u64() < 3000);
    }

    TEST_CASE("regression - #296 the undo of an asset.delete of a file no importer reads puts it back") {
        // A file no importer reads is restored without an import, so the undo keeps the file's only copy.
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "notes" / "readme.txt";
        write_file(file, "keep me");
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        const core::result<assets::asset_id> id = database->add_file("assets://notes/readme.txt");
        CONJURE_REQUIRE_OK(id);
        REQUIRE(database->find(id.value())->importerId.empty());
        std::filesystem::path metaFile = file;
        metaFile += ".meta";
        const std::string metaText = editor_test::read_text_file(metaFile);

        (void) editor.ok("asset.delete", core::json::object({{"asset", "notes/readme.txt"}}));
        REQUIRE_FALSE(std::filesystem::exists(file));
        (void) editor.ok("history.undo");

        REQUIRE(std::filesystem::is_regular_file(file));
        CHECK(editor_test::read_text_file(file) == "keep me");
        CHECK(editor_test::read_text_file(metaFile) == metaText);
        CHECK(database->find_by_path("assets://notes/readme.txt") == id.value());
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(file));
    }
}
