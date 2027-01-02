#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_config.h"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Per-user editor preferences (docs/design/04_editor.md D12, 3.14, 3.15, 04b_editor_widget_kit.md 3.16.2): the active
// theme, the recent projects, the UI scale, the code ligatures switch, the limits of the undo history, the question
// before a change that cannot be undone, the dragged column widths, the forms values are shown in, the Assets panel's
// view and how a box in the Scene view selects, kept in <user config>/editor_settings.json, never in a project. The
// file is UTF-8 JSON:
//
//   {"schema_version": 1, "activeTheme": "Midnight", "uiScale": 100, "codeLigatures": true,
//    "undoSteps": 1024, "undoSizeMib": 4096, "warnUnrecorded": true,
//    "recentProjects": [{"root": "C:/Users/Jo/Games/Grid Sweeper", "name": "Grid Sweeper", "lastOpened": 1798459200}],
//    "newProjectLocation": "C:/Users/Jo/Games",
//    "columnWidths": {"inspector:Transform": 120, "table:assets/Type": 210},
//    "valueForms": {"conjure.scene.local_transform.rotation": "quaternion"}, "assetsView": "tiles",
//    "boxSelection": "intersect", "matchGameExposure": false, "graphicsBackend": "vulkan",
//    "gpuValidation": "debug_layer"}
//
// Several editors may run at once and share the file, so every change is a read-modify-write of the file at the
// moment it is made (update_user_settings), never a write-back of what one editor loaded at startup. Writes are
// atomic (the file holds the old or the new contents, never a torn mix); two editors writing in the same instant can
// still lose one change, the last writer winning. A file the editor cannot use is never overwritten silently: the
// next save first copies the bytes it read to editor_settings.json.bak (replacing an older backup). Members this
// version does not know are kept when the file is saved. Main thread only.

namespace conjure::editor {

    /// <summary>
    /// The settings file inside the user configuration folder.
    /// </summary>
    inline constexpr std::string_view USER_SETTINGS_FILE_NAME = "editor_settings.json";

    /// <summary>
    /// Where the next save keeps a copy of a settings file the editor could not use.
    /// </summary>
    inline constexpr std::string_view USER_SETTINGS_BACKUP_FILE_NAME = "editor_settings.json.bak";

    /// <summary>
    /// The schema_version this editor writes and reads; a file naming another version is not used.
    /// </summary>
    inline constexpr u32 USER_SETTINGS_SCHEMA_VERSION = 1;

    /// <summary>
    /// The theme of a user who never chose one (the first of the built-in themes, 3.15).
    /// </summary>
    inline constexpr std::string_view DEFAULT_THEME_NAME = "Midnight";

    /// <summary>
    /// How many recent projects are remembered; the oldest falls off the end.
    /// </summary>
    inline constexpr usize MAX_RECENT_PROJECTS = 10;

    /// <summary>
    /// The UI scale in percent (04b 3.16.2: the kit's sizes and text scale by fonts.size / 13 times
    /// ui::editor_ui_scale, which is uiScale times the OS UI scale of the window's monitor over its framebuffer scale,
    /// clamped to kit::MIN_KIT_SCALE to kit::MAX_KIT_SCALE; the panels the kit has not taken over yet ignore it): the
    /// default and the range a file may hold.
    /// </summary>
    inline constexpr u32 DEFAULT_UI_SCALE = 100;
    inline constexpr u32 MIN_UI_SCALE = 50;
    inline constexpr u32 MAX_UI_SCALE = 300;

    /// <summary>
    /// How many steps the undo history keeps, and how large it may grow in MiB, in memory and on disk together
    /// (undo_stack::set_limits): the defaults and the ranges a file may hold.
    /// </summary>
    inline constexpr u32 DEFAULT_UNDO_STEPS = 1024;
    inline constexpr u32 MIN_UNDO_STEPS = 16;
    inline constexpr u32 MAX_UNDO_STEPS = 10000;
    inline constexpr u32 DEFAULT_UNDO_SIZE_MIB = 4096;
    inline constexpr u32 MIN_UNDO_SIZE_MIB = 64;
    inline constexpr u32 MAX_UNDO_SIZE_MIB = 65536;

    /// <summary>
    /// The widest dragged column width kept, in pixels at 100 %, and the longest key, in bytes (#352).
    /// </summary>
    inline constexpr f32 MAX_COLUMN_WIDTH = 4096.0f;
    inline constexpr usize MAX_COLUMN_WIDTH_KEY = 256;

    /// <summary>
    /// The longest key and form of a value's form kept, in bytes.
    /// </summary>
    inline constexpr usize MAX_VALUE_FORM_KEY = 256;
    inline constexpr usize MAX_VALUE_FORM = 64;

    /// <summary>
    /// A project the editor opened.
    /// </summary>
    struct recent_project {
        std::filesystem::path root = {};    // absolute and lexically normal, no trailing separator
        std::string name = {};              // display name (project.json "name"), UTF-8
        i64 lastOpened = 0;                 // seconds since 1970 (UTC); 0: not known, an older editor recorded it

        [[nodiscard]] bool operator==(const recent_project &) const = default;
    };

    /// <summary>
    /// How the Assets panel shows the open folder (#183).
    /// </summary>
    enum class assets_view : u8 {
        LIST = 0,       // a table: name, type, status
        TILES           // a grid of tiles with a picture or an icon each
    };

    /// <summary>
    /// "list", "tiles" (the settings file's spelling); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(assets_view view) noexcept;

    /// <summary>
    /// What a box drawn in the Scene view selects (Preferences > Scene View, #381).
    /// </summary>
    enum class box_selection : u8 {
        INTERSECT = 0,  // what the box touches, but not what fills all of it
        ORIGIN,         // what has its origin in the box
        ENCOMPASS       // what lies in the box whole
    };

    /// <summary>
    /// "intersect", "origin", "encompass" (the settings file's spelling); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(box_selection style) noexcept;

    /// <summary>
    /// The style with that spelling; nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<box_selection> parse_box_selection(std::string_view text) noexcept;

    /// <summary>
    /// One bit per level from Trace to Fatal. Info through Fatal by default.
    /// </summary>
    inline constexpr u32 DEFAULT_CONSOLE_LEVELS = 0b111100u;
    inline constexpr u32 ALL_CONSOLE_LEVELS = 0b111111u;

    /// <summary>
    /// A Game preview named in the user's settings. With pixels off, width and height are the two parts of a ratio.
    /// </summary>
    struct game_shape {
        std::string name = {};
        u32 width = 0;
        u32 height = 0;
        bool pixels = false;

        [[nodiscard]] bool operator==(const game_shape &) const = default;
    };

    /// <summary>
    /// The local Game menu. Each name identifies one entry, including devices that share dimensions.
    /// </summary>
    struct game_previews {
        std::string selected = "free";
        std::vector<std::string> hidden = {"800x600"};
        std::vector<game_shape> custom = {};

        [[nodiscard]] bool operator==(const game_previews &) const = default;
    };

    /// <summary>
    /// The per-user preferences of the editor.
    /// </summary>
    struct editor_user_settings {
        std::string activeTheme = std::string(DEFAULT_THEME_NAME);  // never empty
        std::vector<recent_project> recentProjects = {};            // most recent first, at most MAX_RECENT_PROJECTS
        u32 uiScale = DEFAULT_UI_SCALE;                             // percent, MIN_UI_SCALE to MAX_UI_SCALE
        bool codeLigatures = true;                                  // the code font's ligatures (04b 3.16.2)
        u32 undoSteps = DEFAULT_UNDO_STEPS;                         // MIN_UNDO_STEPS to MAX_UNDO_STEPS
        u32 undoSizeMib = DEFAULT_UNDO_SIZE_MIB;                    // MIN_UNDO_SIZE_MIB to MAX_UNDO_SIZE_MIB
        bool warnUnrecorded = true;                                 // ask before a change too large to undo; one that
                                                                    // deletes is asked about either way
        std::map<std::string, f32, std::less<>> columnWidths = {};  // dragged widths in pixels at 100 % by the key of
                                                                    // a panel's section or column (kit::width_store)
        std::string rotationForm = "angles";                       // default for rotations without a Show As choice
        std::string colourForm = "rgba";                           // default for colours without a Show As choice
        std::map<std::string, std::string, std::less<>> valueForms = {};    // the form a value is shown in where a
                                                                    // person chose one ("quaternion"), by
                                                                    // "<component>.<field>"
        // Last clip turned off in the Inspector, by project, scene, object, and picture.
        std::map<std::string, std::string, std::less<>> spriteClips = {};
        assets_view assetsView = assets_view::LIST;                 // the Assets panel's view, as last chosen
        box_selection boxSelection = box_selection::ENCOMPASS;      // what a box in the Scene view selects
        bool preciseIntersect = false;                             // refine only the Intersect style
        u32 consoleLevels = DEFAULT_CONSOLE_LEVELS;
        bool groupDuplicates = true;
        bool checkGameStartup = true;                             // run the staged player from the Export window
        // Last successful Platform Target for each host and project root. Absent until an explicit export succeeds.
        std::map<std::string, std::string, std::less<>> exportTargets = {};
        bool recompileScriptsAfterUi = true;                      // compile once Generate UI has written new names
        bool scaleLock = false;                                  // the axes of a scale keep their proportions
        bool pictureChecker = true;                              // behind transparent pixels
        bool pictureFrames = true;                               // show cuts on a sprite sheet
        bool showOnPlay = true;                                   // bring Game forward at the start of Play
        bool smoothViewChange = true;                             // animate turns on the Scene view's axis disc
        bool orthoOnAxisSelect = true;                            // return to perspective on manual rotation
        bool sameSizeIcons = true;                                // otherwise half a metre at 100 percent
        u32 sceneIconSize = 100;                                  // percent, 25 to 300
        game_previews previews = {};
        bool matchGameExposure = true;                            // the lit Scene view follows the game camera
        // What the windowed editor itself draws with, from its next start or project on. A project's own choice is its
        // exported game's. AUTO, D3D12 or VULKAN; one that can't start is a preference (tryOtherBackends).
        engine::rhi_backend_choice graphicsBackend = engine::rhi_backend_choice::AUTO;
        engine::gpu_validation_level gpuValidation = engine::gpu_validation_level::OFF;
        std::filesystem::path newProjectLocation = {};            // the folder the last new project went into,
                                                                    // absolute; empty until one was made

        [[nodiscard]] bool operator==(const editor_user_settings &) const = default;
    };

    /// <summary>
    /// The graphics backend a person can choose for the editor, by its spelling in the settings file ("auto", "d3d12",
    /// "vulkan"); nullopt for anything else, the null device included.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<engine::rhi_backend_choice> parse_graphics_backend(std::string_view text);

    /// <summary>
    /// The GPU validation a person can choose for the editor, by its spelling in the settings file ("off",
    /// "debug_layer", "gpu_based"); nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<engine::gpu_validation_level> parse_gpu_validation(std::string_view text);

    /// <summary>
    /// What load_user_settings found.
    /// </summary>
    enum class user_settings_state : u8 {
        MISSING = 0,    // no file (or no user configuration folder): the defaults
        LOADED,         // the file's settings
        INVALID,        // not JSON, or a member of the wrong type or value: the defaults; the next save copies it aside
        UNREADABLE      // the file exists but could not be read: the defaults; saving fails until it can be read
    };

    /// <summary>
    /// The result of load_user_settings: the settings to use and where they came from.
    /// </summary>
    struct user_settings_load {
        editor_user_settings settings = {};
        user_settings_state state = user_settings_state::MISSING;
        std::string problem = {};   // why the file was not used (INVALID, UNREADABLE), "" otherwise
    };

    /// <summary>
    /// Changes the settings in place (update_user_settings hands them to it).
    /// </summary>
    using user_settings_change = std::function<void(editor_user_settings &settings)>;

    /// <summary>
    /// The canonical form of a project root in the list: lexically normal, without a trailing separator.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path normalise_recent_root(const std::filesystem::path &root);

    /// <summary>
    /// True when the two roots name one project: their canonical forms are equal, or they differ in ASCII letter case
    /// alone and both folders exist and are the same folder on disk (a volume that ignores case). Only that second
    /// case touches the disk, so a root on a drive or share that is offline costs nothing; a link to a folder and
    /// the folder are two projects.
    /// </summary>
    [[nodiscard]] CONJURE_API bool same_recent_root(
      const std::filesystem::path &first,
      const std::filesystem::path &second
    );

    /// <summary>
    /// Puts a project at the front of the recent list: an entry naming the same project (same_recent_root) is removed
    /// first and the list is cut to MAX_RECENT_PROJECTS. An empty 'name' is replaced by the root's folder name.
    /// 'openedAt' (recent_project::lastOpened) never puts back the time of an entry it replaces: the later one stays.
    /// INVALID_ARGUMENT, and the list unchanged, when 'root' is empty or not absolute.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> add_recent_project(
      editor_user_settings &settings,
      const std::filesystem::path &root,
      std::string_view name,
      i64 openedAt = 0
    );

    /// <summary>
    /// Keeps a dragged column width for 'key' (pixels at 100 %), or forgets the key for nullopt (a double click put
    /// the column back). A key that is empty or longer than MAX_COLUMN_WIDTH_KEY, or a width that is not finite, not
    /// above 0 or above MAX_COLUMN_WIDTH, forgets it too.
    /// </summary>
    CONJURE_API void set_column_width(editor_user_settings &settings, std::string_view key, std::optional<f32> width);

    /// <summary>
    /// Keeps the form a value is shown in for 'key' ("<component>.<field>"), or forgets the key for an empty form (its
    /// type's first one). A key that is empty or longer than MAX_VALUE_FORM_KEY, or a form longer than MAX_VALUE_FORM,
    /// forgets it too.
    /// </summary>
    CONJURE_API void set_value_form(editor_user_settings &settings, std::string_view key, std::string_view form);

    /// <summary>
    /// Reads settings from the text of a settings file. Members may be missing (their defaults apply) and unknown
    /// members are ignored; the recent list is put in canonical form (normalised roots, entries spelled like a more
    /// recent one dropped, cut to MAX_RECENT_PROJECTS) without touching the disk. PARSE_FAILURE when the text is not
    /// JSON; INVALID_ARGUMENT naming the member when the root is not an object, schema_version is not
    /// USER_SETTINGS_SCHEMA_VERSION, activeTheme is not a non-empty string, uiScale is not an integer from
    /// MIN_UI_SCALE to MAX_UI_SCALE, codeLigatures or warnUnrecorded is not a boolean, undoSteps or undoSizeMib is not
    /// an integer in its range, recentProjects is not an array, or an entry is not an object with a string root naming
    /// an absolute folder and a string name. An unknown rotationForm or colourForm falls back to its own default.
    /// A columnWidths or valueForms member that is not an object, each entry of them set_column_width or
    /// set_value_form would not keep, an assetsView that names no view, a boxSelection that names no style,
    /// a non-boolean matchGameExposure or preciseIntersect, a graphicsBackend or gpuValidation that names no choice,
    /// a lastOpened that is not a whole number above 0, and a newProjectLocation that is not an absolute folder
    /// are dropped on their own, without a message.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<editor_user_settings> parse_user_settings(std::string_view text);

    /// <summary>
    /// The text of a settings file holding exactly these settings (pretty JSON, UTF-8, forward slashes in roots).
    /// </summary>
    [[nodiscard]] CONJURE_API std::string serialise_user_settings(const editor_user_settings &settings);

    /// <summary>
    /// Reads <configDirectory>/editor_settings.json. Never fails: a missing folder or file gives the defaults
    /// (MISSING); a file that is not usable gives the defaults and one WARN (INVALID, UNREADABLE). An empty
    /// configDirectory (none could be resolved) is MISSING without a message.
    /// </summary>
    [[nodiscard]] CONJURE_API user_settings_load load_user_settings(const std::filesystem::path &configDirectory);

    /// <summary>
    /// The settings load_user_settings gives, without its warnings: what the engine's first start needs before the
    /// editor has a context, whose console then records the messages of the real load.
    /// </summary>
    [[nodiscard]] CONJURE_API editor_user_settings peek_user_settings(const std::filesystem::path &configDirectory);

    /// <summary>
    /// Writes the settings to <configDirectory>/editor_settings.json atomically, creating the folder, and keeps the
    /// members of the existing file this version does not know. An existing file that is not usable (INVALID) is
    /// first copied, byte for byte as it was read, to editor_settings.json.bak with a WARN. INVALID_ARGUMENT for an
    /// empty configDirectory; the file system's error when the existing file cannot be read or the copy cannot be
    /// written (nothing is saved then), or the new file cannot be written.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> save_user_settings(
      const std::filesystem::path &configDirectory,
      const editor_user_settings &settings
    );

    /// <summary>
    /// Read-modify-write of the file, for editors that share it: reads the settings the file holds now (the defaults
    /// when it is missing or not usable), applies 'change' and saves the result as save_user_settings does. Returns
    /// the settings written. Fails like save_user_settings; nothing is written then.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<editor_user_settings> update_user_settings(
      const std::filesystem::path &configDirectory,
      const user_settings_change &change
    );

    /// <summary>
    /// Records a project as the most recent one: update_user_settings with add_recent_project. INVALID_ARGUMENT,
    /// nothing written, when 'root' is empty or not absolute.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<editor_user_settings> record_recent_project(
      const std::filesystem::path &configDirectory,
      const std::filesystem::path &root,
      std::string_view name,
      i64 openedAt = 0
    );
}
