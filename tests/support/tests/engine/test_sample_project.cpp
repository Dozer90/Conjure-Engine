#include "conjure/testing/doctest.h"

#include "conjure/testing/sample_project.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/project.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view FAKE_PROJECT =
      R"({"schema_version": 1, "name": "fake_sample", "assets_root": "content"})";

    constexpr std::string_view FAKE_DOWNLOADED_LIST = R"({
  "schema": 1,
  "assets": [
    {"source": "models/Fake.glb", "destination": "downloaded/Fake.glb", "meta": "downloaded_meta/Fake.glb.meta"},
    {"source": "hdri/sky.hdr", "destination": "downloaded/sky.hdr", "meta": "downloaded_meta/sky.hdr.meta"}
  ]
})";

    [[nodiscard]] std::string read_text(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] bool path_exists(const std::filesystem::path &path) {
        std::error_code ignored = {};
        return std::filesystem::exists(path, ignored);
    }

    /// <summary>
    /// A sample at &lt;scratch&gt;/sample with project.json, the downloaded list, both metas and one asset; its
    /// downloaded files at &lt;scratch&gt;/downloaded, which the cases pass to the detail:: overloads in place of
    /// environment().downloadedAssetRoot, so they stage against fake downloads whatever tests/.downloaded holds.
    /// </summary>
    void write_downloaded_fixture(const temp_directory &scratch) {
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/downloaded_assets.json", FAKE_DOWNLOADED_LIST));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/downloaded_meta/Fake.glb.meta", "fake glb meta"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/downloaded_meta/sky.hdr.meta", "sky meta"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/models/primitives.gltf", "gltf"));
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/models/Fake.glb", "glb bytes"));
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/hdri/sky.hdr", "hdr bytes"));
    }

    [[nodiscard]] sample_stage_options options_for(const temp_directory &scratch) {
        sample_stage_options options = {};
        options.sampleDirectory = scratch.file("sample");
        options.destination = scratch.file("staged");
        return options;
    }
}

TEST_SUITE("testing/sample_project") {

    TEST_CASE("sample_project - the copy leaves out .conjure, bin, obj, the top-level commands and the excludes") {
        temp_directory scratch("sample_project_copy");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/notes.txt", "notes"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/bin", "a file named bin is no build folder"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/models/primitives.gltf", "gltf"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/scenes/main.scene.json", "{}"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/scenes_extra/kept.json", "{}"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/tools/bin/tool.dat", "nested bin"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/commands/kept.json", "[]"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/Game.csproj", "<Project />"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/scripts/obj/project.assets.json", "{}"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/scripts/bin/Debug/Game.dll", "dll"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/scripts/Mover.cs", "class Mover { }"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/.conjure/scripts/bin/Debug/Game.dll", "dll"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/.conjure/ai_port", "47820"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/.conjure/cache.bin", "cache"));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/commands/build.json", "[]"));

        // The same two excludes in each spelling a caller may use. An exclude in another letter case names no entry
        // of the sample, on a case-insensitive volume as well: it is compared with the sample's own spelling.
        std::array<std::string_view, 2> excludes = {"content/scenes", "notes.txt"};
        bool scenesExcluded = true;
        SUBCASE("plain") {}
        SUBCASE("trailing separator") {
            excludes[0] = "content/scenes/";
        }
        SUBCASE("dot components") {
            excludes[0] = "./content/./scenes";
            excludes[1] = "./notes.txt";
        }
        SUBCASE("another letter case") {
            excludes[0] = "Content/Scenes";
            scenesExcluded = false;
        }
        CAPTURE(excludes[0]);
        CAPTURE(excludes[1]);

        sample_stage_options options = options_for(scratch);
        options.excludeRelative = excludes;
        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        CONJURE_REQUIRE_OK(staged);
        const std::filesystem::path &root = staged.value();
        CHECK(root.is_absolute());
        std::error_code error = {};
        CHECK(std::filesystem::equivalent(root, scratch.file("staged"), error));

        CHECK(read_text(root / "project.cnjr") == FAKE_PROJECT);
        CHECK(read_text(root / "content/models/primitives.gltf") == "gltf");
        CHECK(read_text(root / "content/scenes_extra/kept.json") == "{}");
        CHECK(read_text(root / "content/commands/kept.json") == "[]");
        CHECK(read_text(root / "Game.csproj") == "<Project />");
        CHECK(read_text(root / "content/scripts/Mover.cs") == "class Mover { }");
        CHECK(read_text(root / "bin") == "a file named bin is no build folder");

        CHECK_FALSE(path_exists(root / "notes.txt"));
        CHECK(path_exists(root / "content/scenes/main.scene.json") == !scenesExcluded);
        CHECK_FALSE(path_exists(root / "content/tools/bin"));
        CHECK(path_exists(root / "content/tools"));
        CHECK_FALSE(path_exists(root / "content/scripts/obj"));
        CHECK_FALSE(path_exists(root / "content/scripts/bin"));
        CHECK_FALSE(path_exists(root / ".conjure"));
        CHECK_FALSE(path_exists(root / "content/.conjure"));
        CHECK_FALSE(path_exists(root / "commands"));
        CHECK_FALSE(path_exists(root / "managed"));
        CHECK_FALSE(path_exists(root / "modules"));

        // The sample itself is never written to.
        CHECK(path_exists(scratch.file("sample/.conjure/ai_port")));
        CHECK(path_exists(scratch.file("sample/commands/build.json")));
    }

    TEST_CASE("sample_project - an empty existing destination folder is used") {
        temp_directory scratch("sample_project_empty_destination");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(scratch.file("staged"), error));

        const core::result<std::filesystem::path> staged = stage_sample_project(options_for(scratch));
        CONJURE_REQUIRE_OK(staged);
        CHECK(read_text(staged.value() / "project.cnjr") == FAKE_PROJECT);
    }

    TEST_CASE("sample_project - without withDownloaded no downloaded asset or meta is placed") {
        temp_directory scratch("sample_project_no_downloaded");
        write_downloaded_fixture(scratch);

        const core::result<std::filesystem::path> staged =
          detail::stage_sample_project(options_for(scratch), scratch.file("downloaded"));
        CONJURE_REQUIRE_OK(staged);
        CHECK_FALSE(path_exists(staged.value() / "content/downloaded"));
        CHECK(read_text(staged.value() / "content/models/primitives.gltf") == "gltf");
    }

    TEST_CASE("sample_project - downloaded assets and their metas are placed under the project's assets root") {
        temp_directory scratch("sample_project_downloaded");
        write_downloaded_fixture(scratch);

        // The assets root as project.json spells it, and where the staged assets are then expected.
        std::string_view assetsRoot = "content";
        std::string_view assetsFolder = "content";
        SUBCASE("a folder below the project") {}
        SUBCASE("the project folder itself") {
            assetsRoot = ".";
            assetsFolder = "";
            CONJURE_REQUIRE_OK(scratch.write_text("sample/models/primitives.gltf", "gltf"));
        }
        SUBCASE("the project folder itself, spelled empty") {
            assetsRoot = "";
            assetsFolder = "";
            CONJURE_REQUIRE_OK(scratch.write_text("sample/models/primitives.gltf", "gltf"));
        }
        CAPTURE(assetsRoot);
        const std::string project =
          R"({"schema_version": 1, "name": "fake_sample", "assets_root": ")" + std::string(assetsRoot) + "\"}";
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", project));

        sample_stage_options options = options_for(scratch);
        options.withDownloaded = true;
        const core::result<std::filesystem::path> staged =
          detail::stage_sample_project(options, scratch.file("downloaded"));
        CONJURE_REQUIRE_OK(staged);
        const std::filesystem::path assets = staged.value() / assetsFolder;

        CHECK(read_text(assets / "downloaded/Fake.glb") == "glb bytes");
        CHECK(read_text(assets / "downloaded/Fake.glb.meta") == "fake glb meta");
        CHECK(read_text(assets / "downloaded/sky.hdr") == "hdr bytes");
        CHECK(read_text(assets / "downloaded/sky.hdr.meta") == "sky meta");
        CHECK(read_text(assets / "models/primitives.gltf") == "gltf");
        if (!assetsFolder.empty()) {
            CHECK_FALSE(path_exists(staged.value() / "downloaded"));
        }
    }

    TEST_CASE("sample_project - a missing downloaded source fails with NOT_FOUND naming it and stages nothing") {
        temp_directory scratch("sample_project_missing_source");
        write_downloaded_fixture(scratch);
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(scratch.file("downloaded/hdri/sky.hdr"), error));

        std::filesystem::path downloadedRoot = scratch.file("downloaded");
        SUBCASE("one source is missing") {}
        SUBCASE("there is no downloaded folder at all") {
            downloadedRoot.clear();
        }
        CAPTURE(downloadedRoot);

        sample_stage_options options = options_for(scratch);
        options.withDownloaded = true;
        const core::result<std::filesystem::path> staged = detail::stage_sample_project(options, downloadedRoot);
        REQUIRE_FALSE(staged.has_value());
        CHECK(staged.get_error().is(core::error_code::NOT_FOUND));
        const std::string_view expectedName = downloadedRoot.empty() ? "models/Fake.glb" : "hdri/sky.hdr";
        CAPTURE(staged.get_error().message());
        CHECK(staged.get_error().message().find(expectedName) != std::string::npos);
        CHECK(staged.get_error().message().find("download_test_assets.py") != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("sample_project - a missing meta, downloaded list or project.json fails with NOT_FOUND") {
        temp_directory scratch("sample_project_missing_inputs");
        write_downloaded_fixture(scratch);
        // 'named' is the part of the message the caller can act on: for project.json the sample's own file, never the
        // staged copy the failed stage removes again.
        std::string_view removed = {};
        std::array<std::string_view, 1> excludes = {};
        std::string named = {};
        SUBCASE("meta") {
            removed = "sample/downloaded_meta/sky.hdr.meta";
            named = "sky.hdr.meta";
        }
        SUBCASE("downloaded list") {
            removed = "sample/downloaded_assets.json";
            named = "downloaded_assets.json";
        }
        SUBCASE("project.json") {
            removed = "sample/project.cnjr";
            named = "sample/project.cnjr' does not exist";
        }
        SUBCASE("project.json left out by an exclude") {
            excludes[0] = "project.cnjr";
            named = "sample/project.cnjr' was left out by an exclude";
        }
        CAPTURE(removed);
        CAPTURE(excludes[0]);
        if (!removed.empty()) {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(scratch.file(removed), error));
        }

        sample_stage_options options = options_for(scratch);
        options.withDownloaded = true;
        if (!excludes[0].empty()) {
            options.excludeRelative = excludes;
        }
        const core::result<std::filesystem::path> staged =
          detail::stage_sample_project(options, scratch.file("downloaded"));
        REQUIRE_FALSE(staged.has_value());
        CAPTURE(staged.get_error().to_string());
        CHECK(staged.get_error().is(core::error_code::NOT_FOUND));
        CHECK(staged.get_error().message().find(named) != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("sample_project - a malformed downloaded list fails with PARSE_FAILURE or UNSUPPORTED") {
        temp_directory scratch("sample_project_bad_list");
        write_downloaded_fixture(scratch);

        std::string_view list = {};
        core::error_code expected = core::error_code::PARSE_FAILURE;
        SUBCASE("not json") {
            list = "{ schema: 1";
        }
        SUBCASE("not an object") {
            list = "[1]";
        }
        SUBCASE("no assets array") {
            list = R"({"schema": 1, "assets": {}})";
        }
        SUBCASE("a schema that is not a number") {
            list = R"({"schema": "1", "assets": []})";
        }
        SUBCASE("a later schema") {
            list = R"({"schema": 2, "assets": []})";
            expected = core::error_code::UNSUPPORTED;
        }
        SUBCASE("an entry that is not an object") {
            list = R"({"schema": 1, "assets": ["models/Fake.glb"]})";
        }
        SUBCASE("an entry without a meta") {
            list = R"({"schema": 1, "assets": [{"source": "models/Fake.glb", "destination": "downloaded/Fake.glb"}]})";
        }
        SUBCASE("an empty source") {
            list = R"({"schema": 1, "assets": [{"source": "", "destination": "d/F.glb", "meta": "m/F.glb.meta"}]})";
        }
        SUBCASE("a destination that climbs out") {
            list = R"({"schema": 1, "assets": [{"source": "s/F.glb", "destination": "../F.glb", "meta": "m.meta"}]})";
        }
        SUBCASE("an absolute meta") {
            list = R"({"schema": 1, "assets": [{"source": "s/F.glb", "destination": "d/F.glb", "meta": "/m.meta"}]})";
        }
        SUBCASE("a destination that names the assets root itself") {
            list = R"({"schema": 1, "assets": [{"source": "s/F.glb", "destination": ".", "meta": "m.meta"}]})";
        }
        SUBCASE("a meta that names the sample folder itself") {
            list = R"({"schema": 1, "assets": [{"source": "s/F.glb", "destination": "d/F.glb", "meta": "m/.."}]})";
        }
        SUBCASE("a destination that names a folder") {
            list = R"({"schema": 1, "assets": [{"source": "s/F.glb", "destination": "d/F.glb/", "meta": "m.meta"}]})";
        }
        CAPTURE(list);
        CONJURE_REQUIRE_OK(scratch.write_text("sample/downloaded_assets.json", list));

        sample_stage_options options = options_for(scratch);
        options.withDownloaded = true;
        const core::result<std::filesystem::path> staged =
          detail::stage_sample_project(options, scratch.file("downloaded"));
        REQUIRE_FALSE(staged.has_value());
        CAPTURE(staged.get_error().to_string());
        CHECK(staged.get_error().is(expected));
        CHECK(staged.get_error().message().find("downloaded_assets.json") != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("sample_project - an assets root outside the project fails with INVALID_ARGUMENT") {
        temp_directory scratch("sample_project_outside_assets");
        write_downloaded_fixture(scratch);

        std::string assetsRoot = {};
        SUBCASE("climbing") {
            assetsRoot = "../content";
        }
        SUBCASE("absolute") {
            assetsRoot = scratch.file("elsewhere").generic_string();
        }
        CAPTURE(assetsRoot);
        const std::string project =
          R"({"schema_version": 1, "name": "fake_sample", "assets_root": ")" + assetsRoot + "\"}";
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", project));

        sample_stage_options options = options_for(scratch);
        options.withDownloaded = true;
        CONJURE_CHECK_ERROR(
          detail::stage_sample_project(options, scratch.file("downloaded")),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK_FALSE(path_exists(scratch.file("staged")));
        CHECK_FALSE(path_exists(scratch.file("elsewhere")));
        CHECK_FALSE(path_exists(scratch.file("content")));
    }

    TEST_CASE("sample_project - the game assembly with its pdb and deps and the plugin folder are copied") {
        temp_directory scratch("sample_project_binaries");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        CONJURE_REQUIRE_OK(scratch.write_text("build/managed/Game.dll", "dll"));
        CONJURE_REQUIRE_OK(scratch.write_text("build/managed/Other.dll", "not the game"));
        CONJURE_REQUIRE_OK(scratch.write_text("build/plugin/module.json", "{}"));
        CONJURE_REQUIRE_OK(scratch.write_text("build/plugin/bin/sample_plugin.module", "module"));

        bool withCompanions = true;
        SUBCASE("with the pdb and deps files") {
            CONJURE_REQUIRE_OK(scratch.write_text("build/managed/Game.pdb", "pdb"));
            CONJURE_REQUIRE_OK(scratch.write_text("build/managed/Game.deps.json", "deps"));
        }
        SUBCASE("the assembly alone") {
            withCompanions = false;
        }
        CAPTURE(withCompanions);

        sample_stage_options options = options_for(scratch);
        options.gameAssembly = scratch.file("build/managed/Game.dll");
        options.pluginDirectory = scratch.file("build/plugin");
        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        CONJURE_REQUIRE_OK(staged);
        const std::filesystem::path &root = staged.value();

        CHECK(read_text(root / SAMPLE_MANAGED_FOLDER / "Game.dll") == "dll");
        CHECK(path_exists(root / SAMPLE_MANAGED_FOLDER / "Game.pdb") == withCompanions);
        CHECK(path_exists(root / SAMPLE_MANAGED_FOLDER / "Game.deps.json") == withCompanions);
        CHECK_FALSE(path_exists(root / SAMPLE_MANAGED_FOLDER / "Other.dll"));
        // The plugin is copied whole: the sample's bin/ rule does not apply to a build folder.
        CHECK(read_text(root / SAMPLE_PLUGIN_FOLDER / "module.json") == "{}");
        CHECK(read_text(root / SAMPLE_PLUGIN_FOLDER / "bin/sample_plugin.module") == "module");
    }

    TEST_CASE("sample_project - a missing game assembly or plugin folder fails with NOT_FOUND and stages nothing") {
        temp_directory scratch("sample_project_missing_binaries");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        CONJURE_REQUIRE_OK(scratch.write_text("build/managed/Game.dll", "dll"));

        sample_stage_options options = options_for(scratch);
        std::string_view named = {};
        SUBCASE("game assembly") {
            options.gameAssembly = scratch.file("build/managed/Missing.dll");
            named = "Missing.dll";
        }
        SUBCASE("plugin folder") {
            options.gameAssembly = scratch.file("build/managed/Game.dll");
            options.pluginDirectory = scratch.file("build/no_plugin");
            named = "no_plugin";
        }
        CAPTURE(named);

        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        REQUIRE_FALSE(staged.has_value());
        CHECK(staged.get_error().is(core::error_code::NOT_FOUND));
        CHECK(staged.get_error().message().find(named) != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("sample_project - a failure leaves an empty existing destination empty") {
        temp_directory scratch("sample_project_failure_keeps_folder");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        CONJURE_REQUIRE_OK(scratch.write_text("sample/content/models/primitives.gltf", "gltf"));
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(scratch.file("staged"), error));

        sample_stage_options options = options_for(scratch);
        options.gameAssembly = scratch.file("build/Missing.dll");
        CONJURE_CHECK_ERROR(stage_sample_project(options), core::error_code::NOT_FOUND);
        CHECK(std::filesystem::is_directory(scratch.file("staged"), error));
        CHECK(std::filesystem::is_empty(scratch.file("staged"), error));
    }

    TEST_CASE("sample_project - a destination that is a file or a folder with contents fails with ALREADY_EXISTS") {
        temp_directory scratch("sample_project_occupied");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));

        std::string_view occupant = {};
        SUBCASE("a file") {
            occupant = "staged";
        }
        SUBCASE("a folder with a file") {
            occupant = "staged/earlier.txt";
        }
        CAPTURE(occupant);
        CONJURE_REQUIRE_OK(scratch.write_text(occupant, "earlier"));

        CONJURE_CHECK_ERROR(stage_sample_project(options_for(scratch)), core::error_code::ALREADY_EXISTS);
        CHECK(read_text(scratch.file(occupant)) == "earlier");
        CHECK_FALSE(path_exists(scratch.file("staged/project.json")));
        CHECK_FALSE(path_exists(scratch.file("staged/project.cnjr")));
    }

    TEST_CASE("sample_project - a missing sample folder fails with NOT_FOUND naming it") {
        temp_directory scratch("sample_project_no_sample");
        sample_stage_options options = options_for(scratch);
        options.sampleDirectory = scratch.file("no_such_folder");
        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        REQUIRE_FALSE(staged.has_value());
        CAPTURE(staged.get_error().message());
        CHECK(staged.get_error().is(core::error_code::NOT_FOUND));
        CHECK(staged.get_error().message().find("no_such_folder") != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("sample_project - an entry whose type cannot be read fails with IO_FAILURE and stages nothing") {
        temp_directory scratch("sample_project_dangling_link");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        std::error_code error = {};
        std::filesystem::create_symlink("no_such_target", scratch.file("sample/dangling"), error);
        if (error) {
            // Windows creates a symbolic link only with developer mode on or the privilege; POSIX always can.
            MESSAGE(
              "a symbolic link cannot be created here (" << error.message()
                                                         << "), so the dangling-link case is not exercised"
            );
            return;
        }

        bool excluded = false;
        SUBCASE("a dangling link the copy keeps") {}
        SUBCASE("a dangling link an exclude leaves out") {
            excluded = true;
        }
        CAPTURE(excluded);
        const std::array<std::string_view, 1> excludes = {"dangling"};
        sample_stage_options options = options_for(scratch);
        if (excluded) {
            options.excludeRelative = excludes;
        }
        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        if (excluded) {
            CONJURE_REQUIRE_OK(staged);
            CHECK(read_text(staged.value() / "project.cnjr") == FAKE_PROJECT);
            return;
        }
        REQUIRE_FALSE(staged.has_value());
        CAPTURE(staged.get_error().to_string());
        CHECK(staged.get_error().is(core::error_code::IO_FAILURE));
        CHECK(staged.get_error().message().find("dangling") != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("sample_project - invalid options fail with INVALID_ARGUMENT") {
        temp_directory scratch("sample_project_invalid");
        CONJURE_REQUIRE_OK(scratch.write_text("sample/project.cnjr", FAKE_PROJECT));
        sample_stage_options options = options_for(scratch);
        const std::string absoluteExclude = scratch.file("sample/project.cnjr").string();
        std::array<std::string_view, 1> excludes = {};

        SUBCASE("no sample folder") {
            options.sampleDirectory.clear();
        }
        SUBCASE("no destination") {
            options.destination.clear();
        }
        SUBCASE("a destination inside the sample") {
            options.destination = scratch.file("sample/staged");
        }
        SUBCASE("the sample as its own destination") {
            options.destination = scratch.file("sample");
        }
        SUBCASE("an empty exclude") {
            options.excludeRelative = excludes;
        }
        SUBCASE("an absolute exclude") {
            excludes[0] = absoluteExclude;
            options.excludeRelative = excludes;
        }
        SUBCASE("an exclude that climbs out") {
            excludes[0] = "../sample";
            options.excludeRelative = excludes;
        }
        SUBCASE("an exclude of the whole sample") {
            excludes[0] = "content/..";
            options.excludeRelative = excludes;
        }
        SUBCASE("an exclude of the whole sample spelled '.'") {
            excludes[0] = "./";
            options.excludeRelative = excludes;
        }
        CAPTURE(options.destination);
        CAPTURE(excludes[0]);

        CONJURE_CHECK_ERROR(stage_sample_project(options), core::error_code::INVALID_ARGUMENT);
        CHECK_FALSE(path_exists(scratch.file("sample/staged")));
        CHECK_FALSE(path_exists(scratch.file("staged")));
    }

    TEST_CASE("downloaded_asset_project - the project holds a project.json and the one asset under its assets root") {
        temp_directory scratch("downloaded_asset_project");
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/models/Fake.glb", "glb bytes"));
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/models/Other.glb", "not asked for"));

        bool existingFolder = false;
        SUBCASE("a missing destination") {}
        SUBCASE("an empty existing destination folder") {
            existingFolder = true;
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directories(scratch.file("project"), error));
        }
        CAPTURE(existingFolder);

        downloaded_asset_project_options options = {};
        options.destination = scratch.file("project");
        options.name = "fake_asset";
        options.source = "models/Fake.glb";
        options.assetPath = "imported/Placed.glb";
        const core::result<std::filesystem::path> staged =
          detail::stage_downloaded_asset_project(options, scratch.file("downloaded"));
        CONJURE_REQUIRE_OK(staged);
        const std::filesystem::path &root = staged.value();
        CHECK(root.is_absolute());
        std::error_code error = {};
        CHECK(std::filesystem::equivalent(root, scratch.file("project"), error));

        const core::result<engine::project> project = engine::project::load(root);
        CONJURE_REQUIRE_OK(project);
        CHECK(project.value().description().name == "fake_asset");
        CHECK(project.value().description().assetsRoot == std::filesystem::path(DOWNLOADED_PROJECT_ASSETS_ROOT));
        CHECK(read_text(project.value().assets_directory() / "imported/Placed.glb") == "glb bytes");

        // Nothing else: the project.json and the asset's folder chain.
        usize entries = 0;
        std::filesystem::recursive_directory_iterator walker(root, error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && walker != end) {
            ++entries;
            CAPTURE(walker->path());
            walker.increment(error);
        }
        CHECK_FALSE(error);
        CHECK(entries == 4);  // project.cnjr, assets, assets/imported, assets/imported/Placed.glb
    }

    TEST_CASE("downloaded_asset_project - a missing download fails with NOT_FOUND naming it and stages nothing") {
        temp_directory scratch("downloaded_asset_project_missing");
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/models/Fake.glb", "glb bytes"));

        std::filesystem::path downloadedRoot = scratch.file("downloaded");
        SUBCASE("the file is missing") {}
        SUBCASE("there is no downloaded folder at all") {
            downloadedRoot.clear();
        }
        CAPTURE(downloadedRoot);

        downloaded_asset_project_options options = {};
        options.destination = scratch.file("project");
        options.name = "fake_asset";
        options.source = "models/Missing.glb";
        options.assetPath = "models/Missing.glb";
        const core::result<std::filesystem::path> staged =
          detail::stage_downloaded_asset_project(options, downloadedRoot);
        REQUIRE_FALSE(staged.has_value());
        CAPTURE(staged.get_error().to_string());
        CHECK(staged.get_error().is(core::error_code::NOT_FOUND));
        CHECK(staged.get_error().message().find("models/Missing.glb") != std::string::npos);
        CHECK(staged.get_error().message().find("download_test_assets.py") != std::string::npos);
        CHECK_FALSE(path_exists(scratch.file("project")));
    }

    TEST_CASE("downloaded_asset_project - invalid options fail with INVALID_ARGUMENT") {
        temp_directory scratch("downloaded_asset_project_invalid");
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/models/Fake.glb", "glb bytes"));

        downloaded_asset_project_options options = {};
        options.destination = scratch.file("project");
        options.name = "fake_asset";
        options.source = "models/Fake.glb";
        options.assetPath = "models/Fake.glb";
        SUBCASE("no destination") {
            options.destination.clear();
        }
        SUBCASE("no name") {
            options.name = {};
        }
        SUBCASE("an empty source") {
            options.source.clear();
        }
        SUBCASE("an absolute source") {
            options.source = scratch.file("downloaded/models/Fake.glb");
        }
        SUBCASE("a source that climbs out") {
            options.source = "../downloaded/models/Fake.glb";
        }
        SUBCASE("an asset path that names the assets root itself") {
            options.assetPath = "models/..";
        }
        SUBCASE("an asset path that names a folder") {
            options.assetPath = "models/";
        }
        CAPTURE(options.destination);
        CAPTURE(options.name);
        CAPTURE(options.source);
        CAPTURE(options.assetPath);

        CONJURE_CHECK_ERROR(
          detail::stage_downloaded_asset_project(options, scratch.file("downloaded")),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK_FALSE(path_exists(scratch.file("project")));
    }

    TEST_CASE("downloaded_asset_project - an occupied destination fails with ALREADY_EXISTS") {
        temp_directory scratch("downloaded_asset_project_occupied");
        CONJURE_REQUIRE_OK(scratch.write_text("downloaded/models/Fake.glb", "glb bytes"));

        std::string_view occupant = {};
        SUBCASE("a file") {
            occupant = "project";
        }
        SUBCASE("a folder with a file") {
            occupant = "project/earlier.txt";
        }
        CAPTURE(occupant);
        CONJURE_REQUIRE_OK(scratch.write_text(occupant, "earlier"));

        downloaded_asset_project_options options = {};
        options.destination = scratch.file("project");
        options.name = "fake_asset";
        options.source = "models/Fake.glb";
        options.assetPath = "models/Fake.glb";
        CONJURE_CHECK_ERROR(
          detail::stage_downloaded_asset_project(options, scratch.file("downloaded")),
          core::error_code::ALREADY_EXISTS
        );
        CHECK(read_text(scratch.file(occupant)) == "earlier");
        CHECK_FALSE(path_exists(scratch.file("project/project.json")));
        CHECK_FALSE(path_exists(scratch.file("project/project.cnjr")));
    }
}
