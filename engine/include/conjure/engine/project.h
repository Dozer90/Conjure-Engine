#pragma once

#include "conjure/engine/engine_config.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/types.h"
#include "conjure/ui/context.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A .cnjr project or cooked project.json (docs/design/06_engine_loop.md 2.10, D9): version 1, snake_case
// keys. Unknown top-level keys log one WARN each and are preserved in `extensions` on save, unless `extensions`
// already has a member of that name, which wins; relative paths resolve against the project root; "fixed_hz" is
// stored for readability and converted to fixedDeltaSeconds. The export pipeline writes the same file with
// "cooked": true and "runtime_components", the components the exported game may load at run time
// (docs/CONVENTIONS.md section 9, conjure/core/runtime_loading.h).

namespace conjure::engine {

    inline constexpr u32 PROJECT_SCHEMA_VERSION = 1;
    inline constexpr std::string_view PROJECT_FILE_NAME = "project.json";  // cooked or awaiting a rename
    inline constexpr std::string_view PROJECT_EXTENSION = ".cnjr";

    /// <summary>
    /// The proposed UTF-8 source filename for a new or legacy project. A later title change never renames it.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string project_file_name(std::string_view name);

    /// <summary>
    /// One portable filename stem for the game, in UTF-8. Two display names can give the same stem.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string game_file_stem(std::string_view name);

    /// <summary>
    /// A module manifest the project refers to: the root module.json (the single game module, required)
    /// or one found under modules.search_paths.
    /// </summary>
    struct project_module_entry {
        std::string name = {};                      // directory name of the module (the manifest names itself)
        std::filesystem::path manifestPath = {};    // absolute path of module.json
        bool required = false;                      // listed in modules.required, or the game module

        [[nodiscard]] bool operator==(const project_module_entry &) const = default;
    };

    /// <summary>
    /// The checks of a start that project::startup_problems() makes, in its order.
    /// </summary>
    enum class startup_check : u8 {
        CONFIGURATION,      // engine_config::validate()
        PHYSICS,            // the physics section and layers
        AUDIO,              // audio_settings::validate()
    };

    /// <summary>
    /// Why a start with a window would refuse a project's settings, or run the game without sound.
    /// </summary>
    struct startup_problem {
        startup_check check = startup_check::CONFIGURATION;     // the check that found it, which stops at its first one
        std::string message = {};                               // one sentence

        [[nodiscard]] bool operator==(const startup_problem &) const = default;
    };

    /// <summary>
    /// The "ui.text" object of project.json: the text renderer's budgets (docs/design/19_ui_system.md 12.1.7, 12.1.8).
    /// The defaults are the text module's (text::DEFAULT_GLYPH_POOL_PAGES, text::DEFAULT_RASTERISE_PER_FRAME). The
    /// engine reads them once, at startup, so a change made while it runs takes effect at its next start.
    /// </summary>
    struct ui_text_settings {
        u32 dynamicPoolPages = 16;      // "dynamic_pool_pages": 512 x 512 coverage pages shared by every DYNAMIC family
        u32 rasterisePerFrame = 256;    // "rasterise_per_frame": glyph rasterisations started per frame

        [[nodiscard]] bool operator==(const ui_text_settings &) const = default;
    };

    /// <summary>
    /// A numeric member of ui.text. Read the default through member on a default-constructed ui_text_settings.
    /// </summary>
    struct ui_text_field {
        std::string_view key = {};
        u32 ui_text_settings::*member = nullptr;
        u32 minimum = 0;
        u32 maximum = 0;
        std::string_view help = {};
    };

    /// <summary>
    /// The fields the project loader reads, in file order, with inclusive limits. Valid for the life of the process.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const ui_text_field> ui_text_fields() noexcept;

    /// <summary>
    /// The "ui" section of project.json (docs/design/19_ui_system.md 6.2, 12.8): the registry the game's UI starts
    /// from and the family that text with no font of its own uses. Both paths are asset paths
    /// ("assets://ui/project.uiregistry.json"); empty means none. project::parse refuses a path that names no
    /// document of its kind (a .uiregistry.json or a .font.json file inside its mount) without looking for the file.
    /// The scale (19 11.3) says how large a unit of a UI document is on the game's picture.
    /// </summary>
    struct ui_project_settings {
        std::string registry = {};      // "registry": the .uiregistry.json the game's UI loads; empty = no game UI
        std::string defaultFont = {};   // "default_font": a font document; empty = no implicit family
        // "engine_font_fallback": every font's fallback chain ends with the engine font (19 12.1.16), which an export
        // then cooks whenever it cooks another font.
        bool engineFontFallback = false;
        ui::scale_policy scalePolicy = ui::scale_policy::MATCH_MIN;     // "scale_policy": to_string's names
        // "reference_size": the picture, in units, that documents are laid out for; each side from 1 to
        // MAX_OFFSCREEN_EXTENT. PHYSICAL does not read it.
        math::vec2 referenceSize = math::vec2(1920.0f, 1080.0f);
        ui_text_settings text = {};     // "text"

        [[nodiscard]] bool operator==(const ui_project_settings &) const = default;
    };

    /// <summary>
    /// The name project.json uses for a scale policy: "match_min", "match_height" or "physical".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(ui::scale_policy value) noexcept;

    /// <summary>
    /// Parses the names above case-insensitively. Fails with BAD_ARGUMENTS for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<ui::scale_policy> parse_scale_policy(std::string_view text);

    struct project_description {
        u32 schemaVersion = PROJECT_SCHEMA_VERSION;
        std::string name = {};
        std::string version = "0.1.0";
        std::string engineVersion = {};
        std::filesystem::path assetsRoot = std::filesystem::path("assets");
        std::filesystem::path cookedRoot = std::filesystem::path("cooked");
        std::filesystem::path startupScene = {};    // relative to assetsRoot
        // "icon": the asset path of the project's picture ("assets://textures/logo.png"); empty is Conjure's own.
        // One that read_icon() refuses is kept in extensions, with a WARN, and the file opens; whether the picture is
        // there is not looked at. A file without the key is written without it.
        std::string icon = {};
        modules_settings modules = {};
        window_settings window = {};
        time_settings time = {};
        physics_config physics = {};
        rendering_settings rendering = {};
        audio_config audio = {};
        assets_settings assets = {};                // the "assets" section: hot_reload
        // "assets"/"always_include": asset paths ("assets://scenes/bonus.scene.json") that every export cooks, for the
        // assets that only code names. parse() refuses a path without a scheme or outside its mount, and does not
        // look for the file; an export warns about one that names no asset or a font file, which is not packed alone.
        std::vector<std::string> alwaysInclude = {};
        scripting_settings scripting = {};
        ui_project_settings ui = {};                // the "ui" section: registry, default_font, scale, text
        std::vector<std::string> layers = {};       // scene layer names, index order (at most 32)
        // Keep abbreviated values and private group members for lossless editing in Project Settings.
        core::json::document sourceGroups = core::json::document::array();
        core::json::document physicsSection = core::json::document::object();   // the raw "physics" object (R53)
        // The raw "rendering" object as the file has it: "defaults" (read by the renderer subsystem and checked by
        // the export, never by parse()) and every key the engine does not read survive to_json(). parse() and
        // to_json() move a legacy "anti_aliasing" member into "defaults" ("msaa" renamed "msaa_sample_count"), where
        // the renderer reads the anti-aliasing group. A "defaults.anti_aliasing" already there wins over it, and a
        // "defaults" that is present but not an object leaves both members as they are (the renderer reports that
        // "defaults"). parse() logs one WARN for each of these cases.
        core::json::document renderingSection = core::json::document::object();
        core::json::document extensions = core::json::document::object();       // opaque per-module sections
        bool cooked = false;                        // true in an exported build: only cookedRoot is mounted
        // "runtime_components": what an export lists (component name, file relative to the project root, identity;
        // conjure/core/runtime_loading.h). Read only when "cooked" is true; a source project's list is ignored with
        // a WARN, and its run loads every component.
        std::optional<std::vector<core::runtime_component_listing>> runtimeComponents = std::nullopt;
    };

    // Shared by the engine and the editor, not part of the API games use.
    namespace detail {
        /// <summary>
        /// A project path as text in generic form ('/' separators). A scheme-qualified path
        /// ("assets://scenes/x.scene.json", a scheme core::vfs::mount_table::split accepts) keeps its "//", which the
        /// generic form of the whole text collapses on POSIX (libstdc++ gives "assets:/scenes/x.scene.json"), and the
        /// part after the scheme is made lexically normal ("assets://a//b" gives "assets://a/b"). Any other path is
        /// path.generic_string().
        /// </summary>
        [[nodiscard]] CONJURE_API std::string generic_path_text(const std::filesystem::path &path);

        /// <summary>
        /// The asset path the engine loads a startup scene from: a scheme-qualified path as generic_path_text()
        /// spells it, anything else lexically normal and relative to the assets root ("levels/main.scene.json" and
        /// "/levels/main.scene.json" both give "assets://levels/main.scene.json").
        /// </summary>
        [[nodiscard]] CONJURE_API std::string startup_scene_asset_path(const std::filesystem::path &scene);
    }

    /// <summary>
    /// Whether project::parse logs its WARNs: one for each unknown top-level key, one for a source project's
    /// runtime_components and one for a legacy rendering.anti_aliasing. QUIET is for a further parse of a file whose
    /// warnings were already logged when it was opened, such as the editor comparing project.json with the copy it
    /// holds; the parsed project is the same either way.
    /// </summary>
    enum class project_parse_warnings : u8 {
        LOG,
        QUIET,
    };

    class CONJURE_API project {
        private:
            std::filesystem::path mRootDirectory = {};
            std::string mFileName = "project.cnjr";
            bool mOpened = false;
            project_description mDescription = {};
            // Keep direct edits through description() even when the loaded file had no override.
            std::optional<std::string> mInheritedWindowTitle = std::nullopt;

            [[nodiscard]] static core::result<project> parse_named(
              std::string_view text,
              std::filesystem::path rootDirectory,
              project_parse_warnings warnings,
              std::string_view fileName
            );

            [[nodiscard]] bool inherits_window_title() const noexcept {
                return mInheritedWindowTitle.has_value() && *mInheritedWindowTitle == mDescription.window.title;
            }

        public:
            project();
            ~project();

            project(const project &) = default;
            project &operator=(const project &) = default;
            project(project &&) noexcept = default;
            project &operator=(project &&) noexcept = default;

        public:
            /// <summary>
            /// Selects one existing .cnjr file or project.json, without opening or logging. An explicit filename
            /// selects just that file. A folder must have at most one .cnjr, which takes priority over project.json.
            /// A link to a folder stands for that folder; a link in place of the file itself is refused.
            /// </summary>
            [[nodiscard]] static core::result<std::filesystem::path> locate(const std::filesystem::path &path);

            /// <summary>
            /// Opens the selected project. Unconverted source projects require an interactive rename first.
            /// </summary>
            [[nodiscard]] static core::result<project> load(
              const std::filesystem::path &path,
              project_parse_warnings warnings = project_parse_warnings::LOG
            );

            /// <summary>
            /// Parses JSON text for a project rooted at 'rootDirectory'. PROJECT_PARSE_FAILED (with
            /// yyjson's line and column), PROJECT_SCHEMA_TOO_NEW, PROJECT_INVALID (a non-object root, a
            /// missing or empty "name", a member of the wrong type, a "ui" path that names no document of its kind,
            /// "ui.text.dynamic_pool_pages" 0 or over 16383, "ui.text.rasterise_per_frame" 0). A legacy
            /// rendering.anti_aliasing is moved into rendering.defaults, or dropped or kept as renderingSection
            /// describes, with one WARN; its values are not checked here. 'warnings' QUIET logs none of the WARNs.
            /// </summary>
            [[nodiscard]] static core::result<project> parse(
              std::string_view text,
              std::filesystem::path rootDirectory,
              project_parse_warnings warnings = project_parse_warnings::LOG
            );

            /// <summary>
            /// The picture an "icon" member names, its path made lexically normal; "" (Conjure's own) for an absent or
            /// empty one. PROJECT_INVALID for one that is no text, has no scheme, or lies outside its mount. Which
            /// files are pictures is the importers' to say, so any asset path is taken.
            /// </summary>
            [[nodiscard]] static core::result<std::string> read_icon(const core::json::value &given);

            /// <summary>
            /// Reads edited JSON for this exact file, retaining its name independently of the new title.
            /// </summary>
            [[nodiscard]] core::result<project> reparse(
              std::string_view text,
              project_parse_warnings warnings = project_parse_warnings::QUIET
            ) const;

            /// <summary>
            /// Atomically writes the pretty printed JSON to the selected file. If a loaded file has disappeared
            /// or become a link, saving fails instead of recreating it or following the link.
            /// </summary>
            [[nodiscard]] core::result<void> save() const;

            /// <summary>
            /// The game's display name, before any adjustments to make a filename.
            /// </summary>
            [[nodiscard]] const std::string &game_name() const noexcept {
                return mDescription.name;
            }

            /// <summary>
            /// The document save() writes: an inherited window title stays omitted.
            /// Every section in schema order, "fixed_hz" instead of the delta,
            /// unknown keys inside "extensions". "physics" and "rendering" are the raw sections the file had
            /// (physicsSection, renderingSection) with the engine's own keys written over them, so keys the
            /// engine does not read, rendering.defaults among them, are kept as they were; a legacy
            /// rendering.anti_aliasing is written as rendering.defaults.anti_aliasing, dropped when
            /// rendering.defaults.anti_aliasing is already there, and kept beside a rendering.defaults that is present
            /// and not an object (renderingSection). Logs nothing.
            /// </summary>
            [[nodiscard]] core::json::document to_json() const;

            [[nodiscard]] const project_description &description() const noexcept {
                return mDescription;
            }

            [[nodiscard]] project_description &description() noexcept {
                return mDescription;
            }

            [[nodiscard]] const std::filesystem::path &root_directory() const noexcept {
                return mRootDirectory;
            }

            /// <summary>
            /// The selected filename, in UTF-8.
            /// </summary>
            [[nodiscard]] const std::string &file_name() const noexcept {
                return mFileName;
            }

            /// <summary>
            /// The selected file under root_directory().
            /// </summary>
            [[nodiscard]] std::filesystem::path file_path() const;

            /// <summary>
            /// assetsRoot resolved against the root (an absolute assetsRoot is returned as is).
            /// </summary>
            [[nodiscard]] std::filesystem::path assets_directory() const;

            /// <summary>
            /// cookedRoot resolved against the root.
            /// </summary>
            [[nodiscard]] std::filesystem::path cooked_directory() const;

            /// <summary>
            /// Copies the settings sections, the module settings and startupScene (as startupSceneOverride
            /// when the config has none) into a config; headless, editor, maxFrames, jobs, memory, pacing,
            /// log settings and projectPath are untouched. rendering.enabled, the rendering and audio
            /// backends, assets.hotReload, scripting.enabled and the window size are copied only when the
            /// config is not headless, so headless_defaults() survive a project (the command line turns
            /// scripting back on with --scripting); audio.enabled is copied either way. rendering.gpuValidation is
            /// only raised, to the higher of the two levels: a saved project always names one, usually OFF, and that
            /// must not drop the debug layer of a Debug build (--gpu-validation sets any level).
            /// </summary>
            void apply_to(engine_config &config) const;

            /// <summary>
            /// What would keep an engine with a window from running this project as it is set; empty when nothing
            /// would. The settings are applied to engine_config::defaults(), whatever this run is, and checked as a
            /// start checks them: engine_config::validate() and, with physics enabled, the physics section and layers
            /// (either refuses the start), then, with audio enabled, audio_settings::validate() (the game runs without
            /// sound). At most the first problem of each check: it may hide others of the same check. A build without
            /// physics or audio does not check it. Reading the physics section logs one WARN for each key it does not
            /// know, as a start does.
            /// </summary>
            [[nodiscard]] std::vector<startup_problem> startup_problems() const;

            /// <summary>
            /// The module manifests this project names: &lt;root&gt;/module.json when it exists (required, the game
            /// module) and every &lt;searchPath&gt;/*/module.json found on disk, in path order; `required` follows
            /// modules.required by directory name.
            /// </summary>
            [[nodiscard]] std::vector<project_module_entry> module_manifests() const;
    };
}
