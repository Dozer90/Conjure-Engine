#include "engine/game_icon.h"

#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/vfs/native_file_system.h"

#include <format>

using namespace conjure;
using namespace conjure::engine;

namespace {
#if CONJURE_PLATFORM_LINUX
    // Only Name contains user text. Keep executable, icon and file names free of quotes, field codes and paths.
    [[nodiscard]] std::string desktop_name(std::string_view name) {
        std::string escaped = {};
        for (const char c : name) {
            switch (c) {
                case '\\': escaped += "\\\\"; break;
                case '\n': escaped += "\\n"; break;
                case '\r': escaped += "\\r"; break;
                case '\t': escaped += "\\t"; break;
                case ' ': escaped += "\\s"; break;
                default: escaped += static_cast<u8>(c) < 32 ? '?' : c; break;
            }
        }
        return escaped;
    }

    [[nodiscard]] core::status write_launcher(
      core::vfs::native_file_system &files,
      std::string_view name,
      std::vector<std::string> &written
    ) {
        const auto id = game_icon::launcher_id(name);
        const auto desktop = id + ".desktop";
        CONJURE_TRY(files.write_text_file(desktop, std::format(
          "[Desktop Entry]\nType=Application\nName={}\nTerminal=false\nExec={}\nIcon={}\nStartupWMClass={}\n",
          desktop_name(name), id, id, id
        )));
        CONJURE_TRY(files.write_text_file("INSTALL.txt", std::format(
          "Add the game to your Linux applications menu\n\n"
          "1. Keep the game folder together in its final location. Make the game program at the top of that folder\n"
          "   executable. Link it by its absolute path into a folder on your desktop session's PATH, such as\n"
          "   ~/.local/bin, under the name {0}.\n"
          "2. Use $XDG_DATA_HOME (normally ~/.local/share) for the following destinations. Create missing folders.\n"
          "   For each N.png here, copy it to icons/hicolor/NxN/apps/{0}.png, replacing N with the size\n"
          "   in the filename. For example, 48.png goes under icons/hicolor/48x48/apps/.\n"
          "3. Copy {0}.desktop into applications/. Sign out and back in if the menu hasn't refreshed.\n\n"
          "Don't replace files from another game. If you move this game, update the link in step 1.\n", id
        )));
        written.push_back(desktop);
        written.emplace_back("INSTALL.txt");
        return core::status::success();
    }
#endif

    [[nodiscard]] core::status write_icons(
      const std::filesystem::path &output,
      const project &game,
      std::span<const core::image> icons,
      std::vector<std::string> &written,
      const std::function<bool()> &proceed
    ) {
        // A sibling of new/, never included in the move. The export owns and cleans this scratch space.
        const auto temporary = output.parent_path() / "pictures";
        CONJURE_TRY(core::vfs::create_native_directory(temporary));
        core::vfs::native_file_system files(temporary);
        for (const auto &icon : icons) {
            if (!proceed()) {
                return core::make_error(core::error_code::CANCELLED, "stopped copying the window icons");
            }
            const auto name = std::format("{}.png", icon.width());
            CONJURE_TRY_ASSIGN(const auto bytes, icon.encode_png());
            CONJURE_TRY(files.write_file(name, bytes));
            written.push_back(name);
        }
#if CONJURE_PLATFORM_LINUX
        CONJURE_TRY(write_launcher(files, game.game_name(), written));
#else
        (void) game;
#endif
        if (!proceed()) {
            return core::make_error(core::error_code::CANCELLED, "stopped before publishing the window icons");
        }
        return core::vfs::move_native_entry(temporary, output / "cooked/icons");
    }
}

std::string game_icon::launcher_id(std::string_view name) {
    return std::format("conjure-game-{:016x}", core::hash::fnv1a64(name));
}

void game_icon::stage(
  const project &game,
  const std::filesystem::path &output,
  export_report &report,
  const std::function<bool()> &proceed,
  [[maybe_unused]] core::clock &clock
) {
    if (!proceed()) {
        return;
    }
    const auto icons = pictures(game, report.warnings);
    std::vector<std::string> written = {};
    const auto saved = write_icons(output, game, icons, written, proceed);
    if (!saved) {
        if (!saved.get_error().is(core::error_code::CANCELLED)) {
            report.warnings.push_back(std::format(
              "Couldn't save the game icon for '{}': {}. Using Conjure's window icon.",
              report.runtimeFile, saved.get_error().message()
            ));
        }
        return;
    }
    for (const auto &name : written) {
        report.copiedFiles.push_back("cooked/icons/" + name);
    }
#if CONJURE_PLATFORM_WINDOWS
    const auto &file = report.runtimeFile;
    const auto program = output / std::u8string(file.begin(), file.end());
    const auto result = embed(program, icons, proceed, clock);
    if (!result && !result.get_error().is(core::error_code::CANCELLED)) {
        report.warnings.push_back(std::format(
          "Couldn't set the file icon for '{}': {}. The file icon stays unchanged. The window uses the game icon.",
          file, result.get_error().message()
        ));
    }
#endif
}
