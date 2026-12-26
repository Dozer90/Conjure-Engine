#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/sample_project.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/protocol/protocol_message.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// docs/design/08_testing.md 6.1 and 7.2 (D9): samples/feature_test/commands/build_feature_test.json is the source of
// the sample's scenes and prefabs. The case replays it through a headless editor over a staged copy of the sample that
// leaves out every file the replay writes (generated.json's 'compare' list) and keeps the two scene .meta files
// ('pinned'), then requires each written file to equal the committed one byte for byte and the two scene ids to be the
// pinned ones, and finds no other scene or prefab file (or .meta of one) in the replayed project's assets folder, so a
// file the replay writes cannot escape both lists. The two lists may not share an entry. A difference in a 'compare'
// file is written below test_output/conjure_downloaded_tests/feature_test_replay/ for review; a 'pinned' file that
// differs means an id changed (an engine finding) and is never copied back. Last, the committed and the replayed
// feature_test scene are each loaded into a fresh headless_engine and their world hashes compared: the editor's live
// world reuses entity slots, so only fresh loads are comparable (conjure/ecs/world_hash.h). The editor runs the null
// script host (no Game.dll is staged), so script classes keep the name the command gave; the sample plugin is staged so
// integration.plugin_counter resolves. The executable links conjure_shared (tests/downloaded/CMakeLists.txt): no leak
// gate, and the headless_engine memory check is off.

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view FEATURE_TEST_SCENE_ASSET = "assets://scenes/feature_test.scene.json";
    constexpr std::string_view SUB_SCENE_ASSET = "assets://scenes/sub_scene.scene.json";
    constexpr std::string_view FEATURE_TEST_META = "assets/scenes/feature_test.scene.json.meta";
    constexpr std::string_view SUB_SCENE_META = "assets/scenes/sub_scene.scene.json.meta";

    /// <summary>
    /// Frames each fresh engine steps after loading the scene before its world is hashed: the same in both.
    /// </summary>
    constexpr u32 HASH_FRAMES = 1;

    /// <summary>
    /// The file lists of samples/feature_test/commands/generated.json.
    /// </summary>
    struct generated_files {
        std::vector<std::string> compare = {};
        std::vector<std::string> pinned = {};
    };

    [[nodiscard]] std::filesystem::path sample_directory() {
        return std::filesystem::path(CONJURE_DOWNLOADED_FEATURE_TEST_DIR);
    }

    /// <summary>
    /// The bytes of a file; nullopt when it cannot be read.
    /// </summary>
    [[nodiscard]] std::optional<std::string> read_bytes(const std::filesystem::path &path) {
        std::ifstream input(path, std::ios::binary);
        if (!input.is_open()) {
            return std::nullopt;
        }
        std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        if (input.bad()) {
            return std::nullopt;
        }
        return bytes;
    }

    /// <summary>
    /// Writes 'bytes' to 'path' for review, creating its folder. Empty when it worked, else what failed.
    /// </summary>
    [[nodiscard]] std::string write_review_file(const std::filesystem::path &path, const std::string &bytes) {
        std::error_code folderError = {};
        std::filesystem::create_directories(path.parent_path(), folderError);
        if (folderError) {
            return "cannot create its folder: " + folderError.message();
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << bytes;
        out.close();
        if (!out.good()) {
            return "the write failed";
        }
        return {};
    }

    /// <summary>
    /// The strings of the array 'key' of generated.json.
    /// </summary>
    [[nodiscard]] std::vector<std::string> string_list(const core::json::document &document, std::string_view key) {
        std::vector<std::string> values = {};
        const core::json::value list = document.root()[key];
        REQUIRE_MESSAGE(list.is_array(), "generated.json: '", key, "' is not an array");
        for (const core::json::value entry : list) {
            REQUIRE_MESSAGE(entry.is_string(), "generated.json: '", key, "' holds a value that is not a string");
            values.emplace_back(entry.as_string());
        }
        return values;
    }

    [[nodiscard]] generated_files read_generated_files() {
        const std::filesystem::path path = sample_directory() / "commands" / "generated.json";
        const core::result<core::json::document> document = core::json::document::parse_file(path);
        REQUIRE_MESSAGE(document.has_value(), describe_error(document));
        REQUIRE(document.value().root()["schema"].as_u64() == 1);
        generated_files files = {};
        files.compare = string_list(document.value(), "compare");
        files.pinned = string_list(document.value(), "pinned");
        REQUIRE_FALSE(files.compare.empty());
        REQUIRE(files.pinned.size() == 2);
        for (const std::string &relative : files.pinned) {
            REQUIRE_MESSAGE(
              std::find(files.compare.begin(), files.compare.end(), relative) == files.compare.end(),
              "generated.json lists ", relative, " in both 'compare' and 'pinned'"
            );
        }
        return files;
    }

    /// <summary>
    /// Whether 'name' is a scene or a prefab file, or the .meta file of one: the files the replay may write.
    /// </summary>
    [[nodiscard]] bool is_scene_or_prefab_file(const std::string &name) {
        for (const std::string_view suffix : {".scene.json", ".prefab.json", ".scene.json.meta", ".prefab.json.meta"}) {
            if (name.ends_with(suffix)) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The scene and prefab files (and their .meta files) below the assets folder of 'project' that generated.json
    /// lists in neither 'compare' nor 'pinned', as paths relative to 'project' with '/' separators. A walk that
    /// cannot read a folder fails the case.
    /// </summary>
    [[nodiscard]] std::vector<std::string> unlisted_scene_files(
      const std::filesystem::path &project,
      const generated_files &files
    ) {
        std::vector<std::string> unlisted = {};
        std::error_code error = {};
        std::filesystem::recursive_directory_iterator iterator(project / "assets", error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && iterator != end) {
            const std::filesystem::directory_entry &entry = *iterator;
            std::error_code ignored = {};
            const std::string relative = entry.path().lexically_relative(project).generic_string();
            const bool listed = std::find(files.compare.begin(), files.compare.end(), relative) != files.compare.end()
                             || std::find(files.pinned.begin(), files.pinned.end(), relative) != files.pinned.end();
            if (entry.is_regular_file(ignored) && is_scene_or_prefab_file(relative) && !listed) {
                unlisted.push_back(relative);
            }
            iterator.increment(error);
        }
        REQUIRE_MESSAGE(!error, "cannot walk ", (project / "assets").generic_string(), ": ", error.message());
        return unlisted;
    }

    /// <summary>
    /// The uuid a committed .meta file names.
    /// </summary>
    [[nodiscard]] core::uuid meta_uuid(const std::filesystem::path &metaFile) {
        const core::result<core::json::document> document = core::json::document::parse_file(metaFile);
        REQUIRE_MESSAGE(document.has_value(), describe_error(document));
        const std::optional<core::uuid> id = core::uuid::parse(document.value().root()["uuid"].as_string(""));
        REQUIRE_MESSAGE(id.has_value(), metaFile.generic_string(), " names no uuid");
        return id.value();
    }

    /// <summary>
    /// Stages the sample into 'destination' with the downloaded assets and the sample plugin, leaving out 'excluded'.
    /// </summary>
    [[nodiscard]] std::filesystem::path stage(
      const std::filesystem::path &destination,
      const std::vector<std::string> &excluded
    ) {
        const std::vector<std::string_view> excludes(excluded.begin(), excluded.end());
        sample_stage_options options = {};
        options.sampleDirectory = sample_directory();
        options.destination = destination;
        options.withDownloaded = true;
        options.excludeRelative = excludes;
        options.pluginDirectory = std::filesystem::path(CONJURE_DOWNLOADED_PLUGIN_DIR);
        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        REQUIRE_MESSAGE(staged.has_value(), describe_error(staged));
        return staged.value();
    }

    /// <summary>
    /// What the replay left: the asset ids the editor's database gave the two scenes.
    /// </summary>
    struct replay_ids {
        std::optional<assets::asset_id> featureTest = std::nullopt;
        std::optional<assets::asset_id> subScene = std::nullopt;
    };

    /// <summary>
    /// Replays build_feature_test.json through a headless editor over 'project' (trusted for this run, a scratch
    /// user configuration folder, no protocol server, the null script host and a dotnet that does not exist) and
    /// requires every request to succeed. The editor is shut down again before this returns.
    /// </summary>
    [[nodiscard]] replay_ids replay(const std::filesystem::path &project, const std::filesystem::path &userConfig) {
        const core::result<std::vector<editor::protocol_request>> requests = editor::headless_runner::load_command_file(
          sample_directory() / "commands" / "build_feature_test.json"
        );
        REQUIRE_MESSAGE(requests.has_value(), describe_error(requests));

        editor::editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--log-level", "warn"};
        options.userConfigDirectory = userConfig;
        options.projectPath = project;
        options.trustProject = true;
        editor::editor_application application = {};
        const core::result<void> initialised = application.initialise(options, {});
        REQUIRE_MESSAGE(initialised.has_value(), describe_error(initialised));
        application.context().set_dotnet_executable("conjure-feature-test-replay-no-dotnet-here");

        editor::headless_runner runner = {};
        std::ostringstream output = {};
        const editor::exec_summary summary = runner.run_requests(application, requests.value(), output, false);
        const u32 count = static_cast<u32>(requests.value().size());
        CHECK_MESSAGE(summary.failed == 0, output.str());
        CHECK_MESSAGE(summary.executed == count, output.str());
        CHECK_MESSAGE(summary.succeeded == count, output.str());
        CHECK_MESSAGE(summary.exitCode == 0, output.str());

        replay_ids ids = {};
        const assets::asset_database *database = application.context().asset_database();
        CHECK(database != nullptr);
        if (database != nullptr) {
            ids.featureTest = database->find_by_path(FEATURE_TEST_SCENE_ASSET);
            ids.subScene = database->find_by_path(SUB_SCENE_ASSET);
        }
        application.shutdown();
        return ids;
    }

    /// <summary>
    /// The world hash of the staged project 'project' after loading its feature_test scene into a fresh engine
    /// (scripting off) and stepping HASH_FRAMES frames.
    /// </summary>
    [[nodiscard]] u64 fresh_world_hash(const std::filesystem::path &project) {
        headless_engine_options options = {};
        options.enableScripting = false;
        options.checkMemory = false;    // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.jobThreadCount = 0;
        options.projectDirectory = &project;
        headless_engine engine(options);
        const core::result<scene::scene_id> loaded = engine.load_scene(FEATURE_TEST_SCENE_ASSET);
        REQUIRE_MESSAGE(loaded.has_value(), describe_error(loaded));
        engine.step_frames(HASH_FRAMES);
        return engine.world_hash();
    }
}

TEST_SUITE("downloaded/feature_test_replay") {

    TEST_CASE("feature_test_replay - the Hinge request uses its feature_test name UUID [downloaded]") {
        CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS);
        const auto document = core::json::document::parse_file(sample_directory() / "commands/build_feature_test.json");
        REQUIRE(document.has_value());
        usize matches = 0;
        for (const core::json::value request : document.value().root()) {
            if (request["id"].as_string() == "create-Hinge") {
                ++matches;
                CHECK(request["cmd"].as_string() == "entity.create");
                CHECK(request["args"]["name"].as_string() == "Hinge");
                CHECK(request["args"]["guid"].as_string() == "fd0d780f-7a91-572d-8bcd-3beaa2e3bc92");
            }
        }
        CHECK(matches == 1);
    }

    TEST_CASE(
      "feature_test_replay - build_feature_test.json replays into the committed scenes and prefabs [downloaded]"
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS);

        const generated_files files = read_generated_files();
        const temp_directory scratch("feature_test_replay");
        const std::filesystem::path project = stage(scratch.file("replay"), files.compare);
        const replay_ids ids = replay(project, scratch.file("user_config"));

        // Every written file equals the committed one, byte for byte.
        const std::filesystem::path review = environment().outputRoot / "feature_test_replay";
        for (const std::string &relative : files.compare) {
            CAPTURE(relative);
            const std::optional<std::string> committed = read_bytes(sample_directory() / relative);
            const std::optional<std::string> replayed = read_bytes(project / relative);
            REQUIRE_MESSAGE(replayed.has_value(), "the replay did not write ", relative);
            if (committed == replayed) {
                continue;
            }
            const std::filesystem::path written = review / relative;
            const std::string problem = write_review_file(written, replayed.value());
            if (!problem.empty()) {
                FAIL_CHECK(
                  relative, " differs from the replay, and the replayed file could not be written to ",
                  written.generic_string(), ": ", problem
                );
                continue;
            }
            FAIL_CHECK(
              relative, " differs from the replay (written to ", written.generic_string(),
              "): review, then copy over samples/feature_test/", relative
            );
        }
        for (const std::string &relative : files.pinned) {
            CAPTURE(relative);
            const std::optional<std::string> committed = read_bytes(sample_directory() / relative);
            REQUIRE_MESSAGE(committed.has_value(), "the pinned input samples/feature_test/", relative, " is missing");
            CHECK_MESSAGE(
              committed == read_bytes(project / relative),
              "the replay changed the pinned input ", relative,
              ": the scene's id changed, an engine finding; never copy it from a replay"
            );
        }

        // The replayed project holds no scene or prefab that generated.json leaves out: a file the replay wrote there
        // would be neither compared nor committed, and the world-hash step below cannot see it (both staged projects
        // lack it).
        for (const std::string &relative : unlisted_scene_files(project, files)) {
            FAIL_CHECK(
              relative, " is in the replayed project, but samples/feature_test/commands/generated.json lists it in "
              "neither 'compare' nor 'pinned'"
            );
        }

        // The scenes kept the pinned ids.
        CHECK(ids.featureTest == std::optional<assets::asset_id>(meta_uuid(sample_directory() / FEATURE_TEST_META)));
        CHECK(ids.subScene == std::optional<assets::asset_id>(meta_uuid(sample_directory() / SUB_SCENE_META)));

        // The committed and the replayed scene load into the same world. Each engine gets its own staged copy:
        // opening a project writes into it.
        const std::filesystem::path committedProject = stage(scratch.file("committed"), {});
        const std::filesystem::path replayedProject = stage(scratch.file("replayed"), files.compare);
        for (const std::string &relative : files.compare) {
            CAPTURE(relative);
            std::error_code folderError = {};
            std::filesystem::create_directories((replayedProject / relative).parent_path(), folderError);
            REQUIRE_MESSAGE(!folderError, folderError.message());
            std::error_code copyError = {};
            std::filesystem::copy_file(
              project / relative,
              replayedProject / relative,
              std::filesystem::copy_options::overwrite_existing,
              copyError
            );
            REQUIRE_MESSAGE(!copyError, copyError.message());
        }
        const u64 committedHash = fresh_world_hash(committedProject);
        const u64 replayedHash = fresh_world_hash(replayedProject);
        CHECK(committedHash == replayedHash);
    }
}
