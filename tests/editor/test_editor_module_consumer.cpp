#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_desc.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/kit_panel_desc.h"
#include "conjure/editor/panel_desc.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_version.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// editor_module_consumer.h (docs/design/04_editor.md R14, 07_modules.md, 04b_editor_widget_kit.md 3.16.9): modules
// contribute commands through the editor.command extension point and editor UI through editor.panel (legacy, COMPAT),
// editor.kit_panel, editor.kit_icon and editor.kit_drawer.

using namespace conjure;
using namespace conjure::editor;

namespace {
    core::result<core::json::document> module_handler(const core::json::value &args, void *userData) {
        (void) userData;
        return core::json::object({{"echo", args["x"]}});
    }

    void module_draw(void *imguiContext, void *userData) {
        (void) imguiContext;
        (void) userData;
    }

    void kit_draw(kit::panel_shell *shell, void *userData) {
        (void) shell;
        (void) userData;
    }

    bool drawer_draw(kit::property_row *row, core::json::document *value, void *userData) {
        (void) row;
        (void) value;
        (void) userData;
        return false;
    }

    kit_panel_desc make_kit_panel(const char *name, const char *title) {
        kit_panel_desc desc = {};
        desc.name = name;
        desc.title = title;
        desc.draw = &kit_draw;
        return desc;
    }

    kit_icon_desc make_icon(const char *name, const char *svg) {
        kit_icon_desc desc = {};
        desc.name = name;
        desc.svg = svg;
        return desc;
    }

    kit_drawer_desc make_drawer(const char *typeName) {
        kit_drawer_desc desc = {};
        desc.typeName = typeName;
        desc.draw = &drawer_draw;
        return desc;
    }

    template <typename DescType>
    void add_extension(modules::module_registration_set &set, const DescType &desc) {
        const usize offset = (
          set.extensionStorage.size() + alignof(DescType) - 1
        ) / alignof(DescType) * alignof(DescType);
        set.extensionStorage.resize(offset + sizeof(DescType));
        std::memcpy(set.extensionStorage.data() + offset, &desc, sizeof(DescType));
        modules::extension_record record = {};
        record.point = DescType::EXTENSION_POINT;
        record.offset = static_cast<u32>(offset);
        record.size = static_cast<u32>(sizeof(DescType));
        record.alignment = static_cast<u32>(alignof(DescType));
        set.extensions.push_back(record);
    }

    command_desc make_command(const char *name) {
        command_desc desc = {};
        desc.name = name;
        desc.summary = "a module command";
        desc.argsSchema = R"({"type":"object","properties":{"x":{"type":"integer"}}})";
        desc.flags = command_flags::NONE;
        desc.handler = &module_handler;
        return desc;
    }

    /// <summary>
    /// The engine's first registered (built-in) module stands in for a plugin: it has a manifest and a context
    /// can be built for it.
    /// </summary>
    modules::module_id any_module(editor_test::headless_editor &editor) {
        const std::span<const modules::module_id> all = editor.context().modules()->registry().all();
        REQUIRE_FALSE(all.empty());
        return all.front();
    }

    modules::module_entry_status empty_entry(modules::module_context &context) {
        (void) context;
        return modules::module_entry_status::OK;
    }

    // Two modules whose names meet in a panel's registry name: "studio" + "terrain.brushes" and "studio.terrain" +
    // "brushes" are both "studio.terrain.brushes".
    CONJURE_DECLARE_STATIC_MODULE(
      studio,
      R"({"schema": 1, "name": "studio", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      &empty_entry
    )

    CONJURE_DECLARE_STATIC_MODULE(
      studio_terrain,
      R"({"schema": 1, "name": "studio.terrain", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      &empty_entry
    )

    /// <summary>
    /// A static module added to the editor's module manager (registered, not loaded): its id.
    /// </summary>
    modules::module_id added_module(editor_test::headless_editor &editor, const modules::static_module_desc &desc) {
        const core::result<modules::module_id> added = editor.context().modules()->add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        return added.value();
    }

    /// <summary>
    /// A second registered module, a name apart from any_module()'s.
    /// </summary>
    modules::module_id other_module(editor_test::headless_editor &editor) {
        const std::span<const modules::module_id> all = editor.context().modules()->registry().all();
        REQUIRE(all.size() >= 2);
        return all[1];
    }

    /// <summary>
    /// The context the module manager would give a module at attach.
    /// </summary>
    std::unique_ptr<modules::module_context> context_of(editor_test::headless_editor &editor, modules::module_id id) {
        const modules::module_registry &registry = editor.context().modules()->registry();
        return std::make_unique<modules::module_context>(
          id,
          modules::module_host_kind::EDITOR,
          modules::host_engine_version(),
          registry.manifest(id),
          registry.root_directory(id),
          editor.context().modules()->services()
        );
    }

    /// <summary>
    /// The module.list entry of a module; a null value when the list has none of that name.
    /// </summary>
    core::json::document listed_module(editor_test::headless_editor &editor, std::string_view name) {
        const core::json::document list = editor.ok("module.list");
        for (const core::json::value entry : list.root()["modules"]) {
            if (entry["name"].as_string() == name) {
                return core::json::document::from_value(entry);
            }
        }
        return core::json::document();
    }

    /*-----------------------------------------------------------------------*/
    // A plugin with every editor UI record, as a static module of the editor's module manager.

    constexpr std::string_view RECORDS_PLUGIN = "test.records_plugin";

    modules::module_entry_status records_plugin_entry(modules::module_context &context) {
        context.registrar().register_extension(make_kit_panel("tool", "Tool"));
        panel_desc legacy = {};
        legacy.title = "Old tool";
        legacy.draw = &module_draw;
        context.registrar().register_extension(legacy);
        context.registrar().register_extension(make_icon("records.icon", "<svg/>"));
        context.registrar().register_extension(make_drawer("records::settings"));
        return modules::module_entry_status::OK;
    }

    CONJURE_DECLARE_STATIC_MODULE(
      records_plugin,
      R"({"schema": 1, "name": "test.records_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      &records_plugin_entry
    )

    /// <summary>
    /// The component of the startup plugin below. Its starting value is not the one the regression case stores.
    /// </summary>
    struct startup_marker {
        u32 value = 1;
    };
}

CONJURE_REFLECT_STRUCT(startup_marker, "test.startup_plugin.marker", CONJURE_FIELD(value));
CONJURE_COMPONENT(startup_marker, "test.startup_plugin.marker");

namespace {
    /*-----------------------------------------------------------------------*/
    // A plugin with one component, as the engine has loaded a project's plugin before the editor binds to it.

    constexpr std::string_view STARTUP_PLUGIN = "test.startup_plugin";
    constexpr core::string_id STARTUP_MARKER_NAME("test.startup_plugin.marker");

    u32 sStartupPluginEntryRuns = 0;

    modules::module_entry_status startup_plugin_entry(modules::module_context &context) {
        ++sStartupPluginEntryRuns;
        context.registrar().register_extension(ecs::describe_component<startup_marker>());
        return modules::module_entry_status::OK;
    }

    CONJURE_DECLARE_STATIC_MODULE(
      startup_plugin,
      R"({"schema": 1, "name": "test.startup_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      &startup_plugin_entry
    )
}

TEST_SUITE("editor/editor_module_consumer") {

    TEST_CASE("editor_module_consumer - is installed into the engine's module manager and named") {
        editor_test::headless_editor editor = {};
        editor_module_consumer &consumer = editor.context().module_consumer();
        CHECK(consumer.name() == core::string_id("editor"));
        CHECK(consumer.attached().size() == editor.context().modules()->registry().load_order().size());
        CHECK(consumer.panels().empty());
        CHECK(consumer.live_use_count(any_module(editor)) == 0);
    }

    TEST_CASE("regression - code sweep F073 binding the editor keeps the engine's modules loaded and the scene's "
              "plugin components") {
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        REQUIRE(application.context().modules != nullptr);
        REQUIRE(application.context().components != nullptr);
        REQUIRE(application.context().world != nullptr);
        modules::module_manager &manager = *application.context().modules;
        ecs::world &world = *application.context().world;

        // What a project's plugin is when the editor starts: loaded by the engine, with its component on an entity
        // of the startup scene, holding a value the scene file gave it.
        sStartupPluginEntryRuns = 0;
        const core::result<modules::module_id> added =
          manager.add_static_module(conjure_static_module_startup_plugin());
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        const ecs::component_id marker = application.context().components->find(STARTUP_MARKER_NAME);
        REQUIRE(marker.is_valid());
        const core::result<ecs::entity> holder = world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        const startup_marker fromScene = {42};
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), marker, std::as_bytes(std::span(&fromScene, 1))));

        // Declared after the application so it is destroyed first; the engine shuts down while the context's module
        // consumer is still alive, as editor_application::shutdown does it. Nothing between here and the shutdown
        // may leave the case, so what the bind did is read into locals and checked afterwards.
        editor_context context(application, nullptr, editor_display_mode::HEADLESS);
        const u32 entryRuns = sStartupPluginEntryRuns;
        // By name: an unload would have retired the id the load gave.
        const modules::module_id bound = manager.registry().find(core::string_id(STARTUP_PLUGIN));
        const bool known = manager.registry().is_valid(bound);
        const bool loaded = known && manager.registry().state(bound) == modules::module_state::LOADED;
        const u32 loadCount = known ? manager.registry().load_count(bound) : 0;
        const std::span<const modules::module_id> ofEditor = context.module_consumer().attached();
        const bool attached = std::find(ofEditor.begin(), ofEditor.end(), bound) != ofEditor.end();
        const usize attachedCount = ofEditor.size();
        const usize loadedCount = manager.registry().load_order().size();
        const bool holderAlive = world.is_alive(holder.value());
        const bool keptComponent = holderAlive && world.has_raw(holder.value(), marker);
        u32 keptValue = 0;
        if (keptComponent) {
            std::memcpy(&keptValue, world.get_raw(holder.value(), marker, false), sizeof(keptValue));
        }
        application.shutdown();

        CHECK(entryRuns == 1);
        CHECK(bound == added.value());
        CHECK(loaded);
        CHECK(loadCount == 1);
        CHECK(attached);
        CHECK(attachedCount == loadedCount);
        CHECK(holderAlive);
        CHECK(keptComponent);
        CHECK(keptValue == 42);
    }

    TEST_CASE("editor_module_consumer - validate rejects a command name that is already registered") {
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        CONJURE_REQUIRE_OK(registry.add([]() {
            command_descriptor descriptor = {};
            descriptor.name = "entity.create";
            descriptor.summary = "taken";
            descriptor.handler = [](command_invocation &) -> core::result<command_outcome> {
                return command_outcome{};
            };
            return descriptor;
        }()));
        editor_module_consumer consumer(registry, &editor.context().play());
        modules::module_registration_set conflicting = {};
        add_extension(conflicting, make_command("entity.create"));
        const modules::module_id id = any_module(editor);
        CONJURE_CHECK_ERROR(
          consumer.validate(id, conflicting, editor.context().modules()->registry()),
          modules::module_error::REGISTRATION_CONFLICT
        );
        modules::module_registration_set badSchema = {};
        command_desc bad = make_command("plugin.bad");
        bad.argsSchema = "{not json";
        add_extension(badSchema, bad);
        CONJURE_CHECK_ERROR(
          consumer.validate(id, badSchema, editor.context().modules()->registry()),
          modules::module_error::REGISTRATION_CONFLICT
        );
        modules::module_registration_set fine = {};
        add_extension(fine, make_command("plugin.fine"));
        CONJURE_CHECK_OK(consumer.validate(id, fine, editor.context().modules()->registry()));
    }

    TEST_CASE(
      "editor_module_consumer - attach registers commands and panels owned by the module, detach removes them"
    ) {
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        editor_module_consumer consumer(registry, &editor.context().play());
        int panelChanges = 0;
        core::event_subscription token = consumer.on_records_changed().subscribe([&panelChanges]() {
            ++panelChanges;
        });
        const modules::module_id id = any_module(editor);
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        modules::module_context context(
          id,
          modules::module_host_kind::EDITOR,
          modules::host_engine_version(),
          moduleRegistry.manifest(id),
          moduleRegistry.root_directory(id),
          editor.context().modules()->services()
        );
        modules::module_registration_set set = {};
        add_extension(set, make_command("plugin.echo"));
        panel_desc panel = {};
        panel.title = "Plugin Panel";
        panel.draw = &module_draw;
        add_extension(set, panel);
        consumer.attach(id, context, set);
        REQUIRE(registry.find("plugin.echo") != nullptr);
        CHECK(registry.find("plugin.echo")->owner == moduleRegistry.manifest(id).name);
        REQUIRE(consumer.panels().size() == 1);
        CHECK(consumer.panels()[0].title == "Plugin Panel");
        CHECK(consumer.panels()[0].owner == moduleRegistry.manifest(id).name);
        CHECK(consumer.panels()[0].name == moduleRegistry.manifest(id).name + ".Plugin Panel");
        CHECK(consumer.panels()[0].record == module_panel_record::LEGACY);
        CHECK(consumer.panels()[0].legacy.draw == &module_draw);
        CHECK(consumer.attached().size() == 1);
        CHECK(panelChanges == 1);

        // The adapted handler answers through the C function.
        command_request request = {};
        request.name = "plugin.echo";
        request.args = core::json::object({{"x", 4}});
        editor_context &editorContext = editor.context();
        command_invocation invocation{editorContext, request.args.root(), 0, {}, core::json::document::object()};
        const core::result<command_outcome> outcome = registry.find("plugin.echo")->handler(invocation);
        CONJURE_REQUIRE_OK(outcome);
        CHECK(outcome.value().result.root()["echo"].as_i64() == 4);

        CONJURE_CHECK_OK(consumer.can_detach(id, modules::unload_policy::REFUSE_IF_IN_USE));
        consumer.detach(id, nullptr);
        CHECK(registry.find("plugin.echo") == nullptr);
        CHECK(consumer.panels().empty());
        CHECK(consumer.attached().empty());
        CHECK(panelChanges == 2);
        token.release();
    }

    TEST_CASE("editor_module_consumer - attach copies a module's kit panels, icons and drawers, detach removes them") {
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        editor_module_consumer consumer(registry, &editor.context().play());
        int changes = 0;
        core::event_subscription token = consumer.on_records_changed().subscribe([&changes]() {
            ++changes;
        });
        const modules::module_id id = any_module(editor);
        const std::string owner = editor.context().modules()->registry().manifest(id).name;
        const std::unique_ptr<modules::module_context> context = context_of(editor, id);

        // The module's texts live in its own memory, which it may reuse or unload: the entries hold copies.
        char name[] = "tool";
        char title[] = "Tool";
        char icon[] = "plugin.tool";
        char svg[] = "<svg viewBox='0 0 12 12'/>";
        char typeName[] = "plugin::settings";
        char legacyTitle[] = "Legacy";
        int marker = 0;
        modules::module_registration_set set = {};
        kit_panel_desc panel = make_kit_panel(name, title);
        panel.icon = icon;
        panel.userData = &marker;
        panel.openByDefault = false;
        add_extension(set, panel);
        add_extension(set, make_icon(icon, svg));
        kit_drawer_desc drawer = make_drawer(typeName);
        drawer.userData = &marker;
        add_extension(set, drawer);
        panel_desc legacy = {};
        legacy.title = legacyTitle;
        legacy.draw = &module_draw;
        add_extension(set, legacy);
        CONJURE_REQUIRE_OK(consumer.validate(id, set, editor.context().modules()->registry()));
        consumer.attach(id, *context, set);
        CHECK(changes == 1);
        for (char *text : {&name[0], &title[0], &icon[0], &svg[0], &typeName[0], &legacyTitle[0]}) {
            text[0] = '#';
        }

        // Legacy panels first, then kit panels, each set in its registration order.
        REQUIRE(consumer.panels().size() == 2);
        const module_panel_entry &old = consumer.panels()[0];
        CHECK(old.record == module_panel_record::LEGACY);
        CHECK(old.name == owner + ".Legacy");
        CHECK(old.title == "Legacy");
        CHECK(old.icon.empty());
        CHECK(old.legacy.title == nullptr);
        CHECK(old.legacy.draw == &module_draw);
        CHECK(old.open_by_default());
        CHECK(old.module == id);
        const module_panel_entry &kitPanel = consumer.panels()[1];
        CHECK(kitPanel.record == module_panel_record::KIT);
        CHECK(kitPanel.owner == owner);
        CHECK(kitPanel.name == owner + ".tool");
        CHECK(kitPanel.title == "Tool");
        CHECK(kitPanel.icon == "plugin.tool");
        CHECK(kitPanel.kit.name == nullptr);
        CHECK(kitPanel.kit.title == nullptr);
        CHECK(kitPanel.kit.icon == nullptr);
        CHECK(kitPanel.kit.draw == &kit_draw);
        CHECK(kitPanel.kit.userData == &marker);
        CHECK_FALSE(kitPanel.open_by_default());
        CHECK(kitPanel.stockItems == 0);
        REQUIRE(consumer.icons().size() == 1);
        CHECK(consumer.icons()[0].owner == owner);
        CHECK(consumer.icons()[0].name == "plugin.tool");
        CHECK(consumer.icons()[0].svg == "<svg viewBox='0 0 12 12'/>");
        REQUIRE(consumer.drawers().size() == 1);
        CHECK(consumer.drawers()[0].typeName == "plugin::settings");
        CHECK(consumer.drawers()[0].draw == &drawer_draw);
        CHECK(consumer.drawers()[0].userData == &marker);
        CHECK(consumer.find_drawer("plugin::settings") == &consumer.drawers()[0]);
        CHECK(consumer.find_drawer("plugin::other") == nullptr);
        CHECK(to_string(module_panel_record::KIT) == "kit");
        CHECK(to_string(module_panel_record::LEGACY) == "legacy");

        // The UI notes each panel's stock items under its registry name; an unknown name changes nothing.
        consumer.note_stock_items(owner + ".tool", 3);
        consumer.note_stock_items("plugin.none", 9);
        CHECK(consumer.panels()[1].stockItems == 3);
        CHECK(consumer.panels()[0].stockItems == 0);

        consumer.detach(id, nullptr);
        CHECK(consumer.panels().empty());
        CHECK(consumer.icons().empty());
        CHECK(consumer.drawers().empty());
        CHECK(consumer.find_drawer("plugin::settings") == nullptr);
        CHECK(changes == 2);

        // A module that brings commands only changes no UI record.
        modules::module_registration_set commandsOnly = {};
        add_extension(commandsOnly, make_command("plugin.only"));
        consumer.attach(id, *context, commandsOnly);
        consumer.detach(id, nullptr);
        CHECK(changes == 2);
        token.release();
    }

    TEST_CASE("editor_module_consumer - validate refuses a malformed or clashing kit panel, icon or drawer") {
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        editor_module_consumer consumer(registry, &editor.context().play());
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        const modules::module_id id = any_module(editor);
        const auto refuses = [&](const modules::module_registration_set &set, modules::module_id module) {
            const core::result<void> checked = consumer.validate(module, set, moduleRegistry);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().is(modules::module_error::REGISTRATION_CONFLICT));
            return checked.get_error().message();
        };

        SUBCASE("a kit panel without a name, a title or a draw function") {
            kit_panel_desc noDraw = make_kit_panel("tool", "Tool");
            noDraw.draw = nullptr;
            for (const kit_panel_desc &desc : {make_kit_panel(nullptr, "Tool"), make_kit_panel("", "Tool"),
              make_kit_panel("tool", nullptr), make_kit_panel("tool", ""), noDraw}) {
                modules::module_registration_set set = {};
                add_extension(set, desc);
                const std::string message = refuses(set, id);
                CHECK(message.find("kit panel without a name, a title or a draw function") != std::string::npos);
            }
        }
        SUBCASE("two panels under one registry name, a legacy one's title included") {
            modules::module_registration_set twice = {};
            add_extension(twice, make_kit_panel("tool", "Tool"));
            add_extension(twice, make_kit_panel("tool", "Another"));
            CHECK(refuses(twice, id).find("two panels named") != std::string::npos);
            modules::module_registration_set legacyToo = {};
            panel_desc legacy = {};
            legacy.title = "tool";
            legacy.draw = &module_draw;
            add_extension(legacyToo, legacy);
            add_extension(legacyToo, make_kit_panel("tool", "Tool"));
            CHECK(refuses(legacyToo, id).find("two panels named") != std::string::npos);
        }
        SUBCASE("an icon without a name or an SVG, or named twice") {
            for (const kit_icon_desc &desc : {make_icon(nullptr, "<svg/>"), make_icon("", "<svg/>"),
              make_icon("plugin.icon", nullptr), make_icon("plugin.icon", "")}) {
                modules::module_registration_set set = {};
                add_extension(set, desc);
                CHECK(refuses(set, id).find("kit icon without a name or an SVG") != std::string::npos);
            }
            modules::module_registration_set twice = {};
            add_extension(twice, make_icon("plugin.icon", "<svg/>"));
            add_extension(twice, make_icon("plugin.icon", "<svg/>"));
            CHECK(refuses(twice, id).find("the kit icon 'plugin.icon' twice") != std::string::npos);
        }
        SUBCASE("a drawer without a type name or a draw function, or two for one type") {
            kit_drawer_desc noDraw = make_drawer("plugin::settings");
            noDraw.draw = nullptr;
            for (const kit_drawer_desc &desc : {make_drawer(nullptr), make_drawer(""), noDraw}) {
                modules::module_registration_set set = {};
                add_extension(set, desc);
                const std::string message = refuses(set, id);
                CHECK(message.find("kit drawer without a type name or a draw function") != std::string::npos);
            }
            modules::module_registration_set twice = {};
            add_extension(twice, make_drawer("plugin::settings"));
            add_extension(twice, make_drawer("plugin::settings"));
            CHECK(refuses(twice, id).find("two kit drawers for 'plugin::settings'") != std::string::npos);
        }
        SUBCASE("a drawer for a type another attached module draws, but not for the module's own reload") {
            const std::unique_ptr<modules::module_context> context = context_of(editor, id);
            modules::module_registration_set first = {};
            add_extension(first, make_drawer("plugin::settings"));
            consumer.attach(id, *context, first);
            const modules::module_id other = other_module(editor);
            modules::module_registration_set second = {};
            add_extension(second, make_drawer("plugin::settings"));
            const std::string message = refuses(second, other);
            CHECK(message.find("which module '" + moduleRegistry.manifest(id).name + "' draws") != std::string::npos);
            // A reload validates the new binary while the old one is attached: the module's own drawer is no clash.
            CONJURE_CHECK_OK(consumer.validate(id, second, moduleRegistry));
            consumer.detach(id, nullptr);
            CONJURE_CHECK_OK(consumer.validate(other, second, moduleRegistry));
        }
        SUBCASE("well-formed records of every kind pass") {
            modules::module_registration_set set = {};
            add_extension(set, make_kit_panel("tool", "Tool"));
            add_extension(set, make_kit_panel("other", "Tool"));
            panel_desc legacy = {};
            legacy.title = "Legacy";
            legacy.draw = &module_draw;
            add_extension(set, legacy);
            add_extension(set, make_icon("plugin.a", "<svg/>"));
            add_extension(set, make_icon("plugin.b", "<svg/>"));
            add_extension(set, make_drawer("plugin::a"));
            add_extension(set, make_drawer("plugin::b"));
            CONJURE_CHECK_OK(consumer.validate(id, set, moduleRegistry));
        }
    }

    TEST_CASE("regression - phase4b rules-2 two modules never share a panel's registry name, and a name is fit") {
        // "<module>.<name>" of two modules met when a module name held '.': the second panel replaced the first in the
        // Window menu with no WARN and both shared one open state; a name with a line break broke the layout file.
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        editor_module_consumer consumer(registry, &editor.context().play());
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        const modules::module_id studio = added_module(editor, conjure_static_module_studio());
        const modules::module_id terrain = added_module(editor, conjure_static_module_studio_terrain());
        const auto refuses = [&](const modules::module_registration_set &set, modules::module_id module) {
            const core::result<void> checked = consumer.validate(module, set, moduleRegistry);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().is(modules::module_error::REGISTRATION_CONFLICT));
            return checked.get_error().message();
        };

        // studio's kit panel "terrain.brushes" attached; studio.terrain's "brushes" would be the same name.
        modules::module_registration_set first = {};
        add_extension(first, make_kit_panel("terrain.brushes", "Brushes"));
        CONJURE_REQUIRE_OK(consumer.validate(studio, first, moduleRegistry));
        const std::unique_ptr<modules::module_context> context = context_of(editor, studio);
        consumer.attach(studio, *context, first);
        REQUIRE(consumer.panels().size() == 1);
        REQUIRE(consumer.panels()[0].name == "studio.terrain.brushes");
        modules::module_registration_set second = {};
        add_extension(second, make_kit_panel("brushes", "Brushes"));
        CHECK(refuses(second, terrain).find("'studio.terrain.brushes', which module 'studio' registers") !=
          std::string::npos);
        // A legacy panel's "<module>.<title>" meets it too.
        modules::module_registration_set legacy = {};
        panel_desc brushes = {};
        brushes.title = "brushes";
        brushes.draw = &module_draw;
        add_extension(legacy, brushes);
        CHECK(refuses(legacy, terrain).find("which module 'studio' registers") != std::string::npos);
        // The module's own reload is no clash, and once it is gone the name is free.
        CONJURE_CHECK_OK(consumer.validate(studio, first, moduleRegistry));
        consumer.detach(studio, nullptr);
        CONJURE_CHECK_OK(consumer.validate(terrain, second, moduleRegistry));

        // A kit panel name with what the layout file or ImGui's window id would read: a line break, '=', "##".
        for (const char *name : {"tool\nx", "tool\rx", "tool=1", "tool##x", "tool###x"}) {
            CAPTURE(name);
            modules::module_registration_set set = {};
            add_extension(set, make_kit_panel(name, "Tool"));
            CHECK(refuses(set, studio).find("whose name holds a line break, '=' or '##'") != std::string::npos);
        }
        // A single '#' is fine.
        modules::module_registration_set hash = {};
        add_extension(hash, make_kit_panel("tool#1", "Tool"));
        CONJURE_CHECK_OK(consumer.validate(studio, hash, moduleRegistry));
    }

    TEST_CASE("regression - phase4b rules-6 an icon another attached module registers is refused at load") {
        // Two modules' icons of one name: which one the kit's registry kept depended on the order they attached in,
        // and a FULL reload of the first turned it over.
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        editor_module_consumer consumer(registry, &editor.context().play());
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        const modules::module_id first = any_module(editor);
        const modules::module_id second = other_module(editor);
        modules::module_registration_set icons = {};
        add_extension(icons, make_icon("shared.spark", "<svg/>"));
        CONJURE_REQUIRE_OK(consumer.validate(first, icons, moduleRegistry));
        const std::unique_ptr<modules::module_context> context = context_of(editor, first);
        consumer.attach(first, *context, icons);
        const core::result<void> checked = consumer.validate(second, icons, moduleRegistry);
        REQUIRE_FALSE(checked.has_value());
        CHECK(checked.get_error().is(modules::module_error::REGISTRATION_CONFLICT));
        const std::string expected = "the kit icon 'shared.spark', which module '" +
          std::string(moduleRegistry.manifest(first).name) + "' registers";
        CHECK(checked.get_error().message().find(expected) != std::string::npos);
        // The module's own reload keeps its icon; gone, its name is free.
        CONJURE_CHECK_OK(consumer.validate(first, icons, moduleRegistry));
        consumer.detach(first, nullptr);
        CONJURE_CHECK_OK(consumer.validate(second, icons, moduleRegistry));
    }

    TEST_CASE("editor_module_consumer - a module with legacy panels is told once at attach that they draw in COMPAT") {
        editor_test::headless_editor editor = {};
        command_registry registry = {};
        editor_module_consumer consumer(registry, &editor.context().play());
        const modules::module_id id = any_module(editor);
        const std::string owner = editor.context().modules()->registry().manifest(id).name;
        const std::unique_ptr<modules::module_context> context = context_of(editor, id);
        modules::module_registration_set set = {};
        panel_desc first = {};
        first.title = "First";
        first.draw = &module_draw;
        add_extension(set, first);
        panel_desc second = first;
        second.title = "Second";
        add_extension(set, second);
        add_extension(set, make_kit_panel("tool", "Tool"));
        // The headless editor runs at --log-level warn; the INFO needs the global level lowered for the case.
        const core::log_level levelBefore = core::log::global_level();
        core::log::set_global_level(core::log_level::INFO);
        editor.log().clear();
        consumer.attach(id, *context, set);
        const std::vector<std::string> told = editor.log().messages(core::log_level::INFO);
        usize compat = 0;
        for (const std::string &message : told) {
            if (message.find("deprecated editor.panel record") != std::string::npos) {
                ++compat;
                CHECK(message.find("module '" + owner + "': 2 panel(s)") != std::string::npos);
                CHECK(message.find("COMPAT") != std::string::npos);
            }
        }
        CHECK(compat == 1);
        consumer.detach(id, nullptr);

        // Kit panels alone are not deprecated: nothing to tell.
        modules::module_registration_set kitOnly = {};
        add_extension(kitOnly, make_kit_panel("tool", "Tool"));
        editor.log().clear();
        consumer.attach(id, *context, kitOnly);
        CHECK_FALSE(editor.log().contains("deprecated editor.panel record"));
        consumer.detach(id, nullptr);
        core::log::set_global_level(levelBefore);
    }

    TEST_CASE("module.list - a loaded module lists its panels with their record and stock items, icons and drawers") {
        editor_test::headless_editor editor = {};
        modules::module_manager &manager = *editor.context().modules();
        const core::result<modules::module_id> added = manager.add_static_module(
          conjure_static_module_records_plugin()
        );
        CONJURE_REQUIRE_OK(added);
        // Registered, not loaded: no record is applied, so none is listed.
        core::json::document listed = listed_module(editor, RECORDS_PLUGIN);
        REQUIRE(listed.root().is_object());
        CHECK(listed.root()["panels"].size() == 0);
        CHECK(listed.root()["icons"].as_u64() == 0);
        CHECK(listed.root()["drawers"].as_u64() == 0);

        CONJURE_REQUIRE_OK(manager.load(added.value()));
        const std::string kitName = std::string(RECORDS_PLUGIN) + ".tool";
        editor.context().module_consumer().note_stock_items(kitName, 2);
        listed = listed_module(editor, RECORDS_PLUGIN);
        REQUIRE(listed.root()["panels"].size() == 2);
        const core::json::value legacy = listed.root()["panels"][0];
        CHECK(legacy["name"].as_string() == std::string(RECORDS_PLUGIN) + ".Old tool");
        CHECK(legacy["title"].as_string() == "Old tool");
        CHECK(legacy["record"].as_string() == "legacy");
        CHECK(legacy["stockItems"].as_u64() == 0);
        const core::json::value kitPanel = listed.root()["panels"][1];
        CHECK(kitPanel["name"].as_string() == kitName);
        CHECK(kitPanel["title"].as_string() == "Tool");
        CHECK(kitPanel["record"].as_string() == "kit");
        CHECK(kitPanel["stockItems"].as_u64() == 2);
        CHECK(listed.root()["icons"].as_u64() == 1);
        CHECK(listed.root()["drawers"].as_u64() == 1);
        // Another module's records are not credited to the built-in ones.
        const core::json::document core = listed_module(editor, "conjure.core");
        CHECK(core.root()["panels"].size() == 0);
        CHECK(core.root()["icons"].as_u64() == 0);
        CHECK(core.root()["drawers"].as_u64() == 0);

        const modules::module_id id = manager.registry().find(core::string_id(RECORDS_PLUGIN));
        CONJURE_REQUIRE_OK(manager.unload(id));
        listed = listed_module(editor, RECORDS_PLUGIN);
        REQUIRE(listed.root().is_object());
        CHECK(listed.root()["panels"].size() == 0);
        CHECK(listed.root()["icons"].as_u64() == 0);
    }

    TEST_CASE("regression - a module MUTATES command runs through the dispatcher as NO_UNDO without asserting") {
        editor_test::headless_editor editor = {};
        // A consumer over the editor's own registry, so the command is reachable through the dispatcher.
        editor_module_consumer consumer(editor.context().registry(), &editor.context().play());
        const modules::module_id id = any_module(editor);
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        modules::module_context context(
          id,
          modules::module_host_kind::EDITOR,
          modules::host_engine_version(),
          moduleRegistry.manifest(id),
          moduleRegistry.root_directory(id),
          editor.context().modules()->services()
        );
        modules::module_registration_set set = {};
        command_desc mutating = make_command("plugin.mutate");
        mutating.flags = command_flags::MUTATES;
        add_extension(set, mutating);
        CONJURE_REQUIRE_OK(consumer.validate(id, set, moduleRegistry));
        consumer.attach(id, context, set);
        const command_descriptor *descriptor = editor.context().registry().find("plugin.mutate");
        REQUIRE(descriptor != nullptr);
        CHECK(has_command_flag(*descriptor, command_flags::MUTATES));
        CHECK(has_command_flag(*descriptor, command_flags::NO_UNDO));

        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();
        const core::json::document result = editor.ok("plugin.mutate", core::json::object({{"x", 7}}));
        CHECK(result.root()["echo"].as_i64() == 7);
        CHECK(result.root()["revision"].as_u64() == revision + 1);
        CHECK(editor.context().undo().size() == entries);
        consumer.detach(id, nullptr);
        CHECK(editor.context().registry().find("plugin.mutate") == nullptr);
    }

    TEST_CASE("regression - code sweep F473 a module MUTATES and REQUIRES_SCENE command marks the scene dirty") {
        editor_test::headless_editor editor = {};
        editor_module_consumer consumer(editor.context().registry(), &editor.context().play());
        const modules::module_id id = any_module(editor);
        const std::unique_ptr<modules::module_context> context = context_of(editor, id);
        modules::module_registration_set set = {};
        command_desc sceneEdit = make_command("plugin.scene_edit");
        sceneEdit.flags = command_flags::MUTATES | command_flags::REQUIRES_SCENE;
        add_extension(set, sceneEdit);
        // Without REQUIRES_SCENE, or with the module's own ON_DISK, the command is not a scene edit.
        command_desc sceneless = make_command("plugin.sceneless");
        sceneless.flags = command_flags::MUTATES;
        add_extension(set, sceneless);
        command_desc fileEdit = make_command("plugin.file_edit");
        fileEdit.flags = command_flags::MUTATES | command_flags::REQUIRES_SCENE | command_flags::ON_DISK;
        add_extension(set, fileEdit);
        command_desc failing = make_command("plugin.scene_edit_fails");
        failing.flags = command_flags::MUTATES | command_flags::REQUIRES_SCENE;
        failing.handler = [](const core::json::value &, void *) -> core::result<core::json::document> {
            return core::make_error(protocol_error_code::INVALID_ARGS, "the module refuses");
        };
        add_extension(set, failing);
        CONJURE_REQUIRE_OK(consumer.validate(id, set, editor.context().modules()->registry()));
        consumer.attach(id, *context, set);

        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());
        (void) editor.ok("plugin.sceneless", core::json::object({{"x", 1}}));
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("plugin.file_edit", core::json::object({{"x", 2}}));
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK_FALSE(editor.send("plugin.scene_edit_fails", core::json::object({{"x", 3}})).ok);
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("plugin.scene_edit", core::json::object({{"x", 4}}));
        CHECK(editor.context().scene_dirty());
        (void) editor.create_entity("Later");
        (void) editor.ok("history.undo");
        CHECK(editor.context().scene_dirty());  // the module command has no inverse
        consumer.detach(id, nullptr);
    }

    TEST_CASE("editor_module_consumer - a module command flagged ON_DISK is registered without the flag") {
        editor_test::headless_editor editor = {};
        editor_module_consumer consumer(editor.context().registry(), &editor.context().play());
        const modules::module_id id = any_module(editor);
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        modules::module_context context(
          id,
          modules::module_host_kind::EDITOR,
          modules::host_engine_version(),
          moduleRegistry.manifest(id),
          moduleRegistry.root_directory(id),
          editor.context().modules()->services()
        );
        modules::module_registration_set set = {};
        command_desc file = make_command("plugin.write_file");
        file.flags = command_flags::MUTATES | command_flags::ON_DISK;
        add_extension(set, file);
        // Without MUTATES the flag alone would be refused by the registry; the consumer drops it there too.
        command_desc reader = make_command("plugin.read_file");
        reader.flags = command_flags::ON_DISK;
        add_extension(set, reader);
        CONJURE_REQUIRE_OK(consumer.validate(id, set, moduleRegistry));
        consumer.attach(id, context, set);
        const command_descriptor *descriptor = editor.context().registry().find("plugin.write_file");
        REQUIRE(descriptor != nullptr);
        // A module command has no inverse the play controller could keep: it stays MUTATES | NO_UNDO.
        CHECK(has_command_flag(*descriptor, command_flags::MUTATES));
        CHECK(has_command_flag(*descriptor, command_flags::NO_UNDO));
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::ON_DISK));
        const command_descriptor *readDescriptor = editor.context().registry().find("plugin.read_file");
        REQUIRE(readDescriptor != nullptr);
        CHECK(readDescriptor->flags == command_flags::NONE);

        (void) editor.ok("play.start");
        (void) editor.ok("plugin.write_file", core::json::object({{"x", 1}}));
        CHECK(editor.context().play().kept_file_edits() == 0);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == 0);
        consumer.detach(id, nullptr);
        CHECK(editor.context().registry().find("plugin.write_file") == nullptr);
        CHECK(editor.context().registry().find("plugin.read_file") == nullptr);
    }

    TEST_CASE("editor_module_consumer - a module command flagged SYNC_IN_BATCH is registered without the flag") {
        editor_test::headless_editor editor = {};
        editor_module_consumer consumer(editor.context().registry(), &editor.context().play());
        const modules::module_id id = any_module(editor);
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        modules::module_context context(
          id,
          modules::module_host_kind::EDITOR,
          modules::host_engine_version(),
          moduleRegistry.manifest(id),
          moduleRegistry.root_directory(id),
          editor.context().modules()->services()
        );
        modules::module_registration_set set = {};
        // The record's handler answers with a result only, never through an async reply: the promise of the flag
        // cannot hold, so the command stays out of batches like any other asynchronous one.
        command_desc batched = make_command("plugin.batched");
        batched.flags = command_flags::ASYNC | command_flags::SYNC_IN_BATCH;
        add_extension(set, batched);
        CONJURE_REQUIRE_OK(consumer.validate(id, set, moduleRegistry));
        consumer.attach(id, context, set);
        const command_descriptor *descriptor = editor.context().registry().find("plugin.batched");
        REQUIRE(descriptor != nullptr);
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::SYNC_IN_BATCH));
        CHECK(has_command_flag(*descriptor, command_flags::ASYNC));
        CHECK(has_command_flag(*descriptor, command_flags::NOT_IN_BATCH));
        consumer.detach(id, nullptr);
        CHECK(editor.context().registry().find("plugin.batched") == nullptr);
    }

    TEST_CASE("editor_module_consumer - a module command keeps READ_ONLY unless it also says MUTATES") {
        editor_test::headless_editor editor = {};
        editor_module_consumer consumer(editor.context().registry(), &editor.context().play());
        const modules::module_id id = any_module(editor);
        const modules::module_registry &moduleRegistry = editor.context().modules()->registry();
        modules::module_context context(
          id,
          modules::module_host_kind::EDITOR,
          modules::host_engine_version(),
          moduleRegistry.manifest(id),
          moduleRegistry.root_directory(id),
          editor.context().modules()->services()
        );
        modules::module_registration_set set = {};
        command_desc query = make_command("plugin.query");
        query.flags = command_flags::READ_ONLY;
        add_extension(set, query);
        // The registry would refuse the pair; the consumer keeps the stricter reading instead of losing the
        // command: it mutates, so it is not one for inspect-only clients.
        command_desc confused = make_command("plugin.confused");
        confused.flags = command_flags::READ_ONLY | command_flags::MUTATES;
        add_extension(set, confused);
        CONJURE_REQUIRE_OK(consumer.validate(id, set, moduleRegistry));
        consumer.attach(id, context, set);

        const command_descriptor *queryDescriptor = editor.context().registry().find("plugin.query");
        REQUIRE(queryDescriptor != nullptr);
        CHECK(queryDescriptor->flags == command_flags::READ_ONLY);
        CHECK(required_access(queryDescriptor->flags) == access_level::INSPECT);
        const command_descriptor *confusedDescriptor = editor.context().registry().find("plugin.confused");
        REQUIRE(confusedDescriptor != nullptr);
        CHECK(confusedDescriptor->flags == (command_flags::MUTATES | command_flags::NO_UNDO));
        CHECK(required_access(confusedDescriptor->flags) == access_level::FULL_CONTROL);
        consumer.detach(id, nullptr);
    }

    TEST_CASE("editor_module_consumer - can_detach is UNLOAD_BLOCKED while playing") {
        editor_test::headless_editor editor = {};
        editor_module_consumer &consumer = editor.context().module_consumer();
        const modules::module_id id = any_module(editor);
        CONJURE_CHECK_OK(consumer.can_detach(id, modules::unload_policy::REFUSE_IF_IN_USE));
        (void) editor.ok("play.start");
        CONJURE_CHECK_ERROR(
          consumer.can_detach(id, modules::unload_policy::REFUSE_IF_IN_USE),
          modules::module_error::UNLOAD_BLOCKED
        );
        CONJURE_CHECK_ERROR(
          consumer.can_detach(id, modules::unload_policy::REMOVE_INSTANCES),
          modules::module_error::UNLOAD_BLOCKED
        );
        (void) editor.ok("play.stop");
        CONJURE_CHECK_OK(consumer.can_detach(id, modules::unload_policy::REFUSE_IF_IN_USE));
    }

    TEST_CASE("regression - F101 a module named editor is refused so the built-in commands survive") {
        editor_test::headless_editor editor = {};
        // The failed load reports the refusal through the module manager's own log.
        editor.log().allow_errors();
        modules::module_manager &manager = *editor.context().modules();
        modules::static_module_desc desc = {};
        desc.identifier = "editor_impostor";
        desc.manifestJson = R"({"schema": 1, "name": "editor", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        const modules::module_id id = added.value();
        CONJURE_CHECK_ERROR(
          editor.context().module_consumer().validate(id, {}, manager.registry()),
          modules::module_error::REGISTRATION_CONFLICT
        );
        CHECK_FALSE(manager.load(id).has_value());
        CHECK(manager.registry().state(id) != modules::module_state::LOADED);
        CHECK(editor.context().registry().find("editor.state") != nullptr);
        CHECK(editor.context().registry().find("entity.create") != nullptr);
        // module.list credits the rejected module with none of the built-in commands.
        const core::json::document list = editor.ok("module.list");
        bool found = false;
        for (const core::json::value entry : list.root()["modules"]) {
            if (entry["name"].as_string() == "editor") {
                found = true;
                CHECK(entry["commands"].as_u64() == 0);
            }
        }
        CHECK(found);
        (void) editor.ok("editor.state");
    }

    TEST_CASE("regression - code sweep F073 module.list credits a plugin named editor that the engine loaded first "
              "with no command") {
        testing::log_capture logs = {};
        logs.allow_errors();   // the consumer refuses the reserved name as it joins, which is an ERROR
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        modules::static_module_desc impostor = {};
        impostor.identifier = "editor_impostor";
        impostor.manifestJson =
          R"({"schema": 1, "name": "editor", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        REQUIRE(application.context().modules != nullptr);
        modules::module_manager &manager = *application.context().modules;
        const core::result<modules::module_id> added = manager.add_static_module(impostor);
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));

        // As in the F073 case above: the engine shuts down while the context is alive, so nothing between here and
        // the shutdown may leave the case.
        editor_context context(application, nullptr, editor_display_mode::HEADLESS);
        command_request request = {};
        request.name = "module.list";
        const core::result<core::json::document> list = context.dispatcher().execute(request);
        application.shutdown();

        // It stays loaded without editor records, and the built-in commands, whose owner is also "editor", are not
        // its own.
        CONJURE_REQUIRE_OK(list);
        usize found = 0;
        for (const core::json::value entry : list->root()["modules"]) {
            if (entry["name"].as_string() == "editor") {
                ++found;
                CHECK(entry["state"].as_string() == "LOADED");
                CHECK(entry["commands"].as_u64() == 0);
            }
        }
        CHECK(found == 1);
    }

    TEST_CASE("module.list - every built-in module is loaded and listed with its command count") {
        editor_test::headless_editor editor = {};
        const core::json::document list = editor.ok("module.list");
        REQUIRE(list.root()["modules"].size() >= 1);
        CHECK(list.root()["loadOrder"].size() >= 1);
        CHECK(list.root()["pending"].as_i64() == 0);
        bool core = false;
        for (const core::json::value entry : list.root()["modules"]) {
            CHECK(entry["state"].as_string() == "LOADED");
            CHECK(entry["kind"].as_string() == "engine");
            core = core || entry["name"].as_string() == "conjure.core";
        }
        CHECK(core);
        CHECK(editor.fail(
          "module.unload",
          core::json::object({{"name", "conjure.core"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "module.load",
          core::json::object({{"name", "no_such_module"}})
        ) == protocol_error_code::INVALID_ARGS);
        const core::json::document loaded = editor.ok("module.load", core::json::object({{"name", "conjure.core"}}));
        CHECK_FALSE(loaded.root()["requested"].as_bool());
        CHECK(editor.fail(
          "module.discover",
          core::json::object({{"directory", "nowhere_at_all"}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail("module.build") == protocol_error_code::NOT_AVAILABLE);
    }

    TEST_CASE("regression - code sweep F193 module.build in a folder Windows starts no tool in says so before it "
      "starts cmake") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        {
            // Once the editor is up: a declared binary that does not exist fails at boot.
            const std::filesystem::path manifest = editor.project_directory() / "module.json";
            std::ofstream stream(testing::extended_length_path(manifest), std::ios::binary);
            REQUIRE(stream.is_open());
            stream << R"({"schema": 1, "name": "native", "version": "1.0.0", "engine": "*", "binary": "native"})";
        }
        const protocol_response response = editor.send("module.build");
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        const std::string expected = engine::deep_build_folder_message(editor.project_directory());
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            REQUIRE_FALSE(expected.empty());
            CHECK(response.errorMessage.find(expected) != std::string::npos);
        } else {
            CHECK(expected.empty());
        }
    }

    TEST_CASE("regression - code sweep F656 module.discover answers IO_ERROR for a file where a directory is "
      "expected") {
        editor_test::headless_editor editor = {};
        // project.cnjr exists but is not a directory: something is there, so the answer is not PATH_NOT_FOUND.
        const protocol_response file = editor.send(
          "module.discover",
          core::json::object({{"directory", "project.cnjr"}})
        );
        REQUIRE_FALSE(file.ok);
        CHECK(file.errorCode == protocol_error_code::IO_ERROR);
        CHECK(file.errorMessage.find("not a directory") != std::string::npos);
        const protocol_response missing = editor.send(
          "module.discover",
          core::json::object({{"directory", "nowhere_at_all"}})
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
    }

    TEST_CASE("regression - code sweep F336 module.discover answers how many modules it added beside a bad manifest") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        const auto write_manifest = [&root](std::string_view folder, std::string_view text) {
            const std::filesystem::path directory = root / "discovered" / folder;
            std::filesystem::create_directories(directory);
            std::ofstream(directory / "module.json", std::ios::binary) << text;
        };
        write_manifest("bad", "{");
        write_manifest("one", R"({"schema": 1, "name": "test.discovered_one", "version": "1.0.0", "engine": "*"})");
        write_manifest("two", R"({"schema": 1, "name": "test.discovered_two", "version": "1.0.0", "engine": "*"})");
        const core::json::document arguments = core::json::object({{"directory", "discovered"}});

        const core::json::document first = editor.ok("module.discover", arguments);
        CHECK(first.root()["added"].as_i64() == 2);
        CHECK(first.root()["warning"].as_string("").find("bad/module.json") != std::string_view::npos);
        REQUIRE(first.root()["rejected"].size() == 1);
        const core::json::value bad = first.root()["rejected"][0];
        CHECK(bad["manifest"].as_string("").ends_with("discovered/bad/module.json"));
        CHECK(bad["code"].as_string("") == "MANIFEST_INVALID");
        CHECK(bad["message"].as_string("") == first.root()["warning"].as_string(""));

        // The same folder again: nothing new, and each module that is there already is reported as a duplicate.
        const core::json::document again = editor.ok("module.discover", arguments);
        CHECK(again.root()["added"].as_i64() == 0);
        REQUIRE(again.root()["rejected"].size() == 3);
        CHECK(again.root()["rejected"][1]["code"].as_string("") == "DUPLICATE_NAME");
        CHECK(again.root()["rejected"][2]["code"].as_string("") == "DUPLICATE_NAME");
    }

    TEST_CASE("module.discover - a relative directory is looked up in the project and an empty one is its root") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        std::filesystem::create_directories(root / "modules");
        const core::json::document relative = editor.ok(
          "module.discover",
          core::json::object({{"directory", "modules"}})
        );
        CHECK(std::filesystem::path(std::string(relative.root()["directory"].as_string())) == root / "modules");
        CHECK(relative.root()["added"].as_i64() == 0);

        // The project root itself, as before the path rule was shared with the other commands (F187).
        const core::json::document empty = editor.ok("module.discover", core::json::object({{"directory", ""}}));
        std::error_code ignored = {};
        const std::filesystem::path reported = std::string(empty.root()["directory"].as_string());
        CHECK(std::filesystem::equivalent(reported, root, ignored));
        CHECK(empty.root()["added"].as_i64() == 0);
    }
}
