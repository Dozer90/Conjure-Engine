#include "conjure/engine/export.h"

#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    // engine/src/engine/CMakeLists.txt reads sdk.version of global.json at the repository root into the definition.
    constexpr std::string_view REQUIRED_VERSION = CONJURE_DOTNET_SDK_VERSION;

    // Microsoft's official download page of a .NET release; the release ("10.0") completes it.
    constexpr std::string_view DOWNLOAD_PAGE_PREFIX = "https://dotnet.microsoft.com/download/dotnet/";

    // The most of dotnet's own output a message quotes: its explanation of a missing SDK is a few lines long.
    constexpr usize QUOTED_OUTPUT_LIMIT = 1000;

    /// <summary>
    /// The three numbers a version starts with and whether a prerelease suffix ('-') follows them.
    /// </summary>
    struct sdk_version {
        std::array<u32, 3> numbers = {};
        bool prerelease = false;
    };

    /// <summary>
    /// Reads "<major>.<minor>.<patch>" at the start of 'text', optionally followed by a '-' (prerelease) or '+'
    /// (build metadata) suffix; false for anything else.
    /// </summary>
    [[nodiscard]] bool parse_version(std::string_view text, sdk_version &parsed) noexcept {
        const char *cursor = text.data();
        const char *const end = text.data() + text.size();
        for (usize index = 0; index < parsed.numbers.size(); ++index) {
            if (index > 0) {
                if (cursor == end || *cursor != '.') {
                    return false;
                }
                ++cursor;
            }
            // from_chars accepts neither a sign nor whitespace, so each number is digits only.
            const std::from_chars_result read = std::from_chars(cursor, end, parsed.numbers[index]);
            if (read.ec != std::errc{}) {
                return false;
            }
            cursor = read.ptr;
        }
        if (cursor == end) {
            return true;
        }
        if (*cursor == '-') {
            parsed.prerelease = true;
            return true;
        }
        return *cursor == '+';
    }

    /// <summary>
    /// The major and minor version of the required SDK ("10.0"), which names its release.
    /// </summary>
    [[nodiscard]] std::string_view required_release() noexcept {
        const usize firstDot = REQUIRED_VERSION.find('.');
        const usize secondDot = REQUIRED_VERSION.find('.', firstDot + 1);
        return REQUIRED_VERSION.substr(0, secondDot);
    }

    /// <summary>
    /// The end of dotnet's output without surrounding whitespace, at most QUOTED_OUTPUT_LIMIT bytes.
    /// </summary>
    [[nodiscard]] std::string quoted_output(std::string_view output) {
        std::string_view text = core::str::trim(output);
        if (text.size() > QUOTED_OUTPUT_LIMIT) {
            text = text.substr(text.size() - QUOTED_OUTPUT_LIMIT);
        }
        return std::string(text);
    }

    [[nodiscard]] core::error missing_sdk(std::string_view detail) {
        return core::error(core::error_code::DEPENDENCY_FAILURE, missing_dotnet_sdk_message(detail));
    }

    // What marks a scripts project that already references Conjure.Ui (by its simple name, or by a full name with a
    // version), and the start of the Conjure.Managed reference the game template has had from the first version on
    // (managed/Conjure.Templates/Game/Game.csproj).
    constexpr std::string_view GAME_PROJECT_UI_INCLUDE = "Include=\"Conjure.Ui\"";
    constexpr std::string_view GAME_PROJECT_UI_INCLUDE_FULL_NAME = "Include=\"Conjure.Ui,";
    constexpr std::string_view GAME_PROJECT_MANAGED_REFERENCE = "<Reference Include=\"Conjure.Managed\"";
    constexpr std::string_view GAME_PROJECT_REFERENCE_START = "<Reference";
    constexpr std::string_view GAME_PROJECT_REFERENCE_END = "</Reference>";
    constexpr std::string_view GAME_PROJECT_ITEM_GROUP_END = "</ItemGroup>";
    constexpr std::string_view GAME_PROJECT_END = "</Project>";
    constexpr std::string_view XML_COMMENT_START = "<!--";
    constexpr std::string_view XML_COMMENT_END = "-->";

    /// <summary>
    /// The first 'needle' in 'text' at or after 'from' that is not inside an XML comment; npos when there is none.
    /// 'from' must lie outside a comment. A comment that never ends runs to the end of the text. A project file a
    /// person edited can hold a reference they commented out, which names nothing MSBuild reads.
    /// </summary>
    [[nodiscard]] usize find_outside_comments(std::string_view text, std::string_view needle, usize from) {
        usize at = from;
        while (at <= text.size()) {
            const usize found = text.find(needle, at);
            const usize comment = text.find(XML_COMMENT_START, at);
            if (found == std::string_view::npos || found < comment) {
                return found;
            }
            const usize commentEnd = text.find(XML_COMMENT_END, comment + XML_COMMENT_START.size());
            if (commentEnd == std::string_view::npos) {
                return std::string_view::npos;
            }
            at = commentEnd + XML_COMMENT_END.size();
        }
        return std::string_view::npos;
    }

    /// <summary>
    /// The last 'needle' in 'text' that is not inside an XML comment; npos when there is none.
    /// </summary>
    [[nodiscard]] usize rfind_outside_comments(std::string_view text, std::string_view needle) {
        usize last = std::string_view::npos;
        usize found = find_outside_comments(text, needle, 0);
        while (found != std::string_view::npos) {
            last = found;
            found = find_outside_comments(text, needle, found + needle.size());
        }
        return last;
    }

    // Where an XML start tag ends: one past its '>', and whether it closes itself ("/>").
    struct start_tag_end {
        usize end = 0;
        bool selfClosing = false;
    };

    /// <summary>
    /// The end of the start tag whose attributes begin at 'from'. A '>' inside a quoted attribute value does not end
    /// it. Nothing when the tag never ends.
    /// </summary>
    [[nodiscard]] std::optional<start_tag_end> find_start_tag_end(std::string_view text, usize from) {
        char quote = '\0';
        for (usize at = from; at < text.size(); ++at) {
            const char character = text[at];
            if (quote != '\0') {
                if (character == quote) {
                    quote = '\0';
                }
                continue;
            }
            if (character == '"' || character == '\'') {
                quote = character;
                continue;
            }
            if (character == '>') {
                return start_tag_end{at + 1, at > from && text[at - 1] == '/'};
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// One past the end of the Reference element whose start tag begins at 'managed' (outside a comment): its "/>"
    /// when it closes itself, else its &lt;/Reference&gt;. npos when the element does not end before another
    /// Reference or the end of its ItemGroup, as in a garbled or truncated file: the reference then goes nowhere near
    /// it, since its first &lt;/Reference&gt; after it may close another element in another ItemGroup.
    /// </summary>
    [[nodiscard]] usize managed_reference_end(std::string_view text, usize managed) {
        const std::optional<start_tag_end> startTag =
          find_start_tag_end(text, managed + GAME_PROJECT_MANAGED_REFERENCE.size());
        if (!startTag.has_value()) {
            return std::string_view::npos;
        }
        if (startTag->selfClosing) {
            return startTag->end;
        }
        const usize close = find_outside_comments(text, GAME_PROJECT_REFERENCE_END, startTag->end);
        if (close == std::string_view::npos) {
            return std::string_view::npos;
        }
        const std::string_view content = text.substr(startTag->end, close - startTag->end);
        if (find_outside_comments(content, GAME_PROJECT_REFERENCE_START, 0) != std::string_view::npos ||
            find_outside_comments(content, GAME_PROJECT_ITEM_GROUP_END, 0) != std::string_view::npos) {
            return std::string_view::npos;
        }
        return close + GAME_PROJECT_REFERENCE_END.size();
    }

    /// <summary>
    /// The path with '/' separators as UTF-8, for messages: generic_string() would give the ANSI code page on
    /// Windows.
    /// </summary>
    [[nodiscard]] std::string game_project_display_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Public functions

std::string_view conjure::engine::required_dotnet_sdk_version() noexcept {
    return REQUIRED_VERSION;
}

std::string conjure::engine::dotnet_sdk_download_page() {
    return std::string(DOWNLOAD_PAGE_PREFIX) + std::string(required_release());
}

bool conjure::engine::is_usable_dotnet_sdk_version(std::string_view version) noexcept {
    sdk_version found = {};
    if (!parse_version(core::str::trim(version), found)) {
        return false;
    }
    sdk_version required = {};
    if (!parse_version(REQUIRED_VERSION, required)) {
        return false;
    }
    if (found.numbers != required.numbers) {
        return found.numbers > required.numbers;
    }
    return !found.prerelease;
}

std::string conjure::engine::missing_dotnet_sdk_message(std::string_view detail) {
    return std::format(
      "no usable .NET SDK: {}. Building the game's managed code needs the .NET SDK {} or later (the version the "
      "engine's global.json names); install it from Microsoft's download page {}",
      detail,
      REQUIRED_VERSION,
      dotnet_sdk_download_page()
    );
}

std::string conjure::engine::deep_build_folder_message(const std::filesystem::path &folder, std::string_view name) {
    if (core::can_start_process_in(folder)) {
        return {};
    }
    std::error_code ignored = {};
    return std::format(
      "The {} is {} characters long. Windows starts no build tool in a folder longer than {}. Move the project to a "
      "shorter path.",
      name,
      std::filesystem::absolute(folder, ignored).native().size(),
      core::MAX_WINDOWS_WORKING_DIRECTORY
    );
}

core::result<std::string> conjure::engine::find_dotnet_sdk(
  std::string_view dotnet,
  const std::filesystem::path &workingDirectory,
  f64 timeoutSeconds,
  const std::stop_token &stop
) {
    std::string tooDeep = deep_build_folder_message(workingDirectory);
    if (!tooDeep.empty()) {
        return core::error(core::error_code::UNSUPPORTED, std::move(tooDeep));
    }
    core::process_desc desc = {};
    desc.executable = std::string(dotnet);
    desc.arguments = {"--version"};
    desc.workingDirectory = workingDirectory;
    desc.timeoutSeconds = timeoutSeconds;
    desc.mergeStderr = true;
    // The same quiet environment as every other dotnet command of the engine: no telemetry, no first-run banner.
    desc.environment = {{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}};
    const core::result<core::process_result> ran = core::process::run(desc, stop);
    if (!ran.has_value()) {
        return missing_sdk(std::format("'{}' could not be started ({})", dotnet, ran.get_error().message()));
    }
    const core::process_result &result = ran.value();
    if (result.timedOut) {
        return missing_sdk(std::format("'{} --version' did not answer within {} s", dotnet, timeoutSeconds));
    }
    if (result.exitCode != 0) {
        return missing_sdk(std::format(
          "'{} --version' exited with {}: {}",
          dotnet,
          result.exitCode,
          quoted_output(result.standardOutput)
        ));
    }
    // dotnet prints the version alone; a first-run notice, should one appear despite DOTNET_NOLOGO, comes before it.
    const std::vector<std::string_view> lines = core::str::split_lines(core::str::trim(result.standardOutput));
    const std::string_view version = lines.empty() ? std::string_view() : core::str::trim(lines.back());
    if (!is_usable_dotnet_sdk_version(version)) {
        return missing_sdk(std::format("'{} --version' reports the SDK '{}'", dotnet, version));
    }
    return std::string(version);
}

core::result<std::optional<std::string>> conjure::engine::game_project_with_ui_reference(std::string_view text) {
    if (find_outside_comments(text, GAME_PROJECT_UI_INCLUDE, 0) != std::string_view::npos ||
        find_outside_comments(text, GAME_PROJECT_UI_INCLUDE_FULL_NAME, 0) != std::string_view::npos) {
        return std::optional<std::string>();
    }
    const std::string_view eol = text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
    const usize managed = find_outside_comments(text, GAME_PROJECT_MANAGED_REFERENCE, 0);
    const usize at = managed == std::string_view::npos ? managed : managed_reference_end(text, managed);
    if (at != std::string_view::npos) {
        // rfind answers npos for a reference on the first line, and npos + 1 wraps to its start.
        const usize lineStart = text.rfind('\n', managed) + 1;
        // Only the line's leading blanks: a hand-edited line can open its ItemGroup before the reference.
        const std::string_view before = text.substr(lineStart, managed - lineStart);
        const std::string indent = std::string(before.substr(0, before.find_first_not_of(" \t")));
        const std::string block = std::format(
          "{0}{1}<Reference Include=\"Conjure.Ui\">"
          "{0}{1}  <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>"
          "{0}{1}  <Private>false</Private>"
          "{0}{1}</Reference>",
          eol,
          indent
        );
        return std::optional<std::string>(std::string(text.substr(0, at)) + block + std::string(text.substr(at)));
    }
    const usize end = rfind_outside_comments(text, GAME_PROJECT_END);
    if (end == std::string_view::npos) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "the scripts project has neither a complete Conjure.Managed reference nor a </Project>: the Conjure.Ui "
          "reference cannot be added"
        );
    }
    const std::string block = std::format(
      "  <ItemGroup>"
      "{0}    <Reference Include=\"Conjure.Ui\">"
      "{0}      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>"
      "{0}      <Private>false</Private>"
      "{0}    </Reference>"
      "{0}  </ItemGroup>{0}",
      eol
    );
    return std::optional<std::string>(std::string(text.substr(0, end)) + block + std::string(text.substr(end)));
}

core::result<bool> conjure::engine::add_ui_reference_to_game_project(const std::filesystem::path &project) {
    // symlink_status: replacing a link would turn it into a file of its own and leave its target as it was.
    std::error_code probe = {};
    const std::filesystem::file_status status = std::filesystem::symlink_status(core::native_path(project), probe);
    if (status.type() != std::filesystem::file_type::regular) {
        return false;
    }
    // The folder is the root the file is read through; a bare file name has none of its own.
    const std::filesystem::path absolute = std::filesystem::absolute(project, probe);
    if (probe) {
        return core::error(
          core::error_code::IO_FAILURE,
          std::format("cannot read '{}': {}", game_project_display_path(project), core::system_error_message(probe))
        );
    }
    const std::u8string name = absolute.filename().generic_u8string();
    core::vfs::native_file_system folder(absolute.parent_path(), true);
    const core::result<std::vector<std::byte>> loaded = folder.read_file(std::string(name.begin(), name.end()));
    if (!loaded.has_value()) {
        return core::error(
          core::error_code::IO_FAILURE,
          std::format("cannot read '{}': {}", game_project_display_path(project), loaded.get_error().message())
        );
    }
    const std::vector<std::byte> &bytes = loaded.value();
    const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (find_outside_comments(text, GAME_PROJECT_MANAGED_REFERENCE, 0) == std::string_view::npos) {
        return false;
    }
    // A file with nowhere to put the reference (a truncated or garbled one) is left for the build to report.
    const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(text);
    if (!updated.has_value() || !updated.value().has_value()) {
        return false;
    }
    const std::string &updatedText = *updated.value();
    const core::result<void> written =
      core::vfs::write_native_file_atomic(project, std::as_bytes(std::span(updatedText)));
    if (!written.has_value()) {
        return core::error(
          core::error_code::IO_FAILURE,
          std::format("cannot write '{}': {}", game_project_display_path(project), written.get_error().message())
        );
    }
    return true;
}
