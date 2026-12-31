#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_source.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"

#include <array>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Scripts survive the scene module's round trips without the scene knowing scripting exists (R29):
// script_component registers its own copy / destruct hooks and serializer, so a scene file, a prefab
// instantiation, a subtree duplicate and a play / stop snapshot all carry the script set. The managed
// side is the null host; the scene is driven through scene_manager and scene_serializer directly.

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view TARGETING_CLASS = "Game.Targeting";
    constexpr std::string_view PLAYER_CLASS = "Game.Player";
    constexpr std::string_view FIELDS_JSON = "{\"hp\": 4, \"speed\": 1.5}";

    [[nodiscard]] u64 hash_of(std::string_view name) noexcept {
        return core::hash::fnv1a64(name);
    }

    [[nodiscard]] scripting::script_field_info make_field(
      std::string_view name,
      scripting::script_field_kind kind,
      std::string_view defaultJson
    ) {
        scripting::script_field_info field = {};
        field.name = std::string(name);
        field.hash = hash_of(name);
        field.kind = kind;
        const core::result<core::json::document> parsed = core::json::document::parse(defaultJson);
        REQUIRE(parsed.has_value());
        field.defaultValue = parsed.value();
        return field;
    }

    [[nodiscard]] scripting::script_class_info player_class() {
        scripting::script_class_info info = {};
        info.fullName = std::string(PLAYER_CLASS);
        info.hash = hash_of(PLAYER_CLASS);
        info.callbackMask = scripting::callback_bit(scripting::script_callback::UPDATE);
        info.fields.push_back(make_field("hp", scripting::script_field_kind::INT32, "1"));
        info.fields.push_back(make_field("speed", scripting::script_field_kind::FLOAT, "0.5"));
        info.sort_fields();
        return info;
    }

    [[nodiscard]] scripting::script_class_info targeting_class() {
        scripting::script_class_info info = {};
        info.fullName = std::string(TARGETING_CLASS);
        info.hash = hash_of(TARGETING_CLASS);
        info.fields.push_back(make_field("target", scripting::script_field_kind::ENTITY, "0"));
        auto list = make_field("targets", scripting::script_field_kind::LIST, "[]");
        list.elementKind = scripting::script_field_kind::ENTITY;
        info.fields.push_back(std::move(list));
        info.fields.push_back(make_field("speed", scripting::script_field_kind::FLOAT, "0.5"));
        info.sort_fields();
        return info;
    }

    [[nodiscard]] core::json::document script_row(std::string_view name, const core::json::document &fields) {
        return core::json::object({{"class", name}, {"hash", hash_of(name)}, {"fields", fields}});
    }

    [[nodiscard]] core::json::document script_part(const core::json::document &entry) {
        const auto component = core::json::object({{"scripts", core::json::array({entry})}});
        return core::json::object({{scripting::SCRIPT_COMPONENT_NAME, component}});
    }

    /// <summary>
    /// Registry with the scene components and script_component, a world, an asset manager over a memory
    /// source, a scene_manager and, declared last so it detaches first, a script_runtime over the null
    /// host with Game.Player or the supplied script class loaded.
    /// </summary>
    class scripting_scene_fixture {
        public:
            ecs::component_registry registry = {};
            ecs::world world;                                   // no default: built on the registry
            core::jobs::job_system assetJobs = {};              // never started: loads run inline
            assets::asset_manager assets;                       // no default: built from a desc
            scene::scene_manager manager;                       // no default: bound to world and assets
            scripting::script_runtime runtime;                  // no default: built on the host

        public:
            scripting_scene_fixture() : scripting_scene_fixture(player_class()) {}

            explicit scripting_scene_fixture(scripting::script_class_info scriptClass) :
                world((register_types(registry), registry)),
                assets(make_asset_desc()),
                manager(world, assets),
                runtime(scripting::create_script_host(scripting::script_backend::NULL_HOST)) {
                runtime.attach_registry(&registry);
                runtime.attach_world(&world);
                scripting::script_runtime_config config = {};
                config.host.backend = scripting::script_backend::NULL_HOST;
                CONJURE_REQUIRE_OK(runtime.initialise(config));
                REQUIRE(runtime.status() == scripting::script_host_status::READY);
                null_host().add_fake_class(std::move(scriptClass));
                CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
            }

            ~scripting_scene_fixture() {
                CONJURE_CHECK_OK(manager.active().validate());
                CONJURE_CHECK_OK(world.validate());
                runtime.destroy_all(false);
                runtime.attach_world(nullptr);
            }

            scripting_scene_fixture(const scripting_scene_fixture &) = delete;
            scripting_scene_fixture &operator=(const scripting_scene_fixture &) = delete;

        public:
            [[nodiscard]] scene::scene &active() noexcept {
                return manager.active();
            }

            [[nodiscard]] scripting::null_script_host &null_host() noexcept {
                return static_cast<scripting::null_script_host &>(runtime.host());
            }

            /// <summary>
            /// A scene entity named 'name' carrying one Game.Player script with FIELDS_JSON.
            /// </summary>
            [[nodiscard]] ecs::entity create_scripted(std::string_view name, ecs::entity parent = ecs::NULL_ENTITY) {
                const core::result<ecs::entity> created = active().create_entity(core::string_id(name), parent);
                REQUIRE(created.has_value());
                const core::result<core::json::document> fields = core::json::document::parse(FIELDS_JSON);
                REQUIRE(fields.has_value());
                const scripting::script_entry_id id =
                  runtime.add_script(created.value(), hash_of(PLAYER_CLASS), fields.value().root());
                REQUIRE(id.is_valid());
                return created.value();
            }

            /// <summary>
            /// Checks that the entity carries exactly the Game.Player script with FIELDS_JSON and returns its
            /// set handle.
            /// </summary>
            [[nodiscard]] u32 require_player_script(ecs::entity entity) {
                const std::vector<scripting::script_entry_id> scripts = runtime.scripts_of(entity);
                REQUIRE(scripts.size() == 1);
                const scripting::script_entry *entry = runtime.entry(scripts[0]);
                REQUIRE(entry != nullptr);
                CHECK(entry->classHash == hash_of(PLAYER_CLASS));
                CHECK(entry->fields.root()["hp"].as_i64() == 4);
                CHECK(entry->fields.root()["speed"].as_f64() == doctest::Approx(1.5));
                CHECK_FALSE(entry->has_flag(scripting::script_entry_flags::CLASS_MISSING));
                return scripts[0].setHandle;
            }

        private:
            static void register_types(ecs::component_registry &target) {
                CONJURE_REQUIRE_OK(scene::register_components(target));
                CONJURE_REQUIRE_OK(scripting::register_script_component(target));
            }

            [[nodiscard]] assets::asset_manager_desc make_asset_desc() {
                assets::asset_manager_desc desc = {};
                desc.jobs = &assetJobs;
                desc.source = std::make_unique<assets::memory_asset_source>();
                return desc;
            }
    };

    [[nodiscard]] std::string save_text(const scene::scene &source) {
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(source, out));
        return out.finish();
    }
}

TEST_SUITE("integration/scripting_scene") {

    TEST_CASE("scripting_scene - prefab entries fill known class defaults without changing the stored fields") {
        scripting_scene_fixture fixture = {};
        const auto id = fixture.registry.id_of<scripting::script_component>();
        const auto *hook = fixture.registry.info(id).serializer.keyedList;
        REQUIRE(hook != nullptr);
        REQUIRE(hook->fillDefaults != nullptr);
        CHECK(hook->listMember == "scripts");
        CHECK(hook->keyMember == "hash");
        CHECK(hook->fieldsMember == "fields");
        CHECK(hook->enabledMember == "enabled");
        CHECK(hook->entityFieldsMember == "entityFields");

        namespace json = core::json;
        auto entry = json::object({
          {"hash", hash_of(PLAYER_CLASS)}, {"enabled", false}, {"fields", json::object({{"hp", 9}, {"extra", 2}})}
        });
        json::document filled = {};
        REQUIRE(hook->fillDefaults(entry.root(), filled));
        CHECK(filled.root()["fields"] == json::object({{"hp", 9}, {"extra", 2}, {"speed", 0.5}}).root());
        CHECK_FALSE(filled.root()["enabled"].as_bool(true));
        CHECK_FALSE(entry.root()["fields"].contains("speed"));
        entry.set("hash", hash_of("Game.Unavailable"));
        const auto before = filled.to_string();
        CHECK_FALSE(hook->fillDefaults(entry.root(), filled));
        CHECK(filled.to_string() == before);
    }

    TEST_CASE("scripting_scene - prefab fields rewritten by Play keep following the class") {
        scripting_scene_fixture fixture = {};
        namespace json = core::json;
        const auto part = [](const json::document &fields) { return script_part(script_row(PLAYER_CLASS, fields)); };
        const auto inner = part(json::object({{"speed", 3}, {"hp", 4.0}}));
        const auto now = part(json::object({{"speed", 3.0}, {"hp", 4}}));
        const auto empty = json::document::object();
        const auto same = scene::diff_part(now.root(), inner.root(), empty.root(), {}, fixture.registry);
        CONJURE_REQUIRE_OK(same);
        CHECK(same->root().size() == 0);
        const auto precise = part(json::object({{"speed", 0.123456789}, {"hp", 4}}));
        const auto edit = part(json::object({{"speed", 0.12345679f}, {"hp", 6}}));
        const auto diff = scene::diff_part(edit.root(), precise.root(), empty.root(), {}, fixture.registry);
        CONJURE_REQUIRE_OK(diff);
        const auto row = diff->root()[scripting::SCRIPT_COMPONENT_NAME]["list"][0];
        CHECK(row["set"] == json::object({{"hp", 6}}).root());
    }

    TEST_CASE("scripting_scene - prefab entity fields come from the class even when empty") {
        scripting_scene_fixture fixture{targeting_class()};
        namespace json = core::json;
        const auto id = fixture.registry.id_of<scripting::script_component>();
        const auto *hook = fixture.registry.info(id).serializer.keyedList;
        REQUIRE(hook != nullptr);
        REQUIRE(hook->fillDefaults != nullptr);
        auto entry = script_row(TARGETING_CLASS, json::object({{"target", 0}, {"speed", 2}}));
        entry.set("entityFields", json::array({"speed"}));
        json::document filled = {};
        REQUIRE(hook->fillDefaults(entry.root(), filled));
        const auto names = filled.root()["entityFields"];
        REQUIRE(names.size() == 2);
        CHECK(names == json::array({"target", "targets"}).root());
        const auto previous = script_row(TARGETING_CLASS, json::object({
          {"target", ecs::entity::archive_local(2).to_u64()}, {"speed", 1}
        }));
        const scene::prefab_reference outside{scene::prefab_reference_kind::OUTSIDE, {}, ecs::entity{7, 1}};
        const std::array refs = {scene::numbered_reference{2, outside}};
        const auto empty = json::document::object();
        const auto diff = scene::diff_part(
          script_part(entry).root(), script_part(previous).root(), empty.root(), refs, fixture.registry
        );
        CONJURE_REQUIRE_OK(diff);
        const auto change = diff->root()[scripting::SCRIPT_COMPONENT_NAME]["list"][0];
        CHECK(change["set"] == entry.root()["fields"]);
        CHECK(change["entityFields"] == json::array({"target"}).root());
    }

    TEST_CASE("scripting_scene - an unavailable script distinguishes ordinary unsigned values from marked links") {
        scripting_scene_fixture fixture = {};
        namespace json = core::json;
        const auto part = [](u64 counter, u64 target) {
            auto row = script_row("Game.Absent", json::object({{"counter", counter}, {"target", target}}));
            row.set("entityFields", json::array({"target"}));
            return script_part(row);
        };
        const auto limit = std::numeric_limits<u64>::max();
        const auto inner = part(5, ecs::entity::archive_local(8).to_u64());
        const auto now = part(limit, 0);
        const auto empty = json::document::object();
        const auto diff = scene::diff_part(now.root(), inner.root(), empty.root(), {}, fixture.registry);
        CONJURE_REQUIRE_OK(diff);
        const auto row = diff->root()[scripting::SCRIPT_COMPONENT_NAME]["list"][0];
        CHECK(row["set"] == json::object({{"counter", limit}}).root());
        CHECK_FALSE(row.contains("entityFields"));
    }

    TEST_CASE("scripting_scene - a new script keeps a missing target when its speed changes") {
        scripting_scene_fixture fixture{targeting_class()};
        namespace json = core::json;
        const auto name = scripting::SCRIPT_COMPONENT_NAME;
        const auto target = ecs::entity::archive_local(7).to_u64();
        const auto row = script_row(TARGETING_CLASS, json::object({{"target", target}, {"speed", 1}}));
        const auto changes = json::array({json::object({{"add", row}})});
        const auto old = json::object({{name, json::object({{"list", changes}})}});
        const auto inner = json::object({{name, json::object({{"scripts", json::document::array()}})}});
        const auto now = script_part(script_row(TARGETING_CLASS, json::object({{"target", 0}, {"speed", 2}})));
        const scene::prefab_reference missing{scene::prefab_reference_kind::PART, {}, {}};
        const std::array refs = {scene::numbered_reference{7, missing, false}};
        const auto diff = scene::diff_part(now.root(), inner.root(), old.root(), refs, fixture.registry);
        CONJURE_REQUIRE_OK(diff);
        const auto added = diff->root()[name]["list"][0]["add"];
        CHECK(added["fields"] == json::object({{"target", target}, {"speed", 2}}).root());
        const auto applied = scene::apply_part(inner.root(), diff->root(), fixture.registry);
        CONJURE_REQUIRE_OK(applied);
        CHECK(applied->root()[name]["scripts"][0] == added);
    }

    TEST_CASE("scripting_scene - a whole added script component keeps its missing links when a sibling changes") {
        scripting_scene_fixture fixture{targeting_class()};
        namespace json = core::json;
        const auto name = scripting::SCRIPT_COMPONENT_NAME;
        const auto target = ecs::entity::archive_local(8).to_u64();
        const auto links = json::array({target, 0});
        const auto saved = json::object({{"targets", links}, {"speed", 1}});
        const auto original = script_part(script_row(TARGETING_CLASS, saved));
        const auto old = json::object({{name, json::object({{"add", original.root()[name]}})}});
        const auto fields = json::object({{"targets", json::array({0, 0})}, {"speed", 2}});
        const auto now = script_part(script_row(TARGETING_CLASS, fields));
        const scene::prefab_reference missing{scene::prefab_reference_kind::PART, {}, {}};
        const std::array refs = {scene::numbered_reference{8, missing, false}};
        const auto inner = json::document::object();
        const auto diff = scene::diff_part(now.root(), inner.root(), old.root(), refs, fixture.registry);
        CONJURE_REQUIRE_OK(diff);
        const auto added = diff->root()[name]["add"]["scripts"][0];
        CHECK(added["fields"] == json::object({{"targets", links}, {"speed", 2}}).root());
        const auto next = scene::diff_part(now.root(), inner.root(), diff->root(), refs, fixture.registry);
        CONJURE_REQUIRE_OK(next);
        CHECK(next->to_string() == diff->to_string());
    }

    TEST_CASE("scripting_scene - prefab changes target the second real script and leave default values free") {
        scripting_scene_fixture fixture = {};
        namespace json = core::json;
        const auto player = [](const json::document &fields) {
            return json::object({{"class", PLAYER_CLASS}, {"hash", hash_of(PLAYER_CLASS)}, {"fields", fields}});
        };
        const auto part = [&](const json::document &second) {
            const auto first = player(json::object({{"hp", 6}}));
            const auto entries = json::array({first, player(second)});
            return json::object({{scripting::SCRIPT_COMPONENT_NAME, json::object({{"scripts", entries}})}});
        };
        const auto inner = part(json::object({{"hp", 7}}));
        const auto now = part(json::object({{"speed", 0.5}}));
        const auto old = json::document::object();
        const auto diff = scene::diff_part(now.root(), inner.root(), old.root(), {}, fixture.registry);
        CONJURE_REQUIRE_OK(diff);
        const auto list = diff->root()[scripting::SCRIPT_COMPONENT_NAME]["list"];
        REQUIRE(list.size() == 1);
        CHECK(list[0]["hash"].as_u64() == hash_of(PLAYER_CLASS));
        CHECK(list[0]["nth"].as_u64() == 1);
        CHECK(list[0]["clear"] == json::array({"hp"}).root());
        CHECK_FALSE(list[0].contains("set"));
        const auto applied = scene::apply_part(inner.root(), diff->root(), fixture.registry);
        CONJURE_REQUIRE_OK(applied);
        CHECK(applied->root() == part(json::document::object()).root());
        const auto filled = part(json::object({{"hp", 1}, {"speed", 0.5}}));
        const auto again = scene::diff_part(filled.root(), inner.root(), diff->root(), {}, fixture.registry);
        CONJURE_REQUIRE_OK(again);
        CHECK(again->to_string() == diff->to_string());
    }

    TEST_CASE("scripting_scene - scripts survive scene save and load through the script_component serializer") {
        log_capture logs = {};
        scripting_scene_fixture fixture = {};
        const ecs::entity player = fixture.create_scripted("player");
        const ecs::entity sidekick = fixture.create_scripted("sidekick", player);
        CONJURE_REQUIRE_OK(fixture.active().set_local_transform(sidekick, scene::local_transform{}));
        const u32 originalHandle = fixture.require_player_script(player);
        CHECK(fixture.runtime.store().size() == 2);

        // The file carries the script set as JSON, not the store handle.
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(fixture.active(), fs, "scenes/main.scene.json"));
        const std::string text = fs.read_text_file("scenes/main.scene.json").value();
        const std::string_view expected =
          "\"conjure.scripting.script_component\":{\"scripts\":[{\"class\":\"Game.Player\"";
        CHECK(text.find(expected) != std::string::npos);
        CHECK(text.find("\"hp\":4") != std::string::npos);
        CHECK(text.find("setHandle") == std::string::npos);

        // Unloading frees the sets through ops.destruct; loading the file re-creates them through readJson.
        fixture.manager.unload_all();
        CHECK(fixture.world.entity_count() == 0);
        CHECK(fixture.runtime.store().size() == 0);
        CHECK(fixture.runtime.store().find(originalHandle) == nullptr);

        const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, "scenes/main.scene.json");
        CONJURE_REQUIRE_OK(loaded);
        CHECK(fixture.world.entity_count() == 2);
        CHECK(fixture.runtime.store().size() == 2);
        const ecs::entity loadedPlayer = fixture.active().find_path("player");
        const ecs::entity loadedSidekick = fixture.active().find_path("player/sidekick");
        REQUIRE_FALSE(loadedPlayer.is_null());
        REQUIRE_FALSE(loadedSidekick.is_null());
        const u32 playerHandle = fixture.require_player_script(loadedPlayer);
        const u32 sidekickHandle = fixture.require_player_script(loadedSidekick);
        CHECK(playerHandle != sidekickHandle);
        const scripting::script_set *set = fixture.runtime.store().find(playerHandle);
        REQUIRE(set != nullptr);
        CHECK(set->owner == loadedPlayer);

        // Save -> load -> save is byte-identical with scripts in the file.
        CHECK(save_text(fixture.active()) == text);

        // In PLAY mode the loaded entries get managed instances (one per script) at the next flush.
        fixture.runtime.set_mode(scripting::script_mode::PLAY);
        fixture.runtime.flush_pending();
        CHECK(fixture.null_host().live_slot_count() == 2);
        CHECK(fixture.runtime.stats().liveInstances == 2);
        CHECK(fixture.runtime.entry(fixture.runtime.scripts_of(loadedPlayer)[0])->is_live());
        fixture.runtime.set_mode(scripting::script_mode::EDIT);
        CHECK(fixture.null_host().live_slot_count() == 0);
    }

    TEST_CASE("scripting_scene - prefab instantiation, duplication and snapshots deep-copy the script set") {
        log_capture logs = {};
        scripting_scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity player = fixture.create_scripted("player");
        const ecs::entity weapon = fixture.create_scripted("weapon", player);
        const u32 playerHandle = fixture.require_player_script(player);
        const u32 weaponHandle = fixture.require_player_script(weapon);
        CHECK(weaponHandle != playerHandle);

        // A prefab document of the subtree carries both script sets as JSON.
        const core::result<scene::prefab_document> document = scene::prefab::build_document(target, player, "player");
        CONJURE_REQUIRE_OK(document);
        REQUIRE(document.value().archive != nullptr);
        CHECK(document.value().archive->entity_count() == 2);
        scene::prefab_asset asset = {};
        asset.archive = document.value().archive;
        asset.name = document.value().name;
        asset.id = assets::asset_id(0x5C41u, 7);

        // Instantiating produces fresh sets with the same class and fields, never aliasing the source.
        const core::result<ecs::entity> instance = scene::prefab::instantiate(target, asset);
        CONJURE_REQUIRE_OK(instance);
        const ecs::entity root = instance.value();
        CHECK(fixture.world.has<scene::prefab_instance>(root));
        REQUIRE(target.tree().children_of(root).size() == 1);
        const ecs::entity instanceChild = target.tree().children_of(root)[0];
        const u32 rootHandle = fixture.require_player_script(root);
        const u32 childHandle = fixture.require_player_script(instanceChild);
        CHECK(rootHandle != playerHandle);
        CHECK(childHandle != weaponHandle);
        CHECK(childHandle != rootHandle);
        CHECK(fixture.runtime.store().find(rootHandle)->owner == root);
        CHECK(fixture.runtime.store().find(childHandle)->owner == instanceChild);
        // Two live sets per subtree plus the two the prefab document's archive holds (ops.copy ran at
        // capture, so an archive never aliases a live set either).
        CHECK(fixture.runtime.store().size() == 6);

        // Changing the instance's script leaves the original alone.
        const std::vector<scripting::script_entry_id> rootScripts = fixture.runtime.scripts_of(root);
        const core::result<core::json::document> ninety = core::json::document::parse("90");
        REQUIRE(ninety.has_value());
        CONJURE_REQUIRE_OK(fixture.runtime.set_field(rootScripts[0], hash_of("hp"), ninety.value().root()));
        CHECK(fixture.runtime.entry(rootScripts[0])->fields.root()["hp"].as_i64() == 90);
        CHECK(fixture.runtime.entry(fixture.runtime.scripts_of(player)[0])->fields.root()["hp"].as_i64() == 4);

        // duplicate_subtree goes through ops.copy: another deep copy.
        const core::result<ecs::entity> duplicate = target.duplicate_subtree(player);
        CONJURE_REQUIRE_OK(duplicate);
        const u32 duplicateHandle = fixture.require_player_script(duplicate.value());
        CHECK(duplicateHandle != playerHandle);
        CHECK(fixture.runtime.store().size() == 8);     // the temporary archive of the copy is gone again

        // A snapshot restore (play / stop) rebuilds the sets from the captured JSON.
        const core::result<scene::scene_snapshot> snapshot = scene::capture(target);
        CONJURE_REQUIRE_OK(snapshot);
        const core::result<core::json::document> one = core::json::document::parse("1");
        REQUIRE(one.has_value());
        CONJURE_REQUIRE_OK(fixture.runtime.set_field(rootScripts[0], hash_of("hp"), one.value().root()));
        CHECK(fixture.runtime.store().size() == 14);    // six live, two in the prefab, six in the snapshot
        CONJURE_REQUIRE_OK(target.destroy_now(duplicate.value()));
        CHECK(fixture.runtime.store().size() == 12);
        CONJURE_REQUIRE_OK(scene::restore(target, snapshot.value()));
        CHECK(fixture.world.entity_count() == 6);
        CHECK(fixture.runtime.store().size() == 14);

        // Three roots are named "player" after the restore (the original, the prefab instance and the
        // duplicate), so a path lookup is ambiguous: the instance is the one root carrying
        // prefab_instance, and only its script holds the hp captured in the snapshot (90); the two
        // others still hold FIELDS_JSON.
        std::vector<ecs::entity> players = {};
        target.find_by_name(core::string_id("player"), players);
        REQUIRE(players.size() == 3);
        ecs::entity restoredRoot = ecs::NULL_ENTITY;
        for (const ecs::entity entity : players) {
            CAPTURE(entity.to_u64());
            const std::vector<scripting::script_entry_id> scripts = fixture.runtime.scripts_of(entity);
            REQUIRE(scripts.size() == 1);
            const scripting::script_set *restoredSet = fixture.runtime.store().find(scripts[0].setHandle);
            REQUIRE(restoredSet != nullptr);
            CHECK(restoredSet->owner == entity);
            if (fixture.world.has<scene::prefab_instance>(entity)) {
                CHECK(restoredRoot.is_null());
                restoredRoot = entity;
                CHECK(fixture.runtime.entry(scripts[0])->fields.root()["hp"].as_i64() == 90);
            } else {
                CHECK(fixture.runtime.entry(scripts[0])->fields.root()["hp"].as_i64() == 4);
            }
        }
        REQUIRE_FALSE(restoredRoot.is_null());
        CHECK(scene::prefab::instance_root_of(target, restoredRoot) == restoredRoot);
        REQUIRE(target.tree().children_of(restoredRoot).size() == 1);
        const ecs::entity restoredChild = target.tree().children_of(restoredRoot)[0];
        CHECK(scene::prefab::instance_root_of(target, restoredChild) == restoredRoot);
        const std::vector<scripting::script_entry_id> restoredRootScripts = fixture.runtime.scripts_of(restoredRoot);
        REQUIRE(restoredRootScripts.size() == 1);
        CHECK(fixture.require_player_script(restoredChild) != restoredRootScripts[0].setHandle);
        CHECK(scene::prefab::instance_root_of(target, player).is_null());
    }
}
