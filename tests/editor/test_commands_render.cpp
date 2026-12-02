#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/reflect/json_conversion.h"
    #include "conjure/core/types.h"
    #include "conjure/core/uuid.h"
    #include "conjure/editor/editor_context.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_settings.h"
#endif

#include <array>
#include <string>
#include <string_view>
#include <utility>

// render.resolved_settings and the component.add seeding of the two rendering-settings components (render-settings
// design 2.5, 3.6; anti-aliasing design 2.5): which layer each group comes from for the editor camera, the game camera
// and a camera entity, the scene layer's winner and ambiguity per group, and a new component that starts as the
// settings in effect, and the two types' aliases. The project layer is the live engine_context::renderDefaults the
// renderer subsystem publishes in the headless editor too. The catalogue fixtures render_resolved_settings*.json pin
// the replies of an empty scene.

using namespace conjure;
using namespace conjure::editor;

namespace {
    // The two rendering-settings component types by alias: component.add seeds them, and a build without the
    // renderer does not register them.
    constexpr std::array<std::string_view, 2> SEEDED_TYPES = {"render_settings", "post_process"};
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    // The four groups as the result names them, in render_settings_group order.
    constexpr std::array<std::string_view, 4> GROUPS = {"postProcess", "shadows", "ssao", "antiAliasing"};

    // Two guids in a known order: the scene winner rule sends a priority tie to the lower one.
    constexpr std::string_view LOW_GUID = "11111111-1111-5111-8111-111111111111";
    constexpr std::string_view HIGH_GUID = "22222222-2222-5222-8222-222222222222";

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
    /// Unpublishes the engine context's rendering defaults for its lifetime and publishes them again when it ends,
    /// so a failed REQUIRE does not leave the editor without them.
    /// </summary>
    class unpublished_defaults {
        private:
            renderer::render_defaults *&mPublished;
            renderer::render_defaults *mSaved = nullptr;

        public:
            explicit unpublished_defaults(renderer::render_defaults *&published) noexcept
                : mPublished(published), mSaved(published) {
                mPublished = nullptr;
            }

            ~unpublished_defaults() {
                mPublished = mSaved;
            }

            unpublished_defaults(const unpublished_defaults &) = delete;
            unpublished_defaults &operator=(const unpublished_defaults &) = delete;
    };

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
        renderer::render_defaults *liveDefaults = editor.context().engine_context().renderDefaults;
        REQUIRE(liveDefaults != nullptr);
        renderer::render_settings changed = liveDefaults->get();
        changed.postProcess.bloomIntensity = 0.3f;
        liveDefaults->set(changed);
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
        const unpublished_defaults unpublished(published);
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
