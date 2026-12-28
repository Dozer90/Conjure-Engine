#include "conjure/testing/doctest.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/platform/user_directories.h"
#include "platform/user_directories_internal.h"

#include <filesystem>
#include <string>
#include <string_view>

// user_directories.h (docs/design/11_platform.md P16): the per-user configuration folder and the folder of a person's
// own files. The rule of every operating system is checked on every host through the pure resolvers, with the
// environment given as values (tests never read the environment); the public functions are checked for the shape of
// their answers only.

using namespace conjure;
using namespace conjure::platform;
using namespace conjure::platform::detail;

namespace {
    /// <summary>
    /// A path from UTF-8 text, through char8_t so the host's narrow code page plays no part.
    /// </summary>
    [[nodiscard]] std::filesystem::path utf8_path(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    /// <summary>
    /// The generic (forward-slash) spelling of a path as UTF-8 bytes.
    /// </summary>
    [[nodiscard]] std::string generic_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// The resolver's answer in generic UTF-8, or "" when it failed (the case then fails too).
    /// </summary>
    [[nodiscard]] std::string resolved(user_config_convention convention, const user_config_environment &environment) {
        const core::result<std::filesystem::path> directory = resolve_user_config_directory(convention, environment);
        REQUIRE_MESSAGE(directory.has_value(), testing::describe_error(directory));
        return generic_utf8(directory.value());
    }
}

TEST_SUITE("platform/user_directories") {

    TEST_CASE("user_config_directory - answers an absolute, lexically normal Conjure folder or NOT_FOUND") {
        const core::result<std::filesystem::path> directory = user_config_directory();
        if (!directory.has_value()) {
            // A machine with no home at all (a stripped service environment) is the one allowed failure.
            CHECK(directory.get_error().is(core::error_code::NOT_FOUND));
            return;
        }
        const std::filesystem::path &path = directory.value();
        CHECK(path.is_absolute());
        CHECK(path == path.lexically_normal());
        const std::string name = generic_utf8(path.filename());
        CHECK((name == "Conjure" || name == "conjure"));
    }

    TEST_CASE("user_config_directory - two calls give the same folder") {
        const core::result<std::filesystem::path> first = user_config_directory();
        const core::result<std::filesystem::path> second = user_config_directory();
        REQUIRE(first.has_value() == second.has_value());
        if (first.has_value()) {
            CHECK(first.value() == second.value());
        }
    }

    TEST_CASE("resolve_user_config_directory - Windows uses APPDATA") {
        user_config_environment environment = {};
        environment.appData = utf8_path("C:/Users/Jo/AppData/Roaming");
        environment.userProfile = utf8_path("C:/Users/Other");
        CHECK(resolved(user_config_convention::WINDOWS, environment) == "C:/Users/Jo/AppData/Roaming/Conjure");
    }

    TEST_CASE("resolve_user_config_directory - Windows accepts backslashes, a trailing separator and UNC folders") {
        user_config_environment environment = {};
        environment.appData = utf8_path("C:\\Users\\Jo\\AppData\\Roaming\\");
        const core::result<std::filesystem::path> backslashed = resolve_user_config_directory(
          user_config_convention::WINDOWS,
          environment
        );
        REQUIRE(backslashed.has_value());
        CHECK(generic_utf8(backslashed.value().filename()) == "Conjure");

        // How a host spells the two leading separators after normalising differs (a POSIX host merges them), the
        // folder below them does not.
        environment.appData = utf8_path("//server/profiles/jo/AppData/Roaming");
        const std::string unc = resolved(user_config_convention::WINDOWS, environment);
        CHECK(unc.ends_with("/server/profiles/jo/AppData/Roaming/Conjure"));
    }

    TEST_CASE("resolve_user_config_directory - Windows falls back to USERPROFILE when APPDATA is unset or relative") {
        user_config_environment environment = {};
        environment.userProfile = utf8_path("D:/Profiles/Jo");
        CHECK(resolved(user_config_convention::WINDOWS, environment) == "D:/Profiles/Jo/AppData/Roaming/Conjure");

        // A drive-relative ("C:Roaming"), root-relative ("/Roaming") or plain relative value is no folder.
        for (const std::string_view relative : {"AppData/Roaming", "C:Roaming", "/Users/Jo/AppData/Roaming"}) {
            CAPTURE(relative);
            environment.appData = utf8_path(relative);
            CHECK(resolved(user_config_convention::WINDOWS, environment) == "D:/Profiles/Jo/AppData/Roaming/Conjure");
        }
    }

    TEST_CASE("resolve_user_config_directory - Windows without an absolute APPDATA or USERPROFILE is NOT_FOUND") {
        user_config_environment environment = {};
        CONJURE_CHECK_ERROR(
          resolve_user_config_directory(user_config_convention::WINDOWS, environment),
          core::error_code::NOT_FOUND
        );
        environment.appData = utf8_path("Roaming");
        environment.userProfile = utf8_path("Jo");
        // The POSIX members play no part in the Windows rule.
        environment.home = utf8_path("/home/jo");
        CONJURE_CHECK_ERROR(
          resolve_user_config_directory(user_config_convention::WINDOWS, environment),
          core::error_code::NOT_FOUND
        );
    }

    TEST_CASE("resolve_user_config_directory - XDG uses an absolute XDG_CONFIG_HOME") {
        user_config_environment environment = {};
        environment.xdgConfigHome = utf8_path("/srv/config");
        environment.home = utf8_path("/home/jo");
        CHECK(resolved(user_config_convention::XDG, environment) == "/srv/config/conjure");
    }

    TEST_CASE("resolve_user_config_directory - XDG defaults to ~/.config when XDG_CONFIG_HOME is unset or relative") {
        user_config_environment environment = {};
        environment.home = utf8_path("/home/jo");
        CHECK(resolved(user_config_convention::XDG, environment) == "/home/jo/.config/conjure");

        // The XDG Base Directory specification: a relative path in the variable is invalid and ignored.
        environment.xdgConfigHome = utf8_path("relative/config");
        CHECK(resolved(user_config_convention::XDG, environment) == "/home/jo/.config/conjure");
        environment.xdgConfigHome = utf8_path("C:/config");
        CHECK(resolved(user_config_convention::XDG, environment) == "/home/jo/.config/conjure");
    }

    TEST_CASE("resolve_user_config_directory - XDG takes the user database's home when HOME is unset or relative") {
        user_config_environment environment = {};
        environment.accountHome = utf8_path("/var/lib/jo");
        CHECK(resolved(user_config_convention::XDG, environment) == "/var/lib/jo/.config/conjure");
        environment.home = utf8_path("jo");
        CHECK(resolved(user_config_convention::XDG, environment) == "/var/lib/jo/.config/conjure");
        environment.home = utf8_path("/home/jo");
        CHECK(resolved(user_config_convention::XDG, environment) == "/home/jo/.config/conjure");
    }

    TEST_CASE("resolve_user_config_directory - XDG without any absolute home is NOT_FOUND") {
        user_config_environment environment = {};
        CONJURE_CHECK_ERROR(
          resolve_user_config_directory(user_config_convention::XDG, environment),
          core::error_code::NOT_FOUND
        );
        environment.home = utf8_path("jo");
        environment.accountHome = utf8_path("");
        environment.appData = utf8_path("C:/Users/Jo/AppData/Roaming");
        CONJURE_CHECK_ERROR(
          resolve_user_config_directory(user_config_convention::XDG, environment),
          core::error_code::NOT_FOUND
        );
    }

    TEST_CASE("resolve_user_config_directory - macOS uses Library/Application Support and ignores XDG_CONFIG_HOME") {
        user_config_environment environment = {};
        environment.home = utf8_path("/Users/jo");
        environment.xdgConfigHome = utf8_path("/Users/jo/.config");
        CHECK(resolved(user_config_convention::MACOS, environment) == "/Users/jo/Library/Application Support/Conjure");

        environment.home.clear();
        environment.accountHome = utf8_path("/Users/account");
        CHECK(
          resolved(user_config_convention::MACOS, environment) == "/Users/account/Library/Application Support/Conjure"
        );

        environment.accountHome.clear();
        CONJURE_CHECK_ERROR(
          resolve_user_config_directory(user_config_convention::MACOS, environment),
          core::error_code::NOT_FOUND
        );
    }

    TEST_CASE("resolve_user_config_directory - a user name outside ASCII survives every rule") {
        user_config_environment environment = {};
        environment.appData = utf8_path("C:/Users/J\xC3\xBCrgen \xC3\x85ngstr\xC3\xB6m/AppData/Roaming");
        CHECK(
          resolved(user_config_convention::WINDOWS, environment) ==
          "C:/Users/J\xC3\xBCrgen \xC3\x85ngstr\xC3\xB6m/AppData/Roaming/Conjure"
        );

        environment.home = utf8_path("/home/\xD0\xB4\xD0\xBC\xD0\xB8\xD1\x82\xD1\x80\xD0\xB8\xD0\xB9");
        CHECK(
          resolved(user_config_convention::XDG, environment) ==
          "/home/\xD0\xB4\xD0\xBC\xD0\xB8\xD1\x82\xD1\x80\xD0\xB8\xD0\xB9/.config/conjure"
        );

        environment.home = utf8_path("/Users/\xE5\xB1\xB1\xE7\x94\xB0");
        CHECK(
          resolved(user_config_convention::MACOS, environment) ==
          "/Users/\xE5\xB1\xB1\xE7\x94\xB0/Library/Application Support/Conjure"
        );
    }

    TEST_CASE("resolve_user_config_directory - the answer is lexically normal") {
        user_config_environment environment = {};
        environment.xdgConfigHome = utf8_path("/home/jo//config/./settings/../");
        CHECK(resolved(user_config_convention::XDG, environment) == "/home/jo/config/conjure");
        environment.xdgConfigHome.clear();
        environment.home = utf8_path("/home/jo/");
        CHECK(resolved(user_config_convention::XDG, environment) == "/home/jo/.config/conjure");
    }

    TEST_CASE("user_documents_directory - #469 answers an absolute, lexically normal folder or NOT_FOUND") {
        const core::result<std::filesystem::path> directory = user_documents_directory();
        if (!directory.has_value()) {
            CHECK(directory.get_error().is(core::error_code::NOT_FOUND));
            return;
        }
        CHECK(directory.value().is_absolute());
        CHECK(directory.value() == directory.value().lexically_normal());
    }

    TEST_CASE("resolve_user_documents_directory - #469 each system's folder of a person's own files") {
        const auto documents = [](user_config_convention convention, const user_config_environment &environment) {
            const auto folder = resolve_user_documents_directory(convention, environment);
            return folder.has_value() ? generic_utf8(folder.value()) : std::string();
        };
        user_config_environment environment = {};
        environment.userProfile = utf8_path("C:/Users/Jo");
        CHECK(documents(user_config_convention::WINDOWS, environment) == "C:/Users/Jo/Documents");
        // Where the person moved it, before the place it usually has.
        environment.documents = utf8_path("D:/Papers");
        CHECK(documents(user_config_convention::WINDOWS, environment) == "D:/Papers");
        environment.home = utf8_path("/home/jo");
        CHECK(documents(user_config_convention::XDG, environment) == "/home/jo");
        environment.home = utf8_path("/Users/jo");
        CHECK(documents(user_config_convention::MACOS, environment) == "/Users/jo/Documents");
        environment.home = utf8_path("jo");
        environment.accountHome = utf8_path("/srv/jo");
        CHECK(documents(user_config_convention::XDG, environment) == "/srv/jo");
        for (const user_config_convention convention :
             {user_config_convention::WINDOWS, user_config_convention::XDG, user_config_convention::MACOS}) {
            const core::result<std::filesystem::path> none = resolve_user_documents_directory(convention, {});
            REQUIRE_FALSE(none.has_value());
            CHECK(none.get_error().is(core::error_code::NOT_FOUND));
        }
    }

    TEST_CASE("is_absolute_for - judges a path by the convention's operating system, not by the host") {
        CHECK(is_absolute_for(user_config_convention::XDG, utf8_path("/home/jo")));
        CHECK(is_absolute_for(user_config_convention::MACOS, utf8_path("/Users/jo")));
        CHECK_FALSE(is_absolute_for(user_config_convention::XDG, utf8_path("home/jo")));
        CHECK_FALSE(is_absolute_for(user_config_convention::XDG, utf8_path("C:/Users/jo")));
        CHECK_FALSE(is_absolute_for(user_config_convention::XDG, {}));

        CHECK(is_absolute_for(user_config_convention::WINDOWS, utf8_path("C:/Users/jo")));
        CHECK(is_absolute_for(user_config_convention::WINDOWS, utf8_path("c:\\Users\\jo")));
        CHECK(is_absolute_for(user_config_convention::WINDOWS, utf8_path("\\\\server\\share")));
        CHECK(is_absolute_for(user_config_convention::WINDOWS, utf8_path("\\\\?\\C:\\Users")));
        CHECK_FALSE(is_absolute_for(user_config_convention::WINDOWS, utf8_path("/Users/jo")));
        CHECK_FALSE(is_absolute_for(user_config_convention::WINDOWS, utf8_path("C:")));
        CHECK_FALSE(is_absolute_for(user_config_convention::WINDOWS, utf8_path("C:Users")));
        CHECK_FALSE(is_absolute_for(user_config_convention::WINDOWS, utf8_path("1:/Users")));
        CHECK_FALSE(is_absolute_for(user_config_convention::WINDOWS, utf8_path("\\\\")));
        CHECK_FALSE(is_absolute_for(user_config_convention::WINDOWS, {}));
    }
}
