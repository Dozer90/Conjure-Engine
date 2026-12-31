#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/commands/command_support.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/reflection_path.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// command_support.h (private): the helpers every command group shares; the codec and the build-tool output
// parser in particular, which module.build and asset.restore depend on.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::support;

namespace {
    std::vector<std::byte> bytes_of(std::string_view text) {
        std::vector<std::byte> bytes = {};
        for (const char character : text) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        return bytes;
    }

    ecs::entity entity_of(editor_test::headless_editor &editor, const std::string &guid) {
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        const ecs::entity entity = editor.scene().find_guid(*parsed);
        REQUIRE_FALSE(entity.is_null());
        return entity;
    }

    core::json::document parsed_json(std::string_view text) {
        core::result<core::json::document> parsed = core::json::document::parse(text);
        REQUIRE(parsed.has_value());
        return std::move(parsed).value();
    }

    /// <summary>
    /// A complete player in the folder 'name' of 'directory', as the installed editor carries it: every entry of
    /// player_entries(), each one byte long. Returns its path.
    /// </summary>
    std::filesystem::path make_player(const testing::temp_directory &directory, std::string_view name) {
        const std::filesystem::path player = directory.file(name);
        for (const std::string &entry : player_entries()) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("{}/{}", name, entry), "x"));
        }
        return player;
    }
}

TEST_SUITE("editor/command_support") {

    TEST_CASE("base64_encode / base64_decode - round trip every padding length and reject foreign characters") {
        CHECK(base64_encode(bytes_of("")) == "");
        CHECK(base64_encode(bytes_of("f")) == "Zg==");
        CHECK(base64_encode(bytes_of("fo")) == "Zm8=");
        CHECK(base64_encode(bytes_of("foo")) == "Zm9v");
        CHECK(base64_encode(bytes_of("foobar")) == "Zm9vYmFy");
        const std::array<std::string_view, 6> samples = {
            "", "a", "ab", "abc", "abcd", std::string_view("\x00\xFF\x7F\x80", 4),
        };
        for (const std::string_view text : samples) {
            const std::vector<std::byte> original = bytes_of(text);
            const core::result<std::vector<std::byte>> decoded = base64_decode(base64_encode(original));
            CONJURE_REQUIRE_OK(decoded);
            CHECK(decoded.value() == original);
        }
        const core::result<std::vector<std::byte>> spaced = base64_decode("Zm9v\nYmFy ");
        CONJURE_REQUIRE_OK(spaced);
        CHECK(spaced.value() == bytes_of("foobar"));
        CONJURE_CHECK_ERROR(base64_decode("Zm9v*"), protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - base64_decode refuses misplaced padding, truncated quads and non-zero trailing bits") {
        CONJURE_CHECK_ERROR(base64_decode("QQ=QQ"), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(base64_decode("Zm9"), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(base64_decode("Zh=="), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(base64_decode("Zg==="), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(base64_decode("Zg==Zg=="), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(base64_decode("Zm9vY"), protocol_error_code::INVALID_ARGS);
        const std::array<std::pair<std::string_view, std::string_view>, 4> valid = {
            std::pair{"Zg==", "f"},
            std::pair{"Zm8=", "fo"},
            std::pair{"", ""},
            std::pair{"Zm9v\nYmFy ", "foobar"},
        };
        for (const auto &[encoded, expected] : valid) {
            CAPTURE(encoded);
            const core::result<std::vector<std::byte>> decoded = base64_decode(encoded);
            CONJURE_REQUIRE_OK(decoded);
            CHECK(decoded.value() == bytes_of(expected));
        }
    }

    TEST_CASE("regression - read_vec3, read_rotation and f32_or refuse a number outside the f32 range") {
        const core::json::document huge = parsed_json(R"({"x":1e39,"vector":[1e39,0,0],"fine":[1,2,3],"y":2.5})");
        const core::json::value root = huge.root();
        CONJURE_CHECK_ERROR(read_vec3(root["vector"], "args.vector"), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(read_rotation(root["vector"], "args.rotation"), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(f32_or(root, "x", 0.0f), protocol_error_code::INVALID_ARGS);
        const core::result<math::vec3> fine = read_vec3(root["fine"], "args.fine");
        CONJURE_REQUIRE_OK(fine);
        CONJURE_CHECK_APPROX(fine.value(), math::vec3(1.0f, 2.0f, 3.0f));
        CONJURE_CHECK_OK(read_rotation(root["fine"], "args.fine"));
        const core::result<f32> y = f32_or(root, "y", 0.0f);
        CONJURE_REQUIRE_OK(y);
        CHECK(y.value() == doctest::Approx(2.5f));
        const core::result<f32> absent = f32_or(root, "missing", 7.0f);
        CONJURE_REQUIRE_OK(absent);
        CHECK(absent.value() == doctest::Approx(7.0f));
        CONJURE_CHECK_ERROR(f32_or(root, "fine", 0.0f), protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F485 u32_or reads a whole real such as 2.0 and refuses 2.5, -1 and 4294967296") {
        const core::json::document args = parsed_json(
          R"({"whole":2.0,"plain":7,"fraction":2.5,"negative":-1,"wide":4294967296,"huge":1e20,"text":"3",)"
          R"("top":4294967295.0})"
        );
        const core::json::value root = args.root();
        const core::result<u32> whole = u32_or(root, "whole", 0);
        CONJURE_REQUIRE_OK(whole);
        CHECK(whole.value() == 2);
        const core::result<u32> plain = u32_or(root, "plain", 0);
        CONJURE_REQUIRE_OK(plain);
        CHECK(plain.value() == 7);
        const core::result<u32> top = u32_or(root, "top", 0);
        CONJURE_REQUIRE_OK(top);
        CHECK(top.value() == 4294967295u);
        const core::result<u32> absent = u32_or(root, "missing", 9);
        CONJURE_REQUIRE_OK(absent);
        CHECK(absent.value() == 9);
        CONJURE_CHECK_ERROR(u32_or(root, "fraction", 0), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(u32_or(root, "negative", 0), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(u32_or(root, "wide", 0), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(u32_or(root, "huge", 0), protocol_error_code::INVALID_ARGS);
        CONJURE_CHECK_ERROR(u32_or(root, "text", 0), protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("unusable_path - a missing path is PATH_NOT_FOUND and one that exists IO_ERROR with the reason") {
        const testing::temp_directory directory = {};
        const core::error missing = unusable_path(directory.path() / "absent.txt", "not a regular file");
        CHECK(missing.is(protocol_error_code::PATH_NOT_FOUND));
        CHECK(missing.message().find("absent.txt") != std::string::npos);
        CHECK(missing.message().find("no such file or folder") != std::string::npos);
        // The reason belongs to a path that exists; a missing one never carries it.
        CHECK(missing.message().find("not a regular file") == std::string::npos);
        // A missing parent is a missing path too.
        CHECK(unusable_path(directory.path() / "no" / "such" / "file.txt").is(protocol_error_code::PATH_NOT_FOUND));

        const core::error present = unusable_path(directory.path(), "not a regular file");
        CHECK(present.is(protocol_error_code::IO_ERROR));
        CHECK(present.message().find("not a regular file") != std::string::npos);
        const core::error bare = unusable_path(directory.path());
        CHECK(bare.is(protocol_error_code::IO_ERROR));
        CHECK(bare.message() == std::format("cannot read '{}'", directory.path().generic_string()));
    }

    TEST_CASE("read_failure - core NOT_FOUND is PATH_NOT_FOUND and every other failure IO_ERROR") {
        const core::error missing = read_failure(
          "assets/a.cmat",
          core::error(core::error_code::NOT_FOUND, "'assets/a.cmat' does not exist")
        );
        CHECK(missing.is(protocol_error_code::PATH_NOT_FOUND));
        CHECK(missing.message().find("cannot read 'assets/a.cmat'") != std::string::npos);
        CHECK(missing.message().find("does not exist") != std::string::npos);
        const core::error denied = read_failure(
          "assets/a.cmat",
          core::error(core::error_code::PERMISSION_DENIED, "access denied")
        );
        CHECK(denied.is(protocol_error_code::IO_ERROR));
        CHECK(denied.message().find("access denied") != std::string::npos);
        CHECK(read_failure("x", core::error(core::error_code::IO_FAILURE)).is(protocol_error_code::IO_ERROR));
        CHECK(path_not_found("gone").is(protocol_error_code::PATH_NOT_FOUND));
        CHECK(path_not_found("gone").message() == "gone");
    }

    TEST_CASE("outermost - keeps the first occurrence of each outermost subtree in input order and drops duplicates "
      "and descendants") {
        editor_test::headless_editor editor = {};
        const ecs::entity a = entity_of(editor, editor.create_entity("A"));
        const ecs::entity b = entity_of(editor, editor.create_entity("B"));
        const std::string cGuid = editor.create_entity("C", "A");
        const ecs::entity c = entity_of(editor, cGuid);
        const ecs::entity d = entity_of(editor, editor.create_entity("D", cGuid));
        const ecs::entity e = entity_of(editor, editor.create_entity("E"));
        const std::vector<ecs::entity> mixed = {d, b, a, b, c, e, a};
        CHECK(outermost(editor.scene(), mixed) == std::vector<ecs::entity>{b, a, e});
        // A grandparent in the list hides a grandchild whose parent is not listed.
        const std::vector<ecs::entity> skipped = {d, a};
        CHECK(outermost(editor.scene(), skipped) == std::vector<ecs::entity>{a});
        const std::vector<ecs::entity> alone = {d, d};
        CHECK(outermost(editor.scene(), alone) == std::vector<ecs::entity>{d});
        CHECK(outermost(editor.scene(), std::vector<ecs::entity>{}).empty());
    }

    TEST_CASE("resolve_path - the rules of component.set: full name first, then alias or suffix, then fields") {
        editor_test::headless_editor editor = {};
        const core::result<resolved_path> alias = resolve_path(editor.context(), "transform.position.x");
        CONJURE_REQUIRE_OK(alias);
        CHECK(alias.value().typeName == "conjure.scene.local_transform");
        CHECK(alias.value().reference.pointer == "/position/0");
        const core::result<resolved_path> full = resolve_path(editor.context(), "conjure.scene.local_transform.scale");
        CONJURE_REQUIRE_OK(full);
        CHECK(full.value().component == alias.value().component);
        CHECK(full.value().path.component() == "conjure.scene.local_transform");
        CHECK(full.value().reference.pointer == "/scale");
        const core::result<resolved_path> whole = resolve_path(editor.context(), "sprite");
        CONJURE_REQUIRE_OK(whole);
        CHECK(whole.value().reference.is_whole_component());
        CHECK(whole.value().typeName == "conjure.renderer.sprite");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // An unreflected component takes any field segments; only its JSON can tell.
        const core::result<resolved_path> script = resolve_path(editor.context(), "script.scripts[0].fields.speed");
        CONJURE_REQUIRE_OK(script);
        CHECK(script.value().reference.pointer == "/scripts/0/fields/speed");
#endif

        core::json::document details = core::json::document::object();
        CONJURE_CHECK_ERROR(
          resolve_path(editor.context(), "transform.nope", &details),
          protocol_error_code::PATH_NOT_FOUND
        );
        CONJURE_CHECK_ERROR(resolve_path(editor.context(), "nothing.at_all"), protocol_error_code::TYPE_NOT_FOUND);
        CONJURE_CHECK_ERROR(resolve_path(editor.context(), "a..b"), protocol_error_code::INVALID_ARGS);
        CHECK(details.root().size() == 0);

        reflection_path parsed = reflection_path::parse("conjure.renderer.sprite.size").value();
        CHECK(qualified_component(editor.context().components(), parsed) == whole.value().component);
        CHECK(parsed.component() == "conjure.renderer.sprite");
        reflection_path shortName = reflection_path::parse("sprite.size").value();
        CHECK_FALSE(qualified_component(editor.context().components(), shortName).is_valid());
        CHECK(shortName.component() == "sprite");
    }

    TEST_CASE("capture_entity - the entity alone, without its children, in the prefab format") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        const core::result<core::json::document> captured = capture_entity(editor.scene(), entity_of(editor, parent));
        CONJURE_REQUIRE_OK(captured);
        const core::json::value root = captured.value().root();
        CHECK(root["format"].as_string() == "conjure.prefab");
        CHECK(root["name"].as_string() == "Parent");
        REQUIRE(root["archive"]["entities"].size() == 1);
        CHECK(root["archive"]["entities"][0]["components"]["conjure.scene.guid"]["value"].as_string() == parent);
        const core::result<core::json::document> subtree = capture_subtree(editor.scene(), entity_of(editor, parent));
        CONJURE_REQUIRE_OK(subtree);
        CHECK(subtree.value().root()["archive"]["entities"].size() == 2);
        CONJURE_CHECK_ERROR(
          capture_entity(editor.scene(), ecs::entity{4000, 9}),
          protocol_error_code::ENTITY_NOT_FOUND
        );
        CONJURE_UNUSED(child);
    }

    TEST_CASE("parse_tool_diagnostic - MSVC, linker, GCC/Clang and CMake formats are recognised") {
        const std::optional<tool_diagnostic> msvc = parse_tool_diagnostic(
          R"(A:\src\mod\game.cpp(42,17): error C2065: 'foo': undeclared identifier [A:\build\game.vcxproj])"
        );
        REQUIRE(msvc.has_value());
        CHECK(msvc->isError);
        CHECK(msvc->file == R"(A:\src\mod\game.cpp)");
        CHECK(msvc->line == 42);
        CHECK(msvc->column == 17);
        CHECK(msvc->code == "C2065");
        CHECK(msvc->message.find("undeclared identifier") != std::string::npos);

        const std::optional<tool_diagnostic> msvcWarning = parse_tool_diagnostic(
          "src/error_handling.cpp(10): warning C4100: 'x': unreferenced formal parameter"
        );
        REQUIRE(msvcWarning.has_value());
        CHECK_FALSE(msvcWarning->isError);
        CHECK(msvcWarning->file == "src/error_handling.cpp");
        CHECK(msvcWarning->line == 10);
        CHECK(msvcWarning->column == 0);
        CHECK(msvcWarning->code == "C4100");

        const std::optional<tool_diagnostic> link = parse_tool_diagnostic(
          "LINK : fatal error LNK1104: cannot open file"
        );
        REQUIRE(link.has_value());
        CHECK(link->isError);
        CHECK(link->file == "LINK");
        CHECK(link->code == "LNK1104");
        CHECK(link->message == "cannot open file");

        const std::optional<tool_diagnostic> gcc = parse_tool_diagnostic(
          "/home/dev/mod/game.cpp:42:17: error: 'foo' was not declared in this scope"
        );
        REQUIRE(gcc.has_value());
        CHECK(gcc->isError);
        CHECK(gcc->file == "/home/dev/mod/game.cpp");
        CHECK(gcc->line == 42);
        CHECK(gcc->column == 17);
        CHECK(gcc->code.empty());
        CHECK(gcc->message == "'foo' was not declared in this scope");

        const std::optional<tool_diagnostic> clangWarning = parse_tool_diagnostic(
          "game.cpp:7: warning: unused variable 'y' [-Wunused-variable]"
        );
        REQUIRE(clangWarning.has_value());
        CHECK_FALSE(clangWarning->isError);
        CHECK(clangWarning->line == 7);
        CHECK(clangWarning->column == 0);

        const std::optional<tool_diagnostic> cmake = parse_tool_diagnostic(
          "CMake Error at CMakeLists.txt:12 (add_library):"
        );
        REQUIRE(cmake.has_value());
        CHECK(cmake->isError);
        const std::optional<tool_diagnostic> cmakeWarning = parse_tool_diagnostic("CMake Warning (dev) at x.cmake:3:");
        REQUIRE(cmakeWarning.has_value());
        CHECK_FALSE(cmakeWarning->isError);
    }

    TEST_CASE("regression - lines that merely mention the word error are not diagnostics") {
        CHECK_FALSE(parse_tool_diagnostic("[12/40] Building CXX object src/error_handling.cpp.obj").has_value());
        CHECK_FALSE(parse_tool_diagnostic("  error_handling.cpp").has_value());
        CHECK_FALSE(parse_tool_diagnostic("ninja: build stopped: subcommand failed.").has_value());
        CHECK_FALSE(parse_tool_diagnostic("-- Found error_tools: /usr/lib").has_value());
        CHECK_FALSE(parse_tool_diagnostic("game.cpp: In function 'void error_out()':").has_value());
        CHECK_FALSE(parse_tool_diagnostic("").has_value());
        // A message that mentions "warning" after an error marker stays an error.
        const std::optional<tool_diagnostic> mixed = parse_tool_diagnostic(
          "a.cpp(1): error C2220: the following warning is treated as an error"
        );
        REQUIRE(mixed.has_value());
        CHECK(mixed->isError);
    }

    TEST_CASE("is_safe_tool_argument - accepts names and refuses options, paths and shell characters") {
        CHECK(is_safe_tool_argument("Debug"));
        CHECK(is_safe_tool_argument("conjure_game-1.2"));
        CHECK(is_safe_tool_argument("windows-msvc-debug"));
        CHECK_FALSE(is_safe_tool_argument(""));
        CHECK_FALSE(is_safe_tool_argument("--target"));
        CHECK_FALSE(is_safe_tool_argument("-DFOO=1"));
        CHECK_FALSE(is_safe_tool_argument("a b"));
        CHECK_FALSE(is_safe_tool_argument("a;rm"));
        CHECK_FALSE(is_safe_tool_argument("../x"));
        CHECK_FALSE(is_safe_tool_argument("$(cmd)"));
    }

    TEST_CASE("project_relative_path - a relative path joins the project root, an absolute or empty one stays") {
        editor_test::headless_editor editor = {};
        const editor_context &context = editor.context();
        const std::filesystem::path root = context.project()->root_directory();
        REQUIRE(root.is_absolute());
        CHECK(project_relative_path(context, std::string_view("out/build")) == root / "out" / "build");
        CHECK(project_relative_path(context, std::filesystem::path("shot.png")) == root / "shot.png");
        // Lexical: ".." is kept, so the result may lie outside the project.
        CHECK(project_relative_path(context, std::string_view("../sibling")) == root / ".." / "sibling");
        CHECK(project_relative_path(context, std::string_view("")).empty());
        CHECK(project_relative_path(context, std::filesystem::path()).empty());

        const std::filesystem::path absolute = root / "elsewhere" / "file.json";
        CHECK(project_relative_path(context, absolute) == absolute);
        CHECK(project_relative_path(context, std::string_view(absolute.generic_string())) == absolute);

        // A path that starts with a separator: absolute on POSIX; on Windows it names no drive, so it is not
        // absolute there and lands on the project's drive.
        const std::filesystem::path rooted = project_relative_path(context, std::string_view("/rooted/x"));
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(rooted == root.root_name() / std::filesystem::path("/rooted/x"));
            CHECK(rooted.is_absolute());
        } else {
            CHECK(rooted == std::filesystem::path("/rooted/x"));
        }
    }

    TEST_CASE("regression - #101 player_entries names the runtime, its library, shaders/ and the notices") {
        const std::vector<std::string> entries = player_entries();
        const auto contains = [&entries](std::string_view entry) {
            return std::find(entries.begin(), entries.end(), entry) != entries.end();
        };
        CHECK(contains(engine::export_pipeline::runtime_executable_name()));
        CHECK(contains(core::dynamic_library::decorate_name("conjure_shared")));
        CHECK(contains("shaders/index.json"));
        CHECK(contains(engine::export_pipeline::NOTICES_FILE_NAME));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // conjure_shared of a Windows build with scripting imports nethost.dll when it loads.
        CHECK(contains("nethost.dll") == (CONJURE_PLATFORM_WINDOWS == 1));
#endif
    }

    TEST_CASE("player_entries - names each runtime component's library and notices, as export step 5 needs them") {
        // A player folder without conjure_freetype passed the check and an export of a game with DYNAMIC text then
        // failed in step 5, keeping the files it had copied before.
        const std::vector<std::string> entries = player_entries();
        for (const std::string &file : engine::export_pipeline::runtime_component_files()) {
            CAPTURE(file);
            CHECK(std::find(entries.begin(), entries.end(), file) != entries.end());
        }
        CHECK(std::find(entries.begin(), entries.end(), core::dynamic_library::decorate_name("conjure_freetype")) !=
              entries.end());
        CHECK(std::find(entries.begin(), entries.end(), "THIRD_PARTY_NOTICES.freetype.txt") != entries.end());
    }

    TEST_CASE("default_distribution_directory - a player folder without conjure_freetype is refused naming it") {
        const std::array<std::string, 2> component = {
            core::dynamic_library::decorate_name("conjure_freetype"),
            "THIRD_PARTY_NOTICES.freetype.txt",
        };
        for (const std::string &missing : component) {
            CAPTURE(missing);
            const testing::temp_directory directory = {};
            const std::filesystem::path player = make_player(directory, "player");
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(player / missing, error));
            CHECK(missing_player_entry(player) == missing);
            const core::result<std::filesystem::path> chosen = default_distribution_directory(player);
            CONJURE_CHECK_ERROR(chosen, protocol_error_code::PATH_NOT_FOUND);
            if (!chosen.has_value()) {
                CHECK(chosen.get_error().message().find(std::format("has no {}", missing)) != std::string::npos);
            }
        }
    }

    TEST_CASE("player_backends - only the installed player's complete graphics choices are offered") {
        using backend = engine::rhi_backend_choice;
        const testing::temp_directory directory = {};
        const auto player = make_player(directory, "player");
        const auto index = [&](std::string_view text) {
            CONJURE_REQUIRE_OK(directory.write_text("player/shaders/index.json", text));
        };
        const std::vector vulkan = {backend::VULKAN};
        std::vector<backend> direct = {};
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            direct.push_back(backend::D3D12);
        }
        auto both = direct;
        both.push_back(backend::VULKAN);
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/a.dxil", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/a.spv", "x"));
        // Loose files from a previous install don't add a choice.
        index(R"({"version":1,"shaders":[{"name":"a","entry":"main","stage":"pixel","spirv":"a.spv","dxil":""}]})");
        CHECK(player_backends(player) == vulkan);
        index(R"({"version":1,"shaders":[{"name":"a","entry":"main","stage":"pixel","spirv":"","dxil":"a.dxil"}]})");
        CHECK(player_backends(player) == direct);
        index(R"({"version":1,"shaders":[
          {"name":"a","entry":"main","stage":"pixel","spirv":"a.spv","dxil":"a.dxil"},
          {"name":"b","entry":"main","stage":"vertex","spirv":"b.spv","dxil":"b.dxil"}]})");
        CHECK(player_backends(player).empty());
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/b.spv", "x"));
        CHECK(player_backends(player) == vulkan);
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/b.dxil", "x"));
        CHECK(player_backends(player) == both);
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/b.spv", ""));
        CHECK(player_backends(player) == direct);
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/b.spv", "x"));
        REQUIRE(std::filesystem::remove(player / engine::export_pipeline::runtime_executable_name()));
        CHECK(player_backends(player).empty());
    }

    TEST_CASE("player_backends - a missing player or unusable shader index has no targets") {
        const testing::temp_directory directory = {};
        CHECK(player_backends(directory.file("absent")).empty());
        const auto player = make_player(directory, "player");
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/a.spv", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("player/outside.spv", "x"));
        for (const auto *text : {
               "{",
               R"({"version":1,"shaders":[]})",
               R"({"version":2,"shaders":[{"name":"a","entry":"main","stage":"pixel","spirv":"a.spv"}]})",
               R"({"version":1,"shaders":[{"name":"a","entry":"main","stage":"unknown","spirv":"a.spv"}]})",
               R"({"version":1,"shaders":[{"name":"a","entry":"main","stage":"pixel","spirv":"../outside.spv"}]})"
             }) {
            CAPTURE(text);
            CONJURE_REQUIRE_OK(directory.write_text("player/shaders/index.json", text));
            CHECK(player_backends(player).empty());
        }
    }

    TEST_CASE("regression - #101 a complete player folder is the default distribution directory") {
        const testing::temp_directory directory = {};
        const std::filesystem::path player = make_player(directory, "player");
        CHECK(missing_player_entry(player).empty());
        CHECK(holds_player(player));
        const core::result<std::filesystem::path> chosen = default_distribution_directory(player);
        REQUIRE(chosen.has_value());
        CHECK(chosen.value() == player);
    }

    TEST_CASE("regression - #101 a player folder without any one of its entries is refused, and the export names it") {
        // An incomplete install exported silently without the runtime, and nothing said why the game could not start.
        for (const std::string &entry : player_entries()) {
            CAPTURE(entry);
            const testing::temp_directory directory = {};
            const std::filesystem::path player = make_player(directory, "player");
            std::filesystem::remove_all(player / entry);
            CHECK(missing_player_entry(player) == entry);
            CHECK_FALSE(holds_player(player));
            const core::result<std::filesystem::path> chosen = default_distribution_directory(player);
            CONJURE_CHECK_ERROR(chosen, protocol_error_code::PATH_NOT_FOUND);
            if (!chosen.has_value()) {
                CHECK(chosen.get_error().message().find(std::format("has no {}", entry)) != std::string::npos);
                CHECK(chosen.get_error().message().find("reinstall Conjure") != std::string::npos);
            }
        }
    }

    TEST_CASE("regression - #101 a player folder whose shaders/ is a file, or that is a file itself, is refused") {
        const testing::temp_directory directory = {};
        const std::filesystem::path player = make_player(directory, "player");
        std::filesystem::remove_all(player / "shaders");
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders", "not a folder"));
        CHECK(missing_player_entry(player) == "shaders/index.json");
        CHECK_FALSE(holds_player(player));
        CONJURE_CHECK_ERROR(default_distribution_directory(player), protocol_error_code::PATH_NOT_FOUND);

        CONJURE_REQUIRE_OK(directory.write_text("player_file", "not a folder"));
        const std::filesystem::path file = directory.file("player_file");
        CHECK(missing_player_entry(file) == engine::export_pipeline::runtime_executable_name());
        CONJURE_CHECK_ERROR(default_distribution_directory(file), protocol_error_code::PATH_NOT_FOUND);
    }

    TEST_CASE("regression - #101 without a player folder the export has no default distribution directory") {
        // A build tree: the export copies no runtime and says so in a warning (commands_project.cpp).
        const testing::temp_directory directory = {};
        const core::result<std::filesystem::path> chosen = default_distribution_directory(directory.file("player"));
        REQUIRE(chosen.has_value());
        CHECK(chosen.value().empty());
    }

    TEST_CASE("regression - #101 a player folder reached through a link is accepted") {
        const testing::temp_directory directory = {};
        const std::filesystem::path player = make_player(directory, "installed_player");
        const std::filesystem::path link = directory.file("player");
        // A junction on Windows, which any account can make, a symbolic link elsewhere: the case runs everywhere.
        const std::string linkFailure = testing::link_folder(player, link);
        REQUIRE_MESSAGE(linkFailure.empty(), "cannot link a folder: " << linkFailure);
        CHECK(holds_player(link));
        const core::result<std::filesystem::path> chosen = default_distribution_directory(link);
        REQUIRE(chosen.has_value());
        CHECK(chosen.value() == link);
    }

    TEST_CASE("project_relative_path - without a project a relative path stays as given") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().project() == nullptr);
        const std::filesystem::path given = project_relative_path(editor.context(), std::string_view("out/build"));
        CHECK(given == std::filesystem::path("out/build"));
        CHECK(project_relative_path(editor.context(), std::string_view("")).empty());
    }
}
