#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/panels/persist_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// persist_list.h (docs/design/04_editor.md D16, 3.13): the fifteen cases of section 10, then the gaps the design
// left open and their resolution (an entity pin without children, nested entity pins, references to entities
// created during play, an open transaction, the selection, the stop paths).

using namespace conjure;
using namespace conjure::editor;

namespace {

    // A reflected component with an entity field, registered at runtime: the scene components carry none a test can
    // set freely.
    const std::array<ecs::dynamic_field_desc, 2> FOLLOW_FIELDS = {
        ecs::dynamic_field_desc{core::string_id::intern("target"), core::reflect::type_id_of<ecs::entity>(), 0},
        ecs::dynamic_field_desc{core::string_id::intern("weight"), core::reflect::type_id_of<u32>(), 8},
    };

    void register_follow(editor_test::headless_editor &editor) {
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        ecs::dynamic_component_desc desc = {};
        desc.name = core::string_id::intern("test.follow");
        desc.fields = FOLLOW_FIELDS;
        desc.size = 12;
        desc.alignment = 4;
        CONJURE_REQUIRE_OK(components->register_dynamic(desc));
    }

    [[nodiscard]] core::json::document args(std::initializer_list<core::json::init_member> members) {
        return core::json::object(members);
    }

    [[nodiscard]] core::json::document position(f32 x, f32 y, f32 z) {
        return core::json::array({x, y, z});
    }

    void set_target(editor_test::headless_editor &editor, const std::string &guid, const std::string &target) {
        (void) editor.ok("component.set", args({{"entity", guid}, {"path", "test.follow.target"}, {"value", target}}));
    }

    void move(editor_test::headless_editor &editor, const std::string &guid, f32 x, f32 y, f32 z) {
        (void) editor.ok("entity.set_transform", args({{"entity", guid}, {"position", position(x, y, z)}}));
    }

    [[nodiscard]] core::json::document value_of(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view path
    ) {
        const core::json::document got = editor.ok("component.get", args({{"entity", guid}, {"path", path}}));
        return core::json::document::from_value(got.root()["value"]);
    }

    [[nodiscard]] core::json::document position_of(editor_test::headless_editor &editor, const std::string &guid) {
        return value_of(editor, guid, "transform.position");
    }

    [[nodiscard]] bool exists(editor_test::headless_editor &editor, const std::string &guid) {
        return editor.send("entity.get", args({{"entity", guid}})).ok;
    }

    [[nodiscard]] std::string parent_of(editor_test::headless_editor &editor, const std::string &guid) {
        const core::json::document got = editor.ok("entity.get", args({{"entity", guid}}));
        const core::json::value parent = got.root()["parent"];
        return parent.is_string() ? std::string(parent.as_string()) : std::string();
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// A script class with these fields, each defaulting to 0 (a list or vector field to its empty or zero form).
    /// </summary>
    [[nodiscard]] scripting::script_class_info script_class(
      std::string_view name,
      std::initializer_list<std::pair<std::string_view, scripting::script_field_kind>> fields
    ) {
        scripting::script_class_info type = {};
        type.fullName = std::string(name);
        type.hash = scripting::script_name_hash(name);
        for (const auto &[field, kind] : fields) {
            scripting::script_field_info info = {};
            info.name = std::string(field);
            info.hash = scripting::script_name_hash(field);
            info.kind = kind;
            info.defaultValue = core::json::document::parse("0").value();
            type.fields.push_back(std::move(info));
        }
        type.sort_fields();
        return type;
    }

    /// <summary>
    /// Makes these script classes, and only these, known to the runtime (the null host creates instances of any
    /// class the runtime knows), so play mode runs live instances of them.
    /// </summary>
    void register_script_classes(
      editor_test::headless_editor &editor,
      std::initializer_list<scripting::script_class_info> types
    ) {
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_class_registry &classes = runtime->classes_mutable();
        classes.begin_staging();
        for (const scripting::script_class_info &type : types) {
            CONJURE_REQUIRE_OK(classes.stage_class(type));
        }
        classes.commit_staging();
    }

    void register_script_class(
      editor_test::headless_editor &editor,
      std::string_view name,
      std::initializer_list<std::pair<std::string_view, scripting::script_field_kind>> fields
    ) {
        register_script_classes(editor, {script_class(name, fields)});
    }

    void register_script_class(
      editor_test::headless_editor &editor,
      std::string_view name,
      std::string_view field,
      scripting::script_field_kind kind
    ) {
        register_script_class(editor, name, {{field, kind}});
    }
#endif

    [[nodiscard]] core::json::document pin(editor_test::headless_editor &editor, core::json::document pinArgs) {
        return editor.ok("play.persist", std::move(pinArgs));
    }

    [[nodiscard]] std::string last_label(editor_test::headless_editor &editor) {
        const std::vector<const undo_entry *> entries = editor.context().undo().entries();
        return entries.empty() ? std::string() : entries.back()->label;
    }

    [[nodiscard]] ecs::entity entity_of(editor_test::headless_editor &editor, const std::string &guid) {
        return editor.scene().find_guid(core::uuid::parse(guid).value_or(core::uuid::null()));
    }

    [[nodiscard]] std::vector<std::string> event_names(const editor_test::headless_editor &editor) {
        std::vector<std::string> names = {};
        for (const protocol_event &event : editor.events()) {
            names.push_back(event.name);
        }
        return names;
    }

    [[nodiscard]] const protocol_event *find_event(const editor_test::headless_editor &editor, std::string_view name) {
        for (const protocol_event &event : editor.events()) {
            if (event.name == name) {
                return &event;
            }
        }
        return nullptr;
    }

    [[nodiscard]] usize count_events(const editor_test::headless_editor &editor, std::string_view name) {
        return static_cast<usize>(std::count_if(editor.events().begin(), editor.events().end(), [&name](
          const protocol_event &event
        ) {
            return event.name == name;
        }));
    }

    /// <summary>
    /// A layer index component.set refuses (32 or more), written past the editor: capture reads it like any value,
    /// and the apply's component.set of it fails.
    /// </summary>
    void write_raw_layer(editor_test::headless_editor &editor, const std::string &guid, u8 index) {
        scene::layer *layer = editor.scene().world().get<scene::layer>(entity_of(editor, guid));
        REQUIRE(layer != nullptr);
        layer->index = index;
    }

    /// <summary>
    /// The position the saved test scene file holds for the entity; null when the file does not name it.
    /// </summary>
    [[nodiscard]] core::json::document saved_position(editor_test::headless_editor &editor, const std::string &guid) {
        const std::string text = editor_test::read_text_file(editor_test::test_scene_file(editor));
        const core::result<core::json::document> saved = core::json::document::parse(text);
        REQUIRE(saved.has_value());
        const core::json::document own = editor_test::own_entities(saved.value().root());
        for (const core::json::value entity : own.root()) {
            const core::json::value components = entity["components"];
            if (components["conjure.scene.guid"]["value"].as_string() == guid) {
                return core::json::document::from_value(components["conjure.scene.local_transform"]["position"]);
            }
        }
        return core::json::document::from_value(core::json::value());
    }
}

TEST_SUITE("editor/persist_list") {

    /*-----------------------------------------------------------------------*/
    // The design's cases (04_editor.md section 10)

    TEST_CASE("regression - #439 reflected links follow a delete and an atomic rollback") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        const ecs::entity old = entity_of(editor, target);
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, target);
        SUBCASE("undo after slot reuse") {
            (void) editor.ok("entity.destroy", args({{"entity", target}}));
            // Reuse the place outside the history. The old handle must stay dead.
            const auto spare = editor.scene().create_entity(core::string_id::intern("Spare"));
            CONJURE_REQUIRE_OK(spare);
            REQUIRE(spare.value().index == old.index);
            (void) editor.ok("history.undo");
            REQUIRE(editor.scene().contains(spare.value()));
        }
        SUBCASE("rollback restores links too") {
            const auto destroy = [](const std::string &guid) {
                return args({{"cmd", "entity.destroy"}, {"args", args({{"entity", guid}})}});
            };
            const auto result = editor.send("editor.batch", args({
              {"commands", core::json::array({destroy(target), destroy(target)})},
            }));
            REQUIRE_FALSE(result.ok);
            REQUIRE(result.errorDetails.root()["failedIndex"].as_i64() == 1);
        }
        REQUIRE_FALSE(entity_of(editor, target).is_null());
        CHECK_FALSE(editor.scene().contains(old));
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == target);
    }

    TEST_CASE("regression - #439 separate deletes keep reflected links through rollback and repeated Undo") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, target);
        const auto oldHolder = entity_of(editor, holder);
        const auto oldTarget = entity_of(editor, target);
        const auto check = [&]() {
            REQUIRE_FALSE(entity_of(editor, holder).is_null());
            REQUIRE_FALSE(entity_of(editor, target).is_null());
            REQUIRE(entity_of(editor, holder) != oldHolder);
            REQUIRE(entity_of(editor, target) != oldTarget);
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == target);
        };
        const auto destroy = [](const std::string &guid) {
            return args({{"cmd", "entity.destroy"}, {"args", args({{"entity", guid}})}});
        };
        SUBCASE("the third command fails after both objects disappeared") {
            const auto result = editor.send("editor.batch", args({
              {"commands", core::json::array({destroy(target), destroy(holder), destroy(target)})},
            }));
            REQUIRE_FALSE(result.ok);
            REQUIRE(result.errorDetails.root()["failedIndex"].as_i64() == 2);
            check();
        }
        SUBCASE("the holder is a root in another bulk delete") {
            (void) editor.ok("entity.destroy", args({{"entity", target}}));
            (void) editor.ok("entity.destroy_many", args({{"entities", core::json::array({holder, other})}}));
            (void) editor.ok("history.undo");
            (void) editor.ok("history.undo");
            check();
            (void) editor.ok("history.redo");
            (void) editor.ok("history.redo");
            (void) editor.ok("history.undo");
            (void) editor.ok("history.undo");
            check();
        }
        SUBCASE("the holder leaves first while its target is alive") {
            (void) editor.ok("entity.destroy", args({{"entity", holder}}));
            (void) editor.ok("history.undo");
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == target);
        }
    }

    TEST_CASE("regression - #439 the holder leaves before its reflected target in separate deletes") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, target);
        const auto oldHolder = entity_of(editor, holder);
        const auto oldTarget = entity_of(editor, target);
        const auto check = [&]() {
            REQUIRE_FALSE(entity_of(editor, holder).is_null());
            REQUIRE_FALSE(entity_of(editor, target).is_null());
            REQUIRE(entity_of(editor, holder) != oldHolder);
            REQUIRE(entity_of(editor, target) != oldTarget);
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == target);
        };
        SUBCASE("atomic rollback restores the target first") {
            const auto destroy = [](const std::string &guid) {
                return args({{"cmd", "entity.destroy"}, {"args", args({{"entity", guid}})}});
            };
            const auto result = editor.send("editor.batch", args({
              {"commands", core::json::array({destroy(holder), destroy(target), destroy(target)})},
            }));
            REQUIRE_FALSE(result.ok);
            REQUIRE(result.errorDetails.root()["failedIndex"].as_i64() == 2);
            check();
        }
        SUBCASE("two history entries") {
            bool cycle = false;
            SUBCASE("the target has no links of its own") {
                const auto &world = editor.scene().world();
                const auto id = world.registry().find(core::string_id::intern("test.follow"));
                REQUIRE(id.is_valid());
                REQUIRE_FALSE(world.has_raw(oldTarget, id));
            }
            SUBCASE("a cycle needs both directions") {
                (void) editor.ok("component.add", args({{"entity", target}, {"type", "test.follow"}}));
                set_target(editor, target, holder);
                cycle = true;
            }
            (void) editor.ok("entity.destroy", args({{"entity", holder}}));
            (void) editor.ok("entity.destroy", args({{"entity", target}}));
            for (u32 pass = 0; pass < 3; ++pass) {
                if (pass != 0) {
                    (void) editor.ok("history.redo");
                    (void) editor.ok("history.redo");
                }
                REQUIRE(entity_of(editor, holder).is_null());
                REQUIRE(entity_of(editor, target).is_null());
                (void) editor.ok("history.undo");
                (void) editor.ok("history.undo");
                check();
                if (cycle) {
                    CHECK(value_of(editor, target, "test.follow.target").root().as_string() == holder);
                }
            }
        }
    }

    TEST_CASE("regression - #439 the delete budget charges each archived identity and the shared table") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        const auto charge = [&]() {
            (void) editor.ok("entity.destroy", args({{"entity", holder}}));
            auto step = *editor.context().undo().entries().back();
            REQUIRE(step.undo.size() == 1);
            REQUIRE(step.redo.size() == 1);
            REQUIRE(step.undo.front().links == step.redo.front().links);
            const usize with = undo_stack::size_of(step).memory;
            step.undo.front().links.reset();
            step.redo.front().links.reset();
            const usize without = undo_stack::size_of(step).memory;
            REQUIRE(with > without);
            return with - without;
        };
        const usize member = charge();
        (void) editor.ok("history.undo");
        set_target(editor, holder, target);
        CHECK(charge() == member);
        (void) editor.ok("history.undo");
        (void) editor.create_entity("Child", holder);
        CHECK(charge() > member);
        (void) editor.ok("history.undo");
        auto &history = editor.context().undo();
        usize steps = 0;
        for (const auto *entry : history.entries()) {
            steps += entry->byteSize;
        }
        CHECK(history.byte_size() > steps);
        history.clear();
        CHECK(history.byte_size() == 0);
    }

    TEST_CASE("regression - #439 putting back an oversized deletion repairs an earlier batch member") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Large");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, target);
        for (u32 index = 0; index < 64; ++index) {
            (void) editor.create_entity("Part", target);
        }
        const auto old = entity_of(editor, target);
        const auto remove = [](const std::string &guid) {
            return args({{"cmd", "entity.destroy"}, {"args", args({{"entity", guid}})}});
        };
        editor.context().undo().set_byte_budget(8 * KIB);
        const auto result = editor.send("editor.batch", args({
          {"commands", core::json::array({remove(holder), remove(target)})},
        }));
        REQUIRE(result.errorCode == protocol_error_code::UNDO_TOO_LARGE);
        REQUIRE(result.errorDetails.root()["failedIndex"].as_i64() == 1);
        REQUIRE(entity_of(editor, target) != old);
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == target);
    }

    TEST_CASE("regression - #439 another scene starts with no former ids") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Old");
        const auto old = entity_of(editor, guid);
        (void) editor.ok("scene.save_as", args({{"path", "assets://scenes/old.scene.json"}}));
        const auto replace = [&]() {
            (void) editor.ok("entity.destroy", args({{"entity", guid}}));
            (void) editor.ok("history.undo");
            REQUIRE(entity_of(editor, guid) != old);
            REQUIRE(editor.context().undo().byte_size() > 0);
        };
        replace();
        (void) editor.ok("scene.open", args({{"path", "assets://scenes/old.scene.json"}, {"discard", true}}));
        CHECK(editor.context().undo().byte_size() == 0);
        replace();
        (void) editor.ok("scene.new", args({{"name", "Next"}, {"discard", true}}));
        CHECK(editor.context().undo().byte_size() == 0);
    }

    TEST_CASE("regression - #439 rows that nobody needs go again before a step does") {
        editor_test::headless_editor editor = {};
        auto &history = editor.context().undo();
        const auto parent = editor.create_entity("Parent");
        for (u32 index = 0; index < 40; ++index) {
            (void) editor.create_entity("Part", parent);
        }
        history.clear();
        (void) editor.ok("entity.destroy", args({{"entity", parent}}));
        (void) editor.ok("history.undo");
        const auto trim = [&]() {
            const usize before = history.byte_size();
            history.set_byte_budget(before - 1);
            REQUIRE(history.size() == 1);
            REQUIRE(history.byte_size() < before);
        };
        SUBCASE("after a second Play") {
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            trim();
            history.set_byte_budget(history.byte_size());
            REQUIRE(history.size() == 1);
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            CHECK(history.size() == 1);
            CHECK(history.byte_size() <= history.byte_budget());
        }
        SUBCASE("after the step that named them went") {
            (void) editor.ok("history.redo");
            trim();
            history.set_byte_budget(64 * KIB * KIB);
            for (const char *name : {"One", "Two", "Three"}) {
                (void) editor.create_entity(name);
            }
            const auto entries = history.entries();
            REQUIRE(entries.size() == 4);
            usize rest = 0;
            for (usize index = 1; index < entries.size(); ++index) {
                rest += entries[index]->byteSize;
            }
            const usize table = history.byte_size() - rest - entries.front()->byteSize;
            history.set_byte_budget(rest + table / 2);
            CHECK(history.size() == 3);
        }
    }

    TEST_CASE("regression - #439 a limit lowered during Play takes its steps at Stop") {
        editor_test::headless_editor editor = {};
        auto &history = editor.context().undo();
        std::vector<std::string> guids = {};
        for (const char *name : {"One", "Two", "Three"}) {
            guids.push_back(editor.create_entity(name));
        }
        history.clear();
        for (const std::string &guid : guids) {
            (void) editor.ok("entity.destroy", args({{"entity", guid}}));
        }
        (void) editor.ok("play.start");
        const usize budget = history.byte_size() / 2;
        history.set_byte_budget(budget);
        CHECK(history.size() == 3);
        (void) editor.ok("play.stop");
        CHECK(history.size() > 0);
        CHECK(history.size() < 3);
        CHECK(history.byte_size() <= budget);
    }

    TEST_CASE("regression - #439 one lower limit drops as few steps as lowering it bit by bit") {
        // Each step deletes a parent of another size, so its identities weigh differently in the shared table.
        static constexpr u32 STEPS = 9;
        const auto build = [](editor_test::headless_editor &editor) {
            std::vector<std::string> parents = {};
            for (u32 index = 0; index < STEPS; ++index) {
                parents.push_back(editor.create_entity(std::format("Parent {}", index)));
                for (u32 child = 0; child < 1 + (index * 7) % 5; ++child) {
                    (void) editor.create_entity("Part", parents.back());
                }
            }
            editor.context().undo().clear();
            for (const std::string &parent : parents) {
                (void) editor.ok("entity.destroy", args({{"entity", parent}}));
            }
            REQUIRE(editor.context().undo().size() == STEPS);
        };
        std::array<usize, STEPS + 1> bytes = {};       // by the steps left
        {
            editor_test::headless_editor editor = {};
            build(editor);
            auto &history = editor.context().undo();
            for (u32 left = STEPS; left > 0; --left) {
                REQUIRE(history.size() == left);
                // Rows that no step names any more go before a step does, so the least these steps need is what is
                // left just before one of them goes.
                while (history.size() == left) {
                    bytes[left] = history.byte_size();
                    history.set_byte_budget(bytes[left] - 1);
                }
            }
            REQUIRE(history.size() == 0);
        }
        for (u32 left = STEPS; left > 0; --left) {
            CAPTURE(left);
            editor_test::headless_editor editor = {};
            build(editor);
            auto &history = editor.context().undo();
            history.set_byte_budget(bytes[left]);
            CHECK(history.size() == left);
            CHECK(history.byte_size() <= bytes[left]);
            (void) editor.ok("history.undo");
            CHECK(editor.scene().world().entity_count() > 0);
        }
    }

    TEST_CASE("regression - #439 a limit lowered during Play waits for Stop and keeps what fits") {
        editor_test::headless_editor editor = {};
        const auto part = editor.create_entity("Part");
        for (u32 index = 0; index < 40; ++index) {
            (void) editor.create_entity("Crate");
        }
        auto &history = editor.context().undo();
        history.clear();
        move(editor, part, 1.0f, 0.0f, 0.0f);
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
        (void) editor.ok("entity.rename", args({{"entity", part}, {"name", "Renamed"}}));
        REQUIRE(history.size() == 2);
        usize steps = 0;
        for (const auto *entry : history.entries()) {
            steps += entry->byteSize;
        }
        (void) editor.ok("play.start");
        // Play remembers every object of the scene, which no step here needs.
        REQUIRE(history.byte_size() > steps * 2);
        SUBCASE("memory") {
            history.set_byte_budget(steps * 2);
        }
        SUBCASE("memory and disk") {
            history.set_size_limit(steps * 2);
        }
        CHECK(history.size() == 2);
        (void) editor.ok("play.stop");
        CHECK(history.size() == 2);
        CHECK(history.byte_size() <= steps * 2);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, part).root()[0].as_f32() == doctest::Approx(0.0f));
    }

    TEST_CASE("regression - #439 one bulk Undo reconnects surviving and separately restored roots") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string holder = editor.create_entity("Holder");
        const std::string a = editor.create_entity("A");
        const std::string b = editor.create_entity("B");
        const std::string child = editor.create_entity("Child", b);
        for (const auto &guid : {holder, a, child}) {
            (void) editor.ok("component.add", args({{"entity", guid}, {"type", "test.follow"}}));
        }
        set_target(editor, holder, a);
        set_target(editor, a, child);
        set_target(editor, child, a);
        (void) editor.ok("entity.destroy_many", args({{"entities", core::json::array({b, a, child})}}));
        for (u32 pass = 0; pass < 2; ++pass) {
            if (pass != 0) {
                (void) editor.ok("history.redo");
            }
            REQUIRE(entity_of(editor, a).is_null());
            REQUIRE(entity_of(editor, child).is_null());
            (void) editor.ok("history.undo");
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == a);
            CHECK(value_of(editor, a, "test.follow.target").root().as_string() == child);
            CHECK(value_of(editor, child, "test.follow.target").root().as_string() == a);
        }
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("joint - unrelated edits keep a missing frame available for Undo") {
        editor_test::headless_editor editor = {};
        const auto frame = editor.create_entity("Frame");
        const auto door = editor.create_entity("Door");
        (void) editor.ok("component.add", args({
          {"entity", door}, {"type", "joint"}, {"value", args({{"other", frame}})},
        }));
        const auto old = entity_of(editor, frame);
        const auto &world = std::as_const(editor.scene().world());
        const auto check = [&](ecs::entity expected) {
            const auto &link = CONJURE_REQUIRE_NOT_NULL(world.get<physics::joint>(entity_of(editor, door)));
            CHECK(link.other == expected);
            CHECK_FALSE(link.toWorld);
        };
        (void) editor.ok("entity.destroy", args({{"entity", frame}}));
        REQUIRE_FALSE(world.is_alive(old));
        const auto edit = args({{"entity", door}, {"path", "joint.frequency"}, {"value", 4.0}});
        SUBCASE("frequency") {
            (void) editor.ok("component.set", edit);
        }
        SUBCASE("a sparse whole patch") {
            (void) editor.ok("component.set", args({
              {"entity", door}, {"path", "joint"}, {"value", args({{"frequency", 4.0}})},
            }));
        }
        SUBCASE("a batch") {
            (void) editor.ok("component.set_many", args({{"sets", core::json::array({edit})}}));
        }
        SUBCASE("an explicit clear stays cleared") {
            (void) editor.ok("component.set", args({
              {"entity", door}, {"path", "joint.other"}, {"value", nullptr},
            }));
            (void) editor.ok("history.undo");
            (void) editor.ok("history.undo");
            check(ecs::NULL_ENTITY);
            return;
        }
        check(old);
        (void) editor.ok("history.undo");
        check(old);
        (void) editor.ok("history.undo");
        const auto restored = entity_of(editor, frame);
        REQUIRE(world.is_alive(restored));
        REQUIRE(restored != old);
        check(restored);
    }

    TEST_CASE("joint - history restores the door's actual frame without changing the world setting") {
        editor_test::headless_editor editor = {};
        const auto frame = editor.create_entity("Frame");
        const auto door = editor.create_entity("Door");
        const auto &world = std::as_const(editor.scene().world());
        const auto check = [&](const std::string &holder, ecs::entity partner) {
            const auto &link = CONJURE_REQUIRE_NOT_NULL(world.get<physics::joint>(entity_of(editor, holder)));
            CHECK(link.other == partner);
            CHECK_FALSE(link.toWorld);
        };
        (void) editor.ok("component.add", args({
          {"entity", door}, {"type", "joint"}, {"value", args({{"other", frame}})},
        }));
        const auto first = entity_of(editor, frame);
        check(door, first);
        SUBCASE("the frame is rebuilt before the copy is redone") {
            const auto result = editor.ok("entity.duplicate", args({{"entity", door}}));
            const std::string copy(result.root()["guids"][0].as_string());
            const auto oldCopy = entity_of(editor, copy);
            check(copy, first);
            (void) editor.ok("entity.destroy", args({{"entity", frame}}));
            REQUIRE_FALSE(world.is_alive(first));
            (void) editor.ok("history.undo");
            const auto current = entity_of(editor, frame);
            REQUIRE(world.is_alive(current));
            REQUIRE(current != first);
            check(copy, current);
            (void) editor.ok("history.undo");
            REQUIRE_FALSE(exists(editor, copy));
            (void) editor.ok("history.redo");
            REQUIRE(entity_of(editor, copy) != oldCopy);
            check(copy, current);
            check(door, current);
        }
        SUBCASE("only the holder leaves") {
            const auto oldDoor = entity_of(editor, door);
            (void) editor.ok("entity.destroy", args({{"entity", door}}));
            (void) editor.ok("history.undo");
            REQUIRE(entity_of(editor, door) != oldDoor);
            check(door, first);
        }
        SUBCASE("a replacement serializer with the same name cannot claim the built-in exception") {
            auto &registry = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().components);
            const auto id = registry.find(core::string_id("conjure.physics.joint"));
            auto desc = ecs::describe_component<physics::joint>(ecs::component_flags::SWITCHABLE);
            desc.serializer = ecs::make_default_serializer<physics::joint>();
            desc.serializer.remapEntities = nullptr;
            CONJURE_REQUIRE_OK(registry.rebind_ops(id, desc));
            (void) editor.ok("entity.destroy", args({{"entity", door}}));
            (void) editor.ok("history.undo");
            check(door, ecs::NULL_ENTITY);
        }
        SUBCASE("a file cannot acquire the private link or a spurious override") {
            const auto prefab = editor.ok("prefab.create", args({{"entity", door}, {"path", "missing-frame"}}));
            const auto placed = editor.ok("prefab.instantiate", args({{"prefab", prefab.root()["uuid"]}}));
            const std::string copy(placed.root()["guids"][0].as_string());
            check(copy, ecs::NULL_ENTITY);
            const auto target = args({{"entity", copy}});
            (void) editor.ok("entity.destroy", target);
            (void) editor.ok("history.undo");
            check(copy, ecs::NULL_ENTITY);
            CHECK(editor.ok("prefab.revert", target).root()["overrides"].as_i64(-1) == 0);
            check(door, first);
        }
    }
#endif

    TEST_CASE("entity.duplicate - Redo keeps an outside link and remaps a local one in the same copy") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto target = editor.create_entity("Target");
        const auto holder = editor.create_entity("Holder", target);
        const auto child = editor.create_entity("Child", holder);
        for (const auto &guid : {holder, child}) {
            (void) editor.ok("component.add", args({{"entity", guid}, {"type", "test.follow"}}));
        }
        set_target(editor, holder, target);
        set_target(editor, child, holder);
        const auto result = editor.ok("entity.duplicate", args({{"entity", holder}}));
        const std::string copy(result.root()["guids"][0].as_string());
        const auto check = [&]() {
            CHECK(parent_of(editor, copy) == target);
            CHECK(value_of(editor, copy, "test.follow.target").root().as_string() == target);
            const auto children = editor.scene().tree().children_of(entity_of(editor, copy));
            REQUIRE(children.size() == 1);
            const auto guid = editor.scene().guid_of(children.front());
            REQUIRE(guid.has_value());
            CHECK(value_of(editor, guid->to_string(), "test.follow.target").root().as_string() == copy);
        };
        check();
        (void) editor.ok("history.undo");
        REQUIRE_FALSE(exists(editor, copy));
        (void) editor.ok("history.redo");
        check();
    }

    TEST_CASE("regression - #439 a link to a duplicate is redone after the duplicate") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string holder = editor.create_entity("Holder");
        const std::string original = editor.create_entity("Original");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, original);
        const auto result = editor.ok("entity.duplicate", args({{"entity", original}}));
        const std::string copy(result.root()["guids"][0].as_string());
        const ecs::entity first = entity_of(editor, copy);
        set_target(editor, holder, copy);
        (void) editor.ok("history.undo");
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == original);
        (void) editor.ok("history.undo");
        REQUIRE(entity_of(editor, copy).is_null());
        (void) editor.ok("history.redo");
        REQUIRE(entity_of(editor, copy) != first);
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == original);
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == copy);
    }

    TEST_CASE("regression - #439 a batch can remove the holder before reverting the target") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto root = editor.create_entity("Root");
        const auto child = editor.create_entity("Child", root);
        (void) editor.ok("prefab.create", args({{"entity", root}, {"path", "original"}}));
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, child);
        const auto original = entity_of(editor, child);
        const auto destroy = args({{"cmd", "entity.destroy"}, {"args", args({{"entity", holder}})}});
        const auto revert = args({{"cmd", "prefab.revert"}, {"args", args({{"entity", root}})}});
        const auto result = editor.send("editor.batch", args({
          {"commands", core::json::array({destroy, revert, destroy})},
        }));
        REQUIRE_FALSE(result.ok);
        REQUIRE(result.errorDetails.root()["failedIndex"].as_i64() == 2);
        // A part the prefab has is the entity it was through a Revert.
        REQUIRE_FALSE(entity_of(editor, child).is_null());
        REQUIRE(entity_of(editor, child) == original);
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == child);
    }

    TEST_CASE("regression - #439 a separately deleted holder follows each replay of a reverted root") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto root = editor.create_entity("Root");
        (void) editor.ok("prefab.create", args({{"entity", root}, {"path", "returning"}}));
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, root);
        auto prior = entity_of(editor, root);
        const auto check = [&]() {
            REQUIRE_FALSE(entity_of(editor, holder).is_null());
            REQUIRE_FALSE(entity_of(editor, root).is_null());
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == root);
        };
        for (u32 pass = 0; pass < 3; ++pass) {
            if (pass == 0) {
                (void) editor.ok("prefab.revert", args({{"entity", root}}));
            } else {
                (void) editor.ok("history.redo");
            }
            check();
            // The root is the entity it was through a Revert and each of its replays.
            const auto reverted = entity_of(editor, root);
            REQUIRE(reverted == prior);
            if (pass == 0) {
                (void) editor.ok("entity.destroy", args({{"entity", holder}}));
            } else {
                (void) editor.ok("history.redo");
            }
            REQUIRE(entity_of(editor, holder).is_null());
            (void) editor.ok("history.undo");
            REQUIRE(entity_of(editor, root) == reverted);
            check();
            (void) editor.ok("history.undo");
            check();
            prior = entity_of(editor, root);
            REQUIRE(prior == reverted);
        }
    }

    TEST_CASE("regression - #439 same-key Reverts keep each child identity and charge both pairs in one step") {
        editor_test::headless_editor editor = {};
        editor_test::parked_client client(editor);
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto root = editor.create_entity("Root");
        const auto child = editor.create_entity("Child", root);
        (void) editor.ok("prefab.create", args({{"entity", root}, {"path", "twice"}}));
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, child);
        const auto target = args({{"entity", root}});
        auto &history = editor.context().undo();
        const auto count = history.size();
        bool grouped = false;
        SUBCASE("a client's open transaction") {
            const auto begin = client.dispatch("editor.begin_transaction", args({{"label", "Revert twice"}}));
            REQUIRE(begin.has_value());
            REQUIRE(begin->ok);
            grouped = true;
        }
        SUBCASE("consecutive top-level requests") {
            REQUIRE_FALSE(history.has_transaction(client.client_id()));
        }
        // The child is the entity it was through each Revert and replay.
        auto latest = entity_of(editor, child);
        const auto checkChild = [&]() {
            const auto now = entity_of(editor, child);
            REQUIRE_FALSE(now.is_null());
            REQUIRE(now == latest);
            latest = now;
        };
        for (i64 pass = 0; pass < 2; ++pass) {
            // Each synchronous query also clears this client's previous parked reply.
            const auto query = client.dispatch("entity.get", target);
            REQUIRE(query.has_value());
            REQUIRE(query->ok);
            protocol_request request = {};
            request.id = make_id(800 + pass);
            request.command = "prefab.revert";
            request.args = target;
            request.clientId = client.client_id();
            request.coalesceKey = 42;
            const auto result = editor.context().dispatcher().dispatch(request);
            REQUIRE((result.has_value() ? result->ok : client.wait().ok));
            const auto info = editor.ok("entity.get", target);
            const std::string fresh(info.root()["children"][0].as_string());
            REQUIRE(fresh == child);
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == fresh);
            checkChild();
        }
        if (grouped) {
            const auto end = client.dispatch("editor.end_transaction");
            REQUIRE(end.has_value());
            REQUIRE(end->ok);
        }
        REQUIRE(history.size() == count + 1);
        const auto &recorded = *history.entries().back();
        CHECK(recorded.byteSize == undo_stack::size_of(recorded).memory);
        (void) editor.ok("history.undo");
        checkChild();
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == child);
        (void) editor.ok("history.redo");
        checkChild();
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == child);

        const auto &step = *history.entries().back();
        REQUIRE(step.undo.size() == 2);
        REQUIRE(step.redo.size() == 2);
        REQUIRE(step.undo[0].links != step.undo[1].links);
        REQUIRE(step.byteSize == undo_stack::size_of(step).memory);
        for (usize index = 0; index < 2; ++index) {
            REQUIRE(step.undo[index].links != nullptr);
            REQUIRE(step.undo[index].links == step.redo[index].links);
            auto less = step;
            less.undo[index].links.reset();
            less.redo[index].links.reset();
            CHECK(undo_stack::size_of(less).memory < step.byteSize);
        }
        undo_stack limited = {};
        limited.set_byte_budget(step.byteSize - 1);
        CHECK(limited.push(step) == undo_push::SPLIT);
    }

    TEST_CASE("regression - #439 a reflected link follows Revert and a refused Revert") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string holder = editor.create_entity("Holder");
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        (void) editor.ok("prefab.create", args({{"entity", root}, {"path", "pair"}}));
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, child);
        const auto target = args({{"entity", root}});
        SUBCASE("an atomic rollback of two Reverts reads the generation restored by the first inverse") {
            const auto revert = args({{"cmd", "prefab.revert"}, {"args", target}});
            const auto missing = args({
              {"cmd", "entity.destroy"}, {"args", args({{"entity", "Nobody/Here"}})},
            });
            const auto result = editor.send("editor.batch", args({
              {"commands", core::json::array({revert, revert, missing})},
            }));
            REQUIRE_FALSE(result.ok);
            REQUIRE(result.errorDetails.root()["failedIndex"].as_i64() == 2);
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == child);
        }
        SUBCASE("the history budget refuses the change") {
            editor.context().undo().set_byte_budget(1);
            REQUIRE(editor.fail("prefab.revert", target) == protocol_error_code::UNDO_TOO_LARGE);
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == child);
        }
        SUBCASE("the child is the entity it was on each Revert and replay") {
            auto previous = entity_of(editor, child);
            const auto checkChild = [&]() {
                const auto now = entity_of(editor, child);
                REQUIRE_FALSE(now.is_null());
                REQUIRE(now == previous);
                previous = now;
            };
            (void) editor.ok("prefab.revert", target);
            const auto info = editor.ok("entity.get", target);
            const std::string fresh(info.root()["children"][0].as_string());
            REQUIRE(fresh == child);
            checkChild();
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == fresh);
            (void) editor.ok("history.undo");
            checkChild();
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == child);
            (void) editor.ok("history.redo");
            checkChild();
            CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == fresh);
        }
    }

    TEST_CASE("persist_list - pinning needs the playing or paused state") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        CHECK(editor.fail("play.persist", args({{"entity", guid}})) == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.unpersist", args({{"all", true}})) == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.persisted") == protocol_error_code::WRONG_PLAY_STATE);
        // The list refuses as well, for callers that do not go through a command.
        persist_list list = {};
        persist_request request = {};
        request.entity = entity_of(editor, guid);
        CONJURE_CHECK_ERROR(list.pin(editor.context(), nullptr, request), protocol_error_code::WRONG_PLAY_STATE);
        CONJURE_CHECK_ERROR(
          editor.context().play().unpin(persist_unpin_request{}),
          protocol_error_code::WRONG_PLAY_STATE
        );
        CHECK(list.empty());

        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        CHECK(pin(editor, args({{"entity", guid}})).root()["added"].as_bool());
        (void) editor.ok("play.resume");
        CHECK(editor.ok("play.persisted").root()["entries"].size() == 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - component and entity pins keep either switch direction and the last origin") {
        for (const bool initial : {true, false}) {
            for (const bool byGame : {true, false}) {
                for (const bool whole : {true, false}) {
                    CAPTURE(initial);
                    CAPTURE(byGame);
                    CAPTURE(whole);
                    editor_test::headless_editor editor = {};
                    const auto guid = editor.create_entity("Pinned");
                    const auto free = editor.create_entity("Unpinned");
                    for (const auto &key : {guid, free}) {
                        (void) editor.ok("component.add", args({
                          {"entity", key}, {"type", "sprite"}, {"enabled", initial},
                        }));
                    }
                    const auto id = editor.context().components().find(core::string_id("conjure.renderer.sprite"));
                    const auto state = [&](const std::string &key) {
                        return editor.scene().world().is_component_enabled(entity_of(editor, key), id);
                    };
                    const auto depth = editor.context().undo().cursor();
                    (void) editor.ok("play.start");
                    auto place = args({{"entity", guid}});
                    if (!whole) {
                        place.set("component", "sprite");
                    }
                    (void) pin(editor, place);
                    for (const auto &key : {guid, free}) {
                        if (byGame) {
                            CONJURE_REQUIRE_OK(editor.scene().world().set_component_enabled(
                              entity_of(editor, key), id, !initial
                            ));
                        } else {
                            (void) editor.ok("component.set_enabled", args({
                              {"entity", key}, {"type", "sprite"}, {"enabled", !initial},
                            }));
                        }
                    }
                    const auto pins = editor.ok("play.persisted");
                    const auto item = pins.root()["entries"][0];
                    CHECK(item["changedBy"].as_string() == (byGame ? "game" : "client"));
                    if (!whole) {
                        CHECK(item["beforeEnabled"].as_bool(!initial) == initial);
                        CHECK(item["enabled"].as_bool(initial) != initial);
                    }
                    (void) editor.ok("play.stop");
                    CHECK(state(guid) != initial);
                    CHECK(state(free) == initial);
                    CHECK(editor.context().undo().cursor() == depth + 1);
                    (void) editor.ok("history.undo");
                    CHECK(state(guid) == initial);
                    (void) editor.ok("history.redo");
                    CHECK(state(guid) != initial);
                }
            }
        }
    }

    TEST_CASE("persist_list - field, component and entity scopes") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("component.add", args({{"entity", thing}, {"type", "sprite"}}));
        (void) editor.ok("play.start");

        const core::json::document field = pin(editor, args({{"entity", thing}, {"path", "transform.position.x"}}));
        CHECK(field.root()["entry"]["scope"].as_string() == "field");
        CHECK(field.root()["entry"]["component"].as_string() == "conjure.scene.local_transform");
        CHECK(field.root()["entry"]["path"].as_string() == "conjure.scene.local_transform.position.x");
        CHECK_FALSE(field.root()["promoted"].as_bool());

        const core::json::document component = pin(editor, args({{"entity", thing}, {"component", "sprite"}}));
        CHECK(component.root()["entry"]["scope"].as_string() == "component");
        CHECK(component.root()["entry"]["component"].as_string() == "conjure.renderer.sprite");
        CHECK(component.root()["entry"]["path"].as_string().empty());

        // A path naming a whole component is the component scope.
        const core::json::document whole = pin(editor, args({{"entity", other}, {"path", "transform"}}));
        CHECK(whole.root()["entry"]["scope"].as_string() == "component");

        const core::json::document entity = pin(editor, args({{"entity", "Other"}}));
        CHECK(entity.root()["entry"]["scope"].as_string() == "entity");
        CHECK(entity.root()["entry"]["component"].as_string().empty());
        CHECK_FALSE(entity.root()["entry"]["children"].as_bool());
        // The entity pin replaced Other's component pin; Thing keeps its field and component pins.
        CHECK(entity.root()["subsumed"].as_u64() == 1);
        CHECK(editor.context().play().persisted().size() == 3);
        CHECK(editor.context().play().persisted().is_pinned(core::uuid::parse(thing).value()));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - F591 a pin on a rotation coordinate preserves one complete rotation at Stop") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Turning");
        const core::json::document original = value_of(editor, guid, "transform.rotation");
        (void) editor.ok("play.start");

        constexpr std::string_view PATH = "conjure.scene.local_transform.rotation";
        const core::json::document first = pin(editor, args({{"entity", guid}, {"path", "transform.rotation.y"}}));
        CHECK(first.root()["added"].as_bool());
        CHECK(first.root()["entry"]["scope"].as_string() == "field");
        CHECK(first.root()["entry"]["path"].as_string() == PATH);
        editor.clear_events();
        for (const std::string_view path : {"transform.rotation.w", "transform.rotation.y"}) {
            CAPTURE(path);
            const core::json::document again = pin(editor, args({{"entity", guid}, {"path", path}}));
            CHECK_FALSE(again.root()["added"].as_bool());
            CHECK(again.root()["entry"]["path"].as_string() == PATH);
            CHECK(again.root()["entries"].size() == 1);
        }
        CHECK(count_events(editor, "persist.changed") == 0);

        // Keep the final orientation only. Applying y and w separately normalises twice and changes the angle.
        constexpr f32 HALF_ROOT_TWO = 0.70710678f;
        (void) editor.ok("entity.set_transform", args({
          {"entity", guid},
          {"rotation", core::json::array({0.0f, HALF_ROOT_TWO, 0.0f, HALF_ROOT_TWO})},
          {"position", position(1.0f, 2.0f, 3.0f)},
        }));
        const core::json::document played = value_of(editor, guid, "transform.rotation");
        const core::json::document listed = editor.ok("play.persisted");
        CHECK(listed.root()["entries"].size() == 1);
        CHECK(listed.root()["entries"][0]["current"] == played.root());
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(stopped.root()["skipped"].size() == 0);
        CHECK(value_of(editor, guid, "transform.rotation") == played);
        CHECK(position_of(editor, guid) == position(0.0f, 0.0f, 0.0f));
        (void) editor.ok("history.undo");
        CHECK(value_of(editor, guid, "transform.rotation") == original);
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, guid, "transform.rotation") == played);
    }

    TEST_CASE("persist_list - narrower pins are subsumed by wider ones and stay gone") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        (void) editor.ok("play.start");

        // A pin that changes the list announces the new list once.
        editor.clear_events();
        CHECK(pin(editor, args({{"entity", parent}, {"path", "transform.position.x"}})).root()["added"].as_bool());
        CHECK(count_events(editor, "persist.changed") == 1);
        const protocol_event *added = find_event(editor, "persist.changed");
        REQUIRE(added != nullptr);
        REQUIRE(added->data.root()["entries"].size() == 1);
        CHECK(added->data.root()["entries"][0]["path"].as_string() == "conjure.scene.local_transform.position.x");
        // A field covers the fields below it: the wider one replaces, the narrower one changes nothing.
        editor.clear_events();
        CHECK(pin(editor, args({{"entity", parent}, {"path", "transform.position"}})).root()["subsumed"].as_u64() == 1);
        CHECK(count_events(editor, "persist.changed") == 1);
        const protocol_event *replaced = find_event(editor, "persist.changed");
        REQUIRE(replaced != nullptr);
        REQUIRE(replaced->data.root()["entries"].size() == 1);
        CHECK(replaced->data.root()["entries"][0]["path"].as_string() == "conjure.scene.local_transform.position");
        editor.clear_events();
        const core::json::document again = pin(editor, args({{"entity", parent}, {"path", "transform.position.y"}}));
        CHECK_FALSE(again.root()["added"].as_bool());
        CHECK(again.root()["entry"]["path"].as_string() == "conjure.scene.local_transform.position");
        // A pin that changed nothing announces nothing.
        CHECK(find_event(editor, "persist.changed") == nullptr);
        CHECK(pin(editor, args({{"entity", parent}, {"component", "transform"}})).root()["subsumed"].as_u64() == 1);
        CHECK(pin(editor, args({{"entity", parent}})).root()["subsumed"].as_u64() == 1);
        CHECK_FALSE(pin(editor, args({{"entity", parent}, {"component", "name"}})).root()["added"].as_bool());
        CHECK(editor.context().play().persisted().size() == 1);

        // Unpinning the wide pin does not bring the narrow ones back.
        CHECK(editor.ok("play.unpersist", args({{"entity", parent}})).root()["removed"].as_u64() == 1);
        CHECK(editor.context().play().persisted().empty());

        // An entity pin with children covers the pins of its subtree; one without children does not.
        (void) pin(editor, args({{"entity", child}, {"path", "transform.position"}}));
        CHECK(pin(editor, args({{"entity", parent}})).root()["subsumed"].as_u64() == 0);
        const core::json::document subtree = pin(editor, args({{"entity", parent}, {"children", true}}));
        CHECK(subtree.root()["subsumed"].as_u64() == 2);
        CHECK_FALSE(pin(editor, args({{"entity", child}})).root()["added"].as_bool());
        CHECK_FALSE(pin(editor, args({{"entity", parent}})).root()["added"].as_bool());
        CHECK(editor.context().play().persisted().size() == 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - a pin on an entity created in play is promoted to the entity") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        move(editor, spawned, 3.0f, 0.0f, 0.0f);
        const core::json::document pinned = pin(editor, args({{"entity", spawned}, {"path", "transform.position"}}));
        CHECK(pinned.root()["promoted"].as_bool());
        CHECK(pinned.root()["entry"]["scope"].as_string() == "entity");
        CHECK(pinned.root()["entry"]["path"].as_string().empty());
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        REQUIRE(exists(editor, spawned));
        CHECK(position_of(editor, spawned).root()[0].as_f32() == doctest::Approx(3.0f));
    }

    TEST_CASE("persist_list - the value is read at stop, not when it is pinned") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Tuned");
        (void) editor.ok("play.start");
        move(editor, guid, 1.0f, 1.0f, 1.0f);
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 4.0f, 5.0f, 6.0f);
        (void) editor.ok("play.stop");
        const core::json::document kept = position_of(editor, guid);
        CHECK(kept.root()[0].as_f32() == doctest::Approx(4.0f));
        CHECK(kept.root()[1].as_f32() == doctest::Approx(5.0f));
        CHECK(kept.root()[2].as_f32() == doctest::Approx(6.0f));
    }

    TEST_CASE("persist_list - stop applies the pins as one undo entry") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        const usize before = editor.context().undo().size();
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", first}, {"path", "transform.position"}}));
        (void) pin(editor, args({{"entity", second}, {"component", "transform"}}));
        move(editor, first, 1.0f, 0.0f, 0.0f);
        move(editor, second, 2.0f, 0.0f, 0.0f);
        editor.clear_events();
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 2);
        CHECK(stopped.root()["skipped"].size() == 0);
        CHECK(stopped.root()["undoLabel"].as_string() == "Persist from play (2)");
        CHECK(editor.context().undo().size() == before + 1);
        CHECK(last_label(editor) == "Persist from play (2)");
        const protocol_event *applied = find_event(editor, "persist.applied");
        REQUIRE(applied != nullptr);
        CHECK(applied->data.root()["applied"].as_u64() == 2);
        CHECK(applied->data.root()["undoLabel"].as_string() == "Persist from play (2)");
        CHECK(editor.context().play().last_persist_report().applied == 2);
        CHECK(editor.context().scene_dirty());
        // A pinned value that play did not change costs no command and no entry.
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", first}, {"path", "transform.position"}}));
        const core::json::document unchanged = editor.ok("play.stop");
        CHECK(unchanged.root()["applied"].as_u64() == 1);
        CHECK(unchanged.root()["undoLabel"].as_string().empty());
        CHECK(editor.context().undo().size() == before + 1);
    }

    TEST_CASE("persist_list - undo after stop restores the snapshot values, redo the pinned ones") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Tuned");
        const editor_test::editor_snapshot edited = editor_test::capture_snapshot(editor);
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position.y"}}));
        move(editor, guid, 0.0f, 7.0f, 0.0f);
        (void) editor.ok("play.stop");
        const editor_test::editor_snapshot persisted = editor_test::capture_snapshot(editor);
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(7.0f));
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(0.0f));
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(edited == undone, editor_test::describe_difference(edited, undone));
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(persisted == redone, editor_test::describe_difference(persisted, redone));
    }

    TEST_CASE("persist_list - a pin after a change of owner remembers the original Play object") {
        editor_test::headless_editor editor = {};
        const auto player = editor.create_entity("Player");
        const std::string home = "assets://scenes/test.scene.json";
        const std::string away = "assets://scenes/away.scene.json";
        const std::string third = "assets://scenes/third.scene.json";
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.save_as", args({{"path", away}}));
        const auto platform = editor.create_entity("Platform");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", args({{"name", "Third"}, {"discard", true}}));
        (void) editor.ok("scene.save_as", args({{"path", third}}));
        (void) editor.ok("scene.open", args({{"path", home}}));
        auto &context = editor.context();
        auto &levels = context.scene_manager();
        (void) editor.ok("play.start");
        const auto original = entity_of(editor, player);
        bool replacement = false;
        SUBCASE("the Player is now a child of a platform from the second level") {
            const auto added = levels.load_file(context.filesystem(), away, scene::load_mode::ADDITIVE);
            CONJURE_REQUIRE_OK(added);
            CONJURE_REQUIRE_OK(context.scene().set_parent(
              original, entity_of(editor, platform), scene::reparent_mode::KEEP_LOCAL
            ));
            CHECK(context.scene().root_owner(entity_of(editor, platform)) == added.value());
        }
        SUBCASE("keep the original and pin only after loading the second level") {
            REQUIRE(levels.keep(original));
            CONJURE_REQUIRE_OK(levels.load_file(context.filesystem(), away, scene::load_mode::REPLACE));
            REQUIRE(entity_of(editor, player) == original);
            CHECK(context.scene().root_owner(original) == scene::SCENE_ID_AUTHORED);
        }
        SUBCASE("keep the second level's replacement and pin it in a third level") {
            CONJURE_REQUIRE_OK(levels.load_file(context.filesystem(), away, scene::load_mode::REPLACE));
            const auto copy = entity_of(editor, player);
            REQUIRE(copy != original);
            REQUIRE(levels.keep(copy));
            CONJURE_REQUIRE_OK(levels.load_file(context.filesystem(), third, scene::load_mode::REPLACE));
            REQUIRE(entity_of(editor, player) == copy);
            CHECK(context.scene().root_owner(copy) == scene::SCENE_ID_AUTHORED);
            replacement = true;
        }
        move(editor, player, 5.0f, 0.0f, 0.0f);
        (void) pin(editor, args({{"entity", player}, {"path", "transform.position"}}));
        REQUIRE(editor.ok("play.persisted").root()["entries"].size() == 1);
        const auto stopped = editor.ok("play.stop");
        if (replacement) {
            CHECK(stopped.root()["applied"].as_u64() == 0);
            REQUIRE(stopped.root()["skipped"].size() == 1);
            CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "ENTITY_DESTROYED");
        } else {
            CHECK(stopped.root()["applied"].as_u64() == 1);
            CHECK(stopped.root()["skipped"].size() == 0);
            CHECK(position_of(editor, player) == position(5.0f, 0.0f, 0.0f));
            (void) editor.ok("history.undo");
        }
        CHECK(position_of(editor, player) == position(0.0f, 0.0f, 0.0f));
    }

    TEST_CASE("persist_list - a pin belongs to its level even when Save As copied the object ids") {
        editor_test::headless_editor editor = {};
        const auto box = editor.create_entity("Box");
        const auto player = editor.create_entity("Player");
        const std::string home = "assets://scenes/test.scene.json";
        const std::string away = "assets://scenes/away.scene.json";
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.save_as", args({{"path", away}}));
        move(editor, box, 30.0f, 0.0f, 0.0f);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", args({{"path", home}}));
        REQUIRE(position_of(editor, box) == position(0.0f, 0.0f, 0.0f));

        auto &context = editor.context();
        auto &levels = context.scene_manager();
        const auto change = [&](const std::string &path) {
            CONJURE_REQUIRE_OK(levels.load_file(context.filesystem(), path, scene::load_mode::REPLACE));
        };
        const auto pinBox = [&] {
            move(editor, box, 5.0f, 0.0f, 0.0f);
            (void) pin(editor, args({{"entity", box}, {"path", "transform.position"}}));
            REQUIRE(editor.ok("play.persisted").root()["entries"].size() == 1);
        };
        (void) editor.ok("play.start");
        const auto before = entity_of(editor, box);
        bool survives = false;
        SUBCASE("the other level must not acquire the pin") {
            pinBox();
            REQUIRE(levels.keep(entity_of(editor, player)));
            change(away);
            REQUIRE(entity_of(editor, box) != before);
            REQUIRE(position_of(editor, box) == position(30.0f, 0.0f, 0.0f));
            CHECK(editor.ok("play.persisted").root()["entries"].size() == 0);
        }
        SUBCASE("a new pin in the other level must not edit home") {
            change(away);
            REQUIRE(entity_of(editor, box) != before);
            pinBox();
        }
        SUBCASE("reload the same level through its registered asset") {
            pinBox();
            const auto info = editor.ok("asset.info", args({{"asset", home}}));
            const auto asset = core::uuid::parse(info.root()["uuid"].as_string());
            REQUIRE(asset.has_value());
            CONJURE_REQUIRE_OK(levels.load(*asset));
            REQUIRE(entity_of(editor, box) != before);
            survives = true;
        }
        SUBCASE("Scene.Keep carries the live object and its pin to another level") {
            pinBox();
            REQUIRE(levels.keep(before));
            change(away);
            REQUIRE(entity_of(editor, box) == before);
            survives = true;
        }
        if (survives) {
            CHECK(editor.ok("play.persisted").root()["entries"].size() == 1);
            move(editor, box, 7.0f, 0.0f, 0.0f);
        }
        const auto stopped = editor.ok("play.stop");
        if (!survives) {
            CHECK(stopped.root()["applied"].as_u64() == 0);
            REQUIRE(stopped.root()["skipped"].size() == 1);
            const auto skipped = stopped.root()["skipped"][0];
            CHECK(skipped["entity"].as_string() == box);
            CHECK(skipped["reason"].as_string() == "ENTITY_DESTROYED");
            CHECK(skipped["message"].as_string() == "the entity was destroyed during play");
        } else {
            CHECK(stopped.root()["applied"].as_u64() == 1);
            CHECK(stopped.root()["skipped"].size() == 0);
            CHECK(position_of(editor, box) == position(7.0f, 0.0f, 0.0f));
            (void) editor.ok("history.undo");
        }
        CHECK(position_of(editor, box) == position(0.0f, 0.0f, 0.0f));
    }

    TEST_CASE("persist_list - a destroyed entity is skipped and reported") {
        editor_test::headless_editor editor = {};
        const std::string doomed = editor.create_entity("Doomed");
        const std::string kept = editor.create_entity("Kept");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", doomed}, {"path", "transform.position"}}));
        (void) pin(editor, args({{"entity", kept}}));
        move(editor, kept, 0.0f, 0.0f, 2.0f);
        (void) editor.ok("entity.destroy", args({{"entity", doomed}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        REQUIRE(stopped.root()["skipped"].size() == 1);
        const core::json::value skipped = stopped.root()["skipped"][0];
        CHECK(skipped["entity"].as_string() == doomed);
        CHECK(skipped["reason"].as_string() == "ENTITY_DESTROYED");
        CHECK(skipped["component"].as_string() == "conjure.scene.local_transform");
        CHECK(skipped["path"].as_string() == "conjure.scene.local_transform.position");
        CHECK_FALSE(skipped["message"].as_string().empty());
        // The restore brought the entity back as it was; the other pin still applied.
        CHECK(exists(editor, doomed));
        CHECK(position_of(editor, kept).root()[2].as_f32() == doctest::Approx(2.0f));
    }

    TEST_CASE("persist_list - the list is cleared at start and after stop") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        const u64 versionBefore = editor.context().play().marker_version();
        (void) editor.ok("play.start");
        CHECK(editor.context().play().persisted().empty());
        CHECK(editor.context().play().marker_version() > versionBefore);
        (void) pin(editor, args({{"entity", guid}}));
        CHECK(editor.context().play().persisted().size() == 1);
        editor.clear_events();
        (void) editor.ok("play.stop");
        CHECK(editor.context().play().persisted().empty());
        const protocol_event *changed = find_event(editor, "persist.changed");
        REQUIRE(changed != nullptr);
        CHECK(changed->data.root()["entries"].size() == 0);
        // The order: what was applied, the emptied list, then the state and the selection.
        const std::vector<std::string> names = event_names(editor);
        const auto at = [&names](std::string_view name) {
            return std::find(names.begin(), names.end(), name) - names.begin();
        };
        CHECK(at("persist.applied") < at("persist.changed"));
        CHECK(at("persist.changed") < at("play.state"));
        CHECK(at("play.state") < at("selection.changed"));
        // A stop without pins announces nothing about them.
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.ok("play.stop");
        CHECK(find_event(editor, "persist.changed") == nullptr);
        CHECK(find_event(editor, "persist.applied") == nullptr);
    }

    TEST_CASE("persist_list - pins do not survive into the next play session") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Tuned");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 1.0f, 0.0f, 0.0f);
        (void) editor.ok("play.stop");
        const usize entries = editor.context().undo().size();
        (void) editor.ok("play.start");
        CHECK(editor.ok("play.persisted").root()["entries"].size() == 0);
        move(editor, guid, 9.0f, 0.0f, 0.0f);
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 0);
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(1.0f));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("persist_list - a value on a prefab instance becomes an override of that instance") {
        editor_test::headless_editor editor = {};
        const std::string source = editor.create_entity("Cell");
        const core::json::document created = editor.ok(
          "prefab.create",
          args({{"entity", source}, {"path", "prefabs/cell"}})
        );
        const std::string prefab = std::string(created.root()["uuid"].as_string());
        const core::json::document instances =
          editor.ok("prefab.instantiate", args({{"prefab", prefab}, {"name", "Copy"}}));
        REQUIRE(instances.root()["guids"].size() == 1);
        const std::string instance = std::string(instances.root()["guids"][0].as_string());
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", instance}, {"path", "transform.position"}}));
        move(editor, instance, 0.0f, 3.0f, 0.0f);
        (void) editor.ok("play.stop");
        CHECK(position_of(editor, instance).root()[1].as_f32() == doctest::Approx(3.0f));
        // Still an instance of the prefab: the value is an ordinary override, the prefab file keeps its own.
        (void) editor.ok("component.get", args({{"entity", instance}, {"path", "prefab_instance"}}));
        CHECK(position_of(editor, source).root()[1].as_f32() == doctest::Approx(0.0f));
        const core::json::document copy = editor.ok("prefab.instantiate", args({{"prefab", prefab}}));
        CHECK(position_of(editor, std::string(copy.root()["guids"][0].as_string())).root()[1].as_f32() ==
          doctest::Approx(0.0f));
    }

    TEST_CASE("regression - F087 an entity pin keeps the prefab markers of the snapshot and applies the rest") {
        editor_test::headless_editor editor = {};
        const std::string source = editor.create_entity("Cell");
        const core::json::document created = editor.ok(
          "prefab.create",
          args({{"entity", source}, {"path", "prefabs/cell"}})
        );
        const std::string prefab = std::string(created.root()["uuid"].as_string());
        const core::json::document instances =
          editor.ok("prefab.instantiate", args({{"prefab", prefab}, {"name", "Copy"}}));
        REQUIRE(instances.root()["guids"].size() == 1);
        const std::string instance = std::string(instances.root()["guids"][0].as_string());
        const std::string link = std::string(value_of(editor, instance, "prefab_link.assetGuid").root().as_string());
        REQUIRE_FALSE(link.empty());
        (void) editor.ok("play.start");
        // A script (or any raw write) changes a marker during play; component.set refuses the markers, so a pin
        // that wrote them back would fail as a whole.
        scene::prefab_link *marker = editor.scene().world().get<scene::prefab_link>(entity_of(editor, instance));
        REQUIRE(marker != nullptr);
        marker->assetGuid = core::uuid::generate();
        move(editor, instance, 0.0f, 3.0f, 0.0f);
        (void) pin(editor, args({{"entity", instance}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(stopped.root()["skipped"].size() == 0);
        CHECK(position_of(editor, instance).root()[1].as_f32() == doctest::Approx(3.0f));
        CHECK(value_of(editor, instance, "prefab_link.assetGuid").root().as_string() == link);
        (void) editor.ok("component.get", args({{"entity", instance}, {"path", "prefab_instance"}}));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a script section keeps its switch even when on, a pin of one field does not") {
        for (const bool initial : {true, false}) {
            for (const bool byGame : {true, false}) {
                for (const bool section : {true, false}) {
                    CAPTURE(initial);
                    CAPTURE(byGame);
                    CAPTURE(section);
                    editor_test::headless_editor editor = {};
                    const auto guid = editor.create_entity("Scripted");
                    (void) editor.ok("script.attach", args({
                      {"entity", guid}, {"className", "Game.Mover"}, {"fields", args({{"speed", 1.5f}})},
                    }));
                    auto change = args({{"entity", guid}, {"type", "script"}, {"script", 0}, {"enabled", initial}});
                    (void) editor.ok("component.set_enabled", change);
                    const auto state = [&] {
                        const auto get = editor.ok("component.list", args({{"entity", guid}}));
                        return get.root()["switchedOff"].size() == 0;
                    };
                    (void) editor.ok("play.start");
                    const auto path = section ? "script.scripts[0].fields" : "script.scripts[0].fields.speed";
                    (void) pin(editor, args({{"entity", guid}, {"path", path}}));
                    if (byGame) {
                        CONJURE_REQUIRE_OK(editor.context().scripting()->set_entry_enabled(
                          entity_of(editor, guid), 0, !initial
                        ));
                    } else {
                        change.set("enabled", !initial);
                        (void) editor.ok("component.set_enabled", change);
                    }
                    if (section) {
                        const auto pins = editor.ok("play.persisted");
                        const auto item = pins.root()["entries"][0];
                        CHECK(item["changedBy"].as_string() == (byGame ? "game" : "client"));
                        CHECK(item["enabled"].as_bool(initial) != initial);
                    }
                    (void) editor.ok("play.stop");
                    CHECK(state() == (section ? !initial : initial));
                    if (section) {
                        (void) editor.ok("history.undo");
                        CHECK(state() == initial);
                        (void) editor.ok("history.redo");
                        CHECK(state() != initial);
                    }
                }
            }
        }
    }

    TEST_CASE("persist_list - a replacement Mover cannot pin its speed onto the original") {
        editor_test::headless_editor editor = {};
        register_script_classes(editor, {
          script_class("Game.Mover", {{"speed", scripting::script_field_kind::INT32}}),
          script_class("Game.Runner", {{"speed", scripting::script_field_kind::INT32}}),
        });
        const auto guid = editor.create_entity("Drone");
        for (const int speed : {1, 9}) {
            (void) editor.ok("script.attach", args({
              {"entity", guid}, {"className", speed == 1 ? "Game.Runner" : "Game.Mover"},
              {"fields", args({{"speed", speed}})},
            }));
        }
        const auto original = value_of(editor, guid, "script");
        (void) editor.ok("play.start");
        editor.pump(2);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity = entity_of(editor, guid);
        const auto scripts = runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 2);
        runtime.remove_script(entity, scripts.back());
        (void) editor.ok("script.attach", args({
          {"entity", guid}, {"className", "Game.Mover"}, {"fields", args({{"speed", 17}})},
        }));
        editor.pump(2);
        (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[1].fields.speed"}}));
        const auto shown = editor.ok("play.persisted");
        REQUIRE(shown.root()["entries"].size() == 1);
        CHECK(shown.root()["entries"][0]["current"].as_i64() == 17);
        CHECK(shown.root()["entries"][0]["before"].is_null());
        const auto stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 0);
        REQUIRE(stopped.root()["skipped"].size() == 1);
        const auto skip = stopped.root()["skipped"][0];
        CHECK(skip["reason"].as_string() == "PATH_NOT_FOUND");
        CHECK(value_of(editor, guid, "script").root()["scripts"][1]["fields"]["speed"].as_i64() == 9);
        CHECK(value_of(editor, guid, "script") == original);
        usize notices = 0;
        for (const auto &line : editor.log().entries()) {
            if (line.level == core::log_level::WARN &&
              line.text.find(skip["message"].as_string()) != std::string::npos) {
                ++notices;
            }
        }
        CHECK(notices == 1);
    }

    TEST_CASE("persist_list - a Mover keeps its own change attribution when a neighbour disappears") {
        editor_test::headless_editor editor = {};
        register_script_classes(editor, {
          script_class("Game.Mover", {{"speed", scripting::script_field_kind::INT32}}),
          script_class("Game.Runner", {{"speed", scripting::script_field_kind::INT32}}),
        });
        const auto guid = editor.create_entity("Drone");
        for (const int speed : {1, 9}) {
            (void) editor.ok("script.attach", args({
              {"entity", guid}, {"className", speed == 1 ? "Game.Runner" : "Game.Mover"},
              {"fields", args({{"speed", speed}})},
            }));
        }
        (void) editor.ok("play.start");
        editor.pump(2);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity = entity_of(editor, guid);
        const auto scripts = runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 2);
        const auto path = "script.scripts[1].fields.speed";
        (void) pin(editor, args({{"entity", guid}, {"path", path}}));
        std::string_view origin = "none";
        int current = 9;
        SUBCASE("no change") {}
        SUBCASE("the client edited the surviving Mover") {
            current = 23;
            (void) editor.ok("component.set", args({{"entity", guid}, {"path", path}, {"value", current}}));
            origin = "client";
        }
        SUBCASE("only the removed Runner was edited") {
            (void) editor.ok("component.set", args({
              {"entity", guid}, {"path", "script.scripts[0].fields.speed"}, {"value", 9},
            }));
        }
        SUBCASE("game changes the survivor to the old neighbour's value") {
            origin = "game";
            current = 1;
            const auto next = core::json::init_value(current).to_document();
            CONJURE_REQUIRE_OK(runtime.set_field(scripts.back(), scripting::script_name_hash("speed"), next.root()));
        }
        runtime.remove_script(entity, scripts.front());
        const auto shown = editor.ok("play.persisted");
        REQUIRE(shown.root()["entries"].size() == 1);
        const auto pinNow = shown.root()["entries"][0];
        CHECK(pinNow["before"].as_i64() == 9);
        CHECK(pinNow["current"].as_i64() == current);
        CHECK(pinNow["changedBy"].as_string() == origin);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - a surviving script returns its pinned value to its Play start place") {
        editor_test::headless_editor editor = {};
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(script_class("Game.Runner", {{"speed", scripting::script_field_kind::INT32}}));
        host.add_fake_class(script_class("Game.Mover", {{"speed", scripting::script_field_kind::INT32}}));
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        const auto guid = editor.create_entity("Drone");
        for (const int speed : {1, 9}) {
            (void) editor.ok("script.attach", args({
              {"entity", guid}, {"className", speed == 1 ? "Game.Runner" : "Game.Mover"},
              {"fields", args({{"speed", speed}})},
            }));
            if (speed == 1) {
                (void) editor.ok("component.set_enabled", args({
                  {"entity", guid}, {"type", "script"}, {"script", 0}, {"enabled", false},
                }));
            }
        }
        const auto depth = editor.context().undo().cursor();
        (void) editor.ok("play.start");
        editor.pump(2);
        const auto entity = entity_of(editor, guid);
        const auto scripts = runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 2);
        bool section = false;
        bool after = false;
        bool reload = false;
        SUBCASE("a field pinned before the first script removed itself") {}
        SUBCASE("a section pinned after its neighbour went") {
            after = true;
            section = true;
        }
        SUBCASE("hot reload after compaction") {
            reload = true;
        }
        if (!after) {
            (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[1].fields.speed"}}));
        }
        runtime.remove_script(entity, scripts[0]);
        if (reload) {
            CONJURE_REQUIRE_OK(runtime.reload_game_assembly({}));
        }
        if (after) {
            (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields"}}));
        }
        (void) editor.ok("component.set", args({
          {"entity", guid}, {"path", "script.scripts[0].fields.speed"}, {"value", 17},
        }));
        if (section) {
            CONJURE_REQUIRE_OK(runtime.set_entry_enabled(entity, 0, false));
        }
        const auto shown = editor.ok("play.persisted");
        REQUIRE(shown.root()["entries"].size() == 1);
        const auto item = shown.root()["entries"][0];
        CHECK(item["path"].as_string().find("scripts[0]") != std::string_view::npos);
        if (section) {
            CHECK(item["before"]["speed"].as_i64() == 9);
            CHECK(item["beforeEnabled"].as_bool(false));
            CHECK_FALSE(item["enabled"].as_bool(true));
        } else {
            CHECK(item["before"].as_i64() == 9);
            CHECK(item["current"].as_i64() == 17);
            const auto pins = editor.context().play().persisted().entries();
            REQUIRE(pins.size() == 1);
            CHECK(editor::ui::persist_panel::before_summary(editor.context(), pins.front()) == "9");
            CHECK(editor::ui::persist_panel::value_summary(editor.context(), pins.front()) == "17");
        }
        const auto stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(editor.context().undo().cursor() == depth + 1);
        const auto check = [&](int speed, bool enabled) {
            const auto held = value_of(editor, guid, "script");
            const auto list = held.root()["scripts"];
            REQUIRE(list.size() == 2);
            CHECK(list[0]["fields"]["speed"].as_i64() == 1);
            CHECK_FALSE(list[0]["enabled"].as_bool(true));
            CHECK(list[1]["fields"]["speed"].as_i64() == speed);
            CHECK(list[1]["enabled"].as_bool(true) == enabled);
        };
        check(17, !section);
        (void) editor.ok("history.undo");
        check(9, true);
        (void) editor.ok("history.undo");
        CHECK(value_of(editor, guid, "script").root()["scripts"].size() == 1);
        (void) editor.ok("history.redo");
        (void) editor.ok("history.redo");
        check(17, !section);
    }

    TEST_CASE("persist_list - a moved script keeps the pinned entity reference through Stop and Redo") {
        editor_test::headless_editor editor = {};
        register_script_classes(editor, {
          script_class("Game.Leader", {{"target", scripting::script_field_kind::ENTITY}}),
          script_class("Game.Follower", {{"target", scripting::script_field_kind::ENTITY}}),
        });
        const auto guid = editor.create_entity("Follower");
        const auto anchor = editor.create_entity("Anchor");
        const auto original = editor.create_entity("Original");
        const auto oldId = entity_of(editor, original).to_u64();
        for (int i = 0; i < 2; ++i) {
            (void) editor.ok("script.attach", args({
              {"entity", guid}, {"className", i == 0 ? "Game.Leader" : "Game.Follower"},
              {"fields", args({{"target", oldId}})},
            }));
        }
        const std::string first = "script.scripts[0].fields.target";
        const std::string second = "script.scripts[1].fields.target";
        (void) editor.ok("play.start");
        editor.pump(2);
        const auto entity = entity_of(editor, guid);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        (void) pin(editor, args({{"entity", guid}, {"path", second}}));
        runtime.remove_script(entity, runtime.scripts_of(entity).front());
        (void) editor.ok("component.set", args({
          {"entity", guid}, {"path", first}, {"value", entity_of(editor, anchor).to_u64()},
        }));
        CHECK(editor.ok("play.stop").root()["applied"].as_u64() == 1);
        const auto check = [&](const std::string &expected) {
            CHECK(value_of(editor, guid, first).root().as_u64() == entity_of(editor, original).to_u64());
            CHECK(value_of(editor, guid, second).root().as_u64() == entity_of(editor, expected).to_u64());
        };
        check(anchor);
        (void) editor.ok("history.undo");
        check(original);
        (void) editor.ok("history.redo");
        check(anchor);
    }

    TEST_CASE("persist_list - removing a pinned instance skips its fields once by name without pinning its neighbour") {
        editor_test::headless_editor editor = {};
        using kind = scripting::script_field_kind;
        register_script_classes(editor, {
          script_class("Game.Mover", {{"speed", kind::INT32}, {"turn", kind::INT32}}),
          script_class("Game.Runner", {{"speed", kind::INT32}, {"turn", kind::INT32}}),
        });
        const auto guid = editor.create_entity("Crawler");
        for (const int speed : {3, 7}) {
            (void) editor.ok("script.attach", args({
              {"entity", guid}, {"className", speed == 3 ? "Game.Mover" : "Game.Runner"},
              {"fields", args({{"speed", speed}, {"turn", speed}})},
            }));
        }
        const auto depth = editor.context().undo().cursor();
        (void) editor.ok("play.start");
        editor.pump(2);
        for (const auto *path : {"script.scripts[0].fields.speed", "script.scripts[0].fields.turn"}) {
            (void) pin(editor, args({{"entity", guid}, {"path", path}}));
        }
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity = entity_of(editor, guid);
        std::string_view reason = "PATH_NOT_FOUND";
        bool destroyed = false;
        SUBCASE("the first script goes away and its neighbour moves up") {
            runtime.remove_script(entity, runtime.scripts_of(entity).front());
        }
        SUBCASE("the entire component goes away") {
            (void) editor.ok("component.remove", args({{"entity", guid}, {"type", "script"}}));
            reason = "COMPONENT_REMOVED";
        }
        SUBCASE("the entire object goes away") {
            (void) editor.ok("entity.destroy", args({{"entity", guid}}));
            reason = "ENTITY_DESTROYED";
            destroyed = true;
        }
        SUBCASE("the script goes away, and its object after it") {
            runtime.remove_script(entity, runtime.scripts_of(entity).front());
            CHECK(editor.ok("play.persisted").root()["entries"].size() == 0);
            (void) editor.ok("entity.destroy", args({{"entity", guid}}));
            reason = "ENTITY_DESTROYED";
        }
        // As for every other pin, the list keeps showing the pins of an object that is gone.
        CHECK(editor.ok("play.persisted").root()["entries"].size() == (destroyed ? 2 : 0));
        const auto stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 0);
        REQUIRE(stopped.root()["skipped"].size() == 2);
        CHECK(stopped.root()["skipped"][0]["reason"].as_string() == reason);
        CHECK(stopped.root()["skipped"][1]["reason"].as_string() == reason);
        CHECK(editor.context().undo().cursor() == depth);
        CHECK(value_of(editor, guid, "script").root()["scripts"][0]["fields"]["speed"].as_i64() == 3);
        usize notices = 0;
        for (const auto &line : editor.log().entries()) {
            if (line.level == core::log_level::WARN && line.text.find("Crawler") != std::string::npos &&
              line.text.find("Game.Mover") != std::string::npos) {
                ++notices;
            }
        }
        CHECK(notices == (destroyed ? 0 : 1));
    }

    TEST_CASE("persist_list - a neighbour removed in OnDestroy shifts the dying script but keeps the last pin") {
        editor_test::headless_editor editor = {};
        register_script_classes(editor, {
          script_class("Game.Mover", {{"speed", scripting::script_field_kind::INT32}}),
          script_class("Game.Runner", {{"speed", scripting::script_field_kind::INT32}}),
          script_class("Game.Walker", {{"speed", scripting::script_field_kind::INT32}}),
        });
        const auto guid = editor.create_entity("Three");
        for (const int speed : {2, 4, 6}) {
            (void) editor.ok("script.attach", args({
              {"entity", guid}, {"className", speed == 2 ? "Game.Mover" : speed == 4 ? "Game.Runner" : "Game.Walker"},
              {"fields", args({{"speed", speed}})},
            }));
        }
        (void) editor.ok("play.start");
        editor.pump(2);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        const auto entity = entity_of(editor, guid);
        const auto scripts = runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 3);
        const auto middle = CONJURE_REQUIRE_NOT_NULL(runtime.entry(scripts[1])).managedSlot;
        const auto last = CONJURE_REQUIRE_NOT_NULL(runtime.entry(scripts[2])).managedSlot;
        (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[2].fields.speed"}}));
        host.set_destroy_hook([&](i32 slot) {
            if (slot == middle) {
                runtime.remove_script(entity, scripts[0]);
            }
        });
        runtime.remove_script(entity, scripts[1]);
        host.set_destroy_hook({});
        const auto kept = runtime.scripts_of(entity);
        REQUIRE(kept.size() == 1);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(runtime.entry(kept.front())).managedSlot == last);
        const auto next = core::json::init_value(11).to_document();
        CONJURE_REQUIRE_OK(runtime.set_field(kept.front(), scripting::script_name_hash("speed"), next.root()));
        CHECK(editor.ok("play.stop").root()["applied"].as_u64() == 1);
        CHECK(value_of(editor, guid, "script").root()["scripts"][2]["fields"]["speed"].as_i64() == 11);
    }

    TEST_CASE("persist_list - a copy made during Play has no original script place") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Mover", "speed", scripting::script_field_kind::INT32);
        const auto guid = editor.create_entity("Original");
        (void) editor.ok("script.attach", args({{"entity", guid}, {"className", "Game.Mover"}}));
        bool place = false;
        SUBCASE("Duplicate") {}
        SUBCASE("place a prefab") {
            place = true;
        }
        const auto prefab = editor.ok("prefab.create", args({{"entity", guid}, {"path", "mover"}}));
        (void) editor.ok("play.start");
        const auto result = place ? editor.ok("prefab.instantiate", args({{"prefab", prefab.root()["uuid"]}})) :
          editor.ok("entity.duplicate", args({{"entity", guid}}));
        const std::string copy(result.root()["guids"][0].as_string());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto original = [&](const std::string &object) {
            const auto ids = runtime.scripts_of(entity_of(editor, object));
            REQUIRE(ids.size() == 1);
            return CONJURE_REQUIRE_NOT_NULL(runtime.entry(ids.front())).playIndex;
        };
        CHECK(original(guid) == 0);
        CHECK_FALSE(original(copy).has_value());
        const auto clone = runtime.clone_set_for_copy(runtime.scripts_of(entity_of(editor, guid)).front().setHandle);
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(runtime.entry({clone, 0})).playIndex.has_value());
        REQUIRE(runtime.store().free_set(clone));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - a script field path persists") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok(
          "script.attach",
          args({{"entity", guid}, {"className", "Game.Mover"}, {"fields", args({{"speed", 1.5f}})}})
        );
        (void) editor.ok("play.start");
        const core::json::document pinned =
          pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}}));
        CHECK(pinned.root()["entry"]["path"].as_string() ==
          "conjure.scripting.script_component.scripts[0].fields.speed");
        (void) editor.ok(
          "component.set",
          args({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}, {"value", 9.0f}})
        );
        // A field the script's JSON does not have is refused at pin time.
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"path", "script.scripts[0].fields.nope"}})) ==
          protocol_error_code::PATH_NOT_FOUND);
        (void) editor.ok("play.stop");
        const core::json::document speed =
          editor.ok("component.get", args({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}}));
        CHECK(speed.root()["value"].as_f32() == doctest::Approx(9.0f));
    }
#endif

    TEST_CASE("persist_list - the children flag keeps the subtree as it was at stop") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        const std::string gone = editor.create_entity("Gone", parent);
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned", parent);
        const std::string grandchild = editor.create_entity("Grandchild", spawned);
        move(editor, child, 0.0f, 1.0f, 0.0f);
        move(editor, grandchild, 0.0f, 0.0f, 5.0f);
        (void) editor.ok("entity.destroy", args({{"entity", gone}}));
        (void) pin(editor, args({{"entity", parent}, {"children", true}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        // Created during play: back with its own child; destroyed during play: gone; changed: kept.
        REQUIRE(exists(editor, spawned));
        REQUIRE(exists(editor, grandchild));
        CHECK(parent_of(editor, spawned) == parent);
        CHECK(parent_of(editor, grandchild) == spawned);
        CHECK(position_of(editor, grandchild).root()[2].as_f32() == doctest::Approx(5.0f));
        CHECK_FALSE(exists(editor, gone));
        CHECK(position_of(editor, child).root()[1].as_f32() == doctest::Approx(1.0f));
        // One undo step takes all of it back.
        (void) editor.ok("history.undo");
        CHECK_FALSE(exists(editor, spawned));
        CHECK_FALSE(exists(editor, grandchild));
        CHECK(exists(editor, gone));
        CHECK(position_of(editor, child).root()[1].as_f32() == doctest::Approx(0.0f));
        (void) editor.ok("history.redo");
        CHECK(exists(editor, grandchild));
        CHECK_FALSE(exists(editor, gone));
    }

    TEST_CASE("persist_list - the children flag drops what play destroyed below an entity it moved into the subtree") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string mover = editor.create_entity("Mover");
        const std::string lost = editor.create_entity("Lost", mover);
        const std::string kept = editor.create_entity("Kept", mover);
        (void) editor.ok("play.start");
        (void) editor.ok("entity.destroy", args({{"entity", lost}}));
        usize pins = 1;
        SUBCASE("the moved entity is not pinned itself") {}
        SUBCASE("the moved entity's own children pin ends up inside the outer one") {
            (void) pin(editor, args({{"entity", mover}, {"children", true}}));
            pins = 2;
        }
        (void) pin(editor, args({{"entity", root}, {"children", true}}));
        (void) editor.ok("entity.set_parent", args({{"entity", mover}, {"parent", root}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == pins);
        CHECK(stopped.root()["skipped"].size() == 0);
        // The subtree as the stop had it: Mover under Root with Kept, and not Lost, which the restore brought back
        // under Mover.
        CHECK(parent_of(editor, mover) == root);
        CHECK(parent_of(editor, kept) == mover);
        CHECK_FALSE(exists(editor, lost));
        (void) editor.ok("history.undo");
        REQUIRE(exists(editor, lost));
        CHECK(parent_of(editor, lost) == mover);
        CHECK(parent_of(editor, mover).empty());
        (void) editor.ok("history.redo");
        CHECK_FALSE(exists(editor, lost));
        CHECK(parent_of(editor, mover) == root);
    }

    TEST_CASE("persist_list - the children flag sends an entity that left the subtree back to its snapshot place") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string doomed = editor.create_entity("Doomed", root);
        const std::string leaver = editor.create_entity("Leaver", doomed);
        const std::string sibling = editor.create_entity("Sibling", doomed);
        const std::string stay = editor.create_entity("Stay", root);
        const std::string wanderer = editor.create_entity("Wanderer", stay);
        const editor_test::editor_snapshot edited = editor_test::capture_snapshot(editor);
        (void) editor.ok("play.start");
        // Both leave Root's subtree: Leaver's snapshot place is below an entity play destroys, Wanderer's below one
        // that stays.
        (void) editor.ok("entity.set_parent", args({{"entity", leaver}, {"parent", nullptr}}));
        (void) editor.ok("entity.set_parent", args({{"entity", wanderer}, {"parent", nullptr}}));
        (void) editor.ok("entity.destroy", args({{"entity", doomed}}));
        (void) pin(editor, args({{"entity", root}, {"children", true}}));

        SUBCASE("no pin of its own: it goes with the entity the pin removes") {
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            CHECK(stopped.root()["skipped"].size() == 0);
            CHECK_FALSE(exists(editor, leaver));
        }
        SUBCASE("a pin of its own places it as the stop had it before the removal") {
            move(editor, leaver, 0.0f, 6.0f, 0.0f);
            (void) pin(editor, args({{"entity", leaver}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 2);
            CHECK(stopped.root()["skipped"].size() == 0);
            REQUIRE(exists(editor, leaver));
            CHECK(parent_of(editor, leaver).empty());
            CHECK(position_of(editor, leaver).root()[1].as_f32() == doctest::Approx(6.0f));
        }
        SUBCASE("a pin of its own without a parent of the stop to go to is skipped") {
            // Its parent of the stop is not restored, so it stays in its snapshot place, which the removal takes.
            const std::string spawned = editor.create_entity("Spawned");
            (void) editor.ok("entity.set_parent", args({{"entity", leaver}, {"parent", spawned}}));
            (void) pin(editor, args({{"entity", leaver}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            REQUIRE(stopped.root()["skipped"].size() == 1);
            const core::json::value skipped = stopped.root()["skipped"][0];
            CHECK(skipped["entity"].as_string() == leaver);
            CHECK(skipped["reason"].as_string() == "ENTITY_NOT_FOUND");
            CHECK(std::string(skipped["message"].as_string()).find(leaver) != std::string::npos);
            CHECK_FALSE(exists(editor, leaver));
            CHECK_FALSE(exists(editor, spawned));
        }

        CHECK_FALSE(exists(editor, doomed));
        CHECK_FALSE(exists(editor, sibling));
        REQUIRE(exists(editor, wanderer));
        CHECK(parent_of(editor, wanderer) == stay);
        // One undo step brings back the subtree of before play, the redo the one of the stop.
        const editor_test::editor_snapshot persisted = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(edited == undone, editor_test::describe_difference(edited, undone));
        REQUIRE(exists(editor, leaver));
        CHECK(parent_of(editor, leaver) == doomed);
        CHECK(parent_of(editor, doomed) == root);
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(persisted == redone, editor_test::describe_difference(persisted, redone));
        CHECK_FALSE(exists(editor, doomed));
    }

    TEST_CASE("persist_list - pins from a protocol client record its client id") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("play.start");
        const core::json::document pinned = pin(editor, args({{"entity", guid}}));
        CHECK(pinned.root()["entry"]["clientId"].as_u64() == editor.client_id());
        CHECK(pinned.root()["entry"]["pinnedAtFrame"].as_u64() == editor.context().frame_index());
        // The UI pins as client 0.
        persist_request request = {};
        request.entity = entity_of(editor, other);
        CONJURE_REQUIRE_OK(editor.context().play().pin(request));
        const core::json::document listed = editor.ok("play.persisted");
        REQUIRE(listed.root()["entries"].size() == 2);
        CHECK(listed.root()["entries"][0]["clientId"].as_u64() == editor.client_id());
        CHECK(listed.root()["entries"][1]["clientId"].as_u64() == 0);
        CHECK(listed.root()["entries"][1]["name"].as_string() == "Other");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - a failed restore drops the captured values") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        (void) pin(editor, args({{"entity", guid}, {"component", "name"}}));
        move(editor, guid, 1.0f, 2.0f, 3.0f);
        // Break the snapshot: a second entry with the guid of the first cannot be instantiated with kept guids.
        auto *snapshot = const_cast<scene::scene_snapshot *>(editor.context().play().snapshot());
        REQUIRE(snapshot != nullptr);
        ecs::archive_entry duplicate = {};
        ecs::archive_component identity = {};
        identity.id = editor.scene().ids().guid;
        identity.bytes.resize(sizeof(scene::guid));
        const scene::guid value{core::uuid::parse(guid).value()};
        std::memcpy(identity.bytes.data(), &value, sizeof(value));
        duplicate.mask.set(identity.id);
        duplicate.components.push_back(std::move(identity));
        snapshot->archive.push_entry(std::move(duplicate));
        const usize entries = editor.context().undo().size();

        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["state"].as_string() == "editing");
        CHECK(stopped.root()["applied"].as_u64() == 0);
        REQUIRE(stopped.root()["skipped"].size() == 2);
        CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "RESTORE_FAILED");
        CHECK(stopped.root()["skipped"][1]["reason"].as_string() == "RESTORE_FAILED");
        CHECK(stopped.root()["undoLabel"].as_string().empty());
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().undo().size() == entries);
    }

    /*-----------------------------------------------------------------------*/
    // Resolved gaps (04_editor.md 3.13)

    TEST_CASE("persist_list - an entity pin without children keeps the entity's children") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("play.start");
        move(editor, parent, 2.0f, 0.0f, 0.0f);
        move(editor, child, 0.0f, 4.0f, 0.0f);
        const std::string spawned = editor.create_entity("Spawned", parent);
        (void) editor.ok("component.add", args({{"entity", parent}, {"type", "sprite"}}));
        (void) editor.ok("entity.rename", args({{"entity", parent}, {"name", "Renamed"}}));
        (void) editor.ok("entity.set_enabled", args({{"entity", parent}, {"enabled", false}}));
        (void) editor.ok("entity.set_parent", args({{"entity", parent}, {"parent", other}}));
        (void) pin(editor, args({{"entity", parent}}));
        (void) editor.ok("play.stop");

        // The entity as it was at stop: its values, the added component, its name, state and parent...
        CHECK(position_of(editor, parent).root()[0].as_f32() == doctest::Approx(2.0f));
        (void) editor.ok("component.get", args({{"entity", parent}, {"path", "sprite"}}));
        const core::json::document got = editor.ok("entity.get", args({{"entity", parent}}));
        CHECK(got.root()["name"].as_string() == "Renamed");
        CHECK_FALSE(got.root()["enabled"].as_bool(true));
        CHECK(parent_of(editor, parent) == other);
        // ...but its children are its children of before play: neither destroyed nor replaced.
        REQUIRE(exists(editor, child));
        CHECK(parent_of(editor, child) == parent);
        CHECK(position_of(editor, child).root()[1].as_f32() == doctest::Approx(0.0f));
        CHECK_FALSE(exists(editor, spawned));
    }

    TEST_CASE("persist_list - an entity pin keeps the snapshot parent when the parent of the stop is not restored") {
        editor_test::headless_editor editor = {};
        const std::string holder = editor.create_entity("Holder");
        const std::string moved = editor.create_entity("Moved", holder);
        const editor_test::editor_snapshot edited = editor_test::capture_snapshot(editor);
        (void) editor.ok("play.start");
        // Under an entity created during play that no pin brings back.
        const std::string spawned = editor.create_entity("Spawned");
        (void) editor.ok("entity.set_parent", args({{"entity", moved}, {"parent", spawned}}));
        move(editor, moved, 0.0f, 3.0f, 0.0f);
        (void) pin(editor, args({{"entity", moved}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(stopped.root()["skipped"].size() == 0);
        CHECK_FALSE(exists(editor, spawned));
        // Its values as the stop had them, in its place of before play.
        CHECK(parent_of(editor, moved) == holder);
        CHECK(position_of(editor, moved).root()[1].as_f32() == doctest::Approx(3.0f));

        const editor_test::editor_snapshot persisted = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(edited == undone, editor_test::describe_difference(edited, undone));
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(persisted == redone, editor_test::describe_difference(persisted, redone));
        CHECK(parent_of(editor, moved) == holder);
    }

    TEST_CASE("persist_list - components removed during play are removed by an entity pin") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", args({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok("play.start");
        (void) editor.ok("component.remove", args({{"entity", guid}, {"type", "sprite"}}));
        (void) pin(editor, args({{"entity", guid}}));
        (void) editor.ok("play.stop");
        CHECK(editor.fail("component.get", args({{"entity", guid}, {"path", "sprite"}})) ==
          protocol_error_code::COMPONENT_NOT_FOUND);
        (void) editor.ok("history.undo");
        (void) editor.ok("component.get", args({{"entity", guid}, {"path", "sprite"}}));
    }

    TEST_CASE("persist_list - nested entity pins apply parents first") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        const std::string loose = editor.create_entity("Loose", parent);
        move(editor, child, 0.0f, 0.0f, 8.0f);
        // Pinned child first: the apply still restores the parent before it.
        (void) pin(editor, args({{"entity", child}}));
        (void) pin(editor, args({{"entity", parent}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 2);
        REQUIRE(exists(editor, parent));
        REQUIRE(exists(editor, child));
        CHECK(parent_of(editor, child) == parent);
        CHECK(position_of(editor, child).root()[2].as_f32() == doctest::Approx(8.0f));
        // A child nobody pinned did not come back with its parent.
        CHECK_FALSE(exists(editor, loose));
        // A child pinned under a parent nobody pinned lands at the scene root.
        (void) editor.ok("play.start");
        const std::string holder = editor.create_entity("Holder");
        const std::string orphan = editor.create_entity("Orphan", holder);
        (void) pin(editor, args({{"entity", orphan}}));
        (void) editor.ok("play.stop");
        REQUIRE(exists(editor, orphan));
        CHECK_FALSE(exists(editor, holder));
        CHECK(parent_of(editor, orphan).empty());
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("persist_list - either partner path removes the shared joint pin") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        (void) editor.ok("component.add", args({{"entity", door}, {"type", "joint"}}));
        (void) editor.ok("play.start");
        for (const auto *path : {"joint.toWorld", "joint.other"}) {
            (void) pin(editor, args({{"entity", door}, {"path", "joint.toWorld"}}));
            (void) pin(editor, args({{"entity", door}, {"path", "joint.other"}}));
            CHECK(editor.ok("play.persisted").root()["entries"].size() == 1);
            CHECK(editor.ok("play.unpersist", args({{"entity", door}, {"path", path}})).root()["removed"]
              .as_u64() == 1);
            CHECK(editor.ok("play.persisted").root()["entries"].size() == 0);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - coupled joint pins survive Stop as one sparse patch per holder") {
        editor_test::headless_editor editor = {};
        const auto rod = editor.create_entity("Rod");
        const auto spring = editor.create_entity("Spring");
        for (const auto &holder : {rod, spring}) {
            (void) editor.ok("component.add", args({
              {"entity", holder}, {"type", "joint"}, {"value", args({{"kind", "DISTANCE"}})},
            }));
        }
        const auto set = [&](const std::string &holder, std::string_view path, const auto &value) {
            (void) editor.ok("component.set", args({{"entity", holder}, {"path", path}, {"value", value}}));
        };
        const auto keep = [&](const std::string &holder, std::string_view path) {
            (void) pin(editor, args({{"entity", holder}, {"path", path}}));
        };
        const auto &world = std::as_const(editor.scene().world());
        const auto check = [&](bool kept) {
            const auto &a = CONJURE_REQUIRE_NOT_NULL(world.get<physics::joint>(entity_of(editor, rod)));
            const auto &b = CONJURE_REQUIRE_NOT_NULL(world.get<physics::joint>(entity_of(editor, spring)));
            CHECK(a.minimumLength == (kept ? 3.0f : 0.0f));
            CHECK(a.maximumLength == (kept ? 3.0f : 1.0f));
            CHECK(b.minimumLength == (kept ? 1.0f : 0.0f));
            CHECK(b.maximumLength == 1.0f);
            CHECK(b.spring == kept);
            CHECK(b.frequency == 2.0f);
            CHECK(b.anchor.x == (kept ? 4.0f : 0.0f));
            CHECK(b.anchor.y == 0.0f);
        };
        const auto depth = editor.context().undo().cursor();
        (void) editor.ok("play.start");
        set(rod, "joint.maximumLength", 3.0);
        set(rod, "joint.minimumLength", 3.0);
        set(spring, "joint.minimumLength", 1.0);
        set(spring, "joint.spring", true);
        set(spring, "joint.frequency", 8.0);
        set(spring, "joint.anchor", core::json::array({4, 5, 6}));
        SUBCASE("row order") {
            keep(rod, "joint.minimumLength");
            keep(spring, "joint.spring");
            keep(rod, "joint.maximumLength");
            keep(spring, "joint.minimumLength");
        }
        SUBCASE("reverse order") {
            keep(spring, "joint.minimumLength");
            keep(rod, "joint.maximumLength");
            keep(spring, "joint.spring");
            keep(rod, "joint.minimumLength");
        }
        SUBCASE("an invalid pinned subset leaves the entire joint untouched") {
            keep(spring, "joint.spring");
            keep(spring, "joint.frequency");
            const auto result = editor.ok("play.stop");
            CHECK(result.root()["skipped"].size() == 2);
            CHECK(result.root()["applied"].as_u64() == 0);
            CHECK(editor.context().undo().cursor() == depth);
            check(false);
            return;
        }
        keep(spring, "joint.anchor.x");
        const auto result = editor.ok("play.stop");
        CHECK(result.root()["skipped"].size() == 0);
        CHECK(result.root()["applied"].as_u64() == 5);
        CHECK(editor.context().undo().cursor() == depth + 1);
        check(true);
        (void) editor.ok("history.undo");
        check(false);
        (void) editor.ok("history.redo");
        check(true);
    }

    TEST_CASE("persist_list - a joint field keeps the partner and world intent together without other tuning") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        (void) editor.ok("component.add", args({
          {"entity", door}, {"type", "joint"}, {"value", args({{"toWorld", false}})},
        }));
        const auto check = [&](bool world, std::string_view partner) {
            const auto result = editor.ok("component.get", args({{"entity", door}, {"path", "joint"}}));
            const auto value = result.root()["value"];
            CHECK(value["toWorld"].as_bool(!world) == world);
            CHECK(value["other"].as_string() == partner);
            CHECK(value["frequency"].as_f32() == 2.0f);
        };
        (void) editor.ok("play.start");
        (void) editor.ok("component.set", args({{"entity", door}, {"path", "joint.frequency"}, {"value", 4.0}}));
        SUBCASE("both null but Missing changed to World") {
            (void) editor.ok("component.set", args({{"entity", door}, {"path", "joint.toWorld"}, {"value", true}}));
            (void) pin(editor, args({{"entity", door}, {"path", "joint.other"}}));
            (void) editor.ok("play.stop");
            check(true, "");
            (void) editor.ok("history.undo");
            check(false, "");
            (void) editor.ok("history.redo");
            check(true, "");
        }
        SUBCASE("a partner created during Play") {
            const auto frame = editor.create_entity("Frame");
            (void) editor.ok("component.set", args({{"entity", door}, {"path", "joint.other"}, {"value", frame}}));
            (void) pin(editor, args({{"entity", door}, {"path", "joint.toWorld"}}));
            SUBCASE("pinned") {
                (void) pin(editor, args({{"entity", frame}}));
                (void) editor.ok("play.stop");
                check(false, frame);
                (void) editor.ok("history.undo");
                check(false, "");
                (void) editor.ok("history.redo");
                check(false, frame);
            }
            SUBCASE("unavailable") {
                const auto reply = editor.ok("play.stop");
                REQUIRE(reply.root()["skipped"].size() == 1);
                CHECK(reply.root()["skipped"][0]["reason"].as_string() == "REFERENCE_NOT_PERSISTED");
                check(false, "");
            }
        }
    }
#endif

    TEST_CASE("persist_list - a reference to an entity created during play needs that entity pinned") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string follower = editor.create_entity("Follower");
        const std::string anchor = editor.create_entity("Anchor");
        (void) editor.ok("component.add", args({{"entity", follower}, {"type", "test.follow"}}));
        set_target(editor, follower, anchor);

        SUBCASE("unpinned: the pin is skipped with a reason, the others apply") {
            (void) editor.ok("play.start");
            const std::string spawned = editor.create_entity("Spawned");
            (void) editor.ok("component.set", args({{"entity", follower}, {"path", "test.follow"}, {"value", args({
              {"target", spawned},
              {"weight", 3},
            })}}));
            move(editor, anchor, 1.0f, 0.0f, 0.0f);
            (void) pin(editor, args({{"entity", follower}, {"component", "test.follow"}}));
            (void) pin(editor, args({{"entity", anchor}, {"path", "transform.position"}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            REQUIRE(stopped.root()["skipped"].size() == 1);
            CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "REFERENCE_NOT_PERSISTED");
            CHECK(stopped.root()["skipped"][0]["component"].as_string() == "test.follow");
            const core::json::document follow =
              editor.ok("component.get", args({{"entity", follower}, {"path", "test.follow"}}));
            CHECK(follow.root()["value"]["target"].as_string() == anchor);
            CHECK(position_of(editor, anchor).root()[0].as_f32() == doctest::Approx(1.0f));
        }
        SUBCASE("a field below the reference does not need it") {
            (void) editor.ok("play.start");
            const std::string spawned = editor.create_entity("Spawned");
            (void) editor.ok("component.set", args({{"entity", follower}, {"path", "test.follow"}, {"value", args({
              {"target", spawned},
              {"weight", 3},
            })}}));
            (void) pin(editor, args({{"entity", follower}, {"path", "test.follow.weight"}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            const core::json::document follow =
              editor.ok("component.get", args({{"entity", follower}, {"path", "test.follow"}}));
            CHECK(follow.root()["value"]["weight"].as_u64() == 3);
            CHECK(follow.root()["value"]["target"].as_string() == anchor);
        }
        SUBCASE("pinned: the reference lands on the restored entity") {
            (void) editor.ok("play.start");
            const std::string spawned = editor.create_entity("Spawned");
            const std::string other = editor.create_entity("Other");
            (void) editor.ok("component.add", args({{"entity", spawned}, {"type", "test.follow"}}));
            // Two play-created entities that name each other, each pinned on its own.
            set_target(editor, spawned, other);
            (void) editor.ok("component.add", args({{"entity", other}, {"type", "test.follow"}}));
            set_target(editor, other, spawned);
            set_target(editor, follower, spawned);
            (void) pin(editor, args({{"entity", follower}, {"component", "test.follow"}}));
            (void) pin(editor, args({{"entity", spawned}}));
            (void) pin(editor, args({{"entity", other}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 3);
            CHECK(stopped.root()["skipped"].size() == 0);
            const auto target_of = [&editor](const std::string &guid) {
                return std::string(
                  editor.ok("component.get", args({{"entity", guid}, {"path", "test.follow.target"}})).root()["value"]
                    .as_string()
                );
            };
            CHECK(target_of(follower) == spawned);
            CHECK(target_of(spawned) == other);
            CHECK(target_of(other) == spawned);
        }
    }

    TEST_CASE("persist_list - a pin dropped for its reference drops the pins that name the entities it kept") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string watcher = editor.create_entity("Watcher");
        const std::string anchor = editor.create_entity("Anchor");
        const std::string tuned = editor.create_entity("Tuned");
        (void) editor.ok("component.add", args({{"entity", watcher}, {"type", "test.follow"}}));
        set_target(editor, watcher, anchor);
        (void) editor.ok("play.start");
        // Leader, created during play, names Lost, which no pin keeps; Watcher names Leader.
        const std::string leader = editor.create_entity("Leader");
        const std::string lost = editor.create_entity("Lost");
        (void) editor.ok("component.add", args({{"entity", leader}, {"type", "test.follow"}}));
        set_target(editor, leader, lost);
        set_target(editor, watcher, leader);
        move(editor, tuned, 0.0f, 0.0f, 4.0f);
        // In either order the first look keeps Watcher's pin or drops Leader's first: only a second look, after
        // Leader's pin is dropped, finds Watcher's reference to an entity nothing brings back.
        SUBCASE("the entity pin listed first") {
            (void) pin(editor, args({{"entity", leader}}));
            (void) pin(editor, args({{"entity", watcher}, {"component", "test.follow"}}));
        }
        SUBCASE("the component pin listed first") {
            (void) pin(editor, args({{"entity", watcher}, {"component", "test.follow"}}));
            (void) pin(editor, args({{"entity", leader}}));
        }
        (void) pin(editor, args({{"entity", tuned}, {"path", "transform.position"}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        REQUIRE(stopped.root()["skipped"].size() == 2);
        const core::json::value skipped = stopped.root()["skipped"];
        CHECK(skipped[0]["entity"].as_string() == leader);
        CHECK(skipped[0]["reason"].as_string() == "REFERENCE_NOT_PERSISTED");
        CHECK(std::string(skipped[0]["message"].as_string()).find(lost) != std::string::npos);
        CHECK(skipped[1]["entity"].as_string() == watcher);
        CHECK(skipped[1]["reason"].as_string() == "REFERENCE_NOT_PERSISTED");
        CHECK(std::string(skipped[1]["message"].as_string()).find(leader) != std::string::npos);
        CHECK_FALSE(exists(editor, leader));
        CHECK_FALSE(exists(editor, lost));
        CHECK(value_of(editor, watcher, "test.follow.target").root().as_string() == anchor);
        CHECK(position_of(editor, tuned).root()[2].as_f32() == doctest::Approx(4.0f));
    }

    TEST_CASE("persist_list - an entity without a guid gets one when a pin keeps it") {
        editor_test::headless_editor editor = {};
        const std::string holder = editor.create_entity("Holder");
        (void) editor.ok("play.start");
        // What a script's spawn inside a query makes: an entity of the world with a transform, adopted by the scene,
        // without a guid.
        const auto spawn_bare = [&editor](ecs::entity parent, f32 x) {
            scene::scene &scene = editor.scene();
            const core::result<ecs::entity> created = scene.world().create_entity();
            REQUIRE(created.has_value());
            scene::local_transform local = {};
            local.position = math::vec3(x, 0.0f, 0.0f);
            CONJURE_REQUIRE_OK(scene.add_transform(created.value(), local));
            CONJURE_REQUIRE_OK(scene.set_parent(created.value(), parent, scene::reparent_mode::KEEP_LOCAL));
            REQUIRE_FALSE(scene.guid_of(created.value()).has_value());
            return created.value();
        };
        const auto x_of = [&editor](ecs::entity entity) {
            const std::optional<math::transform> local = editor.scene().local_transform_of(entity);
            REQUIRE(local.has_value());
            return local->position.x;
        };

        SUBCASE("pinned itself: the pin gives it the guid it comes back under") {
            const ecs::entity bare = spawn_bare(ecs::NULL_ENTITY, 2.0f);
            persist_request request = {};
            request.entity = bare;
            const core::result<persist_pin_result> pinned = editor.context().play().pin(request);
            CONJURE_REQUIRE_OK(pinned);
            const core::uuid guid = pinned.value().entry.entity;
            REQUIRE_FALSE(guid.is_null());
            CHECK(editor.scene().guid_of(bare) == std::optional<core::uuid>(guid));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            CHECK(stopped.root()["skipped"].size() == 0);
            const ecs::entity restored = editor.scene().find_guid(guid);
            REQUIRE_FALSE(restored.is_null());
            CHECK(x_of(restored) == doctest::Approx(2.0f));
        }
        SUBCASE("kept by a children pin: capture gives it a guid before it takes the entity's archive") {
            (void) pin(editor, args({{"entity", holder}, {"children", true}}));
            (void) spawn_bare(entity_of(editor, holder), 5.0f);
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            CHECK(stopped.root()["skipped"].size() == 0);
            const std::span<const ecs::entity> children = editor.scene().tree().children_of(entity_of(editor, holder));
            REQUIRE(children.size() == 1);
            const std::optional<core::uuid> guid = editor.scene().guid_of(children[0]);
            REQUIRE(guid.has_value());
            CHECK(x_of(children[0]) == doctest::Approx(5.0f));
            // The archive holds the guid: the redo brings the entity back under it.
            (void) editor.ok("history.undo");
            CHECK(editor.scene().find_guid(*guid).is_null());
            CHECK(editor.scene().tree().children_of(entity_of(editor, holder)).empty());
            (void) editor.ok("history.redo");
            const ecs::entity redone = editor.scene().find_guid(*guid);
            REQUIRE_FALSE(redone.is_null());
            CHECK(editor.scene().tree().parent_of(redone) == entity_of(editor, holder));
            CHECK(x_of(redone) == doctest::Approx(5.0f));
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - F639 a broken captured reference cannot count as an unchanged pin") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Follower", "target", scripting::script_field_kind::ENTITY);
        const std::string follower = editor.create_entity("Follower");
        (void) editor.ok(
          "script.attach",
          args({{"entity", follower}, {"className", "Game.Follower"}, {"fields", args({{"target", 0}})}})
        );
        const core::json::document before = value_of(editor, follower, "script");
        const usize entries = editor.context().undo().size();

        // The captured reference names a list element, but the captured script holds a scalar there.
        persist_capture captured = {};
        persist_captured_entry &pinValue = captured.entries.emplace_back();
        pinValue.entry.entity = core::uuid::parse(follower).value();
        pinValue.entry.component = "conjure.scripting.script_component";
        SUBCASE("a component pin") {
            pinValue.entry.scope = persist_scope::COMPONENT;
        }
        SUBCASE("a field pin") {
            pinValue.entry.scope = persist_scope::FIELD;
            pinValue.entry.path = pinValue.entry.component + ".scripts[0].fields.target";
            pinValue.entry.pointer = "/scripts/0/fields/target";
        }
        pinValue.value.component = pinValue.entry.component;
        pinValue.value.value = before;
        pinValue.value.retarget = true;
        pinValue.value.references.push_back({"/scripts/0/fields/target/0", pinValue.entry.entity});

        const persist_report report = persist_list::apply(editor.context(), captured);
        CHECK(report.applied == 0);
        CHECK(report.undoLabel.empty());
        CHECK(editor.context().undo().size() == entries);
        CHECK(value_of(editor, follower, "script") == before);
        REQUIRE(report.skipped.size() == 1);
        CHECK(report.skipped[0].reason == "PATH_NOT_FOUND");
        CHECK(report.skipped[0].message.find("/scripts/0/fields/target/0") != std::string::npos);
    }

    TEST_CASE("persist_list - a script entity field lands on the entity the restore brings back") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Follower", "target", scripting::script_field_kind::ENTITY);
        const std::string follower = editor.create_entity("Follower");
        const std::string anchor = editor.create_entity("Anchor");
        (void) editor.ok("script.attach", args({{"entity", follower}, {"className", "Game.Follower"}}));
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        const std::string target = "script.scripts[0].fields.target";
        (void) editor.ok(
          "component.set",
          args({{"entity", follower}, {"path", target}, {"value", entity_of(editor, spawned).to_u64()}})
        );
        editor.pump(2);
        (void) pin(editor, args({{"entity", follower}, {"component", "script"}}));

        SUBCASE("the referenced entity is pinned") {
            (void) pin(editor, args({{"entity", spawned}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 2);
            REQUIRE(exists(editor, spawned));
            // The restore gave the entity a new id; the script names that one, not the one of the play session.
            CHECK(value_of(editor, follower, target).root().as_u64() == entity_of(editor, spawned).to_u64());
        }
        SUBCASE("the referenced entity is not pinned") {
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 0);
            REQUIRE(stopped.root()["skipped"].size() == 1);
            CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "REFERENCE_NOT_PERSISTED");
            const std::string message = std::string(stopped.root()["skipped"][0]["message"].as_string());
            CHECK(message.find("/scripts/0/fields/target") != std::string::npos);
        }
        SUBCASE("a reference to an entity of the snapshot") {
            (void) editor.ok(
              "component.set",
              args({{"entity", follower}, {"path", target}, {"value", entity_of(editor, anchor).to_u64()}})
            );
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            CHECK(value_of(editor, follower, target).root().as_u64() == entity_of(editor, anchor).to_u64());
        }
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a script entity field follows the entity the redo restores under a new id") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Follower", "target", scripting::script_field_kind::ENTITY);
        const std::string follower = editor.create_entity("Follower");
        // The field is set before play, so the snapshot's script holds it and a field pin has a field to land in.
        (void) editor.ok(
          "script.attach",
          args({{"entity", follower}, {"className", "Game.Follower"}, {"fields", args({{"target", 0}})}})
        );
        const std::string target = "script.scripts[0].fields.target";
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        (void) editor.ok(
          "component.set",
          args({{"entity", follower}, {"path", target}, {"value", entity_of(editor, spawned).to_u64()}})
        );
        editor.pump(2);
        SUBCASE("a component pin") {
            (void) pin(editor, args({{"entity", follower}, {"component", "script"}}));
        }
        SUBCASE("a field pin") {
            const core::json::document pinned = pin(editor, args({{"entity", follower}, {"path", target}}));
            CHECK(pinned.root()["entry"]["scope"].as_string() == "field");
        }
        (void) pin(editor, args({{"entity", spawned}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 2);
        const u64 applied = entity_of(editor, spawned).to_u64();
        CHECK(value_of(editor, follower, target).root().as_u64() == applied);

        (void) editor.ok("history.undo");
        CHECK_FALSE(exists(editor, spawned));
        (void) editor.ok("history.redo");
        REQUIRE(exists(editor, spawned));
        // The undo destroyed the entity and the redo restored it as another entity id: the script names that one.
        const u64 redone = entity_of(editor, spawned).to_u64();
        CHECK(redone != applied);
        CHECK(value_of(editor, follower, target).root().as_u64() == redone);
        // And again, since every redo resolves the guid anew.
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, follower, target).root().as_u64() == entity_of(editor, spawned).to_u64());
    }
#endif

    TEST_CASE("persist_list - pins a children pin took in during play go with it, applied or skipped") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string wanderer = editor.create_entity("Wanderer");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", wanderer}, {"path", "transform.position"}}));
        (void) pin(editor, args({{"entity", parent}, {"children", true}}));
        // Not inside the subtree when pinned, inside it at the stop.
        (void) editor.ok("entity.set_parent", args({{"entity", wanderer}, {"parent", parent}}));
        move(editor, wanderer, 0.0f, 2.0f, 0.0f);

        SUBCASE("the children pin applies: both count as applied") {
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 2);
            CHECK(stopped.root()["skipped"].size() == 0);
            CHECK(parent_of(editor, wanderer) == parent);
            CHECK(position_of(editor, wanderer).root()[1].as_f32() == doctest::Approx(2.0f));
        }
        SUBCASE("the children pin cannot be read: both are reported") {
            // A play-created entity whose layer only a raw write could set: it cannot be captured to come back.
            const std::string broken = editor.create_entity("Broken", parent);
            (void) editor.ok("component.add", args({{"entity", broken}, {"type", "layer"}}));
            scene::layer *layer = editor.scene().world().get<scene::layer>(entity_of(editor, broken));
            REQUIRE(layer != nullptr);
            layer->index = 40;
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 0);
            REQUIRE(stopped.root()["skipped"].size() == 2);
            CHECK(stopped.root()["skipped"][0]["entity"].as_string() == parent);
            CHECK(stopped.root()["skipped"][1]["entity"].as_string() == wanderer);
            const core::json::value skipped = stopped.root()["skipped"];
            CHECK(skipped[0]["reason"].as_string() == skipped[1]["reason"].as_string());
            CHECK(parent_of(editor, wanderer).empty());
        }
    }

    TEST_CASE("persist_list - an open transaction does not swallow the persist entry") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Dragged");
        (void) editor.ok("play.start");
        // A gizmo drag the stop interrupts: its transaction is still open when play.stop runs.
        (void) editor.ok("editor.begin_transaction", args({{"label", "Move"}}));
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 6.0f, 0.0f, 0.0f);
        const usize entries = editor.context().undo().size();
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["undoLabel"].as_string() == "Persist from play (1)");
        CHECK(editor.context().undo().size() == entries + 1);
        CHECK(last_label(editor) == "Persist from play (1)");
        CHECK(editor.context().undo().has_transaction(editor.client_id()));
        (void) editor.ok("editor.end_transaction");
        // The transaction recorded nothing of the persist, so it adds no entry of its own.
        CHECK(editor.context().undo().size() == entries + 1);
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(0.0f));
    }

    TEST_CASE("persist_list - the selection of before play is restored after the apply") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string doomed = editor.create_entity("Doomed", parent);
        const std::string kept = editor.create_entity("Kept");
        (void) editor.ok("selection.set", args({{"entities", core::json::array({kept, doomed})}}));
        (void) editor.ok("play.start");
        (void) editor.ok("entity.destroy", args({{"entity", doomed}}));
        (void) editor.ok("selection.clear");
        (void) pin(editor, args({{"entity", parent}, {"children", true}}));
        editor.clear_events();
        (void) editor.ok("play.stop");
        CHECK_FALSE(exists(editor, doomed));
        const core::json::document selection = editor.ok("selection.get");
        REQUIRE(selection.root()["guids"].size() == 1);
        CHECK(selection.root()["guids"][0].as_string() == kept);
        // The last selection.changed comes after the apply.
        const std::vector<std::string> names = event_names(editor);
        const auto applied = std::find(names.begin(), names.end(), "persist.applied");
        const auto lastSelection = std::find(names.rbegin(), names.rend(), "selection.changed");
        REQUIRE(applied != names.end());
        REQUIRE(lastSelection != names.rend());
        CHECK(applied - names.begin() < names.rend() - lastSelection - 1);
    }

    TEST_CASE("persist_list - quitting with saveChanges while playing writes the pinned value") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 0.0f, 0.0f, 9.0f);
        (void) editor.ok("editor.quit", args({{"saveChanges", true}}));
        CHECK(editor.context().play().is_editing());
        CHECK_FALSE(editor.context().scene_dirty());
        const core::json::document saved = saved_position(editor, guid);
        REQUIRE(saved.root().is_array());
        CHECK(saved.root()[2].as_f32() == doctest::Approx(9.0f));
    }

    TEST_CASE("persist_list - a module unload or reload while playing applies the pins before it saves") {
        editor_test::headless_editor editor = {};
        // A manifest-only plugin: module.unload and module.reload refuse the engine modules a headless editor has.
        modules::module_manager &manager = *editor.context().modules();
        modules::static_module_desc desc = {};
        desc.identifier = "persist_plugin";
        desc.manifestJson =
          R"({"schema": 1, "name": "test.persist_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        const std::string guid = editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 0.0f, 0.0f, 7.0f);
        editor.clear_events();
        std::string_view command = "";
        SUBCASE("module.unload") {
            command = "module.unload";
        }
        SUBCASE("module.reload") {
            command = "module.reload";
        }
        (void) editor.ok(command, args({{"name", "test.persist_plugin"}}));
        CHECK(editor.context().play().is_editing());
        CHECK(editor.context().play().persisted().empty());
        CHECK(position_of(editor, guid).root()[2].as_f32() == doctest::Approx(7.0f));
        CHECK(last_label(editor) == "Persist from play (1)");
        CHECK(find_event(editor, "persist.applied") != nullptr);
        // The save before the module leaves wrote the pinned value.
        CHECK_FALSE(editor.context().scene_dirty());
        const core::json::document saved = saved_position(editor, guid);
        REQUIRE(saved.root().is_array());
        CHECK(saved.root()[2].as_f32() == doctest::Approx(7.0f));
    }

    TEST_CASE("persist_list - stop() without a mode discards the pins") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 5.0f, 0.0f, 0.0f);
        const usize entries = editor.context().undo().size();
        editor.clear_events();
        CONJURE_REQUIRE_OK(editor.context().play().stop());
        CHECK(editor.context().play().persisted().empty());
        CHECK(editor.context().play().last_persist_report().applied == 0);
        CHECK(editor.context().undo().size() == entries);
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(0.0f));
        CHECK(find_event(editor, "persist.applied") == nullptr);
        CHECK(find_event(editor, "persist.changed") != nullptr);
    }

    TEST_CASE("persist_list - the project.open restart discards the pins") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", args({{"path", other.generic_string()}, {"name", "Second"}}));
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        move(editor, guid, 5.0f, 0.0f, 0.0f);
        editor.clear_events();
        // The host's request skips project.open's play-state check: the restart itself stops play, before the old
        // scene is thrown away, so applying the pins would only cost a persist entry on a scene that is gone.
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Second");
        CHECK(editor.context().play().is_editing());
        CHECK(editor.context().play().persisted().empty());
        CHECK(editor.context().play().last_persist_report().applied == 0);
        CHECK(editor.context().play().last_persist_report().skipped.empty());
        CHECK(find_event(editor, "persist.applied") == nullptr);
        CHECK(find_event(editor, "persist.changed") != nullptr);
    }

    TEST_CASE("persist_list - a pin whose commands fail at stop is taken back, the others apply") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string follower = editor.create_entity("Follower");
        const std::string anchor = editor.create_entity("Anchor");
        const std::string holder = editor.create_entity("Holder");
        const std::string moved = editor.create_entity("Moved");
        (void) editor.ok("component.add", args({{"entity", follower}, {"type", "test.follow"}}));
        set_target(editor, follower, anchor);
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "layer"}}));
        const editor_test::editor_snapshot edited = editor_test::capture_snapshot(editor);
        (void) editor.ok("play.start");
        move(editor, moved, 0.0f, 3.0f, 0.0f);
        (void) pin(editor, args({{"entity", moved}, {"path", "transform.position"}}));

        SUBCASE("a value pin: only its own commands are taken back") {
            write_raw_layer(editor, holder, 40);
            (void) pin(editor, args({{"entity", holder}, {"component", "layer"}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            REQUIRE(stopped.root()["skipped"].size() == 1);
            const core::json::value skipped = stopped.root()["skipped"][0];
            CHECK(skipped["entity"].as_string() == holder);
            CHECK(skipped["component"].as_string() == "conjure.scene.layer");
            CHECK(skipped["reason"].as_string() == "INVALID_ARGS");
            CHECK_FALSE(skipped["message"].as_string().empty());
        }
        SUBCASE("an entity pin that restored entities: the apply starts over without it") {
            const std::string spawned = editor.create_entity("Spawned", holder);
            set_target(editor, follower, spawned);
            write_raw_layer(editor, holder, 40);
            // Follower comes first in the hierarchy: its value, naming Spawned, would be written before Holder's pin
            // fails and takes Spawned away again.
            (void) pin(editor, args({{"entity", follower}}));
            (void) pin(editor, args({{"entity", holder}, {"children", true}}));
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 1);
            REQUIRE(stopped.root()["skipped"].size() == 2);
            const core::json::value dependent = stopped.root()["skipped"][0];
            CHECK(dependent["entity"].as_string() == follower);
            CHECK(dependent["reason"].as_string() == "REFERENCE_NOT_PERSISTED");
            CHECK(std::string(dependent["message"].as_string()).find(spawned) != std::string::npos);
            const core::json::value failed = stopped.root()["skipped"][1];
            CHECK(failed["entity"].as_string() == holder);
            CHECK(failed["reason"].as_string() == "INVALID_ARGS");
            // Nothing of either pin is in the scene: no restored child, no reference to it.
            CHECK_FALSE(exists(editor, spawned));
            CHECK(value_of(editor, follower, "test.follow.target").root().as_string() == anchor);
        }

        // The failed pin left the snapshot's value; the other pin's value landed, and its entry undoes and redoes
        // exactly.
        CHECK(value_of(editor, holder, "layer.index").root().as_u64() == 0);
        CHECK(position_of(editor, moved).root()[1].as_f32() == doctest::Approx(3.0f));
        CHECK(last_label(editor) == "Persist from play (1)");
        const editor_test::editor_snapshot persisted = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(edited == undone, editor_test::describe_difference(edited, undone));
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(persisted == redone, editor_test::describe_difference(persisted, redone));
    }

    TEST_CASE("persist_list - a pin whose restore fails takes back the entities it already restored") {
        editor_test::headless_editor editor = {};
        const std::string ghost = editor.create_entity("Ghost");
        const std::string moved = editor.create_entity("Moved");
        // A play-created entity as capture keeps it: the entity alone in the prefab format, gone after the restore.
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_entity(editor.scene(), entity_of(editor, ghost), out));
        const core::result<core::json::document> archive = core::json::document::parse(out.finish());
        CONJURE_REQUIRE_OK(archive);
        (void) editor.ok("entity.destroy", args({{"entity", ghost}}));
        const protocol_error_code refused =
          editor.fail("entity.restore", args({{"archive", core::json::document::object()}}));
        core::json::document transform = value_of(editor, moved, "transform");
        CHECK(transform.set_pointer("/position/1", 4.0f));
        const editor_test::editor_snapshot edited = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        persist_capture captured = {};
        persist_captured_entry restoring = {};
        restoring.entry.entity = core::uuid::parse(ghost).value();
        restoring.entry.scope = persist_scope::ENTITY;
        restoring.entry.children = true;
        persist_member first = {};
        first.guid = restoring.entry.entity;
        first.inSnapshot = false;
        first.archive = archive.value();
        persist_member broken = {};
        broken.guid = core::uuid(77, 78);
        broken.parent = first.guid;
        broken.inSnapshot = false;
        broken.archive = core::json::document::object();
        restoring.members.push_back(std::move(first));
        restoring.members.push_back(std::move(broken));
        persist_captured_entry value = {};
        value.entry.entity = core::uuid::parse(moved).value();
        value.entry.scope = persist_scope::COMPONENT;
        value.entry.component = "conjure.scene.local_transform";
        value.value.component = "conjure.scene.local_transform";
        value.value.value = transform;
        captured.entries.push_back(std::move(restoring));
        captured.entries.push_back(std::move(value));

        const persist_report report = persist_list::apply(editor.context(), captured);
        CHECK(report.applied == 1);
        REQUIRE(report.skipped.size() == 1);
        CHECK(report.skipped[0].entity == core::uuid::parse(ghost).value());
        CHECK(report.skipped[0].reason == to_string(refused));
        CHECK(report.undoLabel == "Persist from play (1)");
        // The first member came back before the second failed; the pin took it away again.
        CHECK_FALSE(exists(editor, ghost));
        CHECK(position_of(editor, moved).root()[1].as_f32() == doctest::Approx(4.0f));
        CHECK(editor.context().undo().size() == entries + 1);
        const editor_test::editor_snapshot persisted = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(edited == undone, editor_test::describe_difference(edited, undone));
        (void) editor.ok("history.redo");
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(persisted == redone, editor_test::describe_difference(persisted, redone));
        CHECK_FALSE(exists(editor, ghost));
    }

    /*-----------------------------------------------------------------------*/
    // The list itself

    TEST_CASE("persist_list - pin validation answers the error codes of component.set") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        // A disabled child holds the parent link and the disabled tag, its own child the inactive tag.
        const std::string child = editor.create_entity("Child", guid);
        const std::string grandchild = editor.create_entity("Grandchild", child);
        (void) editor.ok("entity.set_enabled", args({{"entity", child}, {"enabled", false}}));
        (void) editor.ok("play.start");
        CHECK(editor.fail("play.persist", args({{"entity", "Nobody"}})) == protocol_error_code::ENTITY_NOT_FOUND);
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"path", "transform.nope"}})) ==
          protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"path", "transform..x"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"component", "camera"}})) ==
          protocol_error_code::COMPONENT_NOT_FOUND);
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"component", "no_such_type"}})) ==
          protocol_error_code::TYPE_NOT_FOUND);
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"component", "transform"}, {"children", true}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "play.persist",
          args({{"entity", guid}, {"component", "name"}, {"path", "transform.position"}})
        ) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("play.persist", args({{"entity", guid}, {"bogus", 1}})) == protocol_error_code::INVALID_ARGS);

        // Identity, parent link and enabled flag belong to the entity, whole or by a field; the transient and hidden
        // types to no pin. Each entity holds the type it is asked for, so only the refusal keeps the pin out.
        ecs::world &world = editor.scene().world();
        const ecs::component_id unresolved =
          world.registry().find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
        CONJURE_REQUIRE_OK(world.add_raw(entity_of(editor, child), unresolved));
        struct refused_pin {
            std::string entity = "";
            std::string_view type = "";             // the registered name the request resolves to
            std::string_view component = "";
            std::string_view path = "";
        };
        const std::array<refused_pin, 8> refused = {
          refused_pin{guid, "conjure.scene.guid", "guid", ""},
          refused_pin{child, "conjure.scene.parent", "parent", ""},
          refused_pin{child, "conjure.scene.parent", "", "parent.siblingIndex"},
          refused_pin{child, "conjure.scene.disabled", "disabled", ""},
          refused_pin{child, "conjure.scene.disabled", "conjure.scene.disabled", ""},
          refused_pin{child, "conjure.scene.world_transform", "conjure.scene.world_transform", ""},
          refused_pin{grandchild, "conjure.scene.inactive", "conjure.scene.inactive", ""},
          refused_pin{child, ecs::UNRESOLVED_COMPONENTS_NAME, ecs::UNRESOLVED_COMPONENTS_NAME, ""},
        };
        for (const refused_pin &one : refused) {
            CAPTURE(one.type);
            CAPTURE(one.path);
            REQUIRE(world.has_raw(entity_of(editor, one.entity), world.registry().find(core::string_id(one.type))));
            core::json::document request = args({{"entity", one.entity}});
            if (!one.component.empty()) {
                request.set("component", one.component);
            }
            if (!one.path.empty()) {
                request.set("path", one.path);
            }
            CHECK(editor.fail("play.persist", std::move(request)) == protocol_error_code::INVALID_ARGS);
        }
        CHECK(editor.context().play().persisted().empty());

        // A component and a path that agree are fine.
        (void) pin(editor, args({{"entity", guid}, {"component", "transform"}, {"path", "transform.position"}}));
        CHECK(editor.context().play().persisted().size() == 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - unpin removes by entity, component, path or all") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        (void) editor.ok("component.add", args({{"entity", first}, {"type", "sprite"}}));
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", first}, {"path", "transform.position"}}));
        (void) pin(editor, args({{"entity", first}, {"component", "sprite"}}));
        (void) pin(editor, args({{"entity", second}}));
        const u64 version = editor.context().play().persisted().version();
        editor.clear_events();

        // Spelled another way, the same field.
        CHECK(editor.ok("play.unpersist", args({{"entity", first}, {"path", "conjure.scene.local_transform.position"}}))
          .root()["removed"].as_u64() == 1);
        CHECK(editor.context().play().persisted().version() > version);
        REQUIRE(find_event(editor, "persist.changed") != nullptr);
        CHECK(find_event(editor, "persist.changed")->data.root()["entries"].size() == 2);
        // Nothing matches: no error, nothing removed, nothing announced.
        editor.clear_events();
        CHECK(editor.ok("play.unpersist", args({{"entity", second}, {"component", "transform"}})).root()["removed"]
          .as_u64() == 0);
        CHECK(find_event(editor, "persist.changed") == nullptr);
        CHECK(editor.ok("play.unpersist", args({{"entity", first}, {"all", true}})).root()["removed"].as_u64() == 1);
        CHECK(editor.fail("play.unpersist", args({{"component", "sprite"}})) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("play.unpersist", args({{"all", true}, {"component", "sprite"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("play.unpersist", args({{"entity", second}, {"path", "transform.nope"}})) ==
          protocol_error_code::PATH_NOT_FOUND);
        // A pin on an entity destroyed during play is still named by its guid.
        (void) editor.ok("entity.destroy", args({{"entity", second}}));
        CHECK(editor.ok("play.unpersist", args({{"entity", second}})).root()["removed"].as_u64() == 1);
        (void) pin(editor, args({{"entity", first}}));
        const core::json::document cleared = editor.ok("play.unpersist", args({{"all", true}}));
        CHECK(cleared.root()["removed"].as_u64() == 1);
        CHECK(cleared.root()["entries"].size() == 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - a vector element named by its member or by its index is one pin") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("play.start");
        // The two spellings are stored apart but resolve to one JSON pointer, which is what the list compares.
        struct spelling_order {
            std::string_view first = "";
            std::string_view second = "";
            std::string_view stored = "";           // the path of the pin the first spelling made
        };
        const std::array<spelling_order, 2> orders = {
          spelling_order{"transform.position.x", "transform.position[0]", "conjure.scene.local_transform.position.x"},
          spelling_order{"transform.position[0]", "transform.position.x", "conjure.scene.local_transform.position[0]"},
        };
        for (const spelling_order &order : orders) {
            const std::string_view first = order.first;
            const std::string_view second = order.second;
            CAPTURE(first);
            const core::json::document pinned = pin(editor, args({{"entity", guid}, {"path", first}}));
            CHECK(pinned.root()["added"].as_bool());
            CHECK(pinned.root()["entry"]["path"].as_string() == order.stored);
            editor.clear_events();
            const core::json::document again = pin(editor, args({{"entity", guid}, {"path", second}}));
            CHECK_FALSE(again.root()["added"].as_bool());
            CHECK(again.root()["entry"]["path"].as_string() == order.stored);
            CHECK(editor.context().play().persisted().size() == 1);
            CHECK(find_event(editor, "persist.changed") == nullptr);
            // Unpinned by the other spelling.
            const core::json::document removed =
              editor.ok("play.unpersist", args({{"entity", guid}, {"path", second}}));
            CHECK(removed.root()["removed"].as_u64() == 1);
            CHECK(editor.context().play().persisted().empty());
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_list - a component removed during play is skipped, a field of a new component promoted") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", args({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"component", "sprite"}}));
        (void) editor.ok("component.remove", args({{"entity", guid}, {"type", "sprite"}}));
        // A field of a component the entity did not have before play becomes the component.
        (void) editor.ok("component.add", args({{"entity", guid}, {"type", "test.follow"}}));
        (void) editor.ok("component.set", args({{"entity", guid}, {"path", "test.follow.weight"}, {"value", 4}}));
        const core::json::document promoted = pin(editor, args({{"entity", guid}, {"path", "test.follow.weight"}}));
        CHECK(promoted.root()["promoted"].as_bool());
        CHECK(promoted.root()["entry"]["scope"].as_string() == "component");
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        REQUIRE(stopped.root()["skipped"].size() == 1);
        CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "COMPONENT_REMOVED");
        // The removal itself was not pinned: the sprite is back with the restore; the new component came along.
        (void) editor.ok("component.get", args({{"entity", guid}, {"path", "sprite"}}));
        CHECK(editor.ok("component.get", args({{"entity", guid}, {"path", "test.follow.weight"}})).root()["value"]
          .as_u64() == 4);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a path that no longer resolves at stop is skipped") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", args({{"entity", guid}, {"className", "Game.Mover"}}));
        (void) editor.ok("component.set", args({{"entity", guid}, {"path", "script.scripts[0].fields"}, {"value", args({
          {"speed", 1},
        })}}));
        (void) editor.ok("play.start");
        (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}}));
        (void) editor.ok("component.set", args({{"entity", guid}, {"path", "script"}, {"value", args({
          {"scripts", core::json::document::array()},
        })}}));
        const core::json::document stopped = editor.ok("play.stop");
        REQUIRE(stopped.root()["skipped"].size() == 1);
        CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "PATH_NOT_FOUND");
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - a field pin on a script field never set while editing is applied at stop") {
        editor_test::headless_editor editor = {};
        register_script_class(
          editor,
          "Game.Tuned",
          {{"speed", scripting::script_field_kind::INT32}, {"target", scripting::script_field_kind::ENTITY}}
        );
        const std::string tuned = editor.create_entity("Tuned");
        const std::string anchor = editor.create_entity("Anchor");
        const u64 anchorId = entity_of(editor, anchor).to_u64();
        // Only the target is set while editing: the edited script holds no speed, the class default stays.
        (void) editor.ok("script.attach", args({{"entity", tuned}, {"className", "Game.Tuned"}}));
        (void) editor.ok(
          "component.set",
          args({{"entity", tuned}, {"path", "script.scripts[0].fields"}, {"value", args({{"target", anchorId}})}})
        );
        const std::string speed = "script.scripts[0].fields.speed";
        const std::string target = "script.scripts[0].fields.target";
        REQUIRE_FALSE(value_of(editor, tuned, "script").root()["scripts"][0]["fields"].contains("speed"));
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        editor.pump(2);
        // A running script lists every field of its class, so the field can be pinned and set.
        REQUIRE(value_of(editor, tuned, "script").root()["scripts"][0]["fields"].contains("speed"));
        (void) pin(editor, args({{"entity", tuned}, {"path", speed}}));
        (void) editor.ok("component.set", args({{"entity", tuned}, {"path", speed}, {"value", 7}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(stopped.root()["skipped"].size() == 0);
        CHECK(editor.context().undo().entries().size() == entries + 1);
        CHECK(last_label(editor) == "Persist from play (1)");
        CHECK(value_of(editor, tuned, speed).root().as_i64() == 7);
        // The field went into the edited script; what else it holds is as it was (the restore gave the anchor a new
        // entity id, which the script names).
        CHECK(value_of(editor, tuned, target).root().as_u64() == entity_of(editor, anchor).to_u64());

        (void) editor.ok("history.undo");
        CHECK_FALSE(value_of(editor, tuned, "script").root()["scripts"][0]["fields"].contains("speed"));
        CHECK(value_of(editor, tuned, target).root().as_u64() == entity_of(editor, anchor).to_u64());
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, tuned, speed).root().as_i64() == 7);
        CHECK(value_of(editor, tuned, target).root().as_u64() == entity_of(editor, anchor).to_u64());
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a never-set script field and its component keep their entity references through redo") {
        editor_test::headless_editor editor = {};
        register_script_class(
          editor,
          "Game.Tuned",
          {{"target", scripting::script_field_kind::ENTITY}, {"aim", scripting::script_field_kind::ENTITY}}
        );
        const std::string tuned = editor.create_entity("Tuned");
        // The target is set while editing, the aim is not: the edited script holds only the target.
        (void) editor.ok(
          "script.attach",
          args({{"entity", tuned}, {"className", "Game.Tuned"}, {"fields", args({{"target", 0}})}})
        );
        const std::string target = "script.scripts[0].fields.target";
        const std::string aim = "script.scripts[0].fields.aim";
        REQUIRE_FALSE(value_of(editor, tuned, "script").root()["scripts"][0]["fields"].contains("aim"));
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        const u64 spawnedId = entity_of(editor, spawned).to_u64();
        (void) editor.ok("component.set", args({{"entity", tuned}, {"path", target}, {"value", spawnedId}}));
        (void) editor.ok("component.set", args({{"entity", tuned}, {"path", aim}, {"value", spawnedId}}));
        editor.pump(2);
        // The target pin applies first, then the aim's writes the whole component, the target in it: both the
        // component's own reference and the field's must follow the entity a redo restores.
        (void) pin(editor, args({{"entity", tuned}, {"path", target}}));
        (void) pin(editor, args({{"entity", tuned}, {"path", aim}}));
        (void) pin(editor, args({{"entity", spawned}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 3);
        CHECK(stopped.root()["skipped"].size() == 0);
        const u64 applied = entity_of(editor, spawned).to_u64();
        CHECK(value_of(editor, tuned, target).root().as_u64() == applied);
        CHECK(value_of(editor, tuned, aim).root().as_u64() == applied);

        (void) editor.ok("history.undo");
        CHECK_FALSE(exists(editor, spawned));
        CHECK_FALSE(value_of(editor, tuned, "script").root()["scripts"][0]["fields"].contains("aim"));
        (void) editor.ok("history.redo");
        REQUIRE(exists(editor, spawned));
        const u64 redone = entity_of(editor, spawned).to_u64();
        CHECK(redone != applied);
        CHECK(value_of(editor, tuned, target).root().as_u64() == redone);
        CHECK(value_of(editor, tuned, aim).root().as_u64() == redone);
        // And again, since every redo resolves the guids anew.
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, tuned, target).root().as_u64() == entity_of(editor, spawned).to_u64());
        CHECK(value_of(editor, tuned, aim).root().as_u64() == entity_of(editor, spawned).to_u64());
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - an element pin of a script list or vector field never set while editing is skipped") {
        editor_test::headless_editor editor = {};
        register_script_class(
          editor,
          "Game.Path",
          {{"tags", scripting::script_field_kind::LIST}, {"offset", scripting::script_field_kind::VEC3}}
        );
        const std::string guid = editor.create_entity("Path");
        (void) editor.ok("script.attach", args({{"entity", guid}, {"className", "Game.Path"}}));
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        editor.pump(2);
        (void) editor.ok("component.set", args({
          {"entity", guid},
          {"path", "script.scripts[0].fields.tags"},
          {"value", core::json::array({4, 5})},
        }));
        (void) editor.ok("component.set", args({
          {"entity", guid},
          {"path", "script.scripts[0].fields.offset"},
          {"value", position(0.0f, 2.0f, 0.0f)},
        }));
        editor.pump(2);
        (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields.tags[1]"}}));
        (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields.offset[1]"}}));
        const core::json::document stopped = editor.ok("play.stop");
        // The edited script has no list or vector to put one element into: building one would make an object keyed
        // by the index, which the next play would throw away.
        CHECK(stopped.root()["applied"].as_u64() == 0);
        REQUIRE(stopped.root()["skipped"].size() == 2);
        for (const core::json::value skip : stopped.root()["skipped"]) {
            CHECK(skip["reason"].as_string() == "PATH_NOT_FOUND");
        }
        const core::json::document script = value_of(editor, guid, "script");
        CHECK_FALSE(script.root()["scripts"][0]["fields"].contains("tags"));
        CHECK_FALSE(script.root()["scripts"][0]["fields"].contains("offset"));
        CHECK(stopped.root()["undoLabel"].as_string().empty());
        CHECK(editor.context().undo().entries().size() == entries);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a field pin of a script that play replaced by another class is skipped") {
        editor_test::headless_editor editor = {};
        constexpr scripting::script_field_kind INT32 = scripting::script_field_kind::INT32;
        register_script_classes(editor, {
          script_class("Game.A", {{"aspeed", INT32}, {"speed", INT32}}),
          script_class("Game.B", {{"bspeed", INT32}, {"speed", INT32}}),
        });
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok(
          "script.attach",
          args({{"entity", guid}, {"className", "Game.A"}, {"fields", args({{"speed", 1}})}})
        );
        const core::json::document before = value_of(editor, guid, "script");
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        // Play puts a Game.B where the Game.A was.
        const core::json::document replaced = core::json::object({{"class", "Game.B"}, {"fields", args({
          {"bspeed", 5},
          {"speed", 9},
        })}});
        core::json::document scripts = core::json::document::array();
        scripts.push_back(replaced);
        (void) editor.ok("component.set", args({{"entity", guid}, {"path", "script"}, {"value", args({
          {"scripts", scripts},
        })}}));
        editor.pump(2);
        SUBCASE("a field the restored class lacks") {
            (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields.bspeed"}}));
        }
        SUBCASE("a field of the same name in both classes") {
            (void) pin(editor, args({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}}));
        }
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 0);
        REQUIRE(stopped.root()["skipped"].size() == 1);
        CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "PATH_NOT_FOUND");
        const std::string message = std::string(stopped.root()["skipped"][0]["message"].as_string());
        CHECK(message.find("Game.A") != std::string::npos);
        CHECK(message.find("Game.B") != std::string::npos);
        // The restored Game.A is as it was before play, and no entry was pushed.
        CHECK(value_of(editor, guid, "script") == before);
        CHECK(editor.context().undo().entries().size() == entries);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a field pin inside a script added during play is skipped with PATH_NOT_FOUND") {
        editor_test::headless_editor editor = {};
        register_script_classes(editor, {
          script_class("Game.Mover", {{"speed", scripting::script_field_kind::INT32}}),
          script_class("Game.Runner", {{"speed", scripting::script_field_kind::INT32}}),
        });
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", args({{"entity", guid}, {"className", "Game.Mover"}}));
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        // A second script on the same component: the snapshot's component has no second entry for the field.
        (void) editor.ok("script.attach", args({{"entity", guid}, {"className", "Game.Runner"}}));
        editor.pump(2);
        REQUIRE(value_of(editor, guid, "script").root()["scripts"].size() == 2);
        const std::string speed = "script.scripts[1].fields.speed";
        const core::json::document pinned = pin(editor, args({{"entity", guid}, {"path", speed}}));
        CHECK(pinned.root()["entry"]["scope"].as_string() == "field");
        (void) editor.ok("component.set", args({{"entity", guid}, {"path", speed}, {"value", 3}}));
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 0);
        REQUIRE(stopped.root()["skipped"].size() == 1);
        CHECK(stopped.root()["skipped"][0]["reason"].as_string() == "PATH_NOT_FOUND");
        // Nothing was written: the edited script is alone on the component, and no entry was pushed.
        CHECK(value_of(editor, guid, "script").root()["scripts"].size() == 1);
        CHECK(stopped.root()["undoLabel"].as_string().empty());
        CHECK(editor.context().undo().entries().size() == entries);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_list - a pinned script component does not come back marked as started or created") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Mover", "speed", scripting::script_field_kind::INT32);
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", args({{"entity", guid}, {"className", "Game.Mover"}}));
        (void) editor.ok("play.start");
        editor.pump(3);
        // The running script is created and started; that is the runtime's state, not a value to keep: written back,
        // the next play would skip its OnStart and run OnReload in place of OnCreate.
        const core::json::document running = value_of(editor, guid, "script");
        REQUIRE(running.root()["scripts"][0]["started"].as_bool());
        REQUIRE(running.root()["scripts"][0]["created"].as_bool());
        (void) pin(editor, args({{"entity", guid}, {"component", "script"}}));
        (void) editor.ok(
          "component.set",
          args({{"entity", guid}, {"path", "script.scripts[0].fields"}, {"value", args({{"speed", 2}})}})
        );
        (void) editor.ok("play.stop");
        const core::json::document script = editor.ok("component.get", args({{"entity", guid}, {"path", "script"}}));
        REQUIRE(script.root()["value"]["scripts"].size() == 1);
        CHECK_FALSE(script.root()["value"]["scripts"][0].contains("started"));
        CHECK_FALSE(script.root()["value"]["scripts"][0].contains("created"));
        CHECK(script.root()["value"]["scripts"][0]["fields"]["speed"].as_i64() == 2);
    }
#endif

    TEST_CASE("persist_list - play.persisted reports the value now and before play") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        (void) pin(editor, args({{"entity", guid}, {"path", "transform.position.x"}}));
        (void) pin(editor, args({{"entity", spawned}}));
        move(editor, guid, 3.0f, 0.0f, 0.0f);
        const core::json::document listed = editor.ok("play.persisted");
        REQUIRE(listed.root()["entries"].size() == 2);
        const core::json::value field = listed.root()["entries"][0];
        CHECK(field["name"].as_string() == "Thing");
        CHECK(field["alive"].as_bool());
        CHECK(field["inSnapshot"].as_bool());
        CHECK(field["current"].as_f32() == doctest::Approx(3.0f));
        CHECK(field["before"].as_f32() == doctest::Approx(0.0f));
        const core::json::value entity = listed.root()["entries"][1];
        CHECK(entity["scope"].as_string() == "entity");
        CHECK_FALSE(entity["inSnapshot"].as_bool(true));
        CHECK(entity["current"].is_null());
        CHECK(entity["before"].is_null());
        (void) editor.ok("entity.destroy", args({{"entity", guid}}));
        const core::json::document after = editor.ok("play.persisted");
        const core::json::value gone = after.root()["entries"][0];
        CHECK_FALSE(gone["alive"].as_bool(true));
        CHECK(gone["current"].is_null());
        CHECK(gone["before"].as_f32() == doctest::Approx(0.0f));
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - F759 old and short script singles do not create a Persist change") {
        using enum scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Precision", {{"speed", FLOAT}, {"weight", DOUBLE}});
        const std::string guid = editor.create_entity("Scripted");
        constexpr f64 WIDENED = static_cast<f64>(0.1f);
        f64 stored = WIDENED;
        SUBCASE("an older prefab") {
            stored = WIDENED;
        }
        SUBCASE("a freshly saved scene") {
            stored = 0.1;
        }
        (void) editor.ok("script.attach", args({
          {"entity", guid},
          {"className", "Game.Precision"},
          {"fields", args({{"speed", stored}, {"weight", WIDENED}})},
        }));
        const usize entries = editor.context().undo().size();
        (void) editor.ok("play.start");
        editor.pump(3);
        (void) pin(editor, args({{"entity", guid}, {"component", "script"}}));
        const auto pins = editor.ok("play.persisted");
        REQUIRE(pins.root()["entries"].size() == 1);
        const auto entry = pins.root()["entries"][0];
        CHECK(entry["current"] == entry["before"]);
        CHECK(entry["changedBy"].as_string() == "none");
        const auto fields = entry["current"]["scripts"][0]["fields"];
        CHECK(fields["speed"].as_f64() == 0.1);
        CHECK(fields["weight"].as_f64() == WIDENED);
        const auto stopped = editor.ok("play.stop");
        CHECK(stopped.root()["skipped"].size() == 0);
        CHECK(stopped.root()["undoLabel"].as_string().empty());
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("persist_list - play.persisted leaves the started and created flags of a running script out") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Mover", "speed", scripting::script_field_kind::INT32);
        const std::string guid = editor.create_entity("Scripted");
        // Every field set before play: a running script's JSON lists each field of its class, the snapshot's only
        // the fields set while editing.
        (void) editor.ok(
          "script.attach",
          args({{"entity", guid}, {"className", "Game.Mover"}, {"fields", args({{"speed", 5}})}})
        );
        (void) editor.ok("play.start");
        editor.pump(3);
        const core::json::document running = value_of(editor, guid, "script");
        REQUIRE(running.root()["scripts"][0]["started"].as_bool());
        REQUIRE(running.root()["scripts"][0]["created"].as_bool());
        (void) pin(editor, args({{"entity", guid}, {"component", "script"}}));
        // A script play did not change reads the same now and before play: started and created are runtime state.
        const core::json::document unchanged = editor.ok("play.persisted");
        REQUIRE(unchanged.root()["entries"].size() == 1);
        const core::json::value entry = unchanged.root()["entries"][0];
        REQUIRE(entry["current"]["scripts"].size() == 1);
        CHECK_FALSE(entry["current"]["scripts"][0].contains("started"));
        CHECK_FALSE(entry["current"]["scripts"][0].contains("created"));
        CHECK(entry["current"] == entry["before"]);
        // A field play changed still shows.
        (void) editor.ok(
          "component.set",
          args({{"entity", guid}, {"path", "script.scripts[0].fields"}, {"value", args({{"speed", 2}})}})
        );
        const core::json::document changed = editor.ok("play.persisted");
        const core::json::value after = changed.root()["entries"][0];
        CHECK(after["current"]["scripts"][0]["fields"]["speed"].as_i64() == 2);
        CHECK_FALSE(after["current"] == after["before"]);
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("persist_list - scope names, wire forms and the dropped report") {
        CHECK(to_string(persist_scope::FIELD) == "field");
        CHECK(to_string(persist_scope::COMPONENT) == "component");
        CHECK(to_string(persist_scope::ENTITY) == "entity");
        persist_entry entry = {};
        entry.entity = core::uuid(1, 2);
        entry.scope = persist_scope::FIELD;
        entry.component = "conjure.scene.local_transform";
        entry.path = "conjure.scene.local_transform.position";
        entry.pointer = "/position";
        entry.clientId = 7;
        entry.pinnedAtFrame = 42;
        const core::json::document wire = to_json(entry);
        CHECK(wire.root()["entity"].as_string() == entry.entity.to_string());
        CHECK(wire.root()["scope"].as_string() == "field");
        CHECK(wire.root()["path"].as_string() == entry.path);
        CHECK(wire.root()["clientId"].as_u64() == 7);
        CHECK(wire.root()["pinnedAtFrame"].as_u64() == 42);
        CHECK_FALSE(wire.root().contains("pointer"));

        persist_capture captured = {};
        persist_captured_entry kept = {};
        kept.entry = entry;
        persist_entry inside = entry;
        inside.entity = core::uuid(3, 4);
        kept.covered.push_back(inside);
        captured.entries.push_back(std::move(kept));
        persist_skip early = {};
        early.entity = core::uuid(5, 6);
        early.reason = "ENTITY_DESTROYED";
        captured.skipped.push_back(early);
        const persist_report dropped = persist_list::drop(captured, "no scene");
        CHECK(dropped.applied == 0);
        CHECK(dropped.undoLabel.empty());
        REQUIRE(dropped.skipped.size() == 3);
        CHECK(dropped.skipped[0].reason == "ENTITY_DESTROYED");
        CHECK(dropped.skipped[1].reason == "RESTORE_FAILED");
        CHECK(dropped.skipped[1].message == "no scene");
        CHECK(dropped.skipped[2].entity == core::uuid(3, 4));
        CHECK(dropped.skipped[2].reason == "RESTORE_FAILED");
        const core::json::document report = dropped.to_json();
        CHECK(report.root()["applied"].as_u64() == 0);
        CHECK(report.root()["skipped"].size() == 3);
        CHECK(report.root()["skipped"][1]["path"].as_string() == entry.path);
        CHECK(report.root()["undoLabel"].as_string().empty());
        // Nothing captured, nothing to apply: no editor needed.
        CHECK(persist_report{}.to_json().root()["skipped"].size() == 0);
        persist_list list = {};
        CHECK(list.empty());
        CHECK(list.version() == 0);
        CHECK_FALSE(list.clear());
        CHECK(list.version() == 0);
    }

    TEST_CASE("persist_list - persist_covers follows the pin rules") {
        // editor UX round 2, item 15: the list's own coverage rule, public for the hierarchy's dot.
        constexpr std::string_view TRANSFORM = "conjure.scene.local_transform";
        constexpr std::string_view NAME = "conjure.scene.name";
        const core::uuid cell = core::uuid(1, 2);
        const core::uuid other = core::uuid(3, 4);
        persist_entry field = {};
        field.entity = cell;
        field.scope = persist_scope::FIELD;
        field.component = std::string(TRANSFORM);
        field.path = "conjure.scene.local_transform.position";
        field.pointer = "/position";
        persist_entry component = {};
        component.entity = cell;
        component.scope = persist_scope::COMPONENT;
        component.component = std::string(TRANSFORM);
        persist_entry entity = {};
        entity.entity = cell;
        entity.scope = persist_scope::ENTITY;
        persist_entry family = entity;
        family.children = true;

        // FIELD: its pointer and every place below it, nothing beside it, never the whole component or entity.
        CHECK(persist_covers(field, cell, TRANSFORM, "/position"));
        CHECK(persist_covers(field, cell, TRANSFORM, "/position/1"));
        CHECK_FALSE(persist_covers(field, cell, TRANSFORM, "/positions"));
        CHECK_FALSE(persist_covers(field, cell, TRANSFORM, "/rotation"));
        CHECK_FALSE(persist_covers(field, cell, TRANSFORM, ""));
        CHECK_FALSE(persist_covers(field, cell, NAME, "/position"));
        CHECK_FALSE(persist_covers(field, cell, "", ""));
        // A narrower FIELD pin does not keep the value around it.
        persist_entry element = field;
        element.path = "conjure.scene.local_transform.position.y";
        element.pointer = "/position/1";
        CHECK(persist_covers(element, cell, TRANSFORM, "/position/1"));
        CHECK_FALSE(persist_covers(element, cell, TRANSFORM, "/position"));
        // COMPONENT: every place of its component, the whole one too; never another component or the entity.
        CHECK(persist_covers(component, cell, TRANSFORM, "/rotation"));
        CHECK(persist_covers(component, cell, TRANSFORM, ""));
        CHECK_FALSE(persist_covers(component, cell, NAME, ""));
        CHECK_FALSE(persist_covers(component, cell, "", ""));
        // ENTITY, with children or not: every place of its entity, the entity as a whole too.
        for (const persist_entry &whole : {entity, family}) {
            CHECK(persist_covers(whole, cell, TRANSFORM, "/scale"));
            CHECK(persist_covers(whole, cell, NAME, ""));
            CHECK(persist_covers(whole, cell, "", ""));
        }
        // Another entity is never covered here, a children pin's subtree included (the caller walks the tree).
        for (const persist_entry &pin : {field, component, entity, family}) {
            CHECK_FALSE(persist_covers(pin, other, TRANSFORM, "/position"));
            CHECK_FALSE(persist_covers(pin, other, "", ""));
        }
    }

    TEST_CASE("regression - #439 reflected entity names containing tilde and slash stay distinct") {
        editor_test::headless_editor editor = {};
        const std::array<ecs::dynamic_field_desc, 2> fields = {
            ecs::dynamic_field_desc{core::string_id::intern("a~1b"), core::reflect::type_id_of<ecs::entity>(), 0},
            ecs::dynamic_field_desc{core::string_id::intern("a/b"), core::reflect::type_id_of<ecs::entity>(), 8},
        };
        ecs::dynamic_component_desc desc = {};
        desc.name = core::string_id::intern("test.links");
        desc.fields = fields;
        desc.size = 16;
        desc.alignment = 4;
        auto *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        const auto registered = components->register_dynamic(desc);
        CONJURE_REQUIRE_OK(registered);
        const auto id = registered.value();
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.links"}}));

        // Read and write native values so a matching mistake in the protocol cannot mask the wrong link.
        const auto write = [&](ecs::entity first, ecs::entity second) {
            const std::array values = {first, second};
            auto *data = editor.scene().world().get_raw(entity_of(editor, holder), id, true);
            REQUIRE(data != nullptr);
            std::memcpy(data, values.data(), desc.size);
        };
        const auto check = [&](ecs::entity first, ecs::entity second) {
            const ecs::world &world = editor.scene().world();
            const auto *data = world.get_raw(entity_of(editor, holder), id);
            REQUIRE(data != nullptr);
            std::array<ecs::entity, 2> values = {};
            std::memcpy(values.data(), data, desc.size);
            CHECK(values[0] == first);
            CHECK(values[1] == second);
        };

        SUBCASE("Undo keeps the live reference and leaves the other slot empty") {
            const auto live = entity_of(editor, target);
            REQUIRE_FALSE(live.is_null());
            write(live, ecs::NULL_ENTITY);
            (void) editor.ok("entity.destroy", args({{"entity", holder}}));
            (void) editor.ok("history.undo");
            check(live, ecs::NULL_ENTITY);
            (void) editor.ok("history.redo");
            (void) editor.ok("history.undo");
            check(live, ecs::NULL_ENTITY);
        }
        SUBCASE("Stop keeps both swapped links and Undo restores the original pair") {
            const auto other = editor.create_entity("Other");
            write(entity_of(editor, target), entity_of(editor, other));
            (void) editor.ok("play.start");
            write(entity_of(editor, other), entity_of(editor, target));
            (void) pin(editor, args({{"entity", holder}, {"component", "test.links"}}));
            const auto listed = editor.ok("play.persisted");
            REQUIRE(listed.root()["entries"].size() == 1);
            const auto entry = listed.root()["entries"][0];
            CHECK(entry["before"]["a~1b"].as_string() == target);
            CHECK(entry["before"]["a/b"].as_string() == other);
            CHECK(entry["current"]["a~1b"].as_string() == other);
            CHECK(entry["current"]["a/b"].as_string() == target);
            const auto stopped = editor.ok("play.stop");
            REQUIRE(stopped.root()["applied"].as_u64() == 1);
            CHECK(stopped.root()["skipped"].size() == 0);
            const auto left = entity_of(editor, target);
            const auto right = entity_of(editor, other);
            REQUIRE_FALSE(left.is_null());
            REQUIRE_FALSE(right.is_null());
            check(right, left);
            (void) editor.ok("history.undo");
            check(left, right);
            (void) editor.ok("history.redo");
            check(right, left);
        }
    }

    TEST_CASE("regression - #439 a deletion must fit with its shared identities under either limit") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("First");
        const auto other = editor.create_entity("Other");
        auto &history = editor.context().undo();
        history.clear();
        const auto request = args({{"entity", first}});
        (void) editor.ok("entity.destroy", request);
        REQUIRE(history.size() == 1);
        const auto step = undo_stack::size_of(*history.entries().back());
        REQUIRE(step.disk == 0);
        const auto required = history.byte_size();
        REQUIRE(required > step.memory);
        (void) editor.ok("history.undo");
        history.clear();

        bool memory = false;
        SUBCASE("memory") {
            memory = true;
        }
        SUBCASE("memory and disk") {}
        const auto limit = [&](usize bytes) {
            if (memory) {
                history.set_byte_budget(bytes);
            } else {
                history.set_size_limit(bytes);
            }
        };
        limit(step.memory);
        for (u32 attempt = 0; attempt < 3; ++attempt) {
            CAPTURE(attempt);
            const auto rejected = editor.send("entity.destroy", request);
            REQUIRE_FALSE(rejected.ok);
            CHECK(rejected.errorCode == protocol_error_code::UNDO_TOO_LARGE);
            const auto details = rejected.errorDetails.root();
            CHECK(details["limit"].as_string() == (memory ? "memory" : "size"));
            CHECK(details["limitBytes"].as_u64() == step.memory);
            CHECK(details["neededBytes"].as_u64() == required);
            CHECK_FALSE(entity_of(editor, first).is_null());
            CHECK(history.size() == 0);
            CHECK(history.byte_size() == 0);
        }
        const auto remove = args({{"cmd", "entity.destroy"}, {"args", request}});
        const auto batch = editor.ok("editor.batch", args({
          {"atomic", false}, {"commands", core::json::array({remove, remove})},
        }));
        REQUIRE(batch.root()["results"].size() == 2);
        for (const auto reply : batch.root()["results"]) {
            CHECK_FALSE(reply["ok"].as_bool());
            CHECK(reply["error"]["code"].as_string() == "UNDO_TOO_LARGE");
        }
        CHECK_FALSE(entity_of(editor, first).is_null());
        CHECK(history.size() == 0);
        CHECK(history.byte_size() == 0);
        limit(required);
        (void) editor.ok("entity.destroy", request);
        REQUIRE(history.can_undo());
        CHECK(history.byte_size() == required);
        // There is room for either delete by itself. Only the older step and its row can go.
        (void) editor.ok("entity.destroy", args({{"entity", other}}));
        REQUIRE(history.size() == 1);
        REQUIRE(history.can_undo());
        CHECK(history.byte_size() == required);
        (void) editor.ok("history.undo");
        CHECK(entity_of(editor, first).is_null());
        CHECK_FALSE(entity_of(editor, other).is_null());
    }

    TEST_CASE("regression - #439 failed batches discard temporary links but keep earlier archived ones") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, target);
        auto &history = editor.context().undo();
        history.clear();
        bool archived = false;
        usize limit = 0;
        SUBCASE("empty history") {}
        SUBCASE("earlier holder archive") {
            (void) editor.ok("entity.destroy", args({{"entity", holder}}));
            archived = true;
            limit = history.byte_size();
            SUBCASE("memory") {
                history.set_byte_budget(limit);
            }
            SUBCASE("memory and disk") {
                history.set_size_limit(limit);
            }
        }
        const auto remove = args({{"cmd", "entity.destroy"}, {"args", args({{"entity", target}})}});
        const auto batch = args({{"commands", core::json::array({remove, remove})}});
        usize retained = 0;
        for (u32 attempt = 0; attempt < 4; ++attempt) {
            CAPTURE(attempt);
            const auto previous = entity_of(editor, target);
            const auto failed = editor.send("editor.batch", batch);
            REQUIRE_FALSE(failed.ok);
            REQUIRE(failed.errorDetails.root()["failedIndex"].as_i64() == 1);
            REQUIRE_FALSE(entity_of(editor, target).is_null());
            REQUIRE(previous != entity_of(editor, target));
            REQUIRE(history.size() == (archived ? 1u : 0u));
            if (archived && attempt == 0) {
                retained = history.byte_size();
                CHECK(retained > limit);
            }
            CHECK(history.byte_size() == retained);
        }
        if (archived) {
            REQUIRE(history.can_undo());
            (void) editor.ok("history.undo");
            CHECK(history.size() == 1);
            CHECK(history.can_redo());
        }
        CHECK(value_of(editor, holder, "test.follow.target").root().as_string() == target);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #439 a failed edit keeps a former id held only in a Missing Script archive") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto ref = args({{"pointer", "/Links/0"}, {"guid", target}});
        (void) editor.ok("script.attach", args({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", args({{"Links", core::json::array({0})}})},
          {"entityRefs", core::json::array({ref})},
        }));
        auto &history = editor.context().undo();
        history.clear();
        (void) editor.ok("entity.destroy", args({{"entity", holder}}));
        history.set_size_limit(history.byte_size());
        const auto old = entity_of(editor, target);
        const auto remove = args({{"cmd", "entity.destroy"}, {"args", args({{"entity", target}})}});
        const auto failed = editor.send("editor.batch", args({{"commands", core::json::array({remove, remove})}}));
        REQUIRE_FALSE(failed.ok);
        REQUIRE(failed.errorDetails.root()["failedIndex"].as_i64() == 1);
        REQUIRE(history.size() == 1);
        SUBCASE("undo after rollback") {}
        SUBCASE("no intervening edit in Play") {
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            REQUIRE(history.size() == 1);
        }
        const auto now = entity_of(editor, target);
        REQUIRE_FALSE(now.is_null());
        REQUIRE(now != old);
        (void) editor.ok("history.undo");
        const auto value = value_of(editor, holder, "script");
        CHECK(value.root()["scripts"][0]["fields"]["Links"][0].as_u64() == now.to_u64());
    }

    TEST_CASE("regression - #439 a failed batch keeps every former id of an object that can still come back") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto other = editor.create_entity("Other");
        (void) editor.ok("script.attach", args({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", args({{"Link", 0}, {"Speed", 1}})},
          {"entityRefs", core::json::array({args({{"pointer", "/Link"}, {"guid", target}})})},
        }));
        const auto link = [&]() {
            return value_of(editor, holder, "script").root()["scripts"][0]["fields"]["Link"].as_u64();
        };
        const auto first = entity_of(editor, target);
        REQUIRE(link() == first.to_u64());
        (void) editor.ok("entity.destroy", args({{"entity", target}}));
        auto script = value_of(editor, holder, "script");
        REQUIRE(script.set_pointer("/scripts/0/fields/Speed", 2));
        (void) editor.ok("component.set", args({{"entity", holder}, {"path", "script"}, {"value", script}}));
        for (const std::string_view command : {"history.undo", "history.undo", "history.redo", "history.redo"}) {
            (void) editor.ok(command);
        }
        // The script goes back to the text of its step, which names the first id, while the second one was the last.
        (void) editor.ok("history.undo");
        REQUIRE(link() == first.to_u64());
        // This edit takes that step off the history: now only the live script names the first id.
        (void) editor.ok("entity.rename", args({{"entity", other}, {"name", "Renamed"}}));
        const auto remove = args({{"cmd", "entity.destroy"}, {"args", args({{"entity", other}})}});
        const auto failed = editor.send("editor.batch", args({{"commands", core::json::array({remove, remove})}}));
        REQUIRE_FALSE(failed.ok);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        const auto now = entity_of(editor, target);
        REQUIRE_FALSE(now.is_null());
        REQUIRE(now != first);
        CHECK(link() == now.to_u64());
    }
#endif

    TEST_CASE("regression - #439 grouping deletes at the limit must leave the last delete undoable") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("First");
        const auto other = editor.create_entity("Other");
        auto &history = editor.context().undo();
        history.clear();
        bool grouped = false;
        SUBCASE("coalescing") {}
        SUBCASE("splitting a transaction") {
            grouped = true;
        }
        const auto remove = [&](const std::string &guid, i64 sequence) {
            protocol_request request = {};
            request.id = make_id(sequence);
            request.command = "entity.destroy";
            request.args = args({{"entity", guid}});
            request.coalesceKey = 87;
            const auto result = editor.context().dispatcher().dispatch(request);
            REQUIRE(result.has_value());
            REQUIRE(result->ok);
        };
        const auto pair = [&](bool fits) {
            if (grouped) {
                CONJURE_REQUIRE_OK(history.begin_transaction("Pair", 0));
            }
            remove(first, 1);
            remove(other, 2);
            if (grouped) {
                const auto ended = history.end_transaction(0);
                REQUIRE(ended.has_value());
                CHECK(ended.value() == (fits ? undo_push::RECORDED : undo_push::SPLIT));
            }
            REQUIRE(history.size() == 1);
            REQUIRE(history.can_undo());
        };
        pair(true);
        const auto required = history.byte_size();
        REQUIRE(required > history.entries().back()->byteSize);
        (void) editor.ok("history.undo");
        history.clear();
        history.set_size_limit(required - 1);
        pair(false);
        CHECK(history.byte_size() < required);
        (void) editor.ok("history.undo");
        CHECK(entity_of(editor, first).is_null());
        CHECK_FALSE(entity_of(editor, other).is_null());
    }

    TEST_CASE("regression - #439 an indispensable rollback mapping lasts until the next edit or lower limit") {
        editor_test::headless_editor editor = {};
        register_follow(editor);
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("component.add", args({{"entity", holder}, {"type", "test.follow"}}));
        set_target(editor, holder, target);
        auto &history = editor.context().undo();
        history.clear();
        (void) editor.ok("entity.destroy", args({{"entity", holder}}));
        const auto limit = history.byte_size();
        history.set_byte_budget(limit);
        const auto remove = args({{"cmd", "entity.destroy"}, {"args", args({{"entity", target}})}});
        const auto failed = editor.send("editor.batch", args({{"commands", core::json::array({remove, remove})}}));
        REQUIRE_FALSE(failed.ok);
        REQUIRE(failed.errorDetails.root()["failedIndex"].as_i64() == 1);
        REQUIRE(history.size() == 1);
        REQUIRE(history.byte_size() > limit);
        SUBCASE("a lower limit") {
            history.set_byte_budget(limit - 1);
            CHECK(history.size() == 0);
            CHECK(history.byte_size() == 0);
        }
        SUBCASE("a smaller step alone fits") {
            move(editor, target, 1.0f, 2.0f, 3.0f);
            REQUIRE(history.size() == 1);
            CHECK(history.byte_size() <= limit);
            (void) editor.ok("history.undo");
            CHECK(position_of(editor, target).root()[0].as_f32() == doctest::Approx(0.0f));
            CHECK(entity_of(editor, holder).is_null());
        }
    }
}
