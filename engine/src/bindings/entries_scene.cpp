#include "bindings/entry_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"

#include <optional>
#include <string>
#include <vector>

// scene_* (docs/design/15_bindings.md 2.3): loads and unloads are requests the scene manager applies at
// FRAME_BEGIN (never immediate), paths resolve through asset_manager::find and the loaded_scene_info path
// (or the database's asset path for scenes loaded by uuid) is what the string entries return.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

    [[nodiscard]] scene::scene_manager *scenes() noexcept {
        return active_context().scenes;
    }

    /// <summary>
    /// The asset behind a path argument; records INVALID_ARGUMENT / SCENE_NOT_FOUND / NOT_SUPPORTED.
    /// </summary>
    [[nodiscard]] std::optional<assets::asset_id> resolve_path(
      native_function_id id,
      const char *utf8,
      int32_t length,
      int32_t &status
    ) noexcept {
        const core::result<std::string_view> text = marshal::read_utf8(utf8, length);
        if (!text.has_value()) {
            status = fail_entry(id, text.get_error());
            return std::nullopt;
        }
        if (scenes() == nullptr) {
            status = unavailable(id, "scene manager");
            return std::nullopt;
        }
        const std::optional<assets::asset_id> asset = scenes()->assets().find(*text);
        if (!asset.has_value()) {
            status = fail_entry(id, bindings_error::SCENE_NOT_FOUND, *text);
            return std::nullopt;
        }
        return asset;
    }

    /// <summary>
    /// The path a loaded scene reports: the file path of a load_file, else the database's asset path
    /// of its uuid, else the uuid itself (cooked projects without a path table). "" for a scene with neither path nor
    /// uuid: the editor recovered it and it was never saved.
    /// </summary>
    [[nodiscard]] std::string path_of(const scene::loaded_scene_info &info) {
        if (!info.path.empty()) {
            return info.path;
        }
        if (info.asset.is_null()) {
            return "";
        }
        if (active_context().assetDatabase != nullptr) {
            const std::optional<std::string> assetPath = active_context().assetDatabase->asset_path_of(info.asset);
            if (assetPath.has_value()) {
                return *assetPath;
            }
        }
        return info.asset.to_string();
    }
}

int32_t conjure::bindings::entries::scene_request_load(const char *utf8Path, int32_t length, int32_t additive) {
    constexpr native_function_id ID = native_function_id::scene_request_load;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    const std::optional<assets::asset_id> asset = resolve_path(ID, utf8Path, length, status);
    if (!asset.has_value()) {
        return status;
    }
    const scene::load_request_id request =
      scenes()->request_load(*asset, additive != 0 ? scene::load_mode::ADDITIVE : scene::load_mode::REPLACE);
    return request.is_valid() ? 0 : fail_entry(ID, bindings_error::INTERNAL, "request refused");
}

int32_t conjure::bindings::entries::scene_request_load_asset(const conjure_uuid *scene, int32_t additive) {
    constexpr native_function_id ID = native_function_id::scene_request_load_asset;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (scene == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "scene");
    }
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    const assets::asset_id asset = marshal::to_uuid(*scene);
    if (asset.is_null()) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null scene uuid");
    }
    const scene::load_request_id request =
      scenes()->request_load(asset, additive != 0 ? scene::load_mode::ADDITIVE : scene::load_mode::REPLACE);
    return request.is_valid() ? 0 : fail_entry(ID, bindings_error::INTERNAL, "request refused");
}

int32_t conjure::bindings::entries::scene_request_tracked(
  const char *path,
  int32_t length,
  const conjure_uuid *scene,
  int32_t additive,
  uint32_t *request
) {
    constexpr native_function_id ID = native_function_id::scene_request_tracked;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (request == nullptr || (scene != nullptr && (path != nullptr || length != 0))) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "expected one scene and a request output");
    }
    *request = 0;
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    assets::asset_id asset = {};
    std::string label = {};
    if (scene == nullptr) {
        int32_t status = 0;
        const auto resolved = resolve_path(ID, path, length, status);
        if (!resolved) {
            return status;
        }
        asset = *resolved;
        if (length > 0) {
            label.assign(path, static_cast<usize>(length));
        }
    } else {
        asset = marshal::to_uuid(*scene);
        if (asset.is_null()) {
            return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "empty scene reference");
        }
        if (active_context().assetDatabase != nullptr) {
            label = active_context().assetDatabase->asset_path_of(asset).value_or("");
        }
    }
    const auto mode = additive != 0 ? scene::load_mode::ADDITIVE : scene::load_mode::REPLACE;
    *request = scenes()->request_tracked_load(asset, mode, label).value;
    return 0;
}

int32_t conjure::bindings::entries::scene_load_result(
  uint32_t request,
  int32_t *done,
  char *utf8,
  int32_t capacity
) {
    constexpr native_function_id ID = native_function_id::scene_load_result;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (request == 0 || done == nullptr || capacity < 0 || (capacity > 0 && utf8 == nullptr)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "invalid request or result buffer");
    }
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    const scene::load_request_id id{request};
    const auto answer = scenes()->load_result(id);
    *done = answer.has_value() ? 1 : 0;
    if (!answer) {
        return 0;
    }
    // The log and failure event retain the detailed diagnostic. Scripts can show this text to a player.
    const int32_t needed =
      answer->has_value() ? 0 : marshal::write_utf8(scenes()->load_error_text(id), utf8, capacity);
    if (needed <= capacity) {
        scenes()->forget_load_result(id);
    }
    return needed;
}

int32_t conjure::bindings::entries::scene_request_unload(const char *utf8Path, int32_t length) {
    constexpr native_function_id ID = native_function_id::scene_request_unload;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    const std::optional<assets::asset_id> asset = resolve_path(ID, utf8Path, length, status);
    if (!asset.has_value()) {
        return status;
    }
    const std::optional<scene::scene_id> loaded = scenes()->find_loaded(*asset);
    if (!loaded.has_value()) {
        // A scene that is not loaded has nothing to unload: a no-op, not an error.
        return 0;
    }
    scenes()->request_unload(*loaded);
    return 0;
}

int32_t conjure::bindings::entries::scene_is_loaded(const char *utf8Path, int32_t length) {
    constexpr native_function_id ID = native_function_id::scene_is_loaded;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const core::result<std::string_view> text = marshal::read_utf8(utf8Path, length);
    if (!text.has_value()) {
        return fail_entry(ID, text.get_error());
    }
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    const std::optional<assets::asset_id> asset = scenes()->assets().find(*text);
    if (!asset.has_value()) {
        return 0;
    }
    return scenes()->find_loaded(*asset).has_value() ? 1 : 0;
}

int32_t conjure::bindings::entries::scene_is_load_pending(const char *utf8Path, int32_t length) {
    constexpr native_function_id ID = native_function_id::scene_is_load_pending;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const core::result<std::string_view> text = marshal::read_utf8(utf8Path, length);
    if (!text.has_value()) {
        return fail_entry(ID, text.get_error());
    }
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    const std::optional<assets::asset_id> asset = scenes()->assets().find(*text);
    if (!asset.has_value()) {
        return 0;
    }
    return scenes()->is_load_pending(*asset) ? 1 : 0;
}

int32_t conjure::bindings::entries::scene_active_path(char *utf8, int32_t capacity) {
    constexpr native_function_id ID = native_function_id::scene_active_path;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    const std::vector<scene::loaded_scene_info> loaded = scenes()->loaded_scenes();
    if (loaded.empty()) {
        return 0;
    }
    // The oldest loaded record supplies the active path. REPLACE retires the old records even when
    // some roots survive. Additive loads append records, so unloading the first hands off to the next.
    return marshal::write_utf8(path_of(loaded.front()), utf8, capacity);
}

int32_t conjure::bindings::entries::scene_loaded_count(void) {
    constexpr native_function_id ID = native_function_id::scene_loaded_count;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    return static_cast<int32_t>(scenes()->loaded_scenes().size());
}

int32_t conjure::bindings::entries::scene_loaded_path(int32_t index, char *utf8, int32_t capacity) {
    constexpr native_function_id ID = native_function_id::scene_loaded_path;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    const std::vector<scene::loaded_scene_info> loaded = scenes()->loaded_scenes();
    if (index < 0 || static_cast<usize>(index) >= loaded.size()) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "index");
    }
    return marshal::write_utf8(path_of(loaded[static_cast<usize>(index)]), utf8, capacity);
}

int32_t conjure::bindings::entries::scene_entity_count(void) {
    constexpr native_function_id ID = native_function_id::scene_entity_count;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (active_world() == nullptr) {
        return unavailable(ID, "world");
    }
    return static_cast<int32_t>(active_world()->stats().aliveEntities);
}

uint64_t conjure::bindings::entries::scene_structure_version(void) {
    constexpr native_function_id ID = native_function_id::scene_structure_version;
    CONJURE_BINDINGS_GUARD_ENTITY(ID);
    if (active_scene() == nullptr) {
        static_cast<void>(unavailable(ID, "scene"));
        return 0;
    }
    return active_scene()->structure_version();
}

int32_t conjure::bindings::entries::scene_roots(uint64_t *out, int32_t capacity) {
    constexpr native_function_id ID = native_function_id::scene_roots;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    if (active_scene() == nullptr) {
        return unavailable(ID, "scene");
    }
    std::vector<ecs::entity> &roots = scratch_entities();
    for (const scene::root_entry &root : active_scene()->roots()) {
        roots.push_back(root.entity);
    }
    return marshal::write_entities(roots, out, capacity);
}

int32_t conjure::bindings::entries::scene_keep(uint64_t root, int32_t keep) {
    constexpr native_function_id ID = native_function_id::scene_keep;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (scenes() == nullptr) {
        return unavailable(ID, "scene manager");
    }
    int32_t status = 0;
    const ecs::entity target = resolve_alive(ID, root, status);
    if (target.is_null()) {
        return status;
    }
    if (!scenes()->keep(target, keep != 0)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT,
          "Keep needs a live scene root and cannot start during a scene change or shutdown");
    }
    return 0;
}
