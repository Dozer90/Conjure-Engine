#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/math.h"
    #include "conjure/core/reflect/json_conversion.h"
    #include "conjure/core/string_id.h"
    #include "conjure/core/types.h"
    #include "conjure/core/uuid.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/world.h"
    #include "conjure/editor/editor_context.h"
    #include "conjure/editor/user_settings.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_settings.h"
#endif

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// render.resolved_settings and the seeding of the two rendering-settings components by component.add, entity.create
// and entity.create_many (render-settings design 2.5, 3.6; anti-aliasing design 2.5): which layer each group comes
// from for the editor camera, the game camera and a camera entity, the scene layer's winner and ambiguity per group, a
// new component that starts as the settings in effect and a redo that puts back the value it was given, and the two
// types' aliases. The project layer is the live engine_context::renderDefaults the renderer subsystem publishes in the
// headless editor too. The catalogue fixtures render_resolved_settings*.json pin the replies of an empty scene.

using namespace conjure;
using namespace conjure::editor;

namespace {
    // The two rendering-settings component types by alias: component.add, entity.create and entity.create_many seed
    // them, and a build without the renderer does not register them.
    constexpr std::array<std::string_view, 2> SEEDED_TYPES = {"render_settings", "post_process"};
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    // The four groups as the result names them, in render_settings_group order.
    constexpr std::array<std::string_view, 4> GROUPS = {"postProcess", "shadows", "ssao", "antiAliasing"};

    // Guids in a known order: the scene winner rule sends a priority tie to the lower one.
    constexpr std::string_view LOW_GUID = "11111111-1111-5111-8111-111111111111";
    constexpr std::string_view HIGH_GUID = "22222222-2222-5222-8222-222222222222";
    constexpr std::string_view HIGHER_GUID = "33333333-3333-5333-8333-333333333333";
    constexpr std::string_view HIGHEST_GUID = "44444444-4444-5444-8444-444444444444";

    // Two guids in a known order, both below a generated (random) guid but for a chance of about 1 in 2^60.
    constexpr std::string_view FIRST_GUID = "00000000-0000-4000-8000-000000000001";
    constexpr std::string_view SECOND_GUID = "00000000-0000-4000-8000-000000000002";

    // Project defaults that differ from the engine's in three groups.
    constexpr std::string_view PROJECT_DEFAULTS = R"("rendering": {"defaults": {)"
                                                  R"("post_process": {"bloom_intensity": 0.06},)"
                                                  R"("ssao": {"radius": 0.75},)"
                                                  R"("anti_aliasing": {"msaa_sample_count": 4}}})";

    /// <summary>
    /// An entity created by entity.create with the given {type: value} components and, when 'guid' is not empty,
    /// that guid; its guid. Two frames run after it, so a camera's transforms are propagated and "game" finds it.
    /// </summary>
    std::string create_entity_with(
      editor_test::headless_editor &editor,
      std::string_view name,
      core::json::document components,
      std::string_view guid = {}
    ) {
        core::json::document create = core::json::object({{"name", name}, {"components", std::move(components)}});
        if (!guid.empty()) {
            create.set("guid", guid);
        }
        const core::json::document created = editor.ok("entity.create", std::move(create));
        editor.pump(2);
        return std::string(created.root()["guid"].as_string());
    }

    /// <summary>
    /// An entity with a render_settings component of the given value; its guid.
    /// </summary>
    std::string add_settings(
      editor_test::headless_editor &editor,
      std::string_view name,
      core::json::document value,
      std::string_view guid = {}
    ) {
        return create_entity_with(editor, name, core::json::object({{"render_settings", std::move(value)}}), guid);
    }

    /// <summary>
    /// render.resolved_settings for a camera; "" omits the argument.
    /// </summary>
    core::json::document resolved(editor_test::headless_editor &editor, std::string_view camera = {}) {
        core::json::document args = core::json::document::object();
        if (!camera.empty()) {
            args.set("camera", camera);
        }
        return editor.ok("render.resolved_settings", std::move(args));
    }

    /// <summary>
    /// The value of the component of the given type an entity carries, as component.get reads it.
    /// </summary>
    core::json::document component_value(
      editor_test::headless_editor &editor,
      std::string_view entity,
      std::string_view type
    ) {
        const core::json::document got =
          editor.ok("component.get", core::json::object({{"entity", entity}, {"path", type}}));
        return core::json::document::from_value(got.root()["value"]);
    }

    /// <summary>
    /// The value component.add gives a component of the given type that comes without one, added to a new entity of
    /// its own (a seed changes nothing the scene resolves).
    /// </summary>
    core::json::document component_add_seed(editor_test::headless_editor &editor, std::string_view type) {
        const std::string entity = editor.create_entity("SeedReference");
        const core::json::document added =
          editor.ok("component.add", core::json::object({{"entity", entity}, {"type", type}}));
        return core::json::document::from_value(added.root()["value"]);
    }

    /// <summary>
    /// Sets the live project defaults' bloom intensity directly, without a history entry, so what a seed reads
    /// changes between an undo and its redo.
    /// </summary>
    void set_live_bloom_intensity(editor_test::headless_editor &editor, f32 intensity) {
        renderer::render_defaults *liveDefaults = editor.context().engine_context().renderDefaults;
        REQUIRE(liveDefaults != nullptr);
        renderer::render_settings changed = liveDefaults->get();
        changed.postProcess.bloomIntensity = intensity;
        liveDefaults->set(changed);
    }

    /// <summary>
    /// The guid string a result names in sceneEntities for a group, "" for null.
    /// </summary>
    std::string scene_entity(const core::json::document &result, std::string_view group) {
        const core::json::value entity = result.root()["sceneEntities"][group];
        REQUIRE(entity.is_valid());
        return entity.is_null() ? std::string() : std::string(entity.as_string());
    }
}

#endif

TEST_SUITE("editor/commands_render") {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("render.resolved_settings - without a scene every group is the project's") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        for (const std::string_view camera : {std::string_view(), std::string_view("editor")}) {
            CAPTURE(camera);
            const core::json::document result = resolved(editor, camera);
            for (const std::string_view group : GROUPS) {
                CAPTURE(group);
                CHECK(result.root()["sources"][group].as_string() == "project");
                CHECK(scene_entity(result, group).empty());
                CHECK_FALSE(result.root()["ambiguous"][group].as_bool(true));
            }
            CHECK(result.root()["settings"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.06));
            CHECK(result.root()["settings"]["ssao"]["radius"].as_f64() == doctest::Approx(0.75));
            CHECK(result.root()["settings"]["antiAliasing"]["msaaSampleCount"].as_u64() == 4);
            CHECK(result.root()["settings"]["shadows"]["distance"].as_f64() == doctest::Approx(100.0));
            CHECK_FALSE(result.root()["postProcessDisabled"].as_bool(true));
        }
        // Another camera needs a scene to look in.
        const core::json::document game = core::json::object({{"camera", "game"}});
        CHECK(editor.fail("render.resolved_settings", game) == protocol_error_code::SCENE_NOT_OPEN);
        const core::json::document guid = core::json::object({{"camera", core::uuid::generate().to_string()}});
        CHECK(editor.fail("render.resolved_settings", guid) == protocol_error_code::SCENE_NOT_OPEN);
    }

    TEST_CASE("render.resolved_settings - a render_settings component wins only the groups it overrides and names "
              "its guid") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const std::string look = add_settings(
          editor,
          "Look",
          core::json::object({
            {"overrideShadows", true},
            {"overrideSsao", true},
            {"shadows", core::json::object({{"distance", 42.0}})},
            {"ssao", core::json::object({{"radius", 2.0}})},
          })
        );
        // A component that overrides nothing takes part in no group, whatever its priority.
        (void) add_settings(editor, "Idle", core::json::object({{"priority", 50}}));
        // A disabled entity's component takes no part either.
        const std::string off = add_settings(
          editor,
          "Off",
          core::json::object({
            {"priority", 9},
            {"overridePostProcess", true},
            {"postProcess", core::json::object({{"bloomIntensity", 0.5}})},
          })
        );
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", false}}));
        // Nor does an inactive one's: a child of the disabled entity, though it outranks Look on shadows.
        const core::json::document createdChild = editor.ok(
          "entity.create",
          core::json::object({
            {"name", "OffChild"},
            {"parent", off},
            {"components",
             core::json::object({
               {"render_settings",
                core::json::object({
                  {"priority", 20},
                  {"overrideShadows", true},
                  {"shadows", core::json::object({{"distance", 7.0}})},
                })},
             })},
          })
        );
        editor.pump(2);
        const std::string child = std::string(createdChild.root()["guid"].as_string());

        for (const std::string_view camera : {std::string_view(), std::string_view("editor")}) {
            CAPTURE(camera);
            const core::json::document result = resolved(editor, camera);
            const core::json::value root = result.root();
            CHECK(root["sources"]["shadows"].as_string() == "scene");
            CHECK(root["sources"]["ssao"].as_string() == "scene");
            CHECK(root["sources"]["postProcess"].as_string() == "project");
            CHECK(root["sources"]["antiAliasing"].as_string() == "project");
            CHECK(scene_entity(result, "shadows") == look);
            CHECK(scene_entity(result, "ssao") == look);
            CHECK(scene_entity(result, "postProcess").empty());
            CHECK(scene_entity(result, "antiAliasing").empty());
            CHECK(root["settings"]["shadows"]["distance"].as_f64() == doctest::Approx(42.0));
            CHECK(root["settings"]["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
            CHECK(root["settings"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.06));
            CHECK(root["settings"]["antiAliasing"]["msaaSampleCount"].as_u64() == 4);
            for (const std::string_view group : GROUPS) {
                CAPTURE(group);
                CHECK_FALSE(root["ambiguous"][group].as_bool(true));
            }
        }

        // Enabled again, it wins the post-process group alone.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", true}}));
        const core::json::document enabled = resolved(editor);
        CHECK(enabled.root()["sources"]["postProcess"].as_string() == "scene");
        CHECK(scene_entity(enabled, "postProcess") == off);
        CHECK(enabled.root()["settings"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.5));
        // Its child is active again and wins shadows over Look.
        CHECK(scene_entity(enabled, "shadows") == child);
        CHECK(enabled.root()["settings"]["shadows"]["distance"].as_f64() == doctest::Approx(7.0));
        CHECK(scene_entity(enabled, "ssao") == look);
    }

    TEST_CASE("render.resolved_settings - two top-priority overrides of one group report it ambiguous") {
        editor_test::headless_editor editor = {};
        const core::json::document tied = core::json::object({
          {"priority", 3},
          {"overrideSsao", true},
          {"ssao", core::json::object({{"radius", 4.0}})},
        });
        (void) add_settings(editor, "High", tied, HIGH_GUID);
        const core::json::document lower = core::json::object({
          {"priority", 3},
          {"overrideSsao", true},
          {"ssao", core::json::object({{"radius", 3.0}})},
        });
        (void) add_settings(editor, "Low", lower, LOW_GUID);
        // A lower priority neither wins nor makes the tie.
        (void) add_settings(
          editor,
          "Under",
          core::json::object({{"priority", 1}, {"overrideSsao", true}, {"overrideShadows", true}})
        );

        const core::json::document result = resolved(editor);
        const core::json::value root = result.root();
        CHECK(root["ambiguous"]["ssao"].as_bool(false));
        CHECK_FALSE(root["ambiguous"]["shadows"].as_bool(true));
        CHECK_FALSE(root["ambiguous"]["postProcess"].as_bool(true));
        CHECK_FALSE(root["ambiguous"]["antiAliasing"].as_bool(true));
        // The tie goes to the lower guid.
        CHECK(scene_entity(result, "ssao") == LOW_GUID);
        CHECK(root["settings"]["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        CHECK(root["sources"]["shadows"].as_string() == "scene");
    }

    TEST_CASE("render.resolved_settings - game and a guid apply the camera's post_process groups, editor and omitted "
              "do not") {
        editor_test::headless_editor editor = {};
        const std::string look = add_settings(
          editor,
          "Look",
          core::json::object({
            {"overridePostProcess", true},
            {"postProcess", core::json::object({{"bloomIntensity", 0.2}})},
          })
        );
        const std::string camera = create_entity_with(
          editor,
          "Main",
          core::json::object({
            {"camera", core::json::object({{"isMain", true}})},
            {"post_process",
             core::json::object({
               {"overridePostProcess", true},
               {"postProcess", core::json::object({{"bloomIntensity", 0.5}})},
             })},
          })
        );

        for (const std::string_view name : {std::string_view("game"), std::string_view(camera)}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            const core::json::value root = result.root();
            CHECK(root["sources"]["postProcess"].as_string() == "camera");
            CHECK(root["settings"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.5));
            // The scene layer's winner, never the camera entity.
            CHECK(scene_entity(result, "postProcess") == look);
            CHECK(root["sources"]["ssao"].as_string() == "project");
            CHECK(root["sources"]["shadows"].as_string() == "project");
            CHECK_FALSE(root["postProcessDisabled"].as_bool(true));
        }
        // By hierarchy path, as view.screenshot takes it.
        CHECK(resolved(editor, "Main").root()["sources"]["postProcess"].as_string() == "camera");
        for (const std::string_view name : {std::string_view(), std::string_view("editor")}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            CHECK(result.root()["sources"]["postProcess"].as_string() == "scene");
            CHECK(result.root()["settings"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.2));
        }

        // Without a scene winner the camera's group still applies and sceneEntities names nobody.
        (void) editor.ok("component.remove", core::json::object({{"entity", look}, {"type", "render_settings"}}));
        for (const std::string_view name : {std::string_view("game"), std::string_view(camera)}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            CHECK(result.root()["sources"]["postProcess"].as_string() == "camera");
            CHECK(scene_entity(result, "postProcess").empty());
        }
    }

    TEST_CASE("render.resolved_settings - game and a guid of a camera without a post_process component resolve as the "
              "editor camera does") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const std::string look = add_settings(
          editor,
          "Look",
          core::json::object({
            {"overridePostProcess", true},
            {"overrideSsao", true},
            {"postProcess", core::json::object({{"bloomIntensity", 0.2}})},
            {"ssao", core::json::object({{"radius", 2.0}})},
          })
        );
        const std::string bare =
          create_entity_with(editor, "Bare", core::json::object({{"camera", core::json::object({{"isMain", true}})}}));
        const core::json::document editorView = resolved(editor);
        for (const std::string_view name : {std::string_view("game"), std::string_view(bare)}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            const core::json::value root = result.root();
            CHECK(root["settings"] == editorView.root()["settings"]);
            CHECK(root["sources"] == editorView.root()["sources"]);
            CHECK(root["sceneEntities"] == editorView.root()["sceneEntities"]);
            CHECK(root["ambiguous"] == editorView.root()["ambiguous"]);
            CHECK(root["sources"]["postProcess"].as_string() == "scene");
            CHECK(scene_entity(result, "postProcess") == look);
            CHECK(scene_entity(result, "ssao") == look);
            CHECK_FALSE(root["postProcessDisabled"].as_bool(true));
        }
    }

    TEST_CASE("render.resolved_settings - reports the anti-aliasing group: project source without a component, scene "
              "source and guid for an overrideAntiAliasing winner, ambiguous for two at the top priority, never camera "
              "for game or a guid") {
        editor_test::headless_editor editor = {};
        const std::string camera = create_entity_with(
          editor,
          "Main",
          core::json::object({
            {"camera", core::json::object({{"isMain", true}})},
            {"post_process", core::json::object({{"overridePostProcess", true}, {"overrideSsao", true}})},
          })
        );
        const core::json::document plain = resolved(editor);
        CHECK(plain.root()["sources"]["antiAliasing"].as_string() == "project");
        CHECK(scene_entity(plain, "antiAliasing").empty());
        CHECK(plain.root()["settings"]["antiAliasing"]["msaaSampleCount"].as_u64() == 1);

        const std::string winner = add_settings(
          editor,
          "Antialiased",
          core::json::object({
            {"priority", 1},
            {"overrideAntiAliasing", true},
            {"antiAliasing", core::json::object({{"msaaSampleCount", 4}, {"post", "FXAA"}})},
          }),
          LOW_GUID
        );
        for (const std::string_view name : {std::string_view(), std::string_view("game"), std::string_view(camera)}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            CHECK(result.root()["sources"]["antiAliasing"].as_string() == "scene");
            CHECK(scene_entity(result, "antiAliasing") == winner);
            CHECK(result.root()["settings"]["antiAliasing"]["msaaSampleCount"].as_u64() == 4);
            CHECK(result.root()["settings"]["antiAliasing"]["post"].as_string() == "FXAA");
            CHECK_FALSE(result.root()["ambiguous"]["antiAliasing"].as_bool(true));
        }

        (void) add_settings(
          editor,
          "Rival",
          core::json::object({
            {"priority", 1},
            {"overrideAntiAliasing", true},
            {"antiAliasing", core::json::object({{"msaaSampleCount", 2}})},
          }),
          HIGH_GUID
        );
        for (const std::string_view name : {std::string_view(), std::string_view("game"), std::string_view(camera)}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            CHECK(result.root()["ambiguous"]["antiAliasing"].as_bool(false));
            CHECK(result.root()["sources"]["antiAliasing"].as_string() == "scene");
            CHECK(scene_entity(result, "antiAliasing") == winner);
        }
    }

    TEST_CASE("render.resolved_settings - editor and game cameras sample volumes independently") {
        editor_test::headless_editor editor = {};
        editor.context().user_settings().matchGameExposure = false;
        const auto main = create_entity_with(
          editor, "Main", core::json::object({{"camera", core::json::object({{"isMain", true}})}})
        );
        const auto inside = create_entity_with(
          editor, "Inside", core::json::object({{"camera", core::json::object({{"isMain", false}})}})
        );
        const auto cave = create_entity_with(editor, "Cave", core::json::object({
          {"post_process_volume", core::json::object({
            {"shape", "SPHERE"}, {"radius", 1.0}, {"fadeDistance", 0.0},
            {"overrideExposureCompensation", true}, {"exposureCompensation", -2.0},
            {"overrideSsaoRadius", true}, {"ssaoRadius", 3.0},
          })},
        }));
        const auto place = [&](std::string_view guid, std::string_view path) {
            (void) editor.ok("component.set", core::json::object({{"entity", guid}, {"path", path}, {"value", 9.0}}));
        };
        place(inside, "transform.position.x");
        place(cave, "post_process_volume.offset.x");
        editor.context().camera().set_look_at(math::vec3(9.0f, 0.0f, 0.0f), math::vec3(0.0f));
        const auto check = [&](std::string_view camera, bool inCave) {
            CAPTURE(camera);
            const auto result = resolved(editor, camera);
            const auto root = result.root();
            const auto source = inCave ? "volume" : "project";
            CHECK(root["sources"]["postProcess"].as_string() == source);
            CHECK(root["sources"]["ssao"].as_string() == source);
            CHECK(root["sources"]["shadows"].as_string() == "project");
            CHECK(root["sources"]["antiAliasing"].as_string() == "project");
            const auto post = root["settings"]["postProcess"];
            CHECK(post["exposureCompensation"].as_f64() == (inCave ? -2.0 : 0.0));
            CHECK(root["settings"]["ssao"]["radius"].as_f64() == (inCave ? 3.0 : 1.0));
            CHECK(scene_entity(result, "postProcess").empty());
        };
        check({}, true);
        check("editor", true);
        check("game", false);
        check(main, false);
        check("Inside", true);
        check(inside, true);
        place(main, "transform.position.x");
        check("game", true);
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", cave}, {"type", "post_process_volume"}, {"enabled", false},
        }));
        check("game", false);
        check("editor", false);
        (void) editor.ok("history.undo");
        check("game", true);
        (void) editor.ok("component.remove", core::json::object({{"entity", cave}, {"type", "post_process_volume"}}));
        check(inside, false);
    }

    TEST_CASE("render.resolved_settings - Lit 3D borrows only exposure from the game camera volume") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.user_settings().matchGameExposure = true;
        const auto main = create_entity_with(
          editor, "Main", core::json::object({{"camera", core::json::object({{"isMain", true}})}})
        );
        (void) create_entity_with(editor, "Cave", core::json::object({
          {"post_process_volume", core::json::object({
            {"shape", "SPHERE"}, {"radius", 1.0}, {"fadeDistance", 0.0},
            {"overrideExposureCompensation", true}, {"exposureCompensation", -2.0},
            {"overrideSsaoRadius", true}, {"ssaoRadius", 3.0},
          })},
        }));
        context.camera().set_look_at(math::vec3(9.0f, 0.0f, 0.0f), math::vec3(0.0f));
        const auto game = resolved(editor, "game");
        REQUIRE(game.root()["settings"]["postProcess"]["exposureCompensation"].as_f64() == -2.0);
        REQUIRE(game.root()["settings"]["ssao"]["radius"].as_f64() == 3.0);
        const auto matched = resolved(editor, "editor");
        CHECK(resolved(editor) == matched);
        CHECK(matched.root()["settings"]["postProcess"]["exposureCompensation"].as_f64() == -2.0);
        CHECK(matched.root()["settings"]["ssao"]["radius"].as_f64() == 1.0);
        CHECK(matched.root()["sources"]["postProcess"].as_string() == "project");
        CHECK_FALSE(matched.root()["postProcessDisabled"].as_bool(true));
        const auto compensation = [&] {
            return resolved(editor).root()["settings"]["postProcess"]["exposureCompensation"].as_f64(99.0);
        };
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
        CHECK(compensation() == 0.0);
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "lit"}}));
        CHECK(compensation() == -2.0);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        CHECK(resolved(editor).root()["postProcessDisabled"].as_bool(false));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        context.camera().set_look_at(math::vec3(9.0f, 0.0f, 0.0f), math::vec3(0.0f));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", main}, {"type", "camera"}, {"enabled", false},
        }));
        CHECK(compensation() == 0.0);
        CHECK_FALSE(resolved(editor).root()["postProcessDisabled"].as_bool(true));
    }

    TEST_CASE("render.resolved_settings - volumes respect priority and GUID without replacing scene evidence") {
        editor_test::headless_editor editor = {};
        const auto sceneLayer = core::json::object({{"overridePostProcess", true}});
        (void) add_settings(editor, "Day", sceneLayer, HIGHER_GUID);
        (void) add_settings(editor, "Night", sceneLayer, HIGHEST_GUID);
        const auto camera = create_entity_with(editor, "Eye", core::json::object({
          {"camera", core::json::object({{"postProcess", false}})},
          {"post_process", core::json::object({
            {"overrideSsao", true}, {"ssao", core::json::object({{"radius", 5.0}})},
          })},
        }));
        const auto add = [&](std::string_view name, std::string_view guid, f64 ev) {
            const auto local = core::json::object({
              {"overrideExposureCompensation", true}, {"exposureCompensation", ev},
              {"overrideSsaoRadius", true}, {"ssaoRadius", 2.0},
            });
            return create_entity_with(editor, name, core::json::object({{"post_process_volume", local}}), guid);
        };
        (void) add("First", LOW_GUID, -3.0);
        const auto later = add("Second", HIGH_GUID, -1.0);
        const auto check = [&](f64 expected, std::string_view aoSource, f64 radius) {
            const auto result = resolved(editor, camera);
            const auto root = result.root();
            CHECK(root["settings"]["postProcess"]["exposureCompensation"].as_f64() == expected);
            CHECK(root["sources"]["postProcess"].as_string() == "volume");
            CHECK(root["sources"]["ssao"].as_string() == aoSource);
            CHECK(root["settings"]["ssao"]["radius"].as_f64() == radius);
            CHECK(root["postProcessDisabled"].as_bool());
            CHECK(root["ambiguous"]["postProcess"].as_bool());
            CHECK(scene_entity(result, "postProcess") == HIGHER_GUID);
        };
        check(-3.0, "camera", 5.0);
        (void) editor.ok("component.set", core::json::object({
          {"entity", later}, {"path", "post_process_volume.priority"}, {"value", 1},
        }));
        check(-1.0, "volume", 2.0);
    }

    TEST_CASE("render.resolved_settings - a stronger volume changes the view and matched exposure independently") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.user_settings().matchGameExposure = true;
        const auto eye = create_entity_with(editor, "Main", core::json::object({
          {"camera", core::json::object({{"priority", 10}})},
          {"post_process", core::json::object({
            {"priority", 2}, {"overridePostProcess", true}, {"overrideSsao", true},
            {"postProcess", core::json::object({{"exposureCompensation", 2.0}, {"bloomIntensity", 0.25}})},
          })},
        }));
        (void) create_entity_with(editor, "Other", core::json::object({
          {"camera", core::json::object({{"priority", 1}})},
          {"post_process", core::json::object({{"priority", 20}, {"overridePostProcess", true}})},
        }));
        (void) create_entity_with(editor, "Door", core::json::object({
          {"post_process_volume", core::json::object({
            {"priority", 3}, {"fadeDistance", 2.0}, {"offset", core::json::array({2.0, 0.0, 0.0})},
            {"overrideExposureCompensation", true}, {"exposureCompensation", -4.0},
            {"overrideBloomIntensity", true}, {"bloomIntensity", 0.75},
            {"overrideSsaoRadius", true}, {"ssaoRadius", 3.0},
          })},
        }));
        context.camera().set_look_at(math::vec3(2.0f, 0.0f, 0.0f), math::vec3(0.0f));
        const auto game = resolved(editor, "game");
        CHECK(game == resolved(editor, eye));
        CHECK(game.root()["sources"]["postProcess"].as_string() == "volume");
        CHECK(game.root()["settings"]["postProcess"]["exposureCompensation"].as_f64() == -1.0);
        CHECK(game.root()["settings"]["postProcess"]["bloomIntensity"].as_f64() == 0.5);
        CHECK(game.root()["settings"]["ssao"]["radius"].as_f64() == 2.0);
        const auto matched = resolved(editor, "editor");
        CHECK(matched.root()["settings"]["postProcess"]["exposureCompensation"].as_f64() == -1.0);
        CHECK(matched.root()["settings"]["postProcess"]["bloomIntensity"].as_f64() == 0.75);
        CHECK(matched.root()["settings"]["ssao"]["radius"].as_f64() == 3.0);
        (void) editor.ok("component.set", core::json::object({
          {"entity", eye}, {"path", "post_process.priority"}, {"value", 3},
        }));
        const auto tied = resolved(editor, "game");
        CHECK(tied.root()["sources"]["postProcess"].as_string() == "camera");
        CHECK(tied.root()["sources"]["ssao"].as_string() == "camera");
        CHECK(tied.root()["settings"]["postProcess"]["exposureCompensation"].as_f64() == 2.0);
        CHECK(resolved(editor).root()["settings"]["postProcess"]["exposureCompensation"].as_f64() == 2.0);
        (void) editor.ok("history.undo");
        CHECK(resolved(editor, "game") == game);
    }

    TEST_CASE("post_process - missing and signed priorities survive a prefab copy and scene reopen") {
        editor_test::headless_editor editor = {};
        // Both files predate the camera's post-process priority, but already have a view priority.
        (void) editor.ok("scene.save");
        const auto file = editor_test::test_scene_file(editor);
        const auto saved = core::json::document::parse_file(file);
        CONJURE_REQUIRE_OK(saved);
        const auto settings = core::json::document::from_value(saved.value().root()["settings"]);
        constexpr std::string_view ENTITY = R"("version":2,"name":"Eye","entities":[{)"
          R"("guid":"11111111-1111-5111-8111-111111111111","order":0,"components":{)"
          R"("conjure.scene.name":{"value":"Eye"},"conjure.scene.local_transform":{},)"
          R"("conjure.renderer.camera":{"priority":7},"conjure.renderer.post_process":{"overridePostProcess":true})"
          R"(}}]})";
        const std::string prefab = "eye.prefab.json";
        const auto contents = std::string(R"({"format":"conjure.prefab",)") + std::string(ENTITY);
        editor_test::write_file_with_folders(editor.project_directory() / "assets" / prefab, contents);
        (void) editor.ok("asset.import", core::json::object({{"source", prefab}}));
        (void) editor.ok("scene.new", core::json::object({{"name", "empty"}}));
        editor_test::write_file_with_folders(
          file, R"({"format":"conjure.scene","settings":)" + settings.to_string() + "," + std::string(ENTITY)
        );
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}, {"discard", true}}));
        const auto source = LOW_GUID;
        CHECK(component_value(editor, source, "post_process").root()["priority"].as_i64(99) == 0);
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", "assets://eye.prefab.json"},
        }));
        REQUIRE(placed.root()["guids"].size() == 1);
        const auto copy = placed.root()["guids"][0].as_string();
        CHECK(component_value(editor, copy, "post_process").root()["priority"].as_i64(99) == 0);
        (void) editor.ok("component.set", core::json::object({
          {"entity", copy}, {"path", "post_process.priority"}, {"value", -2},
        }));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "after"}}));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(component_value(editor, source, "post_process").root()["priority"].as_i64(99) == 0);
        CHECK(component_value(editor, copy, "post_process").root()["priority"].as_i64(99) == -2);
        CHECK(component_value(editor, copy, "camera").root()["priority"].as_i64() == 7);
    }

    TEST_CASE("render.resolved_settings - a component that is switched off is the source of nothing") {
        editor_test::headless_editor editor = {};
        const std::string look = add_settings(
          editor,
          "Look",
          core::json::object({
            {"overridePostProcess", true},
            {"postProcess", core::json::object({{"bloomIntensity", 0.2}})},
          })
        );
        const std::string camera = create_entity_with(
          editor,
          "Main",
          core::json::object({
            {"camera", core::json::object({{"isMain", true}})},
            {"post_process",
             core::json::object({
               {"overridePostProcess", true},
               {"postProcess", core::json::object({{"bloomIntensity", 0.5}})},
             })},
          })
        );
        const auto enable = [&](std::string_view guid, std::string_view typeName, bool enabled) {
            const ecs::component_id id = editor.context().components().find(core::string_id(typeName));
            const std::optional<core::uuid> parsed = core::uuid::parse(guid);
            REQUIRE(parsed.has_value());
            const ecs::entity entity = editor.scene().find_guid(*parsed);
            CONJURE_REQUIRE_OK(editor.context().world().set_component_enabled(entity, id, enabled));
        };
        const auto source = [&](std::string_view name) {
            return std::string(resolved(editor, name).root()["sources"]["postProcess"].as_string());
        };
        REQUIRE(source("game") == "camera");
        REQUIRE(source("editor") == "scene");

        enable(camera, renderer::POST_PROCESS_COMPONENT_TYPE_NAME, false);
        CHECK(source("game") == "scene");
        CHECK(source(camera) == "scene");
        enable(look, renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME, false);
        CHECK(source("game") == "project");
        CHECK(source("editor") == "project");
        CHECK(scene_entity(resolved(editor), "postProcess").empty());

        // An off camera is no game camera, but the command still answers for it by name.
        enable(camera, renderer::POST_PROCESS_COMPONENT_TYPE_NAME, true);
        enable(camera, renderer::CAMERA_COMPONENT_TYPE_NAME, false);
        CHECK(source(camera) == "camera");
        const core::json::document game = core::json::object({{"camera", "game"}});
        CHECK(editor.fail("render.resolved_settings", game) == protocol_error_code::COMPONENT_NOT_FOUND);

        enable(camera, renderer::CAMERA_COMPONENT_TYPE_NAME, true);
        enable(look, renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME, true);
        CHECK(source("game") == "camera");
        CHECK(source("editor") == "scene");
    }

    TEST_CASE("regression - #213 render.resolved_settings reports the 2D skip only for the editor camera") {
        editor_test::headless_editor editor = {};
        const std::string camera =
          create_entity_with(editor, "Main", core::json::object({{"camera", core::json::object({{"isMain", true}})}}));
        const core::json::document threeD = resolved(editor, "editor");
        CHECK_FALSE(threeD.root()["postProcessDisabled"].as_bool(true));
        const core::json::document game = resolved(editor, "game");
        CHECK_FALSE(game.root()["postProcessDisabled"].as_bool(true));

        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        // Changing the view leaves the configured values and their sources intact.
        core::json::document twoD = threeD;
        twoD.set("postProcessDisabled", true);
        CHECK(resolved(editor) == twoD);
        CHECK(resolved(editor, "editor") == twoD);
        CHECK(resolved(editor, "game") == game);
        CHECK(resolved(editor, camera) == game);

        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        CHECK(resolved(editor) == threeD);
        CHECK(resolved(editor, "editor") == threeD);
    }

    TEST_CASE("render.resolved_settings - postProcessDisabled keeps the configured values") {
        editor_test::headless_editor editor = {};
        const std::string camera = create_entity_with(
          editor,
          "Flat",
          core::json::object({
            {"camera", core::json::object({{"isMain", true}, {"postProcess", false}})},
            {"post_process",
             core::json::object({
               {"overridePostProcess", true},
               {"postProcess", core::json::object({{"bloomIntensity", 0.5}})},
             })},
          })
        );
        for (const std::string_view name : {std::string_view("game"), std::string_view(camera)}) {
            CAPTURE(name);
            const core::json::document result = resolved(editor, name);
            CHECK(result.root()["postProcessDisabled"].as_bool(false));
            CHECK(result.root()["sources"]["postProcess"].as_string() == "camera");
            CHECK(result.root()["settings"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.5));
            CHECK(result.root()["settings"]["ssao"]["enabled"].as_bool(false));
        }
        CHECK(resolved(editor, "editor").root()["postProcessDisabled"].as_bool(false));
        editor.context().user_settings().matchGameExposure = false;
        CHECK_FALSE(resolved(editor, "editor").root()["postProcessDisabled"].as_bool(true));
    }

    TEST_CASE("render.resolved_settings - game without a camera is COMPONENT_NOT_FOUND, an unknown entity "
              "ENTITY_NOT_FOUND") {
        editor_test::headless_editor editor = {};
        CHECK(
          editor.fail("render.resolved_settings", core::json::object({{"camera", "game"}})) ==
          protocol_error_code::COMPONENT_NOT_FOUND
        );
        const core::json::document unknown = core::json::object({{"camera", core::uuid::generate().to_string()}});
        CHECK(editor.fail("render.resolved_settings", unknown) == protocol_error_code::ENTITY_NOT_FOUND);
        CHECK(
          editor.fail("render.resolved_settings", core::json::object({{"camera", "Nobody/Here"}})) ==
          protocol_error_code::ENTITY_NOT_FOUND
        );
        // An entity that carries no camera.
        const std::string plain = editor.create_entity("Plain");
        CHECK(
          editor.fail("render.resolved_settings", core::json::object({{"camera", plain}})) ==
          protocol_error_code::COMPONENT_NOT_FOUND
        );
        CHECK(
          editor.fail("render.resolved_settings", core::json::object({{"camera", ""}})) ==
          protocol_error_code::INVALID_ARGS
        );
    }

    TEST_CASE("post_process_volume - modes start unticked with the current scene choices") {
        editor_test::headless_editor editor = {};
        (void) add_settings(editor, "Look", core::json::object({
          {"overridePostProcess", true},
          {"postProcess", core::json::object({
            {"exposure", "MANUAL"}, {"tonemap", "AGX"}, {"agxLook", "GOLDEN"}, {"bloomEnabled", false},
          })},
          {"overrideSsao", true}, {"ssao", core::json::object({{"enabled", false}})},
        }));
        const auto seed = component_add_seed(editor, "post_process_volume");
        CHECK(seed.root()["exposure"].as_string() == "MANUAL");
        CHECK(seed.root()["tonemap"].as_string() == "AGX");
        CHECK(seed.root()["agxLook"].as_string() == "GOLDEN");
        CHECK_FALSE(seed.root()["bloomEnabled"].as_bool(true));
        CHECK_FALSE(seed.root()["ssaoEnabled"].as_bool(true));
        CHECK_FALSE(seed.root()["overrideExposure"].as_bool(true));
        CHECK_FALSE(seed.root()["overrideTonemap"].as_bool(true));
        CHECK_FALSE(seed.root()["overrideAgxLook"].as_bool(true));
        CHECK_FALSE(seed.root()["overrideBloomEnabled"].as_bool(true));
        CHECK_FALSE(seed.root()["overrideSsaoEnabled"].as_bool(true));
    }

    TEST_CASE("post_process_volume - each add route seeds the same inert project and scene numbers") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        (void) add_settings(editor, "Look", core::json::object({
          {"overrideSsao", true}, {"ssao", core::json::object({{"radius", 2.5}})},
        }));
        constexpr std::string_view TYPE = "post_process_volume";
        const auto seed = component_add_seed(editor, TYPE);
        CHECK(seed.root()["shape"].as_string() == "BOX");
        CHECK(seed.root()["bloomIntensity"].as_f64() == doctest::Approx(0.06));
        CHECK(seed.root()["ssaoRadius"].as_f64() == 2.5);
        for (const core::json::member field : seed.root().members()) {
            if (field.key.starts_with("override")) {
                INFO(field.key);
                CHECK_FALSE(field.item.as_bool(true));
            }
        }
        auto components = core::json::document::object();
        components.set_null(TYPE);
        const auto created = editor.ok("entity.create", core::json::object({
          {"name", "Tunnel"}, {"components", components},
        }));
        CHECK(component_value(editor, created.root()["guid"].as_string(), TYPE) == seed);
        const auto batch = editor.ok("entity.create_many", core::json::object({
          {"count", 2}, {"nameFormat", "Door{i}"}, {"components", std::move(components)},
        }));
        REQUIRE(batch.root()["guids"].size() == 2);
        for (const auto guid : batch.root()["guids"]) {
            CHECK(component_value(editor, guid.as_string(), TYPE) == seed);
        }
    }

    TEST_CASE("post_process_volume - ticks and values each undo and redo in one step and Stop restores Edit") {
        editor_test::headless_editor editor = {};
        const auto cave = editor.create_entity("Cave");
        constexpr std::string_view TYPE = "post_process_volume";
        (void) editor.ok("component.add", core::json::object({{"entity", cave}, {"type", TYPE}}));
        const auto before = component_value(editor, cave, TYPE);
        CHECK_FALSE(before.root()["overrideExposureCompensation"].as_bool(true));
        const auto depth = editor.context().undo().cursor();
        (void) editor.ok("component.set", core::json::object({
          {"entity", cave}, {"path", "post_process_volume.overrideExposureCompensation"}, {"value", true},
        }));
        const auto ticked = component_value(editor, cave, TYPE);
        CHECK(ticked.root()["overrideExposureCompensation"].as_bool());
        CHECK(editor.context().undo().cursor() == depth + 1);
        const auto change = [&](f64 ev) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", cave}, {"path", "post_process_volume.exposureCompensation"}, {"value", ev},
            }));
        };
        change(2.0);
        const auto edited = component_value(editor, cave, TYPE);
        CHECK(edited.root()["exposureCompensation"].as_f64() == 2.0);
        CHECK(editor.context().undo().cursor() == depth + 2);
        (void) editor.ok("history.undo");
        CHECK(component_value(editor, cave, TYPE) == ticked);
        (void) editor.ok("history.undo");
        CHECK(component_value(editor, cave, TYPE) == before);
        (void) editor.ok("history.redo");
        CHECK(component_value(editor, cave, TYPE) == ticked);
        (void) editor.ok("history.redo");
        CHECK(component_value(editor, cave, TYPE) == edited);
        (void) editor.ok("play.start");
        change(-3.0);
        CHECK(component_value(editor, cave, TYPE).root()["exposureCompensation"].as_f64() == -3.0);
        (void) editor.ok("play.stop");
        CHECK(component_value(editor, cave, TYPE) == edited);
    }

    TEST_CASE("post_process_volume - a prefab copy and a scene reopen preserve values and the component switch") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view TYPE = "post_process_volume";
        const auto source = create_entity_with(editor, "Fog", core::json::object({
          {TYPE, core::json::object({
            {"shape", "SPHERE"}, {"radius", 3.5}, {"fadeDistance", 0.0}, {"priority", -2},
            {"overrideBloomIntensity", true}, {"bloomIntensity", 0.75},
          })},
        }));
        const auto value = component_value(editor, source, TYPE);
        CHECK(value.root()["shape"].as_string() == "SPHERE");
        CHECK(value.root()["radius"].as_f64() == 3.5);
        CHECK(value.root()["overrideBloomIntensity"].as_bool());
        CHECK(value.root()["bloomIntensity"].as_f64() == 0.75);
        const auto enabled = [&](std::string_view entity) {
            const auto read = editor.ok("component.get", core::json::object({{"entity", entity}, {"path", TYPE}}));
            REQUIRE(read.root()["enabled"].is_bool());
            return read.root()["enabled"].as_bool();
        };
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", source}, {"type", TYPE}, {"enabled", false},
        }));
        CHECK_FALSE(enabled(source));
        (void) editor.ok("history.undo");
        CHECK(enabled(source));
        (void) editor.ok("history.redo");
        CHECK_FALSE(enabled(source));
        const auto made = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "fog"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", made.root()["uuid"].as_string()},
        }));
        REQUIRE(placed.root()["guids"].size() == 1);
        const auto copy = placed.root()["guids"][0].as_string();
        CHECK(component_value(editor, copy, TYPE) == value);
        CHECK_FALSE(enabled(copy));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "empty"}}));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(component_value(editor, source, TYPE) == value);
        CHECK(component_value(editor, copy, TYPE) == value);
        CHECK_FALSE(enabled(source));
        CHECK_FALSE(enabled(copy));
    }

    TEST_CASE("component.add - seeds render_settings and post_process with the settings in effect, flags false, "
              "priority 0, the resolution unchanged") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        // A scene winner for SSAO, so the seed is the scene level and not the project's alone.
        (void) add_settings(
          editor,
          "Look",
          core::json::object({{"overrideSsao", true}, {"ssao", core::json::object({{"radius", 2.0}})}})
        );
        const core::json::document before = resolved(editor);
        const core::json::value settings = before.root()["settings"];

        for (const bool explicitNull : {false, true}) {
            CAPTURE(explicitNull);
            const std::string entity = editor.create_entity(explicitNull ? "NullValue" : "NoValue");
            for (const std::string_view type : SEEDED_TYPES) {
                CAPTURE(type);
                core::json::document args = core::json::object({{"entity", entity}, {"type", type}});
                if (explicitNull) {
                    args.set_null("value");
                }
                const core::json::document added = editor.ok("component.add", std::move(args));
                const core::json::value value = added.root()["value"];
                CHECK_FALSE(value["overridePostProcess"].as_bool(true));
                CHECK_FALSE(value["overrideSsao"].as_bool(true));
                CHECK(value["postProcess"] == settings["postProcess"]);
                CHECK(value["ssao"] == settings["ssao"]);
                CHECK(value["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
                if (type == "render_settings") {
                    CHECK(value["priority"].as_i64(-1) == 0);
                    CHECK_FALSE(value["overrideShadows"].as_bool(true));
                    CHECK_FALSE(value["overrideAntiAliasing"].as_bool(true));
                    CHECK(value["shadows"] == settings["shadows"]);
                    CHECK(value["antiAliasing"] == settings["antiAliasing"]);
                    CHECK(value["antiAliasing"]["msaaSampleCount"].as_u64() == 4);
                }
                // The new component changes nothing the scene resolves.
                CHECK(resolved(editor) == before);
            }
        }

        // Undo and redo put the seeded value back as it was stored, not a new seed: between the two, what a seed
        // reads changes without a history entry (the live project defaults set directly), so a redo that seeded again
        // would differ.
        const std::string entity = editor.create_entity("Redone");
        const core::json::document added =
          editor.ok("component.add", core::json::object({{"entity", entity}, {"type", "render_settings"}}));
        (void) editor.ok("history.undo");
        set_live_bloom_intensity(editor, 0.3f);
        (void) editor.ok("history.redo");
        const core::json::document stored =
          editor.ok("component.get", core::json::object({{"entity", entity}, {"path", "render_settings"}}));
        CHECK(stored.root()["value"] == added.root()["value"]);
        CHECK(stored.root()["value"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.06));
        // A seed now takes the changed defaults.
        const std::string fresh = editor.create_entity("Fresh");
        const core::json::document seeded =
          editor.ok("component.add", core::json::object({{"entity", fresh}, {"type", "render_settings"}}));
        CHECK(seeded.root()["value"]["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.3));
    }

    TEST_CASE("component.set_enabled - a switched render settings winner is read again on Undo") {
        editor_test::headless_editor editor = {};
        const auto guid = add_settings(editor, "Look", core::json::object({{"overrideShadows", true}}));
        CHECK(scene_entity(resolved(editor, "editor"), "shadows") == guid);
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", "render_settings"}, {"enabled", false},
        }));
        CHECK(scene_entity(resolved(editor, "editor"), "shadows").empty());
        (void) editor.ok("history.undo");
        CHECK(scene_entity(resolved(editor, "editor"), "shadows") == guid);
    }

    TEST_CASE("component.add - a given value is never seeded") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const renderer::render_settings engineDefaults = {};

        const std::string empty = editor.create_entity("Empty");
        const core::json::document fromEmpty = editor.ok(
          "component.add",
          core::json::object({
            {"entity", empty},
            {"type", "render_settings"},
            {"value", core::json::document::object()},
          })
        );
        // {} keeps every default: the engine's, not the project's.
        CHECK(
          fromEmpty.root()["value"]["postProcess"]["bloomIntensity"].as_f64() ==
          doctest::Approx(static_cast<f64>(engineDefaults.postProcess.bloomIntensity))
        );
        CHECK(fromEmpty.root()["value"]["antiAliasing"]["msaaSampleCount"].as_u64() == 1);

        const std::string partial = editor.create_entity("Partial");
        const core::json::document fromPartial = editor.ok(
          "component.add",
          core::json::object({
            {"entity", partial},
            {"type", "post_process"},
            {"value", core::json::object({{"overrideSsao", true}})},
          })
        );
        CHECK(fromPartial.root()["value"]["overrideSsao"].as_bool(false));
        CHECK(
          fromPartial.root()["value"]["ssao"]["radius"].as_f64() ==
          doctest::Approx(static_cast<f64>(engineDefaults.ssao.radius))
        );

        // Any other type without a value keeps its own defaults.
        const std::string lit = editor.create_entity("Lit");
        const core::json::document light =
          editor.ok("component.add", core::json::object({{"entity", lit}, {"type", "light"}}));
        CHECK(light.root()["type"].as_string() == "conjure.renderer.light");
        const core::result<core::json::document> lightDefaults =
          core::reflect::to_json_document(renderer::light_component{});
        REQUIRE(lightDefaults.has_value());
        CHECK(light.root()["value"] == lightDefaults.value().root());
    }

    TEST_CASE("render.resolved_settings - NOT_AVAILABLE and no seed while the engine has published no rendering "
              "defaults") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const std::string entity = editor.create_entity("Unseeded");
        // A camera "game" resolves while the defaults are published.
        (void) create_entity_with(
          editor,
          "Main",
          core::json::object({{"camera", core::json::object({{"isMain", true}})}})
        );
        (void) resolved(editor, "game");
        const renderer::render_settings engineDefaults = {};

        renderer::render_defaults *&published = editor.context().engine_context().renderDefaults;
        REQUIRE(published != nullptr);
        const editor_test::unpublished_defaults unpublished(published);
        CHECK(editor.fail("render.resolved_settings") == protocol_error_code::NOT_AVAILABLE);
        CHECK(
          editor.fail("render.resolved_settings", core::json::object({{"camera", "game"}})) ==
          protocol_error_code::NOT_AVAILABLE
        );
        // component.add falls back to the type's defaults: the engine's, not the project's.
        const core::json::document added =
          editor.ok("component.add", core::json::object({{"entity", entity}, {"type", "render_settings"}}));
        CHECK(
          added.root()["value"]["postProcess"]["bloomIntensity"].as_f64() ==
          doctest::Approx(static_cast<f64>(engineDefaults.postProcess.bloomIntensity))
        );
    }

    TEST_CASE("entity.create - seeds render_settings and post_process given without a value, as component.add does") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        // A scene winner for SSAO, so the seed is the scene level and not the project's alone.
        (void) add_settings(
          editor,
          "Look",
          core::json::object({{"overrideSsao", true}, {"ssao", core::json::object({{"radius", 2.0}})}})
        );
        const core::json::document before = resolved(editor);
        const core::json::document settingsSeed = component_add_seed(editor, "render_settings");
        const core::json::document postSeed = component_add_seed(editor, "post_process");

        // Anything that is not an object is no value.
        constexpr std::array<std::string_view, 3> NO_VALUES = {"null", "true", "0"};
        constexpr std::array<std::string_view, 4> OVERRIDE_FLAGS = {
            "overridePostProcess",
            "overrideShadows",
            "overrideSsao",
            "overrideAntiAliasing",
        };
        for (const std::string_view item : NO_VALUES) {
            CAPTURE(item);
            const core::result<core::json::document> parsed = core::json::document::parse(item);
            REQUIRE(parsed.has_value());
            core::json::document components = core::json::document::object();
            components.set("render_settings", parsed.value());
            components.set("post_process", parsed.value());
            const std::string entity = create_entity_with(editor, "Seeded", std::move(components));
            const core::json::document settings = component_value(editor, entity, "render_settings");
            const core::json::document post = component_value(editor, entity, "post_process");
            CHECK(settings == settingsSeed);
            CHECK(post == postSeed);
            for (const std::string_view flag : OVERRIDE_FLAGS) {
                CAPTURE(flag);
                CHECK_FALSE(settings.root()[flag].as_bool(true));
            }
            CHECK_FALSE(post.root()["overridePostProcess"].as_bool(true));
            CHECK_FALSE(post.root()["overrideSsao"].as_bool(true));
            CHECK(settings.root()["priority"].as_i64(-1) == 0);
            CHECK(settings.root()["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
            CHECK(post.root()["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
            CHECK(settings.root()["antiAliasing"]["msaaSampleCount"].as_u64() == 4);
            // The new components change nothing the scene resolves.
            CHECK(resolved(editor) == before);
        }
    }

    TEST_CASE("entity.create - redo puts back the seeded value, not a new seed") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        core::json::document components = core::json::document::object();
        components.set_null("render_settings");
        components.set_null("post_process");
        const std::string entity = create_entity_with(editor, "Redone", std::move(components));
        const core::json::document settings = component_value(editor, entity, "render_settings");
        const core::json::document post = component_value(editor, entity, "post_process");

        // Between the undo and the redo what a seed reads changes without a history entry, so a redo that seeded
        // again would differ.
        (void) editor.ok("history.undo");
        set_live_bloom_intensity(editor, 0.3f);
        (void) editor.ok("history.redo");
        const core::json::document redoneSettings = component_value(editor, entity, "render_settings");
        const core::json::document redonePost = component_value(editor, entity, "post_process");
        CHECK(redoneSettings == settings);
        CHECK(redonePost == post);
        CHECK(redoneSettings.root()["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.06));
        CHECK(redonePost.root()["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.06));

        // A new entity.create seeds from the changed defaults.
        core::json::document fresh = core::json::document::object();
        fresh.set_null("render_settings");
        const std::string freshEntity = create_entity_with(editor, "Fresh", std::move(fresh));
        CHECK(
          component_value(editor, freshEntity, "render_settings").root()["postProcess"]["bloomIntensity"].as_f64() ==
          doctest::Approx(0.3)
        );
    }

    TEST_CASE("entity.create - a valueless component listed after a render_settings that overrides a group takes that "
              "group") {
        editor_test::headless_editor editor = {};
        core::json::document components = core::json::object({
          {"render_settings",
           core::json::object({
             {"priority", 50},
             {"overrideSsao", true},
             {"ssao", core::json::object({{"radius", 3.0}})},
           })},
        });
        components.set_null("post_process");
        const std::string entity = create_entity_with(editor, "Ordered", std::move(components));
        const core::json::document post = component_value(editor, entity, "post_process");
        CHECK(post.root()["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        CHECK_FALSE(post.root()["overrideSsao"].as_bool(true));
    }

    TEST_CASE("entity.create - a given value is never seeded") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const renderer::render_settings engineDefaults = {};
        const std::string entity = create_entity_with(
          editor,
          "Given",
          core::json::object({
            {"render_settings", core::json::document::object()},
            {"post_process", core::json::object({{"overrideSsao", true}})},
          })
        );
        // {} keeps every default: the engine's, not the project's.
        const core::json::document settings = component_value(editor, entity, "render_settings");
        CHECK(
          settings.root()["postProcess"]["bloomIntensity"].as_f64() ==
          doctest::Approx(static_cast<f64>(engineDefaults.postProcess.bloomIntensity))
        );
        CHECK(settings.root()["antiAliasing"]["msaaSampleCount"].as_u64() == 1);
        const core::json::document post = component_value(editor, entity, "post_process");
        CHECK(post.root()["overrideSsao"].as_bool(false));
        CHECK(post.root()["ssao"]["radius"].as_f64() == doctest::Approx(static_cast<f64>(engineDefaults.ssao.radius)));
    }

    TEST_CASE("entity.create - while the engine has published no rendering defaults a valueless render_settings has "
              "its type's defaults, and so has its redo") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const renderer::render_settings engineDefaults = {};
        const f64 engineBloom = static_cast<f64>(engineDefaults.postProcess.bloomIntensity);
        renderer::render_defaults *&published = editor.context().engine_context().renderDefaults;
        REQUIRE(published != nullptr);
        std::string entity = {};
        {
            const editor_test::unpublished_defaults unpublished(published);
            core::json::document components = core::json::document::object();
            components.set_null("render_settings");
            entity = create_entity_with(editor, "Unseeded", std::move(components));
            const core::json::document settings = component_value(editor, entity, "render_settings");
            CHECK(settings.root()["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(engineBloom));
            (void) editor.ok("history.undo");
        }
        // Published again, a new seed would be the project's: the redo puts back the type's defaults it was given.
        REQUIRE(published != nullptr);
        (void) editor.ok("history.redo");
        const core::json::document redone = component_value(editor, entity, "render_settings");
        CHECK(redone.root()["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(engineBloom));
        CHECK(redone.root()["antiAliasing"]["msaaSampleCount"].as_u64() == 1);
    }

    TEST_CASE("entity.create_many - seeds shared components and overrides, and redo is identical") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(PROJECT_DEFAULTS);
        editor_test::headless_editor editor(options);
        const core::json::document settingsSeed = component_add_seed(editor, "render_settings");
        const core::json::document postSeed = component_add_seed(editor, "post_process");
        core::json::document components = core::json::document::object();
        components.set_null("render_settings");
        core::json::document overridden = core::json::document::object();
        overridden.set_null("post_process");
        const core::json::document created = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 3},
            {"components", std::move(components)},
            {"overrides", core::json::array({core::json::document::object(), std::move(overridden)})},
          })
        );
        std::array<std::string, 3> guids = {};
        std::array<core::json::document, 3> settings = {};
        REQUIRE(created.root()["guids"].size() == guids.size());
        for (usize index = 0; index < guids.size(); ++index) {
            CAPTURE(index);
            guids[index] = std::string(created.root()["guids"][index].as_string());
            settings[index] = component_value(editor, guids[index], "render_settings");
            CHECK(settings[index] == settingsSeed);
            if (index != 1) {
                const core::json::document postOf =
                  core::json::object({{"entity", guids[index]}, {"path", "post_process"}});
                CHECK(editor.fail("component.get", postOf) == protocol_error_code::COMPONENT_NOT_FOUND);
            }
        }
        const core::json::document post = component_value(editor, guids[1], "post_process");
        CHECK(post == postSeed);

        (void) editor.ok("history.undo");
        set_live_bloom_intensity(editor, 0.3f);
        (void) editor.ok("history.redo");
        for (usize index = 0; index < guids.size(); ++index) {
            CAPTURE(index);
            CHECK(component_value(editor, guids[index], "render_settings") == settings[index]);
        }
        const core::json::document redonePost = component_value(editor, guids[1], "post_process");
        CHECK(redonePost == post);
        CHECK(redonePost.root()["postProcess"]["bloomIntensity"].as_f64() == doctest::Approx(0.06));
    }

    TEST_CASE("entity.create_many - an override's valueless render_settings takes the group an earlier override's "
              "render_settings overrides") {
        editor_test::headless_editor editor = {};
        const renderer::render_settings engineDefaults = {};
        core::json::document first = core::json::document::object();
        first.set_null("render_settings");
        core::json::document last = core::json::document::object();
        last.set_null("render_settings");
        const core::json::document created = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 3},
            {"overrides",
             core::json::array({
               std::move(first),
               core::json::object({
                 {"render_settings",
                  core::json::object({
                    {"priority", 50},
                    {"overrideSsao", true},
                    {"ssao", core::json::object({{"radius", 3.0}})},
                  })},
               }),
               std::move(last),
             })},
          })
        );
        const core::json::value guids = created.root()["guids"];
        REQUIRE(guids.size() == 3);
        const core::json::document before = component_value(editor, guids[0].as_string(), "render_settings");
        CHECK(
          before.root()["ssao"]["radius"].as_f64() == doctest::Approx(static_cast<f64>(engineDefaults.ssao.radius))
        );
        const core::json::document after = component_value(editor, guids[2].as_string(), "render_settings");
        CHECK(after.root()["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        CHECK_FALSE(after.root()["overrideSsao"].as_bool(true));
    }

    TEST_CASE("entity.create_many - an override's valueless post_process reads the settings in effect after an earlier "
              "override disabled the winner") {
        editor_test::headless_editor editor = {};
        const renderer::render_settings engineDefaults = {};
        core::json::document first = core::json::object({{"disabled", core::json::document::object()}});
        first.set_null("post_process");
        core::json::document last = core::json::object({{"disabled", core::json::document::object()}});
        last.set_null("post_process");
        const core::json::document created = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 3},
            {"components",
             core::json::object({
               {"render_settings",
                core::json::object({
                  {"priority", 10},
                  {"overrideSsao", true},
                  {"ssao", core::json::object({{"radius", 3.0}})},
                })},
             })},
            {"overrides",
             core::json::array({
               std::move(first),
               core::json::object({{"disabled", core::json::document::object()}}),
               std::move(last),
             })},
          })
        );
        const core::json::value guids = created.root()["guids"];
        REQUIRE(guids.size() == 3);
        // Copies 1 and 2 still override SSAO when copy 0's post_process is added.
        const core::json::document before = component_value(editor, guids[0].as_string(), "post_process");
        CHECK(before.root()["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        // Every copy is disabled when copy 2's is added, so no scene component overrides SSAO any more.
        const core::json::document after = component_value(editor, guids[2].as_string(), "post_process");
        CHECK(
          after.root()["ssao"]["radius"].as_f64() == doctest::Approx(static_cast<f64>(engineDefaults.ssao.radius))
        );
        CHECK(after == component_add_seed(editor, "post_process"));
    }

    TEST_CASE("entity.create_many - an override's valueless post_process reads the settings in effect after earlier "
              "overrides made the winners inactive") {
        editor_test::headless_editor editor = {};
        const renderer::render_settings engineDefaults = {};
        // Copy 0's post_process is seeded before its inactive tag is added: the copies still override SSAO then.
        core::json::document first = core::json::document::object();
        first.set_null("post_process");
        first.set("inactive", core::json::document::object());
        core::json::document last = core::json::object({{"inactive", core::json::document::object()}});
        last.set_null("post_process");
        const core::json::document created = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 3},
            {"components",
             core::json::object({
               {"render_settings",
                core::json::object({
                  {"priority", 10},
                  {"overrideSsao", true},
                  {"ssao", core::json::object({{"radius", 3.0}})},
                })},
             })},
            {"overrides",
             core::json::array({
               std::move(first),
               core::json::object({{"inactive", core::json::document::object()}}),
               std::move(last),
             })},
          })
        );
        const core::json::value guids = created.root()["guids"];
        REQUIRE(guids.size() == 3);
        const core::json::document before = component_value(editor, guids[0].as_string(), "post_process");
        CHECK(before.root()["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        // Every copy is inactive when copy 2's is added, so no scene component overrides SSAO any more.
        const core::json::document after = component_value(editor, guids[2].as_string(), "post_process");
        CHECK(
          after.root()["ssao"]["radius"].as_f64() == doctest::Approx(static_cast<f64>(engineDefaults.ssao.radius))
        );
        CHECK(after == component_add_seed(editor, "post_process"));
    }

    TEST_CASE("entity.create_many - an override's valueless post_process reads the winner an earlier override's guid "
              "made") {
        editor_test::headless_editor editor = {};
        (void) add_settings(
          editor,
          "Look",
          core::json::object({
            {"priority", 10},
            {"overrideSsao", true},
            {"ssao", core::json::object({{"radius", 2.0}})},
          }),
          SECOND_GUID
        );
        core::json::document first = core::json::document::object();
        first.set_null("post_process");
        core::json::document last = core::json::document::object();
        last.set_null("post_process");
        const core::json::document created = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 3},
            {"components",
             core::json::object({
               {"render_settings",
                core::json::object({
                  {"priority", 10},
                  {"overrideSsao", true},
                  {"ssao", core::json::object({{"radius", 3.0}})},
                })},
             })},
            {"guids", core::json::array({HIGH_GUID, HIGHER_GUID, HIGHEST_GUID})},
            {"overrides",
             core::json::array({
               std::move(first),
               core::json::object({{"guid", core::json::object({{"value", FIRST_GUID}})}}),
               std::move(last),
             })},
          })
        );
        const core::json::value guids = created.root()["guids"];
        REQUIRE(guids.size() == 3);
        // The priority tie goes to "Look", whose guid is the lowest, when copy 0's post_process is added.
        const core::json::document before = component_value(editor, guids[0].as_string(), "post_process");
        CHECK(before.root()["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
        // Copy 1's guid is then the lowest, so it wins the tie when copy 2's is added.
        const core::json::document after = component_value(editor, guids[2].as_string(), "post_process");
        CHECK(after.root()["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        CHECK(after == component_add_seed(editor, "post_process"));
    }

    TEST_CASE("entity.create_many - an override's valueless post_process reads the guids the copies keep") {
        editor_test::headless_editor editor = {};
        (void) add_settings(
          editor,
          "Look",
          core::json::object({
            {"priority", 10},
            {"overrideSsao", true},
            {"ssao", core::json::object({{"radius", 2.0}})},
          }),
          SECOND_GUID
        );
        core::json::document overridden = core::json::document::object();
        overridden.set_null("post_process");
        const core::json::document created = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 2},
            {"components",
             core::json::object({
               {"render_settings",
                core::json::object({
                  {"priority", 10},
                  {"overrideSsao", true},
                  {"ssao", core::json::object({{"radius", 3.0}})},
                })},
             })},
            {"guids", core::json::array({HIGH_GUID, FIRST_GUID})},
            {"overrides", core::json::array({std::move(overridden)})},
          })
        );
        const core::json::value guids = created.root()["guids"];
        REQUIRE(guids.size() == 2);
        // The priority tie goes to the lowest guid, the one args.guids gives copy 1, so copy 0's post_process takes
        // copy 1's SSAO group, as component.add does once the command is done.
        const core::json::document post = component_value(editor, guids[0].as_string(), "post_process");
        CHECK(post.root()["ssao"]["radius"].as_f64() == doctest::Approx(3.0));
        CHECK(post == component_add_seed(editor, "post_process"));
    }

    TEST_CASE("reflection.components - lists render_settings and post_process as aliases of the renderer's two "
              "settings components") {
        editor_test::headless_editor editor = {};
        const core::json::document components = editor.ok("reflection.components");
        const std::array<std::string_view, 2> registered = {
            renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME,
            renderer::POST_PROCESS_COMPONENT_TYPE_NAME,
        };
        for (usize index = 0; index < SEEDED_TYPES.size(); ++index) {
            CAPTURE(SEEDED_TYPES[index]);
            bool listed = false;
            for (const core::json::value component : components.root()["components"]) {
                if (component["name"].as_string() != registered[index]) {
                    continue;
                }
                for (const core::json::value alias : component["aliases"]) {
                    listed = listed || alias.as_string() == SEEDED_TYPES[index];
                }
            }
            CHECK(listed);
        }
    }

#else

    TEST_CASE("render.resolved_settings - without the renderer the answer is NOT_AVAILABLE") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("render.resolved_settings") == protocol_error_code::NOT_AVAILABLE);
        CHECK(
          editor.fail("render.resolved_settings", core::json::object({{"camera", "game"}})) ==
          protocol_error_code::NOT_AVAILABLE
        );
    }

    TEST_CASE("component.add - render_settings and post_process name types this build does not register") {
        editor_test::headless_editor editor = {};
        const std::string entity = editor.create_entity("Unrendered");
        for (const std::string_view type : SEEDED_TYPES) {
            CAPTURE(type);
            const protocol_response response =
              editor.send("component.add", core::json::object({{"entity", entity}, {"type", type}}));
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::TYPE_NOT_FOUND);
            CHECK_MESSAGE(
              response.errorMessage.find("is not registered in this build") != std::string::npos,
              response.errorMessage
            );
        }
    }

#endif
}
