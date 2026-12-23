#include "prefab_reload_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/engine_context.h"

#include <array>
#include <atomic>
#include <utility>

using namespace conjure;

namespace {
    struct prefab_label {
        std::string text = {};
    };
}

CONJURE_REFLECT_STRUCT(prefab_label, "test.prefab_label", CONJURE_FIELD(text));
CONJURE_COMPONENT(prefab_label, "test.prefab_label");

namespace editor_test {

    reload_prefab::reload_prefab(headless_editor &editor) :
        mManager(CONJURE_REQUIRE_NOT_NULL(editor.context().assets())),
        mCache(CONJURE_REQUIRE_NOT_NULL(CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).cache())) {
        auto &registry = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().components);
        const auto label = registry.register_described(ecs::describe_component<prefab_label>());
        CONJURE_REQUIRE_OK(label);
        mLabel = label.value().value;
        root = editor.create_entity("Cell");
        const auto guid = core::uuid::parse(root);
        REQUIRE(guid.has_value());
        auto &scene = editor.scene();
        CONJURE_REQUIRE_OK(scene.world().add<prefab_label>(scene.find_guid(*guid), {"from the prefab"}));
        const auto created = editor.ok(
          "prefab.create",
          core::json::object({{"entity", root}, {"path", "prefabs/cell"}})
        );
        const auto parsed = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(parsed.has_value());
        id = *parsed;
        mHandle = mManager.make_handle(id);
        REQUIRE(mHandle.state() == assets::asset_state::LOADED);
    }

    void reload_prefab::begin_rebuild() {
        mManager.flush();
        mVersion = mHandle.version();
        const std::array<u16, 1> ids = {mLabel};
        REQUIRE(mManager.release_component_values(ids, assets::component_release_reason::MODULE_CHANGE) == 1);
        REQUIRE(mHandle.state() == assets::asset_state::RELOADING);
        REQUIRE(mHandle.slot()->componentValuesStripped.load(std::memory_order_acquire));
    }

    void reload_prefab::strip() {
        mManager.flush();
        auto blob = mCache.read(id);
        CONJURE_REQUIRE_OK(blob);
        mOriginal = std::move(blob).value();
        CONJURE_REQUIRE_OK(mCache.remove(id));
        begin_rebuild();
    }

    void reload_prefab::fail_read() {
        mManager.flush();
        REQUIRE(mManager.last_error(id) != nullptr);
        REQUIRE(mHandle.state() == assets::asset_state::LOADED);
        REQUIRE(mHandle.version() == mVersion);
        REQUIRE(mHandle.slot()->componentValuesStripped.load(std::memory_order_acquire));
    }

    void reload_prefab::repair() {
        CONJURE_REQUIRE_OK(mCache.write(mOriginal));
        mManager.reload(id);
        finish_rebuild();
    }

    void reload_prefab::finish_rebuild() {
        mManager.flush();
        REQUIRE(mHandle.state() == assets::asset_state::LOADED);
        REQUIRE(mHandle.version() == mVersion + 1);
        REQUIRE_FALSE(mHandle.slot()->componentValuesStripped.load(std::memory_order_acquire));
    }
}
