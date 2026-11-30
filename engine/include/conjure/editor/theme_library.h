#pragma once

#include "conjure/editor/theme.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The themes the editor offers and the one it shows (docs/design/04_editor.md D18, 3.15). The library lists the
// built-in themes (read-only, always valid) and the user themes of <user config>/themes/*.conjure-theme.json. A user
// theme that cannot be read, parsed or validated, or that takes the name of a built-in or of another user theme, is
// listed with its problems and never applied. Names compare without ASCII case.
//
// The user chooses a theme by name (editor_user_settings::activeTheme, handed to request()); the active theme is that
// theme when it is valid. Otherwise it is Midnight, with one WARN, except that a theme which was active and whose
// file turned invalid (a half-typed edit in an external editor) keeps its last valid version until the file is fixed;
// a file that no longer parses is listed under its file stem, so it is recognised by the file the theme came from.
// revision() counts the changes of the active theme (another theme, or new values of the same one), so the UI can
// watch it. The editor_context owns the library (it survives project.open), drives its folder watch and emits
// theme.changed. Main thread only.

namespace conjure::editor {

    /// <summary>
    /// The folder of the user themes inside the user configuration folder.
    /// </summary>
    inline constexpr std::string_view THEME_FOLDER_NAME = "themes";

    /// <summary>
    /// One theme the library lists.
    /// </summary>
    struct theme_entry {
        std::string name = {};                          // the theme's name; for a file without one, its file stem
        std::string fileName = {};                      // user themes: the file inside the themes folder; "" built-in
        theme value = {};                               // complete when 'parsed', the dark base otherwise; its name
                                                        // is the one the file gives, "" when it gives none
        std::vector<theme_problem> problems = {};       // why it cannot be applied; empty when valid
        bool builtIn = false;
        bool parsed = false;                            // the file was read and parsed (it may still break a rule)

        [[nodiscard]] bool valid() const noexcept {
            return problems.empty();
        }
    };

    class CONJURE_API theme_library {
        private:
            /// <summary>
            /// What the folder held when the user themes were last read, to tell a change from a quiet folder.
            /// </summary>
            struct file_stamp {
                std::string fileName = {};
                u64 size = 0;
                u64 writeTimeNanoseconds = 0;

                [[nodiscard]] bool operator==(const file_stamp &) const = default;
            };

            std::vector<theme_entry> mEntries = {};             // built-ins in their order, then user themes by file
            std::vector<file_stamp> mStamps = {};
            std::filesystem::path mDirectory = {};              // the themes folder; empty: no user themes
            theme mActive = {};
            std::string mActiveFileName = {};                   // the file the active user theme came from; ""
            std::string mRequested = std::string(DEFAULT_THEME_NAME);
            std::string mLastWarning = {};                      // the fallback warning given last, to give it once
            u64 mRevision = 0;

        public:
            /// <summary>
            /// The built-in themes, Midnight requested and active, no themes folder.
            /// </summary>
            theme_library();
            ~theme_library();

            theme_library(const theme_library &) = delete;
            theme_library &operator=(const theme_library &) = delete;

            theme_library(theme_library &&) noexcept = default;
            theme_library &operator=(theme_library &&) noexcept = default;

        public:
            /// <summary>
            /// Points the library at a themes folder (<user config>/themes; empty for none) and reads it. The folder
            /// need not exist: save() creates it.
            /// </summary>
            void set_directory(std::filesystem::path directory);

            [[nodiscard]] const std::filesystem::path &directory() const noexcept {
                return mDirectory;
            }

            /// <summary>
            /// Reads every user theme file again and resolves the active theme.
            /// </summary>
            void reload();

            /// <summary>
            /// The watch: lists the folder and, when a theme file appeared, vanished or changed size or write time
            /// since the last read, reads the user themes again and resolves the active theme. True when it did. A
            /// cheap directory listing otherwise; the editor_context calls it every few frames.
            /// </summary>
            bool rescan();

            /// <summary>
            /// Every listed theme: the built-ins in their fixed order, then the user themes in file name order.
            /// </summary>
            [[nodiscard]] std::span<const theme_entry> entries() const noexcept {
                return mEntries;
            }

            /// <summary>
            /// The first entry of that name (compared without ASCII case), nullptr when none.
            /// </summary>
            [[nodiscard]] const theme_entry *find(std::string_view name) const noexcept;

            /// <summary>
            /// The user's choice: the active theme becomes the named theme when it is valid, Midnight otherwise (see
            /// the header comment). An empty name requests Midnight.
            /// </summary>
            void request(std::string_view name);

            /// <summary>
            /// The name last requested.
            /// </summary>
            [[nodiscard]] const std::string &requested() const noexcept {
                return mRequested;
            }

            /// <summary>
            /// The theme the editor shows: always complete and valid.
            /// </summary>
            [[nodiscard]] const theme &active() const noexcept {
                return mActive;
            }

            /// <summary>
            /// Incremented whenever active() changes (another theme or new values).
            /// </summary>
            [[nodiscard]] u64 revision() const noexcept {
                return mRevision;
            }

            /// <summary>
            /// Writes a user theme atomically to the themes folder (creating it) and reads the folder again; returns
            /// the file name. A user theme of the same name keeps its file (a file that gives that name); a file that
            /// cannot be read or parsed or gives no name is never replaced, whatever its stem. Otherwise the file is
            /// theme_file_name() of the name, numbered ("-2", "-3", ...) when another file has it. INVALID_STATE
            /// without a themes folder; INVALID_ARGUMENT for the name of a built-in theme ("built-in themes are
            /// read-only") or a theme that breaks a rule of validate_theme (the message lists the problems); the file
            /// system's error when the file cannot be written; ALREADY_EXISTS in the unlikely case that a thousand
            /// numbered file names are all taken.
            /// </summary>
            [[nodiscard]] core::result<std::string> save(const theme &value);

            /// <summary>
            /// Deletes the file of the user theme of that name and reads the folder again; returns the file name.
            /// Deleting the requested theme requests Midnight. INVALID_ARGUMENT for a built-in theme, NOT_FOUND when
            /// no user theme has the name, the file system's error when the file cannot be deleted (a file that is
            /// already gone counts as deleted).
            /// </summary>
            [[nodiscard]] core::result<std::string> remove(std::string_view name);

        private:
            [[nodiscard]] std::vector<file_stamp> list_folder() const;
            void load_user_themes(std::vector<file_stamp> stamps);
            [[nodiscard]] core::result<std::string> file_name_for(std::string_view themeName) const;
            [[nodiscard]] const theme_entry *broken_active_entry(const theme_entry *requested) const noexcept;
            void resolve();
            void warn_once(std::string message);
    };
}
