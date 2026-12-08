#include "conjure/testing/doctest.h"

#include "conjure/testing/stress_sample.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view SAMPLE_PROJECT =
      R"({"schema_version": 1, "name": "stress_fixture", "assets_root": "assets"})";

    constexpr std::string_view MESH_UUID = "0b7e2f4c-9a51-4d36-8c2e-5f1a6b3d7e90";

    // A command file of five requests that builds two entities and saves the scene.
    constexpr std::string_view BUILDING_COMMANDS = R"([
  {"id": "hello", "cmd": "session.hello", "args": {"clientName": "stress-sample-self-test"}},
  {"id": "scene", "cmd": "scene.new", "args": {"name": "fixture", "path": "scenes/fixture"}},
  {"id": "a", "cmd": "entity.create", "args": {"name": "A"}},
  {"id": "b", "cmd": "entity.create", "args": {"name": "B"}},
  {"id": "save", "cmd": "scene.save", "args": {}}
])";

    // A command file whose second request names no command the editor has; the third never runs.
    constexpr std::string_view FAILING_COMMANDS = R"([
  {"id": "scene", "cmd": "scene.new", "args": {"name": "fixture", "path": "scenes/fixture"}},
  {"id": "bad", "cmd": "stress.no_such_command", "args": {}},
  {"id": "a", "cmd": "entity.create", "args": {"name": "A"}}
])";

    [[nodiscard]] std::string read_text(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] bool path_exists(const std::filesystem::path &path) {
        std::error_code ignored = {};
        return std::filesystem::exists(path, ignored);
    }

    [[nodiscard]] std::string mesh_meta(std::string_view subAsset) {
        return std::string(R"({"schema": 1, "uuid": "8b6132d2-d3d9-45c4-b042-e2b75b722bca", "importer": "x", )")
          + R"("importerVersion": 1, "settings": {}, "subAssets": {")" + std::string(subAsset) + R"(": ")"
          + std::string(MESH_UUID) + R"("}})";
    }

    /// <summary>
    /// A sample at &lt;scratch&gt;/sample with project.json, the cube's sidecar and 'commands' as its command file.
    /// </summary>
    void write_sample(const temp_directory &scratch, std::string_view commands) {
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.json", SAMPLE_PROJECT));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/assets/meshes/cube.gltf.meta", mesh_meta("mesh/0")));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/commands/build_stress_test.json", commands));
    }
}

TEST_SUITE("testing/stress_sample") {

    TEST_CASE("stress_sample - headless_editor_options: headless, no server, trusted, quiet, a scratch user folder") {
        const std::filesystem::path project = "scratch/project";
        const std::filesystem::path userConfig = "scratch/user_config";
        const editor::editor_options options = headless_editor_options(project, userConfig);
        CHECK(options.headless);
        REQUIRE(options.aiPort.has_value());
        CHECK(options.aiPort.value() == 0);
        CHECK_FALSE(options.wants_tcp_server());
        CHECK(options.projectPath == project);
        CHECK(options.userConfigDirectory == userConfig);
        CHECK(options.trustProject);
        CHECK(options.trustStoreFile.empty());
        CHECK(options.timeoutSeconds == HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS);
        CHECK(options.engineArguments == std::vector<std::string>{"--log-level", "warn"});
        CHECK_FALSE(editor::editor_application::records_recent_projects(options));
        CHECK_FALSE(options.dotnetHost);
        CHECK_FALSE(options.keepGoing);
    }

    TEST_CASE("stress_sample - the mesh id is the uuid the sidecar records for mesh/0") {
        const temp_directory scratch("stress_sample_mesh_id");
        write_sample(scratch, "[]");
        const core::result<assets::asset_id> id = stress_sample_mesh_id(scratch.file("sample"));
        CONJURE_REQUIRE_OK(id);
        const std::optional<core::uuid> expected = core::uuid::parse(MESH_UUID);
        REQUIRE(expected.has_value());
        CHECK(id.value() == expected.value());
    }

    TEST_CASE("stress_sample - the committed sample's mesh id is the uuid its command file gives the mesh renderers") {
        const std::filesystem::path sample = CONJURE_SUPPORT_ENGINE_TEST_STRESS_SAMPLE_DIR;
        const core::result<assets::asset_id> id = stress_sample_mesh_id(sample);
        CONJURE_REQUIRE_OK(id);
        const std::string commands = read_text(sample / STRESS_SAMPLE_COMMAND_FILE);
        CHECK(commands.find("\"mesh\": \"" + id.value().to_string() + "\"") != std::string::npos);
    }

    TEST_CASE("stress_sample - the mesh id fails for a missing sidecar, one it cannot parse and one without mesh/0") {
        const temp_directory scratch("stress_sample_mesh_id_errors");

        SUBCASE("missing") {
            CONJURE_REQUIRE_OK(scratch.write_text("sample/project.json", SAMPLE_PROJECT));
            CHECK_FALSE(stress_sample_mesh_id(scratch.file("sample")).has_value());
        }
        SUBCASE("malformed") {
            CONJURE_REQUIRE_OK(scratch.write_text("sample/assets/meshes/cube.gltf.meta", "{ not json"));
            CHECK_FALSE(stress_sample_mesh_id(scratch.file("sample")).has_value());
        }
        SUBCASE("no mesh/0") {
            CONJURE_REQUIRE_OK(scratch.write_text("sample/assets/meshes/cube.gltf.meta", mesh_meta("mesh/1")));
            const core::result<assets::asset_id> id = stress_sample_mesh_id(scratch.file("sample"));
            CONJURE_CHECK_ERROR(id, core::error_code::NOT_FOUND);
            REQUIRE_FALSE(id.has_value());
            const std::string message = id.get_error().to_string();
            CHECK(message.find(STRESS_SAMPLE_MESH_META_FILE) != std::string::npos);
            CHECK(message.find(STRESS_SAMPLE_MESH_SUB_ASSET) != std::string::npos);
        }
    }

    TEST_CASE("stress_sample - the stage leaves out the generated scenes as well as what every stage leaves out") {
        const temp_directory scratch("stress_sample_stage");
        write_sample(scratch, "[]");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/assets/scenes/stress_test.scene.json", "{}"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/assets/scenes_kept/kept.json", "{}"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/.conjure/state.json", "{}"));

        const core::result<std::filesystem::path> staged =
          stage_stress_sample(scratch.file("sample"), scratch.file("staged"));
        CONJURE_REQUIRE_OK(staged);
        CHECK(read_text(staged.value() / "project.json") == SAMPLE_PROJECT);
        CHECK(path_exists(staged.value() / STRESS_SAMPLE_MESH_META_FILE));
        CHECK(path_exists(staged.value() / "assets/scenes_kept/kept.json"));
        CHECK_FALSE(path_exists(staged.value() / STRESS_SAMPLE_GENERATED_SCENES));
        CHECK_FALSE(path_exists(staged.value() / "commands"));
        CHECK_FALSE(path_exists(staged.value() / ".conjure"));
    }

    TEST_CASE("stress_sample - the replay runs every request, counts the scene's entities and saves the scene") {
        const log_capture logs = {};
        const temp_directory scratch("stress_sample_replay");
        write_sample(scratch, BUILDING_COMMANDS);
        const core::result<std::filesystem::path> staged =
          stage_stress_sample(scratch.file("sample"), scratch.file("project"));
        CONJURE_REQUIRE_OK(staged);

        const core::result<stress_sample_replay> replay =
          replay_stress_sample(scratch.file("sample"), staged.value(), scratch.file("user_config"));
        CONJURE_REQUIRE_OK(replay);
        const stress_sample_replay &result = replay.value();
        CHECK_MESSAGE(result.summary.failed == 0, result.output);
        CHECK(result.requestCount == 5);
        CHECK(result.summary.executed == 5);
        CHECK(result.summary.succeeded == 5);
        CHECK(result.summary.exitCode == 0);
        CHECK(result.summary.firstFailedIndex == -1);
        CHECK(result.entityCount == 2);
        CHECK(result.output.find("\"id\":\"save\"") != std::string::npos);
        CHECK(path_exists(staged.value() / "assets/scenes/fixture.scene.json"));
    }

    TEST_CASE("stress_sample - the replay stops at a failed request and reports it in the summary, not as an error") {
        const log_capture logs = {};
        const temp_directory scratch("stress_sample_replay_failure");
        write_sample(scratch, FAILING_COMMANDS);
        const core::result<std::filesystem::path> staged =
          stage_stress_sample(scratch.file("sample"), scratch.file("project"));
        CONJURE_REQUIRE_OK(staged);

        const core::result<stress_sample_replay> replay =
          replay_stress_sample(scratch.file("sample"), staged.value(), scratch.file("user_config"));
        CONJURE_REQUIRE_OK(replay);
        const stress_sample_replay &result = replay.value();
        CHECK(result.requestCount == 3);
        CHECK(result.summary.executed == 2);
        CHECK(result.summary.failed == 1);
        CHECK(result.summary.firstFailedIndex == 1);
        CHECK(result.summary.exitCode != 0);
        CHECK(result.entityCount == 0);
        CHECK(result.output.find("\"id\":\"bad\"") != std::string::npos);
    }

    TEST_CASE("stress_sample - the replay fails for a command file it cannot read and an editor that does not start") {
        log_capture logs = {};
        logs.allow_errors();
        const temp_directory scratch("stress_sample_replay_errors");

        SUBCASE("no command file") {
            CONJURE_REQUIRE_OK(scratch.write_text("sample/project.json", SAMPLE_PROJECT));
            CONJURE_REQUIRE_OK(scratch.write_text("project/project.json", SAMPLE_PROJECT));
            const core::result<stress_sample_replay> replay =
              replay_stress_sample(scratch.file("sample"), scratch.file("project"), scratch.file("user_config"));
            CONJURE_CHECK_ERROR(replay, editor::protocol_error_code::INVALID_ARGS);
        }
        SUBCASE("no project") {
            write_sample(scratch, BUILDING_COMMANDS);
            const core::result<stress_sample_replay> replay =
              replay_stress_sample(scratch.file("sample"), scratch.file("missing"), scratch.file("user_config"));
            CHECK_FALSE(replay.has_value());
        }
    }
}
