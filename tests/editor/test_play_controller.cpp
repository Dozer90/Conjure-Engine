#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"

#include "editor_test_support.h"

#include "editor/core/commands/command_support.h"
#include "engine/subsystems/audio_components.h"
#include "game_ui/hud_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/layer.h"
#include "conjure/engine/project.h"
#include "conjure/platform/window.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/transform_system.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_engine.h"
    #include "conjure/audio/components.h"
    #include "conjure/audio/voice.h"
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/string_id.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_scene.h"
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// play_controller.h (docs/design/04_editor.md D9, 3.7).

using namespace conjure;
using namespace conjure::editor;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    // Play and Stop can both be dispatched between SYNC and EXTRACT. Do not pump a frame
    // between the transition and the extraction: that would give SYNC time to replace the clock.
    void check_sheet_transition(bool start) {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "Dance.png");
        const auto clip = core::json::object({{"name", "Dance"}, {"first", 2}, {"last", 2}});
        const auto sheet = core::json::object({
          {"x", 2}, {"names", core::json::array({"Left", "Right"})}, {"clips", core::json::array({clip})},
        });
        const auto settings = core::json::object({{"filter", "point"}, {"spriteSheet", sheet}});
        (void) editor.ok("asset.import", core::json::object({{"source", "Dance.png"}, {"options", settings}}));
        const auto info = editor.ok("asset.info", core::json::object({{"asset", "Dance.png"}}));
        const auto picture = core::uuid::parse(info.root()["uuid"].as_string());
        REQUIRE(picture.has_value());
        auto &context = editor.context().engine_context();
        const auto loaded = CONJURE_REQUIRE_NOT_NULL(context.assets).load_blocking(
          *picture, assets::blocking_load_warning::EXPECTED
        );
        CONJURE_REQUIRE_OK(loaded);
        const auto created = editor.ok("entity.create", core::json::object({
          {"kind", "sprite"}, {"texture", picture->to_string()},
        }));
        const auto id = core::uuid::parse(created.root()["guid"].as_string());
        REQUIRE(id.has_value());
        const auto entity = editor.scene().find_guid(*id);
        auto &data = CONJURE_REQUIRE_NOT_NULL(context.world->get<renderer::sprite_animation_component>(entity));
        data.frame = core::string_id::intern("Left");
        if (start) {
            data.clip = core::string_id::intern("Dance");
        }
        editor.pump(1);
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(context.spritePlaybacks).entries;
        REQUIRE(clocks.find(entity.to_u64()) != clocks.end());
        (void) editor.ok("play.start");
        if (!start) {
            editor.pump(1);
            REQUIRE(clocks.find(entity.to_u64()) != clocks.end());
            (void) editor.ok("play.stop");
        }
        const auto current = editor.scene().find_guid(*id);
        REQUIRE_FALSE(current.is_null());
        REQUIRE(clocks.find(current.to_u64()) == clocks.end());
        engine::renderer_subsystem *rendererSystem = nullptr;
        for (const auto &subsystem : editor.context().engine().subsystems()) {
            if (subsystem->name() == "renderer") {
                rendererSystem = dynamic_cast<engine::renderer_subsystem *>(subsystem.get());
            }
        }
        REQUIRE(rendererSystem != nullptr);
        engine::render_extract_runner extraction(context, *rendererSystem);
        renderer::render_scene drawn = {};
        extraction.run(drawn);
        REQUIRE(drawn.sprites.size() == 1);
        const auto expected = start ? math::vec4(0.5f, 0, 1, 1) : math::vec4(0, 0, 0.5f, 1);
        CHECK(drawn.sprites.front().uvRect == expected);
        CHECK(clocks.find(current.to_u64()) == clocks.end());
    }

    // The anti-aliasing group editor_test::PROJECT_MSAA_2_JSON gives the project of the play.stop cases: a 2x count,
    // which differs from both the engine default and the script's override those cases set.
    constexpr renderer::anti_aliasing_settings PROJECT_ANTI_ALIASING = {2, renderer::post_anti_aliasing::NONE, 0.75f};
}

#endif

namespace {

    /// <summary>
    /// One frame as play_controller_simulation_log saw it at its end.
    /// </summary>
    struct play_controller_simulated_frame {
        u64 frameIndex = 0;
        u32 fixedSteps = 0;
        bool simulated = false;
    };

    /// <summary>
    /// A layer that records, at the end of every frame, whether the frame simulated and how many fixed steps it ran,
    /// so a frame a command ran inside (play.step's forced frame) can be found afterwards.
    /// </summary>
    class play_controller_simulation_log final : public engine::layer {
        public:
            std::vector<play_controller_simulated_frame> frames = {};

        public:
            play_controller_simulation_log() :
                engine::layer("play_controller_simulation_log") {}
            ~play_controller_simulation_log() override = default;

        public:
            void on_frame_end(engine::engine_context &context) override {
                frames.push_back({context.time->frameIndex, context.time->fixedStepsThisFrame,
                                  context.time->simulatedThisFrame});
            }
    };
}

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS

namespace {

    /// <summary>
    /// A "Body" entity at (1, 2) with a "Child" one up on it, in a headless editor: gives the body its components,
    /// moves it as the gizmo and the inspector do, and checks where the two are and where they are drawn. What is drawn
    /// is render_world_transform. The entities are found by their guid each time: play.stop makes them anew.
    /// </summary>
    class play_controller_drawn_body {
        private:
            struct places {
                math::vec3 is = math::vec3(0.0f);
                math::vec3 drawn = math::vec3(0.0f);
            };

        private:
            editor_test::headless_editor *mEditor = nullptr;
            std::string mBody = {};
            std::string mChild = {};

        public:
            explicit play_controller_drawn_body(editor_test::headless_editor &editor) :
                mEditor(&editor),
                mBody(editor.create_entity("Body")),
                mChild(editor.create_entity("Child", mBody)) {
                place(1.0f, 2.0f);
                (void) mEditor->ok("entity.set_transform", core::json::object({
                  {"entity", mChild},
                  {"position", core::json::array({0.0f, 1.0f, 0.0f})},
                }));
            }

        public:
            /// <summary>
            /// Adds a component to the body.
            /// </summary>
            void add(std::string_view type, core::json::document value) {
                (void) mEditor->ok("component.add", core::json::object({
                  {"entity", mBody},
                  {"type", std::string(type)},
                  {"value", std::move(value)},
                }));
            }

            /// <summary>
            /// Moves the body to (x, y, 0).
            /// </summary>
            void place(f32 x, f32 y) {
                (void) mEditor->ok("entity.set_transform", core::json::object({
                  {"entity", mBody},
                  {"position", core::json::array({x, y, 0.0f})},
                }));
            }

            /// <summary>
            /// Checks that the body and its child are drawn where they are, the child one up on the body.
            /// </summary>
            void check_drawn_where_they_are() const {
                const places ofBody = places_of(mBody);
                CHECK(ofBody.drawn.x == doctest::Approx(ofBody.is.x));
                CHECK(ofBody.drawn.y == doctest::Approx(ofBody.is.y));
                const places ofChild = places_of(mChild);
                CHECK(ofChild.is.x == doctest::Approx(ofBody.is.x));
                CHECK(ofChild.is.y == doctest::Approx(ofBody.is.y + 1.0f));
                CHECK(ofChild.drawn.x == doctest::Approx(ofChild.is.x));
                CHECK(ofChild.drawn.y == doctest::Approx(ofChild.is.y));
            }

            /// <summary>
            /// Checks that the body is at (x, y) and that it and its child are drawn where they are.
            /// </summary>
            void check_drawn_at(f32 x, f32 y) const {
                CAPTURE(x);
                CAPTURE(y);
                const places ofBody = places_of(mBody);
                CHECK(ofBody.is.x == doctest::Approx(x));
                CHECK(ofBody.is.y == doctest::Approx(y));
                check_drawn_where_they_are();
            }

        private:
            [[nodiscard]] places places_of(const std::string &guid) const {
                const ecs::entity entity = mEditor->scene().find_guid(core::uuid::parse(guid).value());
                const ecs::world &world = mEditor->scene().world();
                const scene::world_transform *is = world.get<scene::world_transform>(entity);
                const scene::render_world_transform *drawn = world.get<scene::render_world_transform>(entity);
                REQUIRE(is != nullptr);
                REQUIRE(drawn != nullptr);
                return places{math::vec3(is->matrix[3]), math::vec3(drawn->matrix[3])};
            }
    };
}

#endif

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
namespace {
    /// <summary>
    /// Gives the scene an audio source that loops from the start of a session, its clip loaded, and returns the
    /// entity's guid. Opening the scene loads the clip; giving it to a component does not.
    /// </summary>
    [[nodiscard]] std::string add_looping_speaker(editor_test::headless_editor &editor) {
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets" / "theme.wav", 2.0);
        const core::json::document clip = editor.ok("asset.import", core::json::object({{"source", "theme.wav"}}));
        const core::json::document source = core::json::object({
          {"clip", clip.root()["uuid"].as_string()},
          {"loop", true},
          {"spatial", false},
        });
        const std::string speaker = editor.create_entity("Speaker");
        (void) editor.ok("component.add", core::json::object({
          {"entity", speaker},
          {"type", "conjure.audio.audio_source"},
          {"value", source},
        }));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", editor.context().scene_path()}}));
        const std::optional<assets::asset_id> clipId = core::uuid::parse(clip.root()["uuid"].as_string());
        REQUIRE(clipId.has_value());
        REQUIRE(editor_test::pump_until(editor, [&] {
            return editor.context().assets()->state_of(*clipId) == assets::asset_state::LOADED;
        }));
        return speaker;
    }

    [[nodiscard]] audio::audio_engine &sound_of(editor_test::headless_editor &editor) {
        audio::audio_engine *sound = editor.context().engine().context().audio;
        REQUIRE(sound != nullptr);
        return *sound;
    }
}
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
namespace {
    struct play_site {
        editor_test::headless_editor editor;
        std::string player = {};

        explicit play_site(const editor_test::headless_editor_options &options = {}) :
            editor(options),
            player(editor.create_entity("Courier")) {
            (void) editor.ok("component.add", core::json::object({
              {"entity", player}, {"type", "character_controller"},
            }));
            put(player, math::vec3(-8.0f, 1.0f, 3.0f));
            editor.context().camera().set_look_at(math::vec3(-4.0f, 4.0f, 0.0f), math::vec3(0.0f));
        }

        [[nodiscard]] ecs::entity handle(const std::string &id) {
            return editor.scene().find_guid(core::uuid::parse(id).value());
        }

        [[nodiscard]] math::transform pose(const std::string &id) {
            const auto value = editor.scene().world_transform_of(handle(id));
            REQUIRE(value.has_value());
            return value.value();
        }

        void put(const std::string &id, math::vec3 position, math::quat rotation = math::quat(1, 0, 0, 0)) {
            math::transform value = {};
            value.position = position;
            value.rotation = rotation;
            CONJURE_REQUIRE_OK(editor.scene().set_local_transform(handle(id), value));
        }

        std::string box(math::vec3 position, math::vec3 half, bool trigger = false) {
            const auto id = editor.create_entity("Surface");
            const auto value = core::json::object({
              {"halfExtents", core::json::array({half.x, half.y, half.z})}, {"isTrigger", trigger},
            });
            (void) editor.ok("component.add", core::json::object({
              {"entity", id}, {"type", "box_collider"}, {"value", value},
            }));
            put(id, position);
            return id;
        }

        void floor() {
            box(math::vec3(0.0f, -0.5f, 0.0f), math::vec3(8.0f, 0.5f, 8.0f));
        }

        [[nodiscard]] core::json::document here() {
            return editor.ok("play.start", core::json::object({{"fromHere", true}}));
        }

        void refused(std::string_view reason) {
            const auto before = pose(player);
            const auto count = editor.context().undo().size();
            const auto reply = editor.send("play.start", core::json::object({{"fromHere", true}}));
            REQUIRE_FALSE(reply.ok);
            CHECK_MESSAGE(reply.errorMessage.find(reason) != std::string::npos, reply.errorMessage);
            CHECK(editor.context().play().is_editing());
            CHECK_FALSE(editor.context().undo().frozen());
            CHECK(editor.context().undo().size() == count);
            CHECK(pose(player) == before);
        }
    };

    struct rigid_site : play_site {
        explicit rigid_site(const editor_test::headless_editor_options &options = {}) : play_site(options) {
            (void) editor.ok("component.remove", core::json::object({
              {"entity", player}, {"type", "character_controller"},
            }));
            (void) editor.ok("component.add", core::json::object({{"entity", player}, {"type", "rigid_body"}}));
        }

        void select_player() {
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({player})}}));
        }

        void ball() {
            CONJURE_REQUIRE_OK(editor.context().world().add<physics::sphere_collider>(handle(player)));
        }
    };
}
#endif

TEST_SUITE("editor/play_controller") {

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("Application.Quit - Play stops without closing the editor [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        (void) editor.ok("entity.create", core::json::object({{"name", "Exit"}}));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", "Exit"}, {"className", "Conjure.TestScripts.QuitProbe"}
        }));
        editor.pump(1);
        const testing::log_capture logs = {};
        const auto before = editor.context().play().state_changes();
        (void) editor.ok("play.start");
        editor.pump(3);
        CHECK(editor.context().play().is_editing());
        CHECK(editor.context().play().state_changes() == before + 2);
        CHECK_FALSE(editor.context().engine().is_quit_requested());
        CHECK_FALSE(editor.scene().find_path("Exit").is_null());
        CHECK(logs.contains(core::log_level::WARN, "QuitProbe destroyed after return"));
    }

    TEST_CASE("GameWindow - Play reads its own writes without changing the host [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        (void) editor.ok("entity.create", core::json::object({{"name", "Display"}}));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", "Display"}, {"className", "Conjure.TestScripts.WindowProbe"}
        }));
        editor.pump(1);
        const auto &host = CONJURE_REQUIRE_NOT_NULL(editor.context().engine().context().window);
        const auto hostSize = host.window_size();
        const std::string hostTitle(host.title());
        const bool fullscreen = host.is_fullscreen();
        const auto &project = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        for (int session = 0; session < 2; ++session) {
            CAPTURE(session);
            const testing::log_capture logs = {};
            (void) editor.ok("play.start");
            editor.pump(1);
            auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
            const auto scripts = runtime.scripts_of(editor.scene().find_path("Display"));
            REQUIRE(scripts.size() == 1);
            const auto fields = runtime.collect_entry_fields(scripts.front());
            CONJURE_REQUIRE_OK(fields);
            CHECK(fields->root()["Before"].as_string() == project.description().window.title);
            CHECK(fields->root()["Passed"].as_i64() == 1);
            CHECK(host.window_size() == hostSize);
            CHECK(host.title() == hostTitle);
            CHECK(host.is_fullscreen() == fullscreen);
            CHECK(logs.contains(core::log_level::WARN, "GameWindow"));
            CHECK(logs.count(core::log_level::WARN) == 1);
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("GameWindow - Play applies the pending size only on leaving fullscreen [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        (void) editor.ok("entity.create", core::json::object({{"name", "Display"}}));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", "Display"}, {"className", "Conjure.TestScripts.FullscreenSizeProbe"}
        }));
        editor.pump(1);
        const auto &host = CONJURE_REQUIRE_NOT_NULL(editor.context().engine().context().window);
        const auto size = host.window_size();
        const bool fullscreen = host.is_fullscreen();
        (void) editor.ok("play.start");
        editor.pump(1);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto scripts = runtime.scripts_of(editor.scene().find_path("Display"));
        REQUIRE(scripts.size() == 1);
        const auto fields = runtime.collect_entry_fields(scripts.front());
        CONJURE_REQUIRE_OK(fields);
        CHECK(fields->root()["Passed"].as_i64() == 1);
        CHECK(host.window_size() == size);
        CHECK(host.is_fullscreen() == fullscreen);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("Application.Quit - manual Stop clears a pending request before the next Play") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.native_api().application_quit() == 0);
        CHECK_FALSE(editor.context().play().is_editing());
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        editor.pump(2);
        CHECK_FALSE(editor.context().play().is_editing());
        CHECK_FALSE(editor.context().engine().is_quit_requested());
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("play_controller - snapshot_component_json reads an unchanged component equal to its live JSON") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        play_controller &play = editor.context().play();
        CONJURE_CHECK_ERROR(play.snapshot_component_json(core::uuid::parse(guid).value(), "sprite"),
          protocol_error_code::WRONG_PLAY_STATE);
        CHECK(play.snapshot() == nullptr);
        (void) editor.ok("play.start");
        REQUIRE(play.snapshot() != nullptr);
        const core::uuid id = core::uuid::parse(guid).value();
        const auto live = [&editor, &guid](std::string_view path) {
            const core::json::document got = editor.ok("component.get", core::json::object({
              {"entity", guid},
              {"path", path},
            }));
            return core::json::document::from_value(got.root()["value"]);
        };
        for (const std::string_view component : {"sprite", "transform", "name", "guid"}) {
            CAPTURE(component);
            const core::result<core::json::document> before = play.snapshot_component_json(id, component);
            CONJURE_REQUIRE_OK(before);
            CHECK(before.value() == live(component));
        }
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({4, 0, 0})},
        }));
        const core::result<core::json::document> transform = play.snapshot_component_json(id, "transform");
        CONJURE_REQUIRE_OK(transform);
        CHECK_FALSE(transform.value() == live("transform"));
        CHECK(transform.value().root()["position"][0].as_f32() == doctest::Approx(0.0f));
        // Cached for the session: the same document again.
        CHECK(play.snapshot_component_json(id, "conjure.scene.local_transform").value() == transform.value());

        const std::string spawned = editor.create_entity("Spawned");
        CONJURE_CHECK_ERROR(play.snapshot_component_json(core::uuid::parse(spawned).value(), "transform"),
          protocol_error_code::ENTITY_NOT_FOUND);
        CONJURE_CHECK_ERROR(play.snapshot_component_json(id, "camera"), protocol_error_code::COMPONENT_NOT_FOUND);
        CONJURE_CHECK_ERROR(play.snapshot_component_json(id, "no_such_type"), protocol_error_code::TYPE_NOT_FOUND);
        (void) editor.ok("play.stop");
        CHECK(play.snapshot() == nullptr);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("play_controller - snapshot_component_json reads a script with an entity field as the live one") {
        editor_test::headless_editor editor = {};
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_field_info field = {};
        field.name = "target";
        field.hash = scripting::script_name_hash("target");
        field.kind = scripting::script_field_kind::ENTITY;
        field.defaultValue = core::json::document::parse("0").value();
        scripting::script_class_info type = {};
        type.fullName = "Game.Follower";
        type.hash = scripting::script_name_hash(type.fullName);
        type.fields.push_back(std::move(field));
        type.sort_fields();
        runtime->classes_mutable().begin_staging();
        CONJURE_REQUIRE_OK(runtime->classes_mutable().stage_class(std::move(type)));
        runtime->classes_mutable().commit_staging();
        const std::string follower = editor.create_entity("Follower");
        const std::string anchor = editor.create_entity("Anchor");
        const u64 anchorId = editor.scene().find_guid(core::uuid::parse(anchor).value()).to_u64();
        (void) editor.ok("script.attach", core::json::object({
          {"entity", follower},
          {"className", "Game.Follower"},
          {"fields", core::json::object({{"target", anchorId}})},
        }));
        (void) editor.ok("play.start");
        const core::json::document got = editor.ok("component.get", core::json::object({
          {"entity", follower},
          {"path", "script"},
        }));
        const core::result<core::json::document> before =
          editor.context().play().snapshot_component_json(core::uuid::parse(follower).value(), "script");
        CONJURE_REQUIRE_OK(before);
        // The snapshot's archive holds its own local index; the read names the live entity, as the live JSON does.
        CHECK(before.value().root()["scripts"][0]["fields"]["target"].as_u64() == anchorId);
        // Past the running script's own state (OnCreate ran at play.start), which the snapshot never holds, the two
        // forms are the same.
        core::json::document live = core::json::document::from_value(got.root()["value"]);
        support::strip_script_runtime_state("conjure.scripting.script_component", live);
        CHECK(before.value() == live);
        (void) editor.ok("play.stop");
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #473 component.set on a script while playing starts no script again") {
        editor_test::headless_editor editor = {};
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->host().backend() == scripting::script_backend::NULL_HOST);
        auto &host = static_cast<scripting::null_script_host &>(runtime->host());
        scripting::script_field_info speed = {};
        speed.name = "Speed";
        speed.hash = scripting::script_name_hash(speed.name);
        speed.kind = scripting::script_field_kind::FLOAT;
        speed.defaultValue = core::json::document::parse("6.75").value();
        scripting::script_class_info courier = {};
        courier.fullName = "Game.Courier";
        courier.hash = scripting::script_name_hash(courier.fullName);
        courier.fields.push_back(std::move(speed));
        courier.sort_fields();
        host.add_fake_class(courier);
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));
        const std::string pip = editor.create_entity("Pip");
        (void) editor.ok("script.attach", core::json::object({{"entity", pip}, {"className", "Game.Courier"}}));
        (void) editor.ok("play.start");
        editor.pump(2);
        host.reset_recorder();

        for (const f32 value : {7.0f, 8.0f, 9.5f}) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", pip},
              {"path", "script.scripts[0].fields.Speed"},
              {"value", value},
            }));
            editor.pump(1);
        }
        CHECK(host.recorder().destroys().empty());
        CHECK(host.recorder().creates().empty());
        CHECK(host.recorder().applies().size() == 3);
        const core::json::document got = editor.ok("component.get", core::json::object({
          {"entity", pip},
          {"path", "script.scripts[0].fields.Speed"},
        }));
        CHECK(got.root()["value"].as_f32() == doctest::Approx(9.5f));

        // Stop puts the value from before Play back, as for every other component.
        (void) editor.ok("play.stop");
        const core::json::document edited = editor.ok("component.get", core::json::object({
          {"entity", pip},
          {"path", "script"},
        }));
        CHECK_FALSE(edited.root()["value"]["scripts"][0]["fields"]["Speed"].as_f32(6.75f) == doctest::Approx(9.5f));
    }
#endif

    TEST_CASE("play_controller - stop applies the pins only when asked to") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        play_controller &play = editor.context().play();
        for (const play_stop_mode mode : {play_stop_mode::APPLY_PINS, play_stop_mode::DISCARD_PINS}) {
            CAPTURE(static_cast<u32>(mode));
            (void) editor.ok("play.start");
            persist_request request = {};
            request.entity = editor.scene().find_guid(core::uuid::parse(guid).value());
            request.path = "transform.position";
            CONJURE_REQUIRE_OK(play.pin(request));
            CHECK(play.persisted().size() == 1);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid},
              {"position", core::json::array({2, 0, 0})},
            }));
            CONJURE_REQUIRE_OK(play.stop(mode));
            CHECK(play.persisted().empty());
            const core::json::document got = editor.ok("component.get", core::json::object({
              {"entity", guid},
              {"path", "transform.position.x"},
            }));
            const f32 kept = mode == play_stop_mode::APPLY_PINS ? 2.0f : 0.0f;
            CHECK(got.root()["value"].as_f32() == doctest::Approx(kept));
            CHECK(play.last_persist_report().applied == (mode == play_stop_mode::APPLY_PINS ? 1u : 0u));
            if (mode == play_stop_mode::APPLY_PINS) {
                // Back to the edited value for the discarding round.
                (void) editor.ok("history.undo");
            }
        }
    }

    TEST_CASE("regression - code sweep F473 play.stop puts back the dirty flag the scene had before play") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        bool dirtyBefore = false;
        SUBCASE("a saved scene") {
            (void) editor.ok("scene.save");
            dirtyBefore = false;
        }
        SUBCASE("a scene with unsaved edits") {
            dirtyBefore = true;
        }
        REQUIRE(editor.context().scene_dirty() == dirtyBefore);
        (void) editor.ok("play.start");
        // A scene edit during play marks the scene like any edit, until the restore takes it back.
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({3, 0, 0})},
        }));
        CHECK(editor.context().scene_dirty());
        (void) editor.ok("play.stop");
        CHECK(editor.context().scene_dirty() == dirtyBefore);
    }

    TEST_CASE("regression - code sweep F473 values pinned during play dirty a saved scene at play.stop") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());
        (void) editor.ok("play.start");
        persist_request request = {};
        request.entity = editor.scene().find_guid(core::uuid::parse(guid).value());
        request.path = "transform.position";
        CONJURE_REQUIRE_OK(editor.context().play().pin(request));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({2, 0, 0})},
        }));
        CONJURE_REQUIRE_OK(editor.context().play().stop(play_stop_mode::APPLY_PINS));
        REQUIRE(editor.context().play().last_persist_report().applied == 1);
        CHECK(editor.context().scene_dirty());
        // Discarded pins leave the restored scene as clean as it was.
        (void) editor.ok("scene.save");
        (void) editor.ok("play.start");
        // The restore made the entity anew: its handle is looked up by guid again.
        request.entity = editor.scene().find_guid(core::uuid::parse(guid).value());
        CONJURE_REQUIRE_OK(editor.context().play().pin(request));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({5, 0, 0})},
        }));
        CONJURE_REQUIRE_OK(editor.context().play().stop(play_stop_mode::DISCARD_PINS));
        CHECK_FALSE(editor.context().scene_dirty());
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("Save - Play flushes at frame end and both scene boundaries [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        (void) editor.create_entity("Extra");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/extra"}}));
        (void) editor.ok("scene.new", core::json::object({{"name", "home"}, {"path", "scenes/home.scene.json"}}));
        (void) editor.create_entity("Saver");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", "Saver"}, {"className", "Conjure.TestScripts.SaveProbe"}
        }));
        editor.pump(1);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/home.scene.json"}}));
        scene::scene_manager &manager = editor.context().scene_manager();
        REQUIRE(manager.loaded_scenes().size() == 1);
        const scene::scene_id home = manager.loaded_scenes()[0].id;
        const auto settings = editor.project_directory() / ".conjure/play-data/settings.json";
        REQUIRE_FALSE(std::filesystem::exists(settings));
        (void) editor.ok("play.start");
        editor.pump(1);
        const std::string first = editor_test::read_text_file(settings);
        CHECK(first.find(R"("score":)") != std::string::npos);
        CHECK(first.find("stopped") == std::string::npos);

        // Dirty the settings without another frame end. Loading the second scene must save that change.
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        runtime.run_phase(scripting::script_phase::UPDATE, 0.01f);
        CHECK(editor_test::read_text_file(settings) == first);
        const auto extra = manager.load_file(
          editor.context().filesystem(), "assets://scenes/extra.scene.json", scene::load_mode::ADDITIVE
        );
        CONJURE_REQUIRE_OK(extra);
        CHECK(editor_test::read_text_file(settings) != first);
        CONJURE_REQUIRE_OK(manager.unload(home));
        CHECK(editor_test::read_text_file(settings).find(R"("stopped":true)") != std::string::npos);
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("regression - code sweep F043 play.stop puts back the scene records of before play") {
        editor_test::headless_editor editor = {};
        // Two scene files: the one the editor opens (a load record) and another for the play session to load.
        (void) editor.create_entity("Other");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        (void) editor.ok("scene.new", core::json::object({{"name", "test_scene"}, {"path", "scenes/test.scene.json"}}));
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test.scene.json"}}));
        scene::scene_manager &manager = editor.context().scene_manager();
        REQUIRE(manager.loaded_scenes().size() == 1);
        const scene::scene_id opened = manager.loaded_scenes()[0].id;
        const std::string otherPath = "assets://scenes/other.scene.json";

        (void) editor.ok("play.start");
        scene::scene_id duringPlay = {};
        SUBCASE("an additive load is forgotten") {
            const core::result<scene::scene_id> added =
              manager.load_file(editor.context().filesystem(), otherPath, scene::load_mode::ADDITIVE);
            CONJURE_REQUIRE_OK(added);
            duringPlay = added.value();
        }
        SUBCASE("an unloaded scene comes back") {
            CONJURE_REQUIRE_OK(manager.unload(opened));
        }
        SUBCASE("a replaced scene comes back under its id") {
            const core::result<scene::scene_id> replaced =
              manager.load_file(editor.context().filesystem(), otherPath, scene::load_mode::REPLACE);
            CONJURE_REQUIRE_OK(replaced);
            duringPlay = replaced.value();
            CHECK_FALSE(manager.is_loaded(opened));
        }
        SUBCASE("a load still pending never completes into the edit scene") {
            const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", otherPath}}));
            const std::optional<core::uuid> asset = core::uuid::parse(info.root()["uuid"].as_string());
            REQUIRE(asset.has_value());
            CHECK(manager.request_load(*asset, scene::load_mode::REPLACE).is_valid());
            manager.request_unload(opened);
        }
        (void) editor.ok("play.stop");
        editor.pump(3);

        CHECK(manager.pending_count() == 0);
        CHECK(manager.is_loaded(opened));
        const bool duringPlayLoaded = duringPlay.is_valid() && manager.is_loaded(duringPlay);
        CHECK_FALSE(duringPlayLoaded);
        const std::vector<scene::loaded_scene_info> scenes = manager.loaded_scenes();
        REQUIRE(scenes.size() == 1);
        CHECK(scenes[0].id == opened);
        REQUIRE(scenes[0].roots.size() == 1);
        CHECK(editor.scene().name_of(scenes[0].roots[0]).view() == "Kept");
        CHECK(editor.scene().world().entity_count() == 1);
        // The restored record is a loaded scene like any other.
        CONJURE_REQUIRE_OK(manager.unload(opened));
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("regression - code sweep F043 play.stop keeps a prefab an editor command loaded") {
        // The prefab prefab.create loads is held by no load record; the instance names it through a weak reference.
        // A play session that loads a scene and drops it again at play.stop must not release the prefab.
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Other");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        (void) editor.ok("scene.new", core::json::object({{"name", "test_scene"}, {"path", "scenes/test.scene.json"}}));
        const std::string root = editor.create_entity("Cell");
        const core::json::document created =
          editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const std::optional<core::uuid> prefab = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(prefab.has_value());
        assets::asset_manager *assetManager = editor.context().assets();
        REQUIRE(assetManager != nullptr);
        REQUIRE(assetManager->state_of(*prefab) == assets::asset_state::LOADED);

        (void) editor.ok("play.start");
        scene::scene_manager &manager = editor.context().scene_manager();
        const core::result<scene::scene_id> added = manager.load_file(
          editor.context().filesystem(), "assets://scenes/other.scene.json", scene::load_mode::ADDITIVE
        );
        CONJURE_REQUIRE_OK(added);
        (void) editor.ok("play.stop");

        CHECK_FALSE(manager.is_loaded(added.value()));
        CHECK(assetManager->state_of(*prefab) == assets::asset_state::LOADED);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("play.start - fromHere places the selected ball once and lets physics move it") {
        rigid_site game;
        game.ball();
        game.floor();
        auto &editor = game.editor;
        const auto spare = game.box(math::vec3(3.0f, 2.0f, 0.0f), math::vec3(0.5f));
        CONJURE_REQUIRE_OK(editor.context().world().add<physics::rigid_body>(game.handle(spare)));
        game.select_player();
        const auto before = game.pose(game.player);
        const auto history = editor.context().undo().size();
        const auto read = [&] {
            return editor.context().world().get_enabled<physics::rigid_body>(game.handle(game.player));
        };
        auto *body = editor.context().world().get<physics::rigid_body>(game.handle(game.player));
        REQUIRE(body != nullptr);
        body->linearVelocity = math::vec3(3.0f, 0.0f, 0.0f);
        body->angularVelocity = math::vec3(0.0f, 0.0f, -6.0f);
        const auto authored = *body;
        const auto result = game.here();
        CHECK(result.root()["placed"]["kind"].as_string() == "rigid_body");
        CHECK(result.root()["placed"]["guid"].as_string() == game.player);
        CHECK(result.root()["placed"]["name"].as_string() == "Courier");
        REQUIRE(read() != nullptr);
        CHECK(*read() == authored);
        CHECK(glm::length(game.pose(game.player).position - math::vec3(0.0f, 0.502f, 0.0f)) < 0.0005f);
        CHECK(game.pose(spare).position == math::vec3(3.0f, 2.0f, 0.0f));
        CHECK(editor.context().play().persisted().empty());
        (void) editor.ok("play.pause");
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 3}}));
        CHECK(game.pose(game.player).position.x > 0.01f);
        (void) editor.ok("play.stop");
        CHECK(game.pose(game.player) == before);
        CHECK(editor.context().undo().size() == history);
        CHECK(editor.context().selection().primary() == core::uuid::parse(game.player).value());
        const auto ordinary = editor.ok("play.start");
        CHECK_FALSE(ordinary.root().contains("placed"));
        CHECK(game.pose(game.player) == before);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere fits the turned compound on its wheels including offsets and empty space") {
        rigid_site game;
        auto &editor = game.editor;
        const auto turn = glm::angleAxis(1.57079633f, math::vec3(0.0f, 0.0f, 1.0f));
        game.put(game.player, math::vec3(4.0f, 2.0f, 0.0f), turn);
        const auto axle = editor.create_entity("Axle", game.player);
        game.put(axle, math::vec3(-0.75f, 0.0f, 0.0f));
        for (const auto z : {-1.5f, 1.5f}) {
            const auto wheel = editor.create_entity("Wheel", axle);
            game.put(wheel, math::vec3(0.0f, 0.0f, z));
            physics::sphere_collider tyre = {};
            tyre.offset.x = z < 0.0f ? -0.25f : 0.25f;
            CONJURE_REQUIRE_OK(editor.context().world().add<physics::sphere_collider>(game.handle(wheel), tyre));
        }
        game.floor();
        // This post is between the wheels and misses the diagonal floor ray.
        game.box(math::vec3(0.0f, 0.6f, 0.0f), math::vec3(0.1f));
        game.select_player();
        SUBCASE("only the higher wheel hits an overhang") {
            game.box(math::vec3(0.0f, 1.3f, 1.5f), math::vec3(0.1f));
            game.refused("There isn't room for the Rigid Body here. Aim at a clear floor.");
        }
        SUBCASE("lower wheel sets height without enclosing the post") {
            const auto original = game.pose(game.player);
            (void) game.here();
            const auto pose = game.pose(game.player);
            CHECK(glm::length(pose.position - math::vec3(0.0f, 1.502f, 0.0f)) < 0.0005f);
            CHECK(pose.rotation == original.rotation);
            (void) editor.ok("play.stop");
            CHECK(game.pose(game.player) == original);
        }
    }

    TEST_CASE("play.start - fromHere requires one selected dynamic player with a live solid") {
        rigid_site game;
        auto &editor = game.editor;
        auto &world = editor.context().world();
        game.floor();
        game.select_player();
        SUBCASE("absent") {
            game.refused("Add an enabled solid collider to the selected Rigid Body to play from here.");
        }
        SUBCASE("trigger only") {
            physics::box_collider sensor = {};
            sensor.isTrigger = true;
            CONJURE_REQUIRE_OK(world.add<physics::box_collider>(game.handle(game.player), sensor));
            game.refused("solid collider");
        }
        SUBCASE("disabled collider") {
            game.ball();
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", game.player}, {"type", "sphere_collider"}, {"enabled", false},
            }));
            game.refused("solid collider");
        }
        SUBCASE("a nested body owns its own solid") {
            const auto child = editor.create_entity("Passenger", game.player);
            CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(game.handle(child)));
            CONJURE_REQUIRE_OK(world.add<physics::box_collider>(game.handle(child)));
            game.select_player();
            game.refused("solid collider");
        }
        SUBCASE("two players even with a primary") {
            game.ball();
            const auto other = game.box(math::vec3(6.0f, 2.0f, 0.0f), math::vec3(0.5f));
            CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(game.handle(other)));
            (void) editor.ok("selection.set", core::json::object({
              {"entities", core::json::array({game.player, other})},
            }));
            game.refused("Select just one object with a Rigid Body to play from here.");
        }
        SUBCASE("a controller still wins even over a selected player") {
            SUBCASE("solid") {
                game.ball();
            }
            SUBCASE("no collider") {}
            const auto runner = editor.create_entity("Runner");
            game.put(runner, math::vec3(6.0f, 1.0f, 0.0f));
            (void) editor.ok("component.add", core::json::object({
              {"entity", runner}, {"type", "character_controller"},
            }));
            game.select_player();
            const auto result = game.here();
            CHECK(result.root()["placed"]["guid"].as_string() == runner);
            CHECK(result.root()["placed"]["kind"].as_string() == "character");
            CHECK(game.pose(game.player).position == math::vec3(-8.0f, 1.0f, 3.0f));
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("play.start - fromHere never guesses a ball or treats scenery as a player") {
        rigid_site game;
        auto &editor = game.editor;
        game.ball();
        game.floor();
        const auto parent = editor.create_entity("Parent");
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", game.player}, {"parent", parent}}));
        game.select_player();
        SUBCASE("only body but unselected") {
            (void) editor.ok("selection.clear");
        }
        SUBCASE("disabled body") {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", game.player}, {"type", "rigid_body"}, {"enabled", false},
            }));
        }
        SUBCASE("disabled parent") {
            (void) editor.ok("entity.set_enabled", core::json::object({{"entity", parent}, {"enabled", false}}));
            CHECK(editor.context().selection().contains(core::uuid::parse(game.player).value()));
        }
        SUBCASE("static") {
            (void) editor.ok("component.set", core::json::object({
              {"entity", game.player}, {"path", "rigid_body.motionType"}, {"value", "STATIC"},
            }));
        }
        SUBCASE("kinematic") {
            (void) editor.ok("component.set", core::json::object({
              {"entity", game.player}, {"path", "rigid_body.motionType"}, {"value", "KINEMATIC"},
            }));
        }
        game.refused("Enable a Character Controller or a game camera, or select a player with a Rigid Body.");
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto camera = editor.create_entity("Lens");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        const auto before = game.pose(game.player);
        const auto result = game.here();
        CHECK(result.root()["placed"]["guid"].as_string() == camera);
        CHECK(result.root()["placed"]["kind"].as_string() == "camera");
        CHECK(game.pose(game.player) == before);
        (void) editor.ok("play.stop");
#endif
    }

    TEST_CASE("play.start - fromHere uses the selected body's layers for both floor and clearance") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"(
          "extensions":{"physics_layers":{"names":["Floor","Hero","Props"],"ignore":[["Hero","Props"]]}}
        )";
        rigid_site game(options);
        game.ball();
        game.floor();
        auto &editor = game.editor;
        game.put(game.player, math::vec3(-2.0f, 2.0f, 0.0f));
        (void) editor.ok("component.set", core::json::object({
          {"entity", game.player}, {"path", "rigid_body.layer"}, {"value", 1},
        }));
        game.box(math::vec3(-1.0f, 1.0f, 0.0f), math::vec3(0.25f), true);
        const auto prop = game.box(math::vec3(0.0f, 0.4f, 0.0f), math::vec3(0.4f));
        (void) editor.ok("component.add", core::json::object({
          {"entity", prop}, {"type", "rigid_body"},
          {"value", core::json::object({{"motionType", "STATIC"}, {"layer", 2}})},
        }));
        game.select_player();
        const auto result = game.here();
        CHECK(result.root()["placed"]["kind"].as_string() == "rigid_body");
        CHECK(glm::length(game.pose(game.player).position - math::vec3(0.0f, 0.502f, 0.0f)) < 0.0005f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere respects a Rigid Body's parent scale and refuses shear") {
        rigid_site game;
        auto &editor = game.editor;
        game.ball();
        game.floor();
        const auto parent = editor.create_entity("Rig");
        game.put(parent, math::vec3(-2.0f, 4.0f, 2.0f), glm::angleAxis(0.2f, math::vec3(0.0f, 1.0f, 0.0f)));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", game.player}, {"parent", parent}}));
        game.select_player();
        SUBCASE("uniform") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", parent}, {"scale", core::json::array({2, 2, 2})},
            }));
            const auto original = game.pose(game.player);
            (void) game.here();
            const auto pose = game.pose(game.player);
            CHECK(glm::length(pose.position - math::vec3(0.0f, 1.002f, 0.0f)) < 0.0005f);
            CHECK(pose.rotation == original.rotation);
            CHECK(pose.scale == original.scale);
            (void) editor.ok("play.stop");
            CHECK(game.pose(game.player) == original);
        }
        SUBCASE("nonuniform") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", parent}, {"scale", core::json::array({1, 2, 1})},
            }));
            game.refused("positive, uniform scale");
        }
    }

    TEST_CASE("play.start - fromHere refuses a Rigid Body on either end of a joint") {
        rigid_site game;
        game.ball();
        game.floor();
        auto &editor = game.editor;
        const auto other = game.box(math::vec3(4.0f, 2.0f, 0.0f), math::vec3(0.5f));
        auto holder = game.handle(game.player);
        physics::joint hinge = {};
        SUBCASE("outgoing") {
            hinge.toWorld = false;
            hinge.other = game.handle(other);
        }
        SUBCASE("incoming") {
            holder = game.handle(other);
            hinge.toWorld = false;
            hinge.other = game.handle(game.player);
        }
        SUBCASE("anchor to the world on a child") {
            holder = game.handle(editor.create_entity("Axle", game.player));
            hinge.body = physics::joint_body::PARENT;
        }
        CONJURE_REQUIRE_OK(editor.context().world().add<physics::joint>(holder, hinge));
        game.select_player();
        game.refused("Choose a Rigid Body without joints to play from here.");
        CHECK(game.pose(other).position == math::vec3(4.0f, 2.0f, 0.0f));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", editor.scene().guid_of(holder)->to_string()}, {"type", "joint"}, {"enabled", false},
        }));
        (void) game.here();
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere places only the selected prefab copy and checks the floor first") {
        rigid_site game;
        auto &editor = game.editor;
        game.ball();
        const auto prefab = editor.ok("prefab.create", core::json::object({
          {"entity", game.player}, {"path", "prefabs/ball"},
        }));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab.root()["uuid"]}}));
        const auto source = game.player;
        game.player = std::string(placed.root()["guids"][0].as_string());
        REQUIRE(game.player != source);
        game.put(game.player, math::vec3(5.0f, 2.0f, 3.0f));
        const auto original = game.pose(source);
        const auto copy = game.pose(game.player);
        game.select_player();
        game.refused("Aim at a floor with a collider and try again.");
        game.floor();
        game.select_player();
        const auto result = game.here();
        CHECK(result.root()["placed"]["guid"].as_string() == game.player);
        CHECK(game.pose(source) == original);
        CHECK(glm::length(game.pose(game.player).position - math::vec3(0.0f, 0.502f, 0.0f)) < 0.0005f);
        (void) editor.ok("play.stop");
        CHECK(game.pose(source) == original);
        CHECK(game.pose(game.player) == copy);
    }

    TEST_CASE("play.start - fromHere in 2D keeps the ball's depth and uses the centre only without gravity") {
        rigid_site game;
        auto &editor = game.editor;
        game.ball();
        const auto turn = glm::angleAxis(-0.2f, math::vec3(0.0f, 0.0f, 1.0f));
        game.put(game.player, math::vec3(5.0f, 2.0f, 3.0f), turn);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().camera().set_look_at(math::vec3(2.0f, 5.0f, 10.0f), math::vec3(2.0f, 5.0f, 0.0f));
        math::vec3 position(2.0f, 5.0f, 3.0f);
        SUBCASE("platform") {
            game.box(math::vec3(2.0f, 0.5f, 3.0f), math::vec3(3.0f, 0.5f, 1.0f));
            position.y = 1.502f;
        }
        SUBCASE("top down") {
            const auto settings = core::json::object({{"conjure.physics.gravity", core::json::array({0, 0, 0})}});
            (void) editor.ok("scene.set_settings", core::json::object({{"settings", settings}}));
            SUBCASE("room") {}
            SUBCASE("blocked") {
                game.box(position, math::vec3(0.1f));
                game.select_player();
                game.refused("The centre of the view is blocked. Aim at a clear spot.");
                return;
            }
        }
        game.select_player();
        (void) game.here();
        const auto pose = game.pose(game.player);
        CHECK(glm::length(pose.position - position) < 0.0005f);
        CHECK(pose.rotation == turn);
        (void) editor.ok("play.stop");
        CHECK(game.pose(game.player).position == math::vec3(5.0f, 2.0f, 3.0f));
    }

    TEST_CASE("play.start - fromHere turns a selected character on a rig once and Stop restores the edit") {
        play_site game;
        auto &editor = game.editor;
        const auto rig = editor.create_entity("Rig");
        game.put(rig, math::vec3(2.0f, 1.0f, 0.0f), glm::angleAxis(0.6f, math::vec3(0.0f, 1.0f, 0.0f)));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", game.player}, {"parent", rig}}));
        const auto child = editor.create_entity("Eyes", game.player);
        game.put(child, math::vec3(0.0f, 1.0f, -0.2f));
        const auto other = editor.create_entity("Other");
        (void) editor.ok("component.add", core::json::object({{"entity", other}, {"type", "character_controller"}}));
        game.put(other, math::vec3(4.0f, 1.0f, 0.0f));
        game.floor();
        (void) editor.ok("selection.clear");
        game.refused("Select one character");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, game.player})}}));
        game.refused("Select one character");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({game.player, child})}}));
        const auto original = editor.scene().local_transform_of(game.handle(game.player));
        const auto follower = editor.scene().local_transform_of(game.handle(child));
        const auto history = editor.context().undo().size();
        const auto selection = editor.ok("selection.get");
        REQUIRE(editor.context().scene_dirty());
        const auto result = game.here();
        const auto placed = result.root()["placed"];
        CHECK(placed["name"].as_string() == "Courier");
        CHECK(placed["kind"].as_string() == "character");
        CHECK(placed["guid"].as_string() == game.player);
        CHECK(editor.context().play().persisted().empty());
        CHECK(editor.context().undo().frozen());
        CHECK(game.pose(other).position == math::vec3(4.0f, 1.0f, 0.0f));
        const auto pose = game.pose(game.player);
        CHECK(glm::length(pose.position - math::vec3(0.0f, 0.02f, 0.0f)) < 0.001f);
        CHECK(glm::length(pose.rotation * math::vec3(0, 0, -1) - math::vec3(1, 0, 0)) < 0.0001f);
        CHECK(glm::length(pose.rotation * math::vec3(0, 1, 0) - math::vec3(0, 1, 0)) < 0.0001f);
        CHECK(editor.scene().local_transform_of(game.handle(child)) == follower);
        CHECK(glm::length(game.pose(child).position - math::vec3(0.2f, 1.02f, 0.0f)) < 0.001f);

        auto *body = editor.context().world().get<physics::character_controller>(game.handle(game.player));
        REQUIRE(body != nullptr);
        body->velocity = math::vec3(2.0f, 0.0f, 0.0f);
        (void) editor.ok("play.pause");
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 3}}));
        CHECK(game.pose(game.player).position.x > 0.01f);
        (void) editor.ok("play.resume");
        CHECK(game.pose(game.player).position.x > 0.01f);
        (void) editor.ok("play.stop");
        CHECK(editor.scene().local_transform_of(game.handle(game.player)) == original);
        CHECK(editor.ok("selection.get") == selection);
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().undo().size() == history);
        const auto ordinary = editor.ok("play.start");
        CHECK_FALSE(ordinary.root().contains("placed"));
        CHECK(editor.scene().local_transform_of(game.handle(game.player)) == original);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere filters the floor ray and honours the padded feet pivot") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"(
          "extensions":{"physics_layers":{"names":["Floor","Hero","Props"],"ignore":[["Hero","Props"]]}}
        )";
        play_site game(options);
        auto &editor = game.editor;
        game.floor();
        game.put(game.player, math::vec3(-2.0f, 1.5f, 0.0f));
        (void) editor.ok("component.set", core::json::object({
          {"entity", game.player}, {"path", "character_controller.layer"}, {"value", 1},
        }));
        (void) editor.ok("component.set", core::json::object({
          {"entity", game.player}, {"path", "character_controller.padding"}, {"value", 0.08f},
        }));
        game.box(math::vec3(-1.0f, 1.0f, 0.0f), math::vec3(0.25f), true);
        const auto sign = game.box(math::vec3(-3.0f, 3.0f, 0.0f), math::vec3(0.9f, 0.25f, 1.0f));
        (void) editor.ok("component.add", core::json::object({
          {"entity", sign}, {"type", "rigid_body"},
          {"value", core::json::object({{"motionType", "STATIC"}, {"layer", 2}})},
        }));
        (void) game.here();
        CHECK(glm::length(game.pose(game.player).position - math::vec3(0.0f, 0.08f, 0.0f)) < 0.001f);
        (void) editor.ok("play.stop");
        (void) editor.ok("component.set", core::json::object({
          {"entity", game.player}, {"path", "character_controller.layer"}, {"value", 0},
        }));
        (void) game.here();
        CHECK(game.pose(game.player).position.y > 3.0f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere accounts for the capsule on a slope and obeys its slope limit") {
        play_site game;
        const auto tilt = glm::angleAxis(0.4f, math::vec3(0, 0, 1));
        const auto normal = tilt * math::vec3(0, 1, 0);
        const auto ramp = game.box(math::vec3(0.0f), math::vec3(6.0f, 0.5f, 5.0f));
        game.put(ramp, -0.5f * normal, tilt);
        (void) game.here();
        const physics::character_controller controller = {};
        const auto centre = game.pose(game.player).position + math::vec3(0.0f, controller.radius, 0.0f);
        CHECK(std::abs(glm::dot(normal, centre) - (controller.radius + controller.padding)) < 0.001f);
        (void) game.editor.ok("play.stop");
        (void) game.editor.ok("component.set", core::json::object({
          {"entity", game.player}, {"path", "character_controller.maxSlopeAngleRadians"}, {"value", 0.1f},
        }));
        game.refused("too steep");
    }

    TEST_CASE("play.start - fromHere refuses when outside edits changed the collision layers") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions":{"physics_layers":{"names":["Floor","Player"]}})";
        play_site game(options);
        game.floor();
        auto &context = game.editor.context();
        const auto file = context.project()->file_path();
        const auto original = editor_test::read_text_file(file);
        auto outside = original;
        const auto index = outside.find("\"Player\"");
        REQUIRE(index != std::string::npos);
        outside.replace(index, 8, "\"Bullet\"");
        editor_test::write_file_with_folders(file, outside);
        game.refused("Collision layers changed");
        CHECK(editor_test::read_text_file(file) == outside);
        editor_test::write_file_with_folders(file, original);
        (void) game.here();
        (void) game.editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere refuses missing or steep ground and blocked or invalid starts") {
        play_site game;
        auto &editor = game.editor;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto lens = editor.create_entity("Unrelated");
        (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
#endif
        SUBCASE("no floor even when an unrelated camera is available") {
            game.refused("Aim at a floor with a collider");
        }
        SUBCASE("a wall before the floor") {
            game.floor();
            game.box(math::vec3(-2.0f, 2.0f, 0.0f), math::vec3(0.1f, 2.0f, 2.0f));
            game.refused("too steep");
        }
        SUBCASE("a low beam out of the ray but through the head") {
            game.floor();
            game.box(math::vec3(0.0f, 1.6f, 0.0f), math::vec3(0.5f, 0.1f, 0.5f));
            game.refused("room");
        }
        SUBCASE("a parent with collapsed scale") {
            const auto parent = editor.create_entity("Bad");
            (void) editor.ok("entity.set_parent", core::json::object({{"entity", game.player}, {"parent", parent}}));
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", parent}, {"scale", core::json::array({1, 0, 1})},
            }));
            game.floor();
            game.refused("scale");
        }
    }

    TEST_CASE("play.start - fromHere places a 2D character on a platform at its own depth and keeps facing") {
        play_site game;
        auto &editor = game.editor;
        const auto facing = glm::angleAxis(-1.0f, math::vec3(0.0f, 1.0f, 0.0f));
        game.put(game.player, math::vec3(-5.0f, 1.0f, 3.0f), facing);
        game.box(math::vec3(2.0f, 0.5f, 3.0f), math::vec3(3.0f, 0.5f, 1.0f));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().camera().set_look_at(math::vec3(2.0f, 5.0f, 10.0f), math::vec3(2.0f, 5.0f, 0.0f));
        (void) game.here();
        CHECK(glm::length(game.pose(game.player).position - math::vec3(2.0f, 1.02f, 3.0f)) < 0.001f);
        CHECK(game.pose(game.player).rotation == facing);
        (void) editor.ok("play.stop");
        CHECK(game.pose(game.player).position == math::vec3(-5.0f, 1.0f, 3.0f));
    }

    TEST_CASE("play.start - fromHere in zero gravity 2D needs a free centre but no floor") {
        play_site game;
        auto &editor = game.editor;
        const auto settings = core::json::object({{"conjure.physics.gravity", core::json::array({0, 0, 0})}});
        (void) editor.ok("scene.set_settings", core::json::object({{"settings", settings}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().camera().set_look_at(math::vec3(2.0f, 5.0f, 10.0f), math::vec3(2.0f, 5.0f, 0.0f));
        SUBCASE("the capsule fits") {
            (void) game.here();
            CHECK(game.pose(game.player).position == math::vec3(2.0f, 5.0f, 3.0f));
            (void) editor.ok("play.stop");
        }
        SUBCASE("a thin obstacle crosses only the middle of the capsule") {
            game.box(math::vec3(2.0f, 5.9f, 3.0f), math::vec3(0.1f));
            game.refused("blocked");
        }
    }

    TEST_CASE("play.start - fromHere preserves a tilted character's up axis and vertical aim keeps its heading") {
        play_site game;
        auto &editor = game.editor;
        game.floor();
        const auto pose = glm::angleAxis(0.2f, math::vec3(0.0f, 0.0f, 1.0f));
        game.put(game.player, math::vec3(4.0f, 1.0f, 0.0f), pose);
        const auto up = pose * math::vec3(0, 1, 0);
        editor.context().camera().set_look_at(up * 5.0f, math::vec3(0.0f));
        (void) game.here();
        const auto facing = game.pose(game.player).rotation;
        CHECK(glm::length(facing * math::vec3(0, 1, 0) - up) < 0.0001f);
        CHECK(glm::length(facing * math::vec3(0, 0, -1) - pose * math::vec3(0, 0, -1)) < 0.0001f);
        (void) editor.ok("play.stop");
    }

    #if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("play.start - fromHere respects requireScripts and OnCreate sees the temporary pose") {
        play_site game;
        auto &editor = game.editor;
        game.floor();
        auto *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->host().backend() == scripting::script_backend::NULL_HOST);
        auto &host = static_cast<scripting::null_script_host &>(runtime->host());
        scripting::script_class_info follow = {};
        follow.fullName = "Game.Follow";
        follow.hash = scripting::script_name_hash(follow.fullName);
        follow.callbackMask = static_cast<u16>(scripting::callback_bit(scripting::script_callback::CREATE));
        host.add_fake_class(follow);
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));
        const auto eye = editor.create_entity("Eye");
        REQUIRE(runtime->add_script(game.handle(eye), follow.hash, {}).is_valid());
        const auto before = game.pose(game.player);
        const auto strict = editor.send("play.start", core::json::object({
          {"fromHere", true}, {"requireScripts", true},
        }));
        CHECK(strict.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(strict.errorDetails.root()["nonRunningScripts"].as_i64() == 1);
        CHECK(game.pose(game.player) == before);
        CHECK(editor.context().play().is_editing());
        math::vec3 seen = before.position;
        host.set_create_hook([&](const conjure_create_request &, i32) {
            seen = game.pose(game.player).position;
        });
        (void) game.here();
        host.set_create_hook({});
        CHECK(glm::length(seen - math::vec3(0.0f, 0.02f, 0.0f)) < 0.001f);
        (void) editor.ok("play.stop");
        CHECK(game.pose(game.player) == before);
    }
    #endif
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("play.start - fromHere uses the Play camera in 2D and restores the level except for explicit pins") {
        editor_test::headless_editor editor = {};
        const auto rig = editor.create_entity("Rig");
        const auto lens = editor.create_entity("Game Lens", rig);
        const auto other = editor.create_entity("Selected");
        (void) editor.ok("component.add", core::json::object({
          {"entity", lens}, {"type", "camera"}, {"value", core::json::object({{"isMain", true}, {"priority", 7}})},
        }));
        (void) editor.ok("component.add", core::json::object({{"entity", other}, {"type", "camera"}}));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other})}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", rig}, {"position", core::json::array({1, 2, 7})},
        }));
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        const auto player = editor.create_entity("Sleeping");
        (void) editor.ok("component.add", core::json::object({
          {"entity", player}, {"type", "character_controller"},
        }));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", player}, {"type", "character_controller"}, {"enabled", false},
        }));
#endif
        (void) editor.ok("scene.save");
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        auto &context = editor.context();
        auto &view = context.camera();
        view.set_look_at(math::vec3(4.0f, 8.0f, 10.0f), math::vec3(4.0f, 8.0f, 0.0f));
        view.set_orthographic_height(14.0f);
        const auto history = context.undo().size();
        const auto entity = [&] { return editor.scene().find_guid(core::uuid::parse(lens).value()); };
        const auto data = [&] {
            const ecs::world &world = context.world();
            return CONJURE_REQUIRE_NOT_NULL(world.get<renderer::camera_component>(entity())).cameraData;
        };
        const auto before = data();
        const auto started = editor.ok("play.start", core::json::object({{"fromHere", true}}));
        CHECK(started.root()["placed"]["name"].as_string() == "Game Lens");
        CHECK(started.root()["placed"]["kind"].as_string() == "camera");
        CHECK(started.root()["placed"]["guid"].as_string() == lens);
        CHECK(editor.scene().world_transform_of(entity())->position == math::vec3(4, 8, 7));
        CHECK(data().projection == renderer::projection_type::ORTHOGRAPHIC);
        CHECK(data().orthographicHeight == 14.0f);
        CHECK(data().verticalFovRadians == before.verticalFovRadians);
        CHECK(context.play().persisted().empty());
        CHECK_FALSE(context.scene_dirty());
        bool pin = false;
        SUBCASE("Stop without pins") {}
        SUBCASE("pin only the position") {
            pin = true;
            (void) editor.ok("play.persist", core::json::object({{"entity", lens}, {"path", "transform.position"}}));
        }
        (void) editor.ok("play.stop");
        CHECK(data() == before);
        CHECK(context.undo().size() == history + (pin ? 1u : 0u));
        CHECK(context.scene_dirty() == pin);
        if (pin) {
            CHECK(editor.scene().world_transform_of(entity())->position == math::vec3(4, 8, 7));
            (void) editor.ok("history.undo");
        }
        CHECK(editor.scene().world_transform_of(entity())->position == math::vec3(1, 2, 7));
        const auto ordinary = editor.ok("play.start", core::json::object({{"fromHere", false}}));
        CHECK_FALSE(ordinary.root().contains("placed"));
        CHECK(editor.scene().world_transform_of(entity())->position == math::vec3(1, 2, 7));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - fromHere leaves the original camera alone after a failed start or a scene replacement") {
        editor_test::headless_editor_options options = {};
        bool broken = false;
        SUBCASE("startup failure") {
            broken = true;
            options.extraProjectJson = std::string(editor_test::HUD_PROJECT_JSON);
        }
        SUBCASE("game replaces the scene") {}
        editor_test::headless_editor editor(options);
        (void) editor.create_entity("Other");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        (void) editor.ok("scene.new", core::json::object({{"name", "First"}, {"path", "scenes/test.scene.json"}}));
        const auto lens = editor.create_entity("Lens");
        (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
        editor.context().camera().set_look_at(math::vec3(1, 2, 9), math::vec3(0.0f));
        const auto camera = [&] { return editor.scene().find_guid(core::uuid::parse(lens).value()); };
        const auto history = editor.context().undo().size();
        const auto reply = editor.send("play.start", core::json::object({{"fromHere", true}}));
        if (broken) {
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::ASSET_NOT_FOUND);
        } else {
            REQUIRE(reply.ok);
            CHECK(editor.scene().local_transform_of(camera())->position == math::vec3(1, 2, 9));
            CONJURE_REQUIRE_OK(editor.context().scene_manager().load_file(
              editor.context().filesystem(), "assets://scenes/other.scene.json", scene::load_mode::REPLACE
            ));
            CHECK(camera().is_null());
            (void) editor.ok("play.stop");
        }
        REQUIRE_FALSE(camera().is_null());
        CHECK(editor.scene().local_transform_of(camera())->position == math::vec3(0.0f));
        CHECK(editor.context().play().is_editing());
        CHECK_FALSE(editor.context().undo().frozen());
        CHECK(editor.context().undo().size() == history);
    }
#endif

    TEST_CASE("play.start - fromHere explains missing targets and observes Safe Mode without starting") {
        editor_test::headless_editor_options options = {};
        SUBCASE("Safe Mode") {
            options.safeMode = true;
        }
        SUBCASE("empty level") {}
        editor_test::headless_editor editor(options);
        const auto reply = editor.send("play.start", core::json::object({{"fromHere", true}}));
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorCode == (options.safeMode ? protocol_error_code::SAFE_MODE :
          protocol_error_code::COMPONENT_NOT_FOUND));
        CHECK_FALSE(reply.errorMessage.empty());
        CHECK(editor.context().play().is_editing());
    }

    TEST_CASE("play_state - names") {
        CHECK(to_string(play_state::EDITING) == "editing");
        CHECK(to_string(play_state::PLAYING) == "playing");
        CHECK(to_string(play_state::PAUSED) == "paused");
    }

    TEST_CASE("play.start - snapshots the scene, freezes undo and runs the engine") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Thing");
        editor.clear_events();
        const core::json::document state = editor.ok("play.start");
        CHECK(state.root()["state"].as_string() == "playing");
        CHECK(editor.context().play().state() == play_state::PLAYING);
        CHECK(editor.context().undo().frozen());
        CHECK(editor.saw_event("play.state"));
        const u64 fixedBefore = editor.context().engine().time().fixedStepIndex;
        editor.pump(3);
        CHECK(editor.context().engine().time().fixedStepIndex > fixedBefore);
        const u64 simulated = editor.context().play().simulation_frame();
        CHECK(simulated >= 3);
        (void) editor.ok("play.stop");
        CHECK_FALSE(editor.context().undo().frozen());
        CHECK(editor.context().play().simulation_frame() == simulated);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("play.start and play.stop - the game UI starts before OnCreate and stops after OnDestroy") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(editor_test::HUD_PROJECT_JSON);
        editor_test::headless_editor editor(options);
        editor_test::add_hud(editor);
        engine::engine_context &engine = editor.context().engine_context();
        REQUIRE(engine.scripting != nullptr);
        REQUIRE(engine.ui != nullptr);
        REQUIRE(engine.scripting->host().backend() == scripting::script_backend::NULL_HOST);
        auto &host = static_cast<scripting::null_script_host &>(engine.scripting->host());
        constexpr std::string_view LOOKER = "Game.HudLooker";
        scripting::script_class_info looker = {};
        looker.fullName = std::string(LOOKER);
        looker.hash = scripting::script_name_hash(LOOKER);
        looker.callbackMask = static_cast<u16>(
          scripting::callback_bit(scripting::script_callback::CREATE) |
          scripting::callback_bit(scripting::script_callback::DESTROY)
        );
        host.add_fake_class(looker);
        CONJURE_REQUIRE_OK(engine.scripting->load_game_assembly({}));
        const std::string guid = editor.create_entity("Looker");
        const ecs::entity entity = editor.scene().find_guid(core::uuid::parse(guid).value());
        REQUIRE(engine.scripting->add_script(entity, looker.hash, {}).is_valid());
        const auto hud_live = [&engine]() {
            return engine.ui->find_registered(ui::GAME_CONTEXT, editor_test::HUD_INSTANCE).is_valid();
        };
        CHECK_FALSE(hud_live());

        // OnCreate and OnDestroy see the game UI's instances (docs/design/19_ui_system.md 17.3).
        int creates = 0;
        int createsWithHud = 0;
        int destroys = 0;
        int destroysWithHud = 0;
        host.set_create_hook([&](const conjure_create_request &, i32) {
            ++creates;
            createsWithHud += hud_live() ? 1 : 0;
        });
        host.set_destroy_hook([&](i32) {
            ++destroys;
            destroysWithHud += hud_live() ? 1 : 0;
        });
        (void) editor.ok("play.start");
        CHECK(creates == 1);
        CHECK(createsWithHud == 1);
        editor.pump(2);
        (void) editor.ok("play.stop");
        CHECK(destroys == 1);
        CHECK(destroysWithHud == 1);
        CHECK_FALSE(hud_live());
        host.set_create_hook({});
        host.set_destroy_hook({});
    }
#endif

    TEST_CASE("play.start - a registry that cannot load leaves the editor editing") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(editor_test::HUD_PROJECT_JSON);
        editor_test::headless_editor editor(options);
        (void) editor.create_entity("Thing");
        const usize undoBefore = editor.context().undo().size();
        // project.json names a registry the project does not hold.
        const protocol_response refused = editor.send("play.start");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::ASSET_NOT_FOUND);
        CHECK(refused.errorMessage.find("game.uiregistry.json") != std::string::npos);
        CHECK(editor.context().play().is_editing());
        CHECK_FALSE(editor.context().undo().frozen());
        CHECK(editor.context().undo().size() == undoBefore);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(editor.context().engine_context().scripting->mode() == scripting::script_mode::EDIT);
#endif
        // Once the files exist, play starts.
        editor_test::add_hud(editor);
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - shutting the editor down while playing leaves play first") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Live");
        (void) editor.ok("play.start");
        editor.pump(2);
        CHECK_FALSE(editor.context().play().is_editing());
        // The fixture's destructor shuts the application down mid-play; nothing may crash or assert.
    }

    TEST_CASE("play.stop - restores 10,000 entities byte for byte and discards play-time edits") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 10000},
            {"components", core::json::object({{"sprite", core::json::document::object()}})},
          })
        );
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        (void) editor.ok("play.start");
        (void) editor.create_entity("transient");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", "Entity_7"}}));
        editor.pump(2);
        CHECK(editor.scene().world().entity_count() == 10000);
        (void) editor.ok("play.stop");
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == 1);
    }

    TEST_CASE("play.stop - the selection is remapped by guid") {
        editor_test::headless_editor editor = {};
        const std::string kept = editor.create_entity("Kept");
        const std::string gone = editor.create_entity("Gone");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({kept, gone})}}));
        (void) editor.ok("play.start");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", gone}}));
        (void) editor.ok("selection.clear");
        editor.clear_events();
        (void) editor.ok("play.stop");
        const core::json::document selection = editor.ok("selection.get");
        REQUIRE(selection.root()["guids"].size() == 2);
        CHECK(editor.saw_event("selection.changed"));
        (void) editor.ok("entity.get", core::json::object({{"entity", gone}}));
    }

    TEST_CASE("regression - F657 play.stop keeps the primary selection of before the play session") {
        editor_test::headless_editor editor = {};
        const std::string firstText = editor.create_entity("First");
        const std::string secondText = editor.create_entity("Second");
        const std::optional<core::uuid> first = core::uuid::parse(firstText);
        const std::optional<core::uuid> second = core::uuid::parse(secondText);
        REQUIRE(first.has_value());
        REQUIRE(second.has_value());
        // Name the lower guid last: the sorted backup alone would hand the primary to the higher one.
        const bool firstIsLower = *first < *second;
        const std::string &lower = firstIsLower ? firstText : secondText;
        const std::string &higher = firstIsLower ? secondText : firstText;
        const core::uuid lowerGuid = firstIsLower ? *first : *second;
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({higher, lower})}}));
        const core::json::document before = editor.ok("selection.get");
        CHECK(core::uuid::parse(before.root()["primary"].as_string()) == lowerGuid);
        (void) editor.ok("play.start");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({higher})}}));
        (void) editor.ok("play.stop");
        const core::json::document after = editor.ok("selection.get");
        CHECK(after.root()["guids"].size() == 2);
        CHECK(core::uuid::parse(after.root()["primary"].as_string()) == lowerGuid);
    }

    TEST_CASE("regression - play.stop selects the scene itself again when it was selected before play") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        selection_set &selection = editor.context().selection();
        play_controller &play = editor.context().play();
        selection.select_scene();
        (void) editor.ok("play.start");
        SUBCASE("nothing else was selected") {}
        SUBCASE("an entity was selected during play") {
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
            REQUIRE_FALSE(selection.scene_selected());
        }
        SUBCASE("a value was pinned, which selects once more after it is applied") {
            persist_request request = {};
            request.entity = editor.scene().find_guid(core::uuid::parse(guid).value());
            request.path = "transform.position";
            CONJURE_REQUIRE_OK(play.pin(request));
        }
        (void) editor.ok("play.stop");
        CHECK(selection.scene_selected());
        CHECK(selection.empty());

        // An entity selected since then is the one the next session gives back.
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        (void) editor.ok("play.start");
        selection.select_scene();
        (void) editor.ok("play.stop");
        CHECK_FALSE(selection.scene_selected());
        CHECK(selection.size() == 1);
    }

    TEST_CASE("play.start and play.stop - a game's time scale ends with its play session") {
        editor_test::headless_editor editor = {};
        engine::application &app = editor.context().engine();
        const f32 configured = app.desc().config.time.timeScale;
        (void) editor.ok("play.start");
        editor.pump(1);
        // What a script's Time.TimeScale does (time_set_scale): the scale of the frames from the next one on.
        CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
        editor.pump(1);
        CHECK(app.time().timeScale == 0.25f);
        (void) editor.ok("play.stop");
        editor.pump(1);
        CHECK(app.time().timeScale == configured);
        CHECK(app.desc().config.time.timeScale == configured);

        // A request still pending when play starts does not reach the session either.
        CONJURE_REQUIRE_OK(app.request_time_scale(0.5f));
        (void) editor.ok("play.start");
        editor.pump(1);
        CHECK(app.time().timeScale == configured);
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("play.start - a time scale a script sets in OnCreate wins over the project's [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        // play.start returns to the project's scale before the scripts' OnCreate runs (inside the start), so the
        // probe's Time.TimeScale = 0.5 in OnCreate is the one the session's frames run at.
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->is_assembly_loaded());
        engine::application &app = editor.context().engine();
        const f32 configured = app.desc().config.time.timeScale;
        REQUIRE(configured != 0.5f);
        const std::string guid = editor.create_entity("probe");
        (void) editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Conjure.TestScripts.TimeScaleProbe"},
            {"fields", core::json::object({{"HalfSpeedOnCreate", true}})},
          })
        );
        (void) editor.ok("play.start");
        editor.pump(2);
        CHECK(app.time().timeScale == 0.5f);
        CHECK(app.desc().config.time.timeScale == configured);
        (void) editor.ok("play.stop");
        editor.pump(1);
        CHECK(app.time().timeScale == configured);
    }
#endif

    TEST_CASE("play controller - simulatedThisFrame is true under PLAYING, STEP_ONCE and play.step only") {
        editor_test::headless_editor editor = {};
        engine::application &app = editor.context().engine();
        editor.pump(1);
        CHECK_FALSE(app.time().simulatedThisFrame);          // editing runs PAUSED
        (void) editor.ok("play.start");
        editor.pump(1);
        CHECK(app.time().simulatedThisFrame);
        (void) editor.ok("play.pause");
        editor.pump(1);
        CHECK_FALSE(app.time().simulatedThisFrame);
        app.set_simulation_mode(engine::simulation_mode::STEP_ONCE);
        editor.pump(1);
        CHECK(app.time().simulatedThisFrame);
        editor.pump(1);
        CHECK_FALSE(app.time().simulatedThisFrame);

        // play.step answers in a frame after its forced one: the log finds the forced frame by its two steps.
        auto *log = static_cast<play_controller_simulation_log *>(
          app.layers().push_layer(std::make_unique<play_controller_simulation_log>())
        );
        editor.pump(1);
        log->frames.clear();
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 2}}));
        editor.pump(1);
        usize forced = 0;
        for (const play_controller_simulated_frame &frame : log->frames) {
            CAPTURE(frame.frameIndex);
            if (frame.fixedSteps == 2) {
                ++forced;
                CHECK(frame.simulated);
            } else {
                CHECK(frame.fixedSteps == 0);
                CHECK_FALSE(frame.simulated);
            }
        }
        CHECK(forced == 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.pause / resume / step - run exactly n fixed updates") {
        editor_test::headless_editor editor = {};
        // Steps before this session: play.step answers with the session's count, not the engine's.
        (void) editor.ok("play.start");
        editor.pump(2);
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        const u64 sessionStart = editor.context().engine().time().fixedStepIndex;
        REQUIRE(sessionStart > 0);
        (void) editor.ok("play.pause");
        CHECK(editor.context().play().state() == play_state::PAUSED);
        editor.pump(3);
        const u64 paused = editor.context().engine().time().fixedStepIndex;
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == paused);
        const core::json::document stepped = editor.ok("play.step", core::json::object({{"fixedSteps", 4}}));
        CHECK(stepped.root()["state"].as_string() == "paused");
        CHECK(editor.context().engine().time().fixedStepIndex == paused + 4);
        CHECK(stepped.root()["fixedStepIndex"].as_u64() == paused + 4 - sessionStart);
        CHECK(editor.context().play().simulation_fixed_steps() == paused + 4 - sessionStart);
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == paused + 4);
        (void) editor.ok("play.resume");
        CHECK(editor.context().play().state() == play_state::PLAYING);
        editor.pump(1);
        CHECK(editor.context().engine().time().fixedStepIndex > paused + 4);
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("regression - #386 pausing holds the game's sound, step and resume go on from there, stop ends it") {
        editor_test::headless_editor editor = {};
        const std::string speaker = add_looping_speaker(editor);
        audio::audio_engine *sound = &sound_of(editor);
        const auto voice = [&editor, &speaker, sound]() -> std::optional<audio::voice_info> {
            const ecs::entity entity = editor.scene().find_guid(core::uuid::parse(speaker).value());
            const audio::audio_source *component = editor.scene().world().get<audio::audio_source>(entity);
            return component != nullptr ? sound->voice(component->handle.voice) : std::nullopt;
        };
        // The scene being edited makes no sound, though its source plays on start.
        editor.pump(5);
        CHECK(sound->active_voice_count() == 0);

        (void) editor.ok("play.start");
        REQUIRE(editor_test::pump_until(editor, [&] {
            return voice().has_value() && voice()->cursorFrames > 0;
        }));
        // A sound a script starts belongs to no entity.
        audio::play_params oneShot = {};
        oneShot.loop = true;
        const audio::audio_source *component = editor.scene().world().get<audio::audio_source>(
          editor.scene().find_guid(core::uuid::parse(speaker).value())
        );
        REQUIRE(component != nullptr);
        CONJURE_REQUIRE_OK(sound->play(component->clip, oneShot));
        editor.pump(2);
        CHECK(sound->active_voice_count() == 2);

        (void) editor.ok("play.pause");
        editor.pump(2);
        CHECK(sound->is_paused());
        const u64 held = voice()->cursorFrames;
        editor.pump(5);
        CHECK(voice()->cursorFrames == held);

        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 3}}));
        CHECK(sound->is_paused());
        editor.pump(2);
        const u64 stepped = voice()->cursorFrames;
        CHECK(stepped > held);
        editor.pump(3);
        CHECK(voice()->cursorFrames == stepped);

        (void) editor.ok("play.resume");
        CHECK_FALSE(sound->is_paused());
        editor.pump(2);
        CHECK(voice()->cursorFrames > stepped);

        // Stop ends both, from play as from a pause, and the next session starts anew.
        for (const bool paused : {false, true}) {
            CAPTURE(paused);
            if (paused) {
                (void) editor.ok("play.pause");
                editor.pump(2);
            }
            (void) editor.ok("play.stop");
            editor.pump(3);
            CHECK(sound->active_voice_count() == 0);
            CHECK_FALSE(sound->is_paused());
            (void) editor.ok("play.start");
            REQUIRE(editor_test::pump_until(editor, [&] {
                return voice().has_value() && voice()->cursorFrames > 0;
            }));
            CHECK(sound->active_voice_count() == 1);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - #386 play.stop that arrives inside a frame leaves the edited scene silent") {
        editor_test::headless_editor editor = {};
        (void) add_looping_speaker(editor);
        audio::audio_engine &sound = sound_of(editor);
        editor_test::loopback_session session(editor);
        const auto play = [&] {
            (void) session.ok("play.start");
            REQUIRE(editor_test::pump_until(editor, [&] {
                return sound.active_voice_count() == 1;
            }));
        };
        play();
        SUBCASE("while the game plays") {
            (void) session.ok("play.stop");
        }
        SUBCASE("in the frame that play.step runs") {
            (void) session.ok("play.pause");
            session.client().send(R"({"id":900,"cmd":"play.step","args":{"fixedSteps":1}})");
            editor.pump(1);
            // The next frame is the forced one: it simulates, and only then reads the request.
            (void) session.ok("play.stop");
        }
        REQUIRE(editor.context().play().is_editing());
        REQUIRE(editor_test::pump_until(editor, [&] {
            return sound.active_voice_count() == 0;
        }));
        for (int frame = 0; frame < 10; ++frame) {
            editor.pump(1);
            CHECK(sound.active_voice_count() == 0);
        }
        // The scene is as it was: its source starts with the next session.
        play();
        (void) session.ok("play.stop");
    }

    TEST_CASE("regression - #414 play.stop works while no device plays, and the next session has the device again") {
        editor_test::headless_editor editor = {};
        (void) add_looping_speaker(editor);
        audio::audio_engine &sound = sound_of(editor);
        audio::null_backend *const device = sound.null_backend_instance();
        REQUIRE(device != nullptr);
        const f32 volume = sound.group(audio::MASTER_GROUP)->gain;
        (void) editor.ok("play.start");
        REQUIRE(editor_test::pump_until(editor, [&] {
            return sound.active_voice_count() == 1;
        }));

        // Every output goes away. The audio engine's time runs ahead of the frames here, so its restarts and its
        // search do not take the case some hundred frames.
        device->fail_next_starts(std::numeric_limits<u32>::max());
        device->simulate_device_loss();
        REQUIRE(editor_test::pump_until(editor, [&] {
            sound.update(1.0f);
            return sound.stats().fellBackToNull;
        }));
        sound.set_master_gain(0.25f);
        editor.pump(2);
        (void) editor.ok("play.stop");
        REQUIRE(editor_test::pump_until(editor, [&] {
            return sound.active_voice_count() == 0 && sound.group(audio::MASTER_GROUP)->gain == volume;
        }));
        CHECK(sound.stats().fellBackToNull);

        // The output returns while the scene is edited: nothing plays by itself.
        CONJURE_REQUIRE_OK(sound.enumerate_devices());   // no search is under way that still reads the device
        device->fail_next_starts(0);
        REQUIRE(editor_test::pump_until(editor, [&] {
            sound.update(1.0f);
            return !sound.stats().fellBackToNull;
        }));
        CHECK(sound.null_backend_instance() == device);
        CHECK(sound.active_voice_count() == 0);
        (void) editor.ok("play.start");
        REQUIRE(editor_test::pump_until(editor, [&] {
            return sound.active_voice_count() == 1;
        }));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.pause - a pause of the mixer that the game holds itself outlasts resume and step") {
        editor_test::headless_editor editor = {};
        (void) add_looping_speaker(editor);
        audio::audio_engine &sound = sound_of(editor);
        (void) editor.ok("play.start");
        editor.pump(2);
        sound.set_paused(true);
        (void) editor.ok("play.pause");
        editor.pump(1);
        CHECK(sound.is_paused());
        (void) editor.ok("play.step");
        CHECK(sound.is_paused());
        editor.pump(3);
        (void) editor.ok("play.resume");
        CHECK(sound.is_paused());
        // The next session starts without it.
        (void) editor.ok("play.stop");
        CHECK_FALSE(sound.is_paused());
        // One the game lets go of does not come back.
        (void) editor.ok("play.start");
        sound.set_paused(true);
        sound.set_paused(false);
        (void) editor.ok("play.pause");
        (void) editor.ok("play.resume");
        CHECK_FALSE(sound.is_paused());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.stop - a game with its volume at 0 fades out before the volume comes back") {
        editor_test::headless_editor editor = {};
        (void) add_looping_speaker(editor);
        audio::audio_engine &sound = sound_of(editor);
        (void) editor.ok("play.start");
        REQUIRE(editor_test::pump_until(editor, [&] {
            return sound.active_voice_count() == 1;
        }));
        const f32 before = sound.group(audio::MASTER_GROUP)->gain;
        REQUIRE(before > 0.0f);
        sound.set_master_gain(0.0f);
        editor.pump(2);
        (void) editor.ok("play.stop");
        REQUIRE(sound.active_voice_count() == 1);
        CHECK(sound.group(audio::MASTER_GROUP)->gain == 0.0f);
        REQUIRE(editor_test::pump_until(editor, [&] {
            return sound.group(audio::MASTER_GROUP)->gain == before;
        }));
        CHECK(sound.active_voice_count() == 0);
        // A new session at once does not take the game's volume for the project's.
        (void) editor.ok("play.start");
        sound.set_master_gain(0.0f);
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        CHECK(sound.group(audio::MASTER_GROUP)->gain == before);
        (void) editor.ok("play.stop");
        editor.pump(3);
        CHECK(sound.group(audio::MASTER_GROUP)->gain == before);
    }

    TEST_CASE("play.stop - puts back the volumes and pauses a session changed, the master's and a group's") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson =
          R"("audio": {"master_gain": 0.8, "groups": [{"name": "Music", "gain": 0.5}, {"name": "Effects"}]})";
        editor_test::headless_editor editor(options);
        audio::audio_engine *sound = editor.context().engine().context().audio;
        REQUIRE(sound != nullptr);
        const audio::group_id music = sound->find_group(core::string_id("Music"));
        REQUIRE(music.is_valid());
        const std::vector<audio::group_info> before(sound->groups().begin(), sound->groups().end());
        for (int session = 0; session < 2; ++session) {
            CAPTURE(session);
            (void) editor.ok("play.start");
            editor.pump(1);
            // As a script's options menu does (audio_set_master_gain, audio_set_group_gain).
            sound->set_master_gain(0.1f);
            sound->set_group_gain(music, 0.0f);
            // As a module's pause menu does.
            sound->set_group_paused(music, true);
            editor.pump(1);
            CHECK(sound->group(audio::MASTER_GROUP)->gain == doctest::Approx(0.1f));
            CHECK(sound->group(music)->paused);
            (void) editor.ok("play.stop");
            editor.pump(1);
            const std::vector<audio::group_info> after(sound->groups().begin(), sound->groups().end());
            CHECK(after == before);
        }
    }
#endif

    TEST_CASE("regression - code sweep F146 play.step honours the time scale and answers after the forced frame") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        editor.pump(1);
        (void) editor.ok("play.pause");
        engine::application &app = editor.context().engine();
        const f64 fixedDelta = static_cast<f64>(app.time().fixedDeltaTime);
        struct step_case {
            f32 timeScale = 1.0f;
            u32 requested = 0;
            u64 ran = 0;
        };
        // The owner's 'scaled' ruling (2026-12-10): at 0 a step runs nothing and still answers; at 0.5 one step owes
        // half a step, which the next one makes whole.
        const std::array<step_case, 6> cases = {{
            {.timeScale = 0.0f, .requested = 3, .ran = 0},
            {.timeScale = 1.0f, .requested = 3, .ran = 3},
            {.timeScale = 2.0f, .requested = 3, .ran = 6},
            {.timeScale = 0.5f, .requested = 4, .ran = 2},
            {.timeScale = 0.5f, .requested = 1, .ran = 0},
            {.timeScale = 0.5f, .requested = 1, .ran = 1},
        }};
        for (usize index = 0; index < cases.size(); ++index) {
            CAPTURE(index);
            const step_case &stepCase = cases[index];
            app.set_time_scale(stepCase.timeScale);
            const u64 stepsBefore = app.time().fixedStepIndex;
            const f64 fixedTimeBefore = app.time().fixedTime;
            const u64 framesBefore = editor.context().play().simulation_frame();
            const core::json::document stepped = editor.ok(
              "play.step",
              core::json::object({{"fixedSteps", stepCase.requested}})
            );
            CHECK(stepped.root()["state"].as_string() == "paused");
            CHECK(app.time().fixedStepIndex == stepsBefore + stepCase.ran);
            CHECK(app.time().fixedTime == doctest::Approx(fixedTimeBefore + static_cast<f64>(stepCase.ran) *
              fixedDelta));
            CHECK(stepped.root()["simulationFrame"].as_u64() == framesBefore + 1);
            CHECK_FALSE(editor.context().play().has_pending_step());
        }

        // The carried fraction belongs to its session: play.stop drops it, also when the next session pauses before
        // any running frame could.
        app.set_time_scale(0.5f);
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        const u64 stepsBefore = app.time().fixedStepIndex;
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        CHECK(app.time().fixedStepIndex == stepsBefore);
        app.set_time_scale(1.0f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.* - illegal transitions are WRONG_PLAY_STATE and a step count outside 1..100000 INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("play.stop") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.pause") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.resume") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.step") == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.start");
        CHECK(editor.fail("play.start") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.resume") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.step") == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.pause");
        CHECK(editor.fail("play.pause") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("play.step", core::json::object({{"fixedSteps", 0}})) == protocol_error_code::INVALID_ARGS);
        CHECK(
          editor.fail("play.step", core::json::object({{"fixedSteps", 100001}})) == protocol_error_code::INVALID_ARGS
        );
        CHECK(editor.fail("history.undo") == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.stop");
        CHECK(editor.context().play().is_editing());
    }

    TEST_CASE("play.state - reports frame counters") {
        editor_test::headless_editor editor = {};
        core::json::document state = editor.ok("play.state");
        CHECK(state.root()["state"].as_string() == "editing");
        CHECK(state.root()["simulationFrame"].as_u64() == 0);
        (void) editor.ok("play.start");
        editor.pump(2);
        state = editor.ok("play.state");
        CHECK(state.root()["state"].as_string() == "playing");
        CHECK(state.root()["simulationFrame"].as_u64() >= 2);
        CHECK(state.root()["frame"].as_u64() == editor.context().frame_index());
        CHECK(state.root().contains("simulationTime"));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - F730 play.* report the clocks of the play session and keep the ended session's") {
        editor_test::headless_editor editor = {};
        const f64 fixedDelta = static_cast<f64>(editor.context().engine().time().fixedDeltaTime);
        // A first session moves the engine's clocks on, so the second one starts from engine values above 0.
        (void) editor.ok("play.start");
        editor.pump(3);
        (void) editor.ok("play.stop");
        REQUIRE(editor.context().engine().time().fixedStepIndex > 0);

        const core::json::document started = editor.ok("play.start");
        CHECK(started.root()["simulationFrame"].as_u64() == 0);
        CHECK(started.root()["fixedStepIndex"].as_u64() == 0);
        CHECK(started.root()["simulationTime"].as_f64() == 0.0);
        editor.pump(4);
        const core::json::document running = editor.ok("play.state");
        const u64 runningSteps = running.root()["fixedStepIndex"].as_u64();
        CHECK(runningSteps > 0);
        const f64 runningTime = running.root()["simulationTime"].as_f64();
        CHECK(runningTime == doctest::Approx(static_cast<f64>(runningSteps) * fixedDelta));

        // Paused frames still run (UPDATE systems flagged RUNS_WHILE_PAUSED), the session's clocks stand still.
        const core::json::document paused = editor.ok("play.pause");
        editor.pump(3);
        const core::json::document stillPaused = editor.ok("play.state");
        CHECK(stillPaused.root()["fixedStepIndex"].as_u64() == paused.root()["fixedStepIndex"].as_u64());
        CHECK(stillPaused.root()["simulationTime"].as_f64() == paused.root()["simulationTime"].as_f64());
        CHECK(stillPaused.root()["simulationFrame"].as_u64() == paused.root()["simulationFrame"].as_u64());

        // play.stop and the play.state event it emits carry the ended session's clocks, which stay while editing.
        editor.clear_events();
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["state"].as_string() == "editing");
        CHECK(stopped.root()["simulationFrame"].as_u64() == paused.root()["simulationFrame"].as_u64());
        CHECK(stopped.root()["simulationFrame"].as_u64() >= 4);
        CHECK(stopped.root()["fixedStepIndex"].as_u64() == paused.root()["fixedStepIndex"].as_u64());
        CHECK(stopped.root()["simulationTime"].as_f64() == paused.root()["simulationTime"].as_f64());
        bool sawStopState = false;
        for (const protocol_event &event : editor.events()) {
            if (event.name != "play.state") {
                continue;
            }
            sawStopState = true;
            CHECK(event.data.root()["simulationFrame"].as_u64() == stopped.root()["simulationFrame"].as_u64());
            CHECK(event.data.root()["fixedStepIndex"].as_u64() == stopped.root()["fixedStepIndex"].as_u64());
        }
        CHECK(sawStopState);
        editor.pump(2);
        const core::json::document editing = editor.ok("play.state");
        CHECK(editing.root()["fixedStepIndex"].as_u64() == stopped.root()["fixedStepIndex"].as_u64());
        CHECK(editing.root()["simulationTime"].as_f64() == stopped.root()["simulationTime"].as_f64());
        CHECK(editor.context().play().simulation_fixed_steps() == stopped.root()["fixedStepIndex"].as_u64());
        CHECK(editor.context().play().simulation_time() == stopped.root()["simulationTime"].as_f64());

        // profiler.frame_stats keeps the engine's clocks under the same names.
        const core::json::document stats = editor.ok("profiler.frame_stats");
        CHECK(stats.root()["fixedStepIndex"].as_u64() == editor.context().engine().time().fixedStepIndex);
        CHECK(stats.root()["fixedStepIndex"].as_u64() > stopped.root()["fixedStepIndex"].as_u64());
    }

    TEST_CASE("play_controller - a second step while one is pending is BUSY") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        protocol_request first = {};
        first.id = make_id(1);
        first.command = "play.step";
        first.args = core::json::object({{"fixedSteps", 1}});
        first.clientId = editor.client_id();
        CHECK_FALSE(editor.context().dispatcher().dispatch(first).has_value());
        CHECK(editor.context().play().has_pending_step());
        CHECK(editor.fail("play.step") == protocol_error_code::BUSY);
        editor.pump(2);
        CHECK_FALSE(editor.context().play().has_pending_step());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - N1 play.stop in the same frame as play.step runs no fixed step while editing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        editor.pump(1);
        (void) editor.ok("play.pause");
        protocol_request step = {};
        step.id = make_id(1);
        step.command = "play.step";
        step.args = core::json::object({{"fixedSteps", 3}});
        step.clientId = editor.client_id();
        CHECK_FALSE(editor.context().dispatcher().dispatch(step).has_value());
        REQUIRE(editor.context().play().has_pending_step());
        (void) editor.ok("play.stop");
        CHECK_FALSE(editor.context().play().has_pending_step());
        const u64 stopped = editor.context().engine().time().fixedStepIndex;
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == stopped);
        CHECK(editor.context().engine().time().fixedStepsThisFrame == 0);
        CHECK(editor.context().play().is_editing());
    }

    TEST_CASE("regression - N2 play.start is refused while a project.open is pending") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
        REQUIRE(editor.application().has_pending_project_open());
        CHECK(editor.fail("play.start") == protocol_error_code::BUSY);
        CHECK(editor.context().play().is_editing());
        CHECK_FALSE(editor.context().undo().frozen());

        editor.pump(1);
        CHECK_FALSE(editor.application().has_pending_project_open());
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Second");
        CHECK(editor.context().play().is_editing());
        CHECK(editor.context().engine().current_simulation_mode() == engine::simulation_mode::PAUSED);
        // Once the engine has restarted, play works on the new project.
        (void) editor.ok("scene.new", core::json::object({{"name", "Played"}}));
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.stop - a file step follows the same client's earlier group and leaves its label open") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets" / "scripts" / "Later.cs";
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Before Play"}}));
        (void) editor.create_entity("Earlier");
        (void) editor.ok("play.start");
        (void) editor.ok("script.write", editor_test::script_write_args("Later.cs", "// kept"));
        (void) editor.ok("play.stop");
        auto &stack = editor.context().undo();
        REQUIRE(stack.size() == 2);
        CHECK(stack.entries().front()->label == "Before Play");
        CHECK(stack.entries().back()->label == play_controller::FILE_EDITS_LABEL);
        CHECK_FALSE(stack.has_open_transaction());
        CHECK(stack.has_transaction(editor.client_id()));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(editor.scene().world().entity_count() == 1);
        (void) editor.ok("editor.end_transaction");
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("regression - code sweep F089 play.stop makes one undo step of the session's file edits, newest first") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "scripts" / "Tuned.cs";
        (void) editor.ok("script.write", editor_test::script_write_args("Tuned.cs", "// v1"));
        REQUIRE(editor.context().undo().size() == 1);
        (void) editor.ok("play.start");
        (void) editor.ok("script.write", editor_test::script_write_args("Tuned.cs", "// v2"));
        (void) editor.ok("script.write", editor_test::script_write_args("Tuned.cs", "// v3"));
        // Paused is still not EDITING: the edit is kept the same way.
        (void) editor.ok("play.pause");
        (void) editor.ok("script.write", editor_test::script_write_args("Tuned.cs", "// v4"));
        CHECK(editor.context().play().kept_file_edits() == 3);
        CHECK(editor.context().undo().size() == 1);

        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["fileChanges"].as_u64() == 3);
        CHECK(editor_test::read_text_file(file) == "// v4");
        REQUIRE(editor.context().undo().size() == 2);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);
        CHECK(editor.context().undo().entries().back()->undo.size() == 3);

        // The inverses run newest first, so one step lands on the content of before the session, not on v2 or v3.
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "// v1");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == "// v4");
        // The entry of before the session is still below it.
        (void) editor.ok("history.undo", core::json::object({{"count", 2}}));
        CHECK_FALSE(std::filesystem::exists(file));
    }

    TEST_CASE("play.stop - answers fileChanges 0 and pushes no undo entry when no file changed") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Thing");
        const core::json::document started = editor.ok("play.start");
        // Only play.stop reports the count: the other play.* results and the play.state event keep their shape.
        CHECK_FALSE(started.root().contains("fileChanges"));
        CHECK_FALSE(editor.ok("play.state").root().contains("fileChanges"));
        const core::json::document stopped = editor.ok("play.stop");
        REQUIRE(stopped.root().contains("fileChanges"));
        CHECK(stopped.root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().back()->label == "Create 'Thing'");
    }

    TEST_CASE("play_controller - keep_file_edit is ignored while editing") {
        editor_test::headless_editor editor = {};
        editor.clear_events();
        command_request replay = {};
        replay.name = "script.write";
        replay.args = editor_test::script_write_args("Never.cs", "// never");
        command_inverse inverse = {};
        inverse.name = "script.delete";
        inverse.args = core::json::object({{"path", "Never.cs"}});
        editor.context().play().keep_file_edit("script.write", replay, inverse);
        CHECK(editor.context().play().kept_file_edits() == 0);
        CHECK(editor.warnings("PLAY_FILE_EDIT").size() == 0);
        // Nothing waits for the next session either.
        (void) editor.ok("play.start");
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("play_controller - keep_file_edit collects in order, warns once and clears the coalesce key") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        editor.clear_events();
        play_controller &play = editor.context().play();
        for (int index = 0; index < 3; ++index) {
            command_request replay = {};
            replay.name = "asset.create_folder";
            replay.args = core::json::object({{"path", std::format("kept_{}", index)}});
            replay.clientId = 7;
            replay.coalesceKey = 99;
            command_inverse inverse = {};
            inverse.name = "asset.delete";
            inverse.args = core::json::object({{"asset", std::format("kept_{}", index)}});
            play.keep_file_edit("asset.create_folder", std::move(replay), std::move(inverse));
        }
        CHECK(play.kept_file_edits() == 3);
        CHECK(editor.warnings("PLAY_FILE_EDIT").size() == 1);
        // Straight through the controller, as the shutdown and project-restart paths stop a session.
        CONJURE_REQUIRE_OK(play.stop());
        CHECK(play.kept_file_edits() == 0);
        REQUIRE(editor.context().undo().size() == 1);
        const undo_entry *entry = editor.context().undo().entries().back();
        CHECK(entry->label == "File changes during play");
        CHECK(entry->clientId == 7);
        CHECK(entry->coalesceKey == 0);
        REQUIRE(entry->redo.size() == 3);
        REQUIRE(entry->undo.size() == 3);
        for (usize index = 0; index < 3; ++index) {
            CAPTURE(index);
            CHECK(entry->redo[index].args.root()["path"].as_string() == std::format("kept_{}", index));
            CHECK(entry->undo[index].args.root()["asset"].as_string() == std::format("kept_{}", index));
            CHECK(entry->redo[index].coalesceKey == 0);
        }
    }

    TEST_CASE("play_controller - every play session collects its own file edits and warns again") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.ok("script.write", editor_test::script_write_args("One.cs", "// one"));
        CHECK(editor.warnings("PLAY_FILE_EDIT").size() == 1);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        REQUIRE(editor.context().undo().size() == 1);

        // A session without file edits adds nothing.
        (void) editor.ok("play.start");
        CHECK(editor.context().play().kept_file_edits() == 0);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == 1);

        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.ok("script.write", editor_test::script_write_args("Two.cs", "// two"));
        CHECK(editor.warnings("PLAY_FILE_EDIT").size() == 1);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        REQUIRE(editor.context().undo().size() == 2);
        CHECK(editor.context().undo().entries().back()->undo.size() == 1);
        // Each session is its own step.
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "scripts" / "Two.cs"));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "scripts" / "One.cs"));
    }

    TEST_CASE("play_controller - history.clear is refused while playing, as undo and redo, keeping stack and edits") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Before play");
        REQUIRE(editor.context().undo().size() == 1);
        (void) editor.ok("play.start");
        (void) editor.ok("script.write", editor_test::script_write_args("Kept.cs", "// kept"));
        const std::filesystem::path script = editor.project_directory() / "assets" / "scripts" / "Kept.cs";
        REQUIRE(std::filesystem::is_regular_file(script));

        // Play freezes the stack (04b 3.16.12): neither it nor what the session kept is touched, playing or paused.
        CHECK(editor.fail("history.clear") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.context().undo().size() == 1);
        CHECK(editor.context().play().kept_file_edits() == 1);
        (void) editor.ok("play.pause");
        CHECK(editor.fail("history.clear") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.context().undo().size() == 1);

        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        REQUIRE(editor.context().undo().size() == 2);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(script));
        // Stopped, it clears again.
        CHECK(editor.ok("history.clear").root()["cleared"].as_u64() == 2);
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("play_controller - a file edit kept at play.stop drops the redo tail like any new edit") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Undone");
        (void) editor.ok("history.undo");
        REQUIRE(editor.context().undo().can_redo());
        (void) editor.ok("play.start");
        (void) editor.ok("script.write", editor_test::script_write_args("AfterUndo.cs", "// new"));
        (void) editor.ok("play.stop");
        CHECK_FALSE(editor.context().undo().can_redo());
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);
    }

    TEST_CASE("play_controller - state_changes counts every transition and no refused one") {
        editor_test::headless_editor editor = {};
        const play_controller &play = editor.context().play();
        const u64 start = play.state_changes();
        (void) editor.ok("play.start");
        CHECK(play.state_changes() == start + 1);
        CHECK(editor.fail("play.start") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(play.state_changes() == start + 1);
        (void) editor.ok("play.pause");
        (void) editor.ok("play.resume");
        CHECK(play.state_changes() == start + 3);
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        // Back in the state it was in two transitions ago, and still told apart from it.
        CHECK(play.state() == play_state::PLAYING);
        CHECK(play.state_changes() == start + 5);
        (void) editor.ok("play.stop");
        CHECK(editor.fail("play.stop") == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(play.state_changes() == start + 6);
    }

    TEST_CASE("play_controller - pins_added counts only pins that add an entry") {
        // editor UX round 2, item 16: the workspace brings the Persist panel forward when this grows, so it moves for
        // a new entry alone, through the controller (as the Inspector pins) or the protocol's play.persist alike.
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string other = editor.create_entity("Other");
        play_controller &play = editor.context().play();
        const u64 start = play.pins_added();
        // Refused while editing: nothing added.
        CHECK(editor.fail("play.persist", core::json::object({{"entity", thing}})) ==
          protocol_error_code::WRONG_PLAY_STATE);
        CHECK(play.pins_added() == start);
        // play.start's clearing of the list does not move it.
        (void) editor.ok("play.start");
        CHECK(play.pins_added() == start);
        // A field pin from the UI (play_controller::pin), then one the protocol makes: one each.
        persist_request request = {};
        request.entity = editor.scene().find_guid(core::uuid::parse(thing).value());
        request.path = "transform.position";
        const core::result<persist_pin_result> field = play.pin(request);
        CONJURE_REQUIRE_OK(field);
        REQUIRE(field.value().added);
        CHECK(play.pins_added() == start + 1);
        (void) editor.ok("play.persist", core::json::object({{"entity", other}}));
        CHECK(play.pins_added() == start + 2);
        // The same pin again, and a field a whole-entity pin covers: no new entry, no count.
        const core::result<persist_pin_result> again = play.pin(request);
        CONJURE_REQUIRE_OK(again);
        CHECK_FALSE(again.value().added);
        (void) editor.ok("play.persist", core::json::object({{"entity", other}, {"path", "transform.position"}}));
        CHECK(play.pins_added() == start + 2);
        CHECK(play.persisted().size() == 2);
        // A wider pin that replaces the narrower one is a new entry.
        (void) editor.ok("play.persist", core::json::object({{"entity", thing}, {"component", "transform"}}));
        CHECK(play.persisted().size() == 2);
        CHECK(play.pins_added() == start + 3);
        // Unpins do not move it, neither does a stop or the next start.
        (void) editor.ok("play.unpersist", core::json::object({{"entity", other}}));
        CHECK(play.pins_added() == start + 3);
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        CHECK(play.pins_added() == start + 3);
        CHECK(play.persisted().empty());
        (void) editor.ok("play.persist", core::json::object({{"entity", other}}));
        CHECK(play.pins_added() == start + 4);
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("play_controller - Play extracts the first clip cell without waiting for another sync") {
        check_sheet_transition(true);
    }

    TEST_CASE("play_controller - Stop extracts the restored still without waiting for another sync") {
        check_sheet_transition(false);
    }

    TEST_CASE("play_controller - sprite animation starts a fresh clock on Play and drops game time on Stop") {
        editor_test::headless_editor editor = {};
        const auto id = editor.create_entity("Fly");
        (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "sprite"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "sprite_animation"}}));
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().spritePlaybacks).entries;
        const auto entity = editor.scene().find_guid(core::uuid::parse(id).value_or(core::uuid{}));
        REQUIRE_FALSE(entity.is_null());
        clocks[entity.to_u64()].cursor = 42.0;
        (void) editor.ok("play.start");
        CHECK(clocks[entity.to_u64()].cursor == 0.0);
        clocks[entity.to_u64()].cursor = 71.0;
        (void) editor.ok("play.stop");
        CHECK(clocks.find(entity.to_u64()) == clocks.end());
    }

    TEST_CASE("regression - anti-aliasing design 2.5 play.stop ends a script's anti-aliasing override and the "
      "project's group renders again") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        renderer::renderer *instance = editor.context().renderer();
        REQUIRE(instance != nullptr);
        editor.pump(1);
        CHECK(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);

        // anti_aliasing(), not render_stats: an offscreen editor may get a real device, whose mask lowers counts.
        const renderer::anti_aliasing_settings scripted = {8, renderer::post_anti_aliasing::FXAA, 0.5f};
        (void) editor.ok("play.start");
        // What the setter of a script's Rendering.AntiAliasing does.
        instance->set_anti_aliasing(scripted);
        editor.pump(1);
        CHECK(instance->anti_aliasing() == scripted);

        // Every session end goes through play_controller::stop: the command while playing or paused, and the stop
        // that discards the pins (editor shutdown, project.open).
        SUBCASE("play.stop while playing") {
            (void) editor.ok("play.stop");
        }
        SUBCASE("play.stop while paused") {
            (void) editor.ok("play.pause");
            (void) editor.ok("play.stop");
        }
        SUBCASE("stop discarding the pins") {
            CONJURE_REQUIRE_OK(editor.context().play().stop(play_stop_mode::DISCARD_PINS));
        }
        CHECK(editor.context().play().is_editing());
        // Straight after the stop: the override is gone and the last frame's project group is in effect.
        CHECK(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);
        editor.pump(1);
        CHECK(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);
    }

    TEST_CASE("regression - anti-aliasing design 2.5 play.stop clears the override without re-applying a layer: the "
      "scene's group renders again, and the next session starts with no override") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        renderer::renderer *instance = editor.context().renderer();
        REQUIRE(instance != nullptr);
        // A scene component that overrides the project's group with a 4x count, which neither the project's 2x nor
        // the script's 8x has, so a stop that set the project's group again would show.
        const core::json::document settings = core::json::object({
          {"overrideAntiAliasing", true},
          {"antiAliasing", core::json::object({{"msaaSampleCount", 4}})},
        });
        (void) editor.ok(
          "entity.create",
          core::json::object({
            {"name", "Antialiased"},
            {"components", core::json::object({{"render_settings", settings}})},
          })
        );
        editor.pump(1);
        REQUIRE(instance->anti_aliasing().msaaSampleCount == 4);

        (void) editor.ok("play.start");
        instance->set_anti_aliasing({8, renderer::post_anti_aliasing::FXAA, 0.5f});
        editor.pump(1);
        CHECK(instance->anti_aliasing().msaaSampleCount == 8);
        (void) editor.ok("play.stop");
        editor.pump(1);
        CHECK(instance->anti_aliasing().msaaSampleCount == 4);
        CHECK(instance->anti_aliasing().post == renderer::post_anti_aliasing::NONE);

        // A second session that sets nothing renders the scene's group from start to stop.
        (void) editor.ok("play.start");
        editor.pump(1);
        CHECK(instance->anti_aliasing().msaaSampleCount == 4);
        (void) editor.ok("play.stop");
        editor.pump(1);
        CHECK(instance->anti_aliasing().msaaSampleCount == 4);
    }

    TEST_CASE("play.stop - leaves anti-aliasing alone when no script overrode it") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        renderer::renderer *instance = editor.context().renderer();
        REQUIRE(instance != nullptr);
        editor.pump(1);
        REQUIRE(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);
        (void) editor.ok("play.start");
        editor.pump(1);
        CHECK(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);
        (void) editor.ok("play.stop");
        CHECK(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);
        editor.pump(1);
        CHECK(instance->anti_aliasing() == PROJECT_ANTI_ALIASING);
    }
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE(
      "regression - #372 Interpolated matches the first picture with steps on Play and Resume [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.is_assembly_loaded());
        play_controller_drawn_body bodies(editor);
        bodies.add("rigid_body", core::json::object({{"motionType", "DYNAMIC"}}));
        bodies.add("box_collider", core::json::object({}));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", "Body"},
          {"className", "Conjure.TestScripts.InterpolatedPoseProbe"},
        }));
        editor.pump(1);
        (void) editor.ok("play.start");
        engine::application &app = editor.context().engine();
        const ecs::entity body = editor.scene().find_path("Body");
        const ecs::world &world = editor.scene().world();
        const std::vector<scripting::script_entry_id> scripts = runtime.scripts_of(body);
        REQUIRE(scripts.size() == 1);
        const auto check = [&](i64 updates, bool blending) {
            CAPTURE(updates);
            const auto fields = runtime.collect_entry_fields(scripts.front());
            CONJURE_REQUIRE_OK(fields);
            const core::json::value sample = fields.value().root();
            CHECK_MESSAGE(sample["Errors"].as_string().empty(), sample["Errors"].as_string());
            CHECK(sample["Updates"].as_i64(-1) == updates);
            CHECK(sample["LateUpdates"].as_i64(-1) == updates);
            const auto &picture = CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(body));
            const auto &simulation = CONJURE_REQUIRE_NOT_NULL(world.get<scene::world_transform>(body));
            const f32 drawn = picture.matrix[3].y;
            if (blending) {
                CHECK(drawn > simulation.matrix[3].y);
            } else {
                CHECK(drawn == doctest::Approx(simulation.matrix[3].y));
            }
            CHECK(sample["UpdateY"].as_f64() == doctest::Approx(drawn));
            CHECK(sample["LateY"].as_f64() == doctest::Approx(drawn));
        };

        // The first pull seeds both endpoints. Two steps in the first frame make the poses distinct,
        // exposing an editor that waits until between OnUpdate and OnLateUpdate to turn blending on.
        app.set_time_scale(2.0f);
        editor.pump(1);
        CHECK(app.time().fixedStepsThisFrame == 2);
        check(1, true);
        (void) editor.ok("play.pause");
        editor.pump(1);
        app.set_time_scale(1.0f);
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        check(2, false);

        // The first frame after Resume has no step. The second must already blend in both callbacks.
        (void) editor.ok("play.resume");
        app.set_time_scale(0.5f);
        editor.pump(1);
        CHECK(app.time().fixedStepsThisFrame == 0);
        check(3, false);
        editor.pump(1);
        CHECK(app.time().fixedStepsThisFrame == 1);
        check(4, true);
        (void) editor.ok("play.stop");
    }
    #endif

    TEST_CASE("regression - #363 an entity with a body is drawn where it is moved to while editing") {
        // On an entity that carries interpolated_transform the scene drew from that component alone, and only a fixed
        // step writes the component. While editing none runs, so the entity, and a child that hangs on it, stayed
        // drawn where the body component had found it. The editor now has the scene leave the component out there.
        editor_test::headless_editor editor = {};
        play_controller_drawn_body bodies(editor);
        SUBCASE("a DYNAMIC rigid_body") {
            bodies.add("rigid_body", core::json::object({{"motionType", "DYNAMIC"}}));
            bodies.add("box_collider", core::json::object({}));
        }
        SUBCASE("a KINEMATIC rigid_body") {
            bodies.add("rigid_body", core::json::object({{"motionType", "KINEMATIC"}}));
            bodies.add("box_collider", core::json::object({}));
        }
        SUBCASE("a character_controller") {
            bodies.add("character_controller", core::json::object({}));
        }
        const scene::transform_system &transforms = editor.context().scene_manager().transforms();
        editor.pump(1);
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_at(1.0f, 2.0f);

        // Moved as the gizmo and the inspector move it.
        bodies.place(6.0f, 2.0f);
        editor.pump(1);
        bodies.check_drawn_at(6.0f, 2.0f);
        bodies.place(6.0f, 5.0f);
        editor.pump(2);
        bodies.check_drawn_at(6.0f, 5.0f);

        // Through a play session, whose steps write the component, and back to editing.
        (void) editor.ok("play.start");
        editor.pump(3);
        (void) editor.ok("play.stop");
        editor.pump(1);
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_at(6.0f, 5.0f);
        bodies.place(9.0f, 5.0f);
        editor.pump(1);
        bodies.check_drawn_at(9.0f, 5.0f);
    }

    TEST_CASE("regression - #363 an entity with a body is drawn where it is before a session's first step and while "
              "play is paused") {
        // A play session's steps write interpolated_transform, so there the scene draws from it: but not before the
        // session's first step, when it still holds what the editor left in it, and not while play is paused, when no
        // step runs and an entity that is moved would stay drawn where the last one left it.
        editor_test::headless_editor editor = {};
        play_controller_drawn_body bodies(editor);
        SUBCASE("a DYNAMIC rigid_body") {
            bodies.add("rigid_body", core::json::object({{"motionType", "DYNAMIC"}}));
            bodies.add("box_collider", core::json::object({}));
        }
        SUBCASE("a KINEMATIC rigid_body") {
            bodies.add("rigid_body", core::json::object({{"motionType", "KINEMATIC"}}));
            bodies.add("box_collider", core::json::object({}));
        }
        SUBCASE("a character_controller") {
            bodies.add("character_controller", core::json::object({}));
        }
        const scene::transform_system &transforms = editor.context().scene_manager().transforms();
        engine::application &app = editor.context().engine();
        editor.pump(1);
        bodies.place(6.0f, 2.0f);
        editor.pump(1);

        // Frames of the session with no step of it yet: time stands still, as it does for the frames a fast display
        // shows before the first step is due.
        const u64 stepsBefore = app.time().fixedStepIndex;
        (void) editor.ok("play.start");
        app.set_time_scale(0.0f);
        editor.pump(2);
        REQUIRE(app.time().fixedStepIndex == stepsBefore);
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_at(6.0f, 2.0f);

        // Once its steps run, the scene draws from what they write.
        app.set_time_scale(1.0f);
        editor.pump(3);
        REQUIRE(app.time().fixedStepIndex > stepsBefore);
        CHECK(transforms.interpolation_enabled());

        // Paused: drawn where the last step left it, and where it is moved to.
        (void) editor.ok("play.pause");
        editor.pump(1);
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_where_they_are();
        bodies.place(3.0f, 4.0f);
        editor.pump(1);
        bodies.check_drawn_at(3.0f, 4.0f);

        // Resumed, in the frames before the next step is due: still drawn where it was moved to, not back where
        // the last step had left it. A display faster than the fixed rate shows such frames after every resume.
        const u64 stepsAtResume = app.time().fixedStepIndex;
        app.set_time_scale(0.0f);
        (void) editor.ok("play.resume");
        editor.pump(2);
        REQUIRE(app.time().fixedStepIndex == stepsAtResume);
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_at(3.0f, 4.0f);
        app.set_time_scale(1.0f);
        editor.pump(3);
        REQUIRE(app.time().fixedStepIndex > stepsAtResume);
        CHECK(transforms.interpolation_enabled());
        (void) editor.ok("play.pause");
        editor.pump(1);
        CHECK_FALSE(transforms.interpolation_enabled());

        // A single step shows the step that ran.
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_where_they_are();

        (void) editor.ok("play.resume");
        editor.pump(2);
        CHECK(transforms.interpolation_enabled());
        (void) editor.ok("play.stop");
        editor.pump(1);
        CHECK_FALSE(transforms.interpolation_enabled());
        bodies.check_drawn_at(6.0f, 2.0f);
    }
#endif
}
