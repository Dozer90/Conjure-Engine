#include "conjure/editor/theme_library.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"

#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The theme library (docs/design/04_editor.md 3.15): the built-ins, the user themes folder and the active theme.
// Every file access goes through a native_file_system over the themes folder: its write_file_atomic means a theme
// file is never seen half written by this editor or another one watching the same folder.

namespace conjure::editor {

    namespace {
        // A file name the watch numbers past this many collisions is not worth looking for.
        constexpr u32 MAX_FILE_NAME_NUMBER = 1000;

        /// <summary>
        /// "ocean" for "ocean.conjure-theme.json": the name a file that holds no usable name is listed under.
        /// </summary>
        [[nodiscard]] std::string file_stem(std::string_view fileName) {
            if (core::str::iends_with(fileName, THEME_FILE_EXTENSION)) {
                fileName.remove_suffix(THEME_FILE_EXTENSION.size());
            }
            return std::string(fileName);
        }

        /// <summary>
        /// The first problem of a list and how many follow, for one-line messages.
        /// </summary>
        [[nodiscard]] std::string summarise(const std::vector<theme_problem> &problems) {
            if (problems.empty()) {
                return "";
            }
            if (problems.size() == 1) {
                return to_string(problems.front());
            }
            return std::format("{} (and {} more)", to_string(problems.front()), problems.size() - 1);
        }

        [[nodiscard]] theme_entry builtin_entry(const theme &value) {
            theme_entry entry = {};
            entry.name = value.name;
            entry.value = value;
            entry.problems = validate_theme(value);
            entry.builtIn = true;
            entry.parsed = true;
            return entry;
        }
    }

    theme_library::theme_library() {
        for (const theme &value : builtin_themes()) {
            mEntries.push_back(builtin_entry(value));
        }
        if (!builtin_themes().empty()) {
            mActive = builtin_themes().front();
        }
    }

    theme_library::~theme_library() = default;

    void theme_library::set_directory(std::filesystem::path directory) {
        mDirectory = std::move(directory);
        reload();
    }

    void theme_library::reload() {
        load_user_themes(list_folder());
        resolve();
    }

    bool theme_library::rescan() {
        std::vector<file_stamp> stamps = list_folder();
        if (stamps == mStamps) {
            return false;
        }
        load_user_themes(std::move(stamps));
        resolve();
        return true;
    }

    const theme_entry *theme_library::find(std::string_view name) const noexcept {
        for (const theme_entry &entry : mEntries) {
            if (core::str::iequals(entry.name, name)) {
                return &entry;
            }
        }
        return nullptr;
    }

    void theme_library::request(std::string_view name) {
        mRequested = name.empty() ? std::string(DEFAULT_THEME_NAME) : std::string(name);
        resolve();
    }

    core::result<std::string> theme_library::save(const theme &value) {
        if (mDirectory.empty()) {
            return core::error(
              core::error_code::INVALID_STATE,
              "there is no user configuration folder to keep user themes in"
            );
        }
        if (find_builtin_theme(value.name) != nullptr) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format(
                "'{}' is a built-in theme: built-in themes are read-only; save a copy under another name",
                value.name
              )
            );
        }
        const std::vector<theme_problem> problems = validate_theme(value);
        if (!problems.empty()) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("the theme breaks a rule: {}", summarise(problems))
            );
        }

        CONJURE_TRY_ASSIGN(const std::string fileName, file_name_for(value.name));
        const std::string text = serialise_theme(value);
        core::vfs::native_file_system files(mDirectory);
        CONJURE_TRY(files.write_file_atomic(fileName, std::as_bytes(std::span(text))));
        reload();
        return fileName;
    }

    core::result<std::string> theme_library::remove(std::string_view name) {
        if (find_builtin_theme(name) != nullptr) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("'{}' is a built-in theme: built-in themes are read-only", name)
            );
        }
        const theme_entry *found = nullptr;
        for (const theme_entry &entry : mEntries) {
            if (!entry.builtIn && core::str::iequals(entry.name, name)) {
                found = &entry;
                break;
            }
        }
        if (found == nullptr) {
            return core::error(core::error_code::NOT_FOUND, std::format("no user theme is named '{}'", name));
        }

        const std::string fileName = found->fileName;
        const bool wasRequested = core::str::iequals(mRequested, found->name);
        core::vfs::native_file_system files(mDirectory);
        const core::result<void> removed = files.remove(fileName);
        if (!removed.has_value() && !removed.get_error().is(core::error_code::NOT_FOUND)) {
            return removed.get_error();
        }
        // Deleting the theme the user chose is choosing Midnight: no fallback warning for what was asked for.
        if (wasRequested) {
            mRequested = std::string(DEFAULT_THEME_NAME);
        }
        reload();
        return fileName;
    }

    /*---------------------------------------------------------------*/
    // Internals

    std::vector<theme_library::file_stamp> theme_library::list_folder() const {
        std::vector<file_stamp> stamps = {};
        if (mDirectory.empty()) {
            return stamps;
        }
        // A folder that is missing or cannot be listed holds no user themes; the next listing tries again.
        core::vfs::native_file_system files(mDirectory, true);
        (void) files.enumerate(
          "",
          core::vfs::enumerate_flags::FILES,
          [&stamps](std::string_view path, const core::vfs::file_stat &stat) {
              if (!core::str::iends_with(path, THEME_FILE_EXTENSION) || path.size() == THEME_FILE_EXTENSION.size()) {
                  return;
              }
              stamps.push_back({std::string(path), stat.size, stat.writeTimeNanoseconds});
          }
        );
        return stamps;
    }

    void theme_library::load_user_themes(std::vector<file_stamp> stamps) {
        std::erase_if(mEntries, [](const theme_entry &entry) {
            return !entry.builtIn;
        });
        core::vfs::native_file_system files(mDirectory, true);
        for (const file_stamp &stamp : stamps) {
            theme_entry entry = {};
            entry.fileName = stamp.fileName;
            core::result<std::string> text = files.read_text_file(stamp.fileName);
            if (!text.has_value()) {
                entry.name = file_stem(stamp.fileName);
                entry.value = builtin_themes().empty() ? theme{} : builtin_themes().front();
                // The dark base without its name, as parse_theme gives it: the file names no theme.
                entry.value.name.clear();
                entry.problems.push_back({
                  theme_rule::DOCUMENT,
                  "",
                  std::format("the file cannot be read: {}", text.get_error().message()),
                });
                mEntries.push_back(std::move(entry));
                continue;
            }

            theme_parse_result parsed = parse_theme(text.value());
            entry.parsed = parsed.ok();
            entry.name = parsed.value.name.empty() ? file_stem(stamp.fileName) : parsed.value.name;
            entry.problems = std::move(parsed.problems);
            entry.value = std::move(parsed.value);
            if (entry.parsed) {
                entry.problems = validate_theme(entry.value);
            }
            // A name is one theme: a built-in's stays the built-in's, and of two files the first keeps it.
            if (find_builtin_theme(entry.name) != nullptr) {
                entry.problems.push_back({
                  theme_rule::NAME,
                  "name",
                  std::format("'{}' is the name of a built-in theme, and built-in themes are read-only", entry.name),
                });
            } else {
                for (const theme_entry &earlier : mEntries) {
                    if (!earlier.builtIn && core::str::iequals(earlier.name, entry.name)) {
                        entry.problems.push_back({
                          theme_rule::NAME,
                          "name",
                          std::format("the name '{}' is already used by {}", entry.name, earlier.fileName),
                        });
                        break;
                    }
                }
            }
            mEntries.push_back(std::move(entry));
        }
        mStamps = std::move(stamps);
    }

    core::result<std::string> theme_library::file_name_for(std::string_view themeName) const {
        // Only a file that names the theme is its file. One listed under its file stem (it cannot be read or parsed,
        // or holds no name) may be a half-typed edit of another theme: it is never replaced, and taken() below
        // counts its name as taken.
        for (const theme_entry &entry : mEntries) {
            if (!entry.builtIn && !entry.value.name.empty() && core::str::iequals(entry.value.name, themeName)) {
                return entry.fileName;
            }
        }
        const std::string first = theme_file_name(themeName);
        const std::string stem = first.substr(0, first.size() - THEME_FILE_EXTENSION.size());
        core::vfs::native_file_system files(mDirectory, true);
        const auto taken = [this, &files](std::string_view fileName) {
            for (const theme_entry &entry : mEntries) {
                if (!entry.builtIn && core::str::iequals(entry.fileName, fileName)) {
                    return true;
                }
            }
            // A file written since the last listing (another editor) is not in the list yet.
            return files.exists(fileName);
        };
        std::string candidate = first;
        for (u32 number = 2; taken(candidate); ++number) {
            if (number > MAX_FILE_NAME_NUMBER) {
                return core::error(
                  core::error_code::ALREADY_EXISTS,
                  std::format(
                    "every file name from {} to {}-{}{} is taken",
                    first,
                    stem,
                    MAX_FILE_NAME_NUMBER,
                    THEME_FILE_EXTENSION
                  )
                );
            }
            candidate = std::format("{}-{}{}", stem, number, THEME_FILE_EXTENSION);
        }
        return candidate;
    }

    const theme_entry *theme_library::broken_active_entry(const theme_entry *requested) const noexcept {
        // Only the theme that shows has a last valid version to keep.
        if (!core::str::iequals(mActive.name, mRequested)) {
            return nullptr;
        }
        if (requested != nullptr) {
            return requested->valid() ? nullptr : requested;
        }
        // A file that no longer names its theme (a half-typed edit that does not parse) is listed under its file
        // stem, which differs from the name for any name a slug changes ("Ocean Copy" in ocean-copy...): it is found
        // by its file instead. A file that names another theme now holds that theme, not a broken edit of this one.
        if (mActiveFileName.empty()) {
            return nullptr;
        }
        for (const theme_entry &entry : mEntries) {
            if (!entry.builtIn && core::str::iequals(entry.fileName, mActiveFileName)) {
                return entry.value.name.empty() && !entry.valid() ? &entry : nullptr;
            }
        }
        return nullptr;
    }

    void theme_library::resolve() {
        const std::span<const theme> builtins = builtin_themes();
        const theme_entry *entry = find(mRequested);
        const theme_entry *broken = broken_active_entry(entry);
        const theme *chosen = nullptr;
        std::string warning = {};
        if (entry != nullptr && entry->valid()) {
            chosen = &entry->value;
            mActiveFileName = entry->fileName;
        } else if (broken != nullptr) {
            // The active theme's file turned invalid (an edit in progress): its last valid version stays.
            warning = std::format(
              "theme '{}' ({}) cannot be applied: {}; its last valid version stays until the file is fixed",
              mActive.name,
              broken->fileName,
              summarise(broken->problems)
            );
        } else {
            mActiveFileName.clear();
            chosen = builtins.empty() ? nullptr : &builtins.front();
            if (entry == nullptr) {
                warning = std::format(
                  "there is no theme named '{}'; {} is used instead",
                  mRequested,
                  DEFAULT_THEME_NAME
                );
            } else {
                warning = std::format(
                  "theme '{}' ({}) cannot be applied: {}; {} is used instead",
                  entry->name,
                  entry->fileName,
                  summarise(entry->problems),
                  DEFAULT_THEME_NAME
                );
            }
        }

        if (warning.empty()) {
            mLastWarning.clear();
        } else {
            warn_once(std::move(warning));
        }
        if (chosen != nullptr && !(*chosen == mActive)) {
            mActive = *chosen;
            ++mRevision;
        }
    }

    void theme_library::warn_once(std::string message) {
        if (message == mLastWarning) {
            return;
        }
        CONJURE_LOG_WARN(LOG_EDITOR, "themes: {}", message);
        mLastWarning = std::move(message);
    }
}
