#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "conjure/core/hash.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/runtime_loading.h"

#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;

namespace {
    // Built in bin/core_system_libraries by tests/core/system/CMakeLists.txt.
    const std::filesystem::path LIBRARY_PATH = CONJURE_TEST_SHARED_LIBRARY_PATH;

    /// <summary>
    /// Turns the gate on for one case and puts the process defaults back when the case ends: the build's
    /// enforcement, an open startup window and no listing.
    /// </summary>
    class enforced_gate {
        public:
            enforced_gate() {
                runtime_loading::clear_listing();
                runtime_loading::open_startup_window();
                runtime_loading::set_enforced(true);
            }

            ~enforced_gate() {
                runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
                runtime_loading::open_startup_window();
                runtime_loading::clear_listing();
            }

            enforced_gate(const enforced_gate &) = delete;
            enforced_gate &operator=(const enforced_gate &) = delete;
    };

    std::filesystem::path copy_into(const std::filesystem::path &file, const std::filesystem::path &directory) {
        const std::filesystem::path target = directory / file.filename();
        std::error_code failure = {};
        std::filesystem::copy_file(file, target, std::filesystem::copy_options::overwrite_existing, failure);
        REQUIRE_FALSE(static_cast<bool>(failure));
        return target;
    }

    std::string identity_of(const std::filesystem::path &file) {
        result<std::string> identity = runtime_loading::file_identity(file);
        CONJURE_REQUIRE_OK(identity);
        return std::move(identity).value();
    }
}

TEST_SUITE("core/runtime_loading") {
    TEST_CASE("runtime_component - every entry has a name that maps back to it") {
        for (u32 index = 0; index < static_cast<u32>(runtime_component::COUNT); ++index) {
            const runtime_component component = static_cast<runtime_component>(index);
            const std::string_view name = runtime_component_name(component);
            CHECK_FALSE(name.empty());
            REQUIRE(runtime_component_from_name(name).has_value());
            CHECK(runtime_component_from_name(name).value() == component);
        }
        CHECK(runtime_component_name(runtime_component::GAME_MODULE) == "game_module");
        CHECK(runtime_component_name(runtime_component::COUNT).empty());
        CHECK_FALSE(runtime_component_from_name("plugin").has_value());
        CHECK_FALSE(runtime_component_from_name("").has_value());
    }

    TEST_CASE("runtime_loading - nothing is refused while the gate is not enforced") {
        const enforced_gate gate = {};
        runtime_loading::set_enforced(false);
        runtime_loading::close_startup_window();
        runtime_loading::set_listing(std::filesystem::path("/export"), {});
        CHECK_FALSE(runtime_loading::is_enforced());
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::GAME_MODULE, LIBRARY_PATH));
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::COUNT, std::filesystem::path()));
    }

    TEST_CASE("runtime_loading - the closed startup window refuses every component until it opens again") {
        const enforced_gate gate = {};
        CHECK(runtime_loading::is_startup_window_open());
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::GRAPHICS_API_LOADER, "vulkan-1.dll"));

        runtime_loading::close_startup_window();
        CHECK_FALSE(runtime_loading::is_startup_window_open());
        for (u32 index = 0; index < static_cast<u32>(runtime_component::COUNT); ++index) {
            const result<void> admitted =
              runtime_loading::admit(static_cast<runtime_component>(index), std::filesystem::path("x"));
            CONJURE_CHECK_ERROR(admitted, error_code::PERMISSION_DENIED);
            if (!admitted.has_value()) {
                CHECK(admitted.get_error().message().find("only at startup") != std::string::npos);
            }
        }

        runtime_loading::open_startup_window();
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::CSHARP_RUNTIME, "hostfxr"));
        CONJURE_CHECK_ERROR(
          runtime_loading::admit(runtime_component::COUNT, std::filesystem::path()),
          error_code::PERMISSION_DENIED
        );
    }

    TEST_CASE("runtime_loading - an installed listing admits only the listed components, files and identities") {
        const enforced_gate gate = {};
        const testing::temp_directory exported("runtime_loading");
        std::error_code failure = {};
        std::filesystem::create_directories(exported.path() / "modules", failure);
        REQUIRE_FALSE(static_cast<bool>(failure));
        const std::filesystem::path module = copy_into(LIBRARY_PATH, exported.path() / "modules");
        const std::filesystem::path other = exported.path() / ("other" + module.extension().string());
        std::filesystem::copy_file(module, other, failure);
        REQUIRE_FALSE(static_cast<bool>(failure));

        std::vector<runtime_component_listing> listed = {};
        listed.push_back({runtime_component::GAME_MODULE, "modules" / module.filename(), identity_of(module)});
        listed.push_back(
          {runtime_component::GRAPHICS_API_LOADER, {}, std::string(runtime_loading::SYSTEM_IDENTITY)}
        );
        runtime_loading::set_listing(exported.path(), listed);
        REQUIRE(runtime_loading::has_listing());

        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::GAME_MODULE, module));
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::GRAPHICS_API_LOADER, "vulkan-1.dll"));

        // A file the export does not list, even one with the same bytes, and a component it does not list.
        const result<void> unlistedFile = runtime_loading::admit(runtime_component::GAME_MODULE, other);
        CONJURE_CHECK_ERROR(unlistedFile, error_code::PERMISSION_DENIED);
        const result<void> unlisted = runtime_loading::admit(runtime_component::CSHARP_RUNTIME, "hostfxr");
        CONJURE_CHECK_ERROR(unlisted, error_code::PERMISSION_DENIED);
        if (!unlisted.has_value()) {
            CHECK(unlisted.get_error().message().find("does not list") != std::string::npos);
            CHECK(unlisted.get_error().message().find("csharp_runtime") != std::string::npos);
        }

        // The listing changes nothing once the gate is off, and clearing it admits every component (a run from
        // sources, doc 19 D64).
        runtime_loading::clear_listing();
        CHECK_FALSE(runtime_loading::has_listing());
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::CSHARP_RUNTIME, "hostfxr"));
    }

    TEST_CASE("runtime_loading - a listed file whose bytes changed is refused by its identity") {
        const enforced_gate gate = {};
        const testing::temp_directory exported("runtime_loading");
        const std::filesystem::path module = copy_into(LIBRARY_PATH, exported.path());
        std::vector<runtime_component_listing> listed = {};
        listed.push_back({runtime_component::FREETYPE, module.filename(), identity_of(module)});
        runtime_loading::set_listing(exported.path(), listed);
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::FREETYPE, module));

        // Another build's library in the listed place.
        CONJURE_REQUIRE_OK(exported.write_text(module.filename().string(), "not the listed library"));
        const result<void> admitted = runtime_loading::admit(runtime_component::FREETYPE, module);
        CONJURE_CHECK_ERROR(admitted, error_code::PERMISSION_DENIED);
        if (!admitted.has_value()) {
            CHECK(admitted.get_error().message().find("identity") != std::string::npos);
        }

        // The listed file is gone.
        std::error_code failure = {};
        std::filesystem::remove(module, failure);
        REQUIRE_FALSE(static_cast<bool>(failure));
        CHECK_FALSE(runtime_loading::admit(runtime_component::FREETYPE, module).has_value());
    }

    TEST_CASE("runtime_loading - a listed system component never loads from the exported folder") {
        // A framework-dependent export lists the C# runtime as the installed one: a hostfxr placed in the export
        // cannot pass as it (code review of #222).
        const enforced_gate gate = {};
        const testing::temp_directory exported("runtime_loading");
        const testing::temp_directory installed("runtime_loading_system");
        CONJURE_REQUIRE_OK(exported.write_text("managed/hostfxr.dll", "planted"));
        CONJURE_REQUIRE_OK(installed.write_text("host/fxr/9.0.0/hostfxr.dll", "installed"));
        std::vector<runtime_component_listing> listed = {};
        listed.push_back({runtime_component::CSHARP_RUNTIME, {}, std::string(runtime_loading::SYSTEM_IDENTITY)});
        runtime_loading::set_listing(exported.path(), listed);

        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::CSHARP_RUNTIME, std::filesystem::path()));
        CONJURE_CHECK_OK(runtime_loading::admit(runtime_component::CSHARP_RUNTIME, "hostfxr.dll"));
        CONJURE_CHECK_OK(
          runtime_loading::admit(runtime_component::CSHARP_RUNTIME, installed.file("host/fxr/9.0.0/hostfxr.dll"))
        );
        for (const std::filesystem::path &inside : {
               exported.file("managed/hostfxr.dll"),
               exported.path() / "managed" / ".." / "managed" / "hostfxr.dll",
               exported.path() / "not_yet_there.dll",
             }) {
            const result<void> admitted = runtime_loading::admit(runtime_component::CSHARP_RUNTIME, inside);
            CONJURE_CHECK_ERROR(admitted, error_code::PERMISSION_DENIED);
            if (!admitted.has_value()) {
                CHECK(admitted.get_error().message().find("system component") != std::string::npos);
            }
        }
    }

    TEST_CASE("runtime_loading - file_identity is the FNV-1a 64 of the bytes") {
        const testing::temp_directory directory("runtime_loading");
        CONJURE_REQUIRE_OK(directory.write_text("component.bin", "conjure"));
        const std::string expected = std::format("fnv1a64:{:016x}", hash::fnv1a64(std::string_view("conjure")));
        CHECK(identity_of(directory.file("component.bin")) == expected);

        CONJURE_REQUIRE_OK(directory.write_text("empty.bin", ""));
        const std::string emptyIdentity = std::format("fnv1a64:{:016x}", hash::FNV1A64_OFFSET_BASIS);
        CHECK(identity_of(directory.file("empty.bin")) == emptyIdentity);

        // Larger than one read chunk: the hash runs on across the chunks.
        const std::string large(200 * 1024 + 7, 'q');
        CONJURE_REQUIRE_OK(directory.write_text("large.bin", large));
        CHECK(identity_of(directory.file("large.bin")) == std::format("fnv1a64:{:016x}", hash::fnv1a64(large)));

        CONJURE_CHECK_ERROR(runtime_loading::file_identity(directory.file("missing.bin")), error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(runtime_loading::file_identity(directory.path()), error_code::NOT_FOUND);
    }
}
