#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/component_access.h"
#include "editor/core/property_help.h"
#include "editor/core/property_help_texts.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/engine/project.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_settings.h"
#endif

#include <cctype>
#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// property_help.h: every property of the Inspector and the Project Settings says what it does, in words for people
// making a game. A new field without a text turns these red, by its name, and so does a text whose field is gone.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// The longest text, in characters: about three lines and a half of a tooltip.
    /// </summary>
    constexpr usize LONGEST_TEXT = 260;

    /// <summary>
    /// A property by the name a person would look for it under, and its text.
    /// </summary>
    using named_text = std::pair<std::string, std::string>;

    /// <summary>
    /// Every field the Inspector draws of a built-in type, the structs inside it included, once a type.
    /// </summary>
    void collect(const core::reflect::type_info &type, std::set<std::string> &seen, std::vector<named_text> &found) {
        if (!seen.insert(type.name).second) {
            return;
        }
        for (const core::reflect::field_info &field : type.fields) {
            if (field.attributes.hidden) {
                continue;
            }
            // One source for each text: a built-in field has none beside its reflection.
            CAPTURE(type.name);
            CAPTURE(field.name);
            CHECK(field.attributes.tooltip.empty());
            found.emplace_back(std::format("{}.{}", type.name, field.name), std::string(help::field_text(type, field)));
            if (field.structType != nullptr) {
                collect(*field.structType, seen, found);
            }
        }
    }

    [[nodiscard]] std::vector<named_text> component_texts(editor_test::headless_editor &editor) {
        std::vector<named_text> found = {};
        std::set<std::string> seen = {};
        const auto listed = editor.ok("reflection.components", core::json::object({{"includeHidden", true}}));
        const ecs::component_registry &registry = editor.context().components();
        for (const core::json::value component : listed.root()["components"]) {
            // Parent is visible but only entity.set_parent can change it. Hidden switch tags cannot
            // even be named by a command, so check visibility before resolving a name.
            const ecs::component_id listedId = {static_cast<u16>(component["id"].as_u64(ecs::component_id::INVALID))};
            REQUIRE(registry.is_registered(listedId));
            if (!access::is_editable(registry.info(listedId))) {
                continue;
            }
            const std::string name(component["name"].as_string());
            const core::result<ecs::component_id> id = access::resolve_component_type(registry, name);
            REQUIRE_MESSAGE(id.has_value(), name);
            const core::reflect::type_info *type = access::reflection_of(registry, id.value());
            if (name.starts_with("conjure.") && type != nullptr) {
                collect(*type, seen, found);
            }
        }
        return found;
    }

    /// <summary>
    /// The keys physics reads from the project file, as its source spells them: the panel shows each one the file has.
    /// </summary>
    [[nodiscard]] std::vector<std::string> physics_keys() {
        const std::filesystem::path path =
          std::filesystem::path(CONJURE_EDITOR_TEST_INCLUDE_DIR) / "../src/physics/physics_settings.cpp";
        std::ifstream stream(path, std::ios::binary);
        REQUIRE_MESSAGE(stream.is_open(), path.string());
        const std::string source(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>{});
        constexpr std::string_view OPENING = "key == \"";
        std::vector<std::string> keys = {};
        for (usize at = source.find(OPENING); at != std::string::npos; at = source.find(OPENING, at)) {
            at += OPENING.size();
            keys.push_back(source.substr(at, source.find('"', at) - at));
        }
        return keys;
    }

    [[nodiscard]] std::vector<named_text> setting_texts(const engine::project &project) {
        std::vector<named_text> found = {};
        const auto add = [&found](std::string_view section, std::string_view key) {
            found.emplace_back(std::format("{}/{}", section, key), std::string(help::setting_text(section, key)));
        };
        add("", "folder");
        add("", "icon");        // in the file once a picture is chosen
        const core::json::document file = project.to_json();
        if (!file.root()["window"].contains("title")) {
            add("window", "title");
        }
        for (const core::json::member entry : file.root().members()) {
            if (entry.key == "extensions") {
                continue;       // each module's own
            }
            if (entry.item.is_array()) {
                add(entry.key, "");
            } else if (entry.item.is_object()) {
                for (const core::json::member setting : entry.item.members()) {
                    add(entry.key, setting.key);
                }
            } else {
                add("", entry.key);
            }
        }
        if (!file.root().contains("runtime_components")) {
            add("runtime_components", "");      // an exported game's file has the list
        }
        // The two numbers of the text section have a row each, in people's units.
        for (const std::string_view key : {"dynamic_pool_pages", "rasterise_per_frame"}) {
            add("ui/text", key);
        }
        const std::vector<std::string> physics = physics_keys();
        CHECK(physics.size() >= 22);
        for (const std::string &key : physics) {
            add("physics", key);
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        add("rendering", "defaults");
        for (usize index = 0; index < renderer::SETTINGS_GROUP_COUNT; ++index) {
            add("rendering.defaults", renderer::to_string(static_cast<renderer::render_settings_group>(index)));
        }
#endif
        return found;
    }

    /// <summary>
    /// True when this build has the types or settings of a text's owner: a type of a module that is left out exists
    /// nowhere, and without the renderer the project has no Defaults rows.
    /// </summary>
    [[nodiscard]] bool built(std::string_view owner, std::string_view key) {
        const auto of = [owner](std::string_view module) {
            return owner.starts_with(module);
        };
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        if (of("conjure.renderer.") || of("rendering.defaults") || (owner == "rendering" && key == "defaults")) {
            return false;
        }
#endif
#if !defined(CONJURE_WITH_PHYSICS) || !CONJURE_WITH_PHYSICS
        if (of("conjure.physics.")) {
            return false;
        }
#endif
#if !defined(CONJURE_WITH_AUDIO) || !CONJURE_WITH_AUDIO
        if (of("conjure.audio.")) {
            return false;
        }
#endif
        (void) of;
        (void) key;
        return true;
    }

    [[nodiscard]] bool has_name(const std::vector<named_text> &texts, std::string_view name) {
        return std::any_of(texts.begin(), texts.end(), [name](const named_text &entry) {
            return entry.first == name;
        });
    }

    /// <summary>
    /// The texts of 'table' about none of 'existing' ("owner" + 'separator' + "key"), a line each.
    /// </summary>
    template <usize COUNT>
    [[nodiscard]] std::string stale_of(
      const std::array<help::help_entry, COUNT> &table,
      std::string_view separator,
      const std::vector<named_text> &existing
    ) {
        std::string stale = {};
        for (const help::help_entry &entry : table) {
            const std::string name = std::format("{}{}{}", entry.owner, separator, entry.key);
            if (built(entry.owner, entry.key) && !has_name(existing, name)) {
                stale += name + "\n";
            }
        }
        return stale;
    }

    [[nodiscard]] std::string missing_of(const std::vector<named_text> &texts) {
        std::string missing = {};
        for (const auto &[name, text] : texts) {
            if (text.empty()) {
                missing += name + "\n";
            }
        }
        return missing;
    }

    /// <summary>
    /// True for a letter in 'text' at 'index', of the given case.
    /// </summary>
    [[nodiscard]] bool letter_at(std::string_view text, usize index, bool upper) {
        if (index >= text.size()) {
            return false;
        }
        const unsigned char character = static_cast<unsigned char>(text[index]);
        return (upper ? std::isupper(character) : std::islower(character)) != 0;
    }

    /// <summary>
    /// What makes a text read as code: "" when nothing does.
    /// </summary>
    [[nodiscard]] std::string_view code_in(std::string_view text) {
        if (text.find('_') != std::string_view::npos) {
            return "an underscore name";
        }
        if (text.find("project.json") != std::string_view::npos) {
            return "the project file's name";
        }
        for (usize index = 1; index < text.size(); ++index) {
            const bool lowerBefore = letter_at(text, index - 1, false);
            // AgX is a tone mapping's own name.
            const bool agx = index >= 2 && text.substr(index - 2, 3) == "AgX";
            if (lowerBefore && letter_at(text, index, true) && !agx) {
                return "a camelCase name";
            }
            if (lowerBefore && (text[index] == '.' || text[index] == '/') && letter_at(text, index + 1, false)) {
                return "a path of names";
            }
        }
        return {};
    }
}

TEST_SUITE("editor/property_help") {

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("property_help - the body and trigger texts explain child colliders") {
        editor_test::headless_editor editor = {};
        bool motion = false;
        usize triggers = 0;
        for (const auto &[name, text] : component_texts(editor)) {
            if (name == "conjure.physics.rigid_body.motionType") {
                CHECK(text.find("child without its own rigid body") != std::string::npos);
                motion = true;
            } else if (name.starts_with("conjure.physics.") && name.ends_with("_collider.isTrigger")) {
                CAPTURE(name);
                CHECK(text.find("child of a solid body") != std::string::npos);
                ++triggers;
            }
        }
        CHECK(motion);
        CHECK(triggers == 5);
    }

    TEST_CASE("property_help - the lift departure help names the choice shown in the Inspector") {
        editor_test::headless_editor editor = {};
        bool found = false;
        for (const auto &[name, text] : component_texts(editor)) {
            if (name == "conjure.physics.character_controller.whenLeavingAPlatform") {
                found = true;
                CHECK(text.find("Keep All But Downward Speed") != std::string::npos);
            }
        }
        CHECK(found);
    }

    TEST_CASE("property_help - joint fields explain both angle stops in Inspector units") {
        editor_test::headless_editor editor = {};
        const std::vector<named_text> texts = component_texts(editor);
        usize count = 0;
        usize stops = 0;
        for (const auto &[name, text] : texts) {
            if (name.starts_with("conjure.physics.joint.")) {
                CAPTURE(name);
                ++count;
                CHECK_FALSE(text.empty());
                if (name.ends_with("minimumAngle") || name.ends_with("maximumAngle")) {
                    ++stops;
                    CHECK(text.find("degrees") != std::string::npos);
                }
            }
        }
        CHECK(count == 23);
        CHECK(stops == 2);
    }
#endif

    TEST_CASE("property_help - every built-in component field the Inspector shows has a text") {
        editor_test::headless_editor editor = {};
        const std::vector<named_text> texts = component_texts(editor);
        CHECK(texts.size() > 100);
        CHECK(missing_of(texts) == "");
    }

    TEST_CASE("property_help - the two Hot reload switches explain when saved scripts compile") {
        const auto scripts = help::setting_text("scripting", "hot_reload");
        CHECK(scripts.find("Compile saved scripts automatically") != std::string_view::npos);
        CHECK(scripts.find("stop playing") != std::string_view::npos);
        CHECK(scripts.find("Compile scripts or Play") != std::string_view::npos);
        const auto imports = help::setting_text("assets", "hot_reload");
        CHECK(imports.find("its own Hot reload setting") != std::string_view::npos);
        CHECK(imports.find("project opens next") != std::string_view::npos);
    }

    TEST_CASE("property_help - every setting the Project Settings show has a text") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().project() != nullptr);
        const std::vector<named_text> texts = setting_texts(*editor.context().project());
        CHECK(texts.size() > 60);
        CHECK(missing_of(texts) == "");
        // A module's own section has none.
        CHECK(help::setting_text("extensions", "physics_layers").empty());
    }

    TEST_CASE("property_help - every preference has a text") {
        editor_test::headless_editor editor = {};
        const core::json::document stored = editor.ok("editor.preferences.get");
        std::vector<named_text> texts = {};
        for (const auto [key, value] : stored.root().members()) {
            (void) value;
            // The size of the UI has no control in the editor, and the Game tab's menu shows the previews by name.
            if (key != "uiScale" && key != "gameShape" && key != "gameShapes") {
                texts.emplace_back(std::string(key), std::string(help::preference_text(key)));
            }
        }
        CHECK(texts.size() == help::PREFERENCE_TEXTS.size());
        CHECK(missing_of(texts) == "");
    }

    TEST_CASE("property_help - a text whose field or setting no longer exists is found, by name") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().project() != nullptr);
        const std::vector<named_text> fields = component_texts(editor);
        CHECK(stale_of(help::FIELD_TEXTS, ".", fields) == "");
        CHECK(stale_of(help::SETTING_TEXTS, "/", setting_texts(*editor.context().project())) == "");
        // The check itself: a field renamed and a component gone.
        constexpr std::array<help::help_entry, 3> OLD = {{
            {"conjure.scene.name", "value", "Kept."},
            {"conjure.scene.name", "title", "Renamed."},
            {"conjure.scene.gone", "value", "Removed."},
        }};
        CHECK(stale_of(OLD, ".", fields) == "conjure.scene.name.title\nconjure.scene.gone.value\n");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("property_help - local mode ticks and values explain the switch and a smooth alternative") {
        editor_test::headless_editor editor = {};
        const auto texts = component_texts(editor);
        constexpr std::array<std::string_view, 10> MODES = {
          "overrideExposure", "exposure", "overrideTonemap", "tonemap", "overrideAgxLook", "agxLook",
          "overrideBloomEnabled", "bloomEnabled", "overrideSsaoEnabled", "ssaoEnabled",
        };
        for (const auto field : MODES) {
            CAPTURE(field);
            const auto name = std::format("conjure.renderer.post_process_volume.{}", field);
            const auto found = std::find_if(texts.begin(), texts.end(), [&](const named_text &row) {
                return row.first == name;
            });
            REQUIRE(found != texts.end());
            const auto &text = found->second;
            CHECK(text.find("switch") != std::string::npos);
            CHECK(text.find("half weight") != std::string::npos);
            CHECK(text.find("fade") != std::string::npos);
        }
    }

    TEST_CASE("property_help - a particle trail explains which movement keeps births evenly spaced") {
        editor_test::headless_editor editor = {};
        bool found = false;
        for (const auto &[name, text] : component_texts(editor)) {
            if (name == "conjure.renderer.particle_emitter.rate") {
                found = true;
                CHECK(text.find("fixed update") != std::string::npos);
                CHECK(text.find("physics") != std::string::npos);
            }
        }
        CHECK(found);
    }

    TEST_CASE("property_help - the rendering fields whose texts left the renderer's headers are among those checked") {
        // They carried a tooltip beside their reflection until #328, held by "render_settings - every numeric field
        // carries its range".
        constexpr std::array<std::string_view, 34> MOVED = {
            "conjure.renderer.render_settings.priority",
            "conjure.renderer.render_settings.overridePostProcess",
            "conjure.renderer.render_settings.overrideShadows",
            "conjure.renderer.render_settings.overrideSsao",
            "conjure.renderer.render_settings.overrideAntiAliasing",
            "conjure.renderer.post_process.overridePostProcess",
            "conjure.renderer.post_process.overrideSsao",
            "conjure.renderer.post_process_settings.manualEv100",
            "conjure.renderer.post_process_settings.exposureCompensation",
            "conjure.renderer.post_process_settings.adaptationSpeedUp",
            "conjure.renderer.post_process_settings.adaptationSpeedDown",
            "conjure.renderer.post_process_settings.minEv100",
            "conjure.renderer.post_process_settings.maxEv100",
            "conjure.renderer.post_process_settings.bloomIntensity",
            "conjure.renderer.post_process_settings.reinhardWhitePoint",
            "conjure.renderer.post_process_settings.exposure",
            "conjure.renderer.post_process_settings.tonemap",
            "conjure.renderer.post_process_settings.agxLook",
            "conjure.renderer.post_process_settings.bloomEnabled",
            "conjure.renderer.shadow_settings.distance",
            "conjure.renderer.shadow_settings.splitLambda",
            "conjure.renderer.shadow_settings.casterPadding",
            "conjure.renderer.shadow_settings.pcfRadiusTexels",
            "conjure.renderer.shadow_settings.normalOffsetTexels",
            "conjure.renderer.shadow_settings.cascadeCount",
            "conjure.renderer.shadow_settings.defaultFilter",
            "conjure.renderer.shadow_settings.enabled",
            "conjure.renderer.ssao_settings.radius",
            "conjure.renderer.ssao_settings.intensity",
            "conjure.renderer.ssao_settings.thickness",
            "conjure.renderer.ssao_settings.enabled",
            "conjure.renderer.anti_aliasing_settings.msaaSampleCount",
            "conjure.renderer.anti_aliasing_settings.post",
            "conjure.renderer.anti_aliasing_settings.fxaaSubpixel",
        };
        editor_test::headless_editor editor = {};
        const std::vector<named_text> texts = component_texts(editor);
        for (const std::string_view name : MOVED) {
            CAPTURE(name);
            const auto found = std::find_if(texts.begin(), texts.end(), [name](const named_text &entry) {
                return entry.first == name;
            });
            REQUIRE(found != texts.end());
            CHECK_FALSE(found->second.empty());
        }
    }
#endif

    TEST_CASE("property_help - a text is one to three short sentences without a name of code") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().project() != nullptr);
        std::vector<named_text> texts = component_texts(editor);
        const std::vector<named_text> settings = setting_texts(*editor.context().project());
        texts.insert(texts.end(), settings.begin(), settings.end());
        for (const auto &[name, text] : texts) {
            CAPTURE(name);
            CAPTURE(text);
            CHECK(code_in(text) == "");
            CHECK(text.size() <= LONGEST_TEXT);
            CHECK(text.ends_with('.'));
            CHECK(letter_at(text, 0, true));
            usize sentences = 1;
            for (usize at = text.find(". "); at != std::string::npos; at = text.find(". ", at + 1)) {
                ++sentences;
            }
            CHECK(sentences <= 3);
        }
        // The check itself: what it is there to catch.
        CHECK(code_in("time.fixed_hz in the file") != "");
        CHECK(code_in("Set rendering.backend first.") != "");
        CHECK(code_in("The nearPlane distance.") != "");
        CHECK(code_in("See project.json.") != "");
        CHECK(code_in("The look of AgX.") == "");
        CHECK(code_in("At least 0.05. Needs .NET on the PC.") == "");
    }

    TEST_CASE("property_help - a field the editor has no text for keeps its own tooltip, a module's") {
        core::reflect::field_info field = {};
        field.name = "speed";
        field.attributes.tooltip = "How fast the enemy walks.";
        core::reflect::type_info type = {};
        type.name = "game.enemy";
        CHECK(help::field_text(type, field) == "How fast the enemy walks.");
        field.attributes.tooltip.clear();
        CHECK(help::field_text(type, field).empty());
    }

    TEST_CASE("reflection.type - a field's tooltip is the text the Inspector shows") {
        editor_test::headless_editor editor = {};
        const core::json::document camera = editor.ok("reflection.type", core::json::object({{"name", "camera"}}));
        const ecs::component_registry &registry = editor.context().components();
        const core::result<ecs::component_id> id = access::resolve_component_type(registry, "camera");
        REQUIRE(id.has_value());
        const core::reflect::type_info *type = access::reflection_of(registry, id.value());
        REQUIRE(type != nullptr);
        for (const core::json::value field : camera.root()["type"]["fields"]) {
            const std::string name(field["name"].as_string());
            CAPTURE(name);
            const core::reflect::field_info *info = type->find_field(name);
            REQUIRE(info != nullptr);
            const std::string_view text = help::field_text(*type, *info);
            CHECK_FALSE(text.empty());
            CHECK(field["attributes"]["tooltip"].as_string() == text);
        }
    }
}
