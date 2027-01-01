#pragma once

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/editor/protocol/protocol_message.h"

    #include "conjure/core/clock.h"
    #include "conjure/core/json/value.h"
    #include "conjure/core/result.h"
    #include "conjure/core/types.h"
    #include "conjure/engine/project_scripts.h"
    #include "conjure/engine/script_source.h"
    #include "conjure/scripting/managed_build.h"
    #include "conjure/scripting/script_class_registry.h"

    #include <array>
    #include <filesystem>
    #include <functional>
    #include <map>
    #include <memory>
    #include <optional>
    #include <set>
    #include <span>
    #include <string>
    #include <string_view>
    #include <utility>
    #include <vector>
#endif

// Whether the build of the open project's scripts still belongs to their files, and what follows from it: the editor
// loads a build only while it is current, compiles changed scripts by itself in a person's window, and starts Play on a
// current build alone. editor_application owns the one object; editor_context::scripts() points at it.

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
namespace conjure::assets {
    class asset_database;
}

namespace conjure::engine {
    struct engine_context;
}

namespace conjure::scripting {
    class script_runtime;
}

namespace conjure::editor {

    class editor_context;

    enum class script_build_state : u8 {
        UNAVAILABLE,    // no project, or no runtime that can run its scripts
        NO_SCRIPTS,
        CURRENT,
        OUTDATED,       // changes() names the files
        COMPILING,
        FAILED,         // errors() holds what the compiler said about the files as they are
    };

    /// <summary>
    /// What script.compile answers about a build that dotnet ran: its report as the result, or COMPILE_FAILED with the
    /// report as its details.
    /// </summary>
    [[nodiscard]] protocol_response answer_of_build(const scripting::build_report &report);

    /// <summary>
    /// One cached Inspector section. A legacy entry may still have no name after looking in the sources and the
    /// class note. lastFile is the current declaration or the last place Locate knew to look.
    /// </summary>
    struct script_section {
        engine::script_section_state state = engine::script_section_state::NOT_COMPILED;
        std::string name = "";
        std::string widthKey = "";
        std::array<std::string, 2> lines = {};
        std::string tooltip = "";
        std::filesystem::path lastFile = {};
    };

    class script_build {
        public:
            /// <summary>
            /// How long the scripts must have stayed as they are before they are compiled, and how long a Play waits
            /// before the window says so.
            /// </summary>
            static constexpr f64 QUIET_SECONDS = 1.0;
            static constexpr f64 PANEL_SECONDS = 0.5;

        private:
            static constexpr f64 LOOK_SECONDS = 0.5;    // between two looks at the asset database's list
            static constexpr u32 MAX_UNUSED_BUILDS = 3;

            struct own_compile {
                u32 clientId = 0;
                bool forPlay = false;   // cancelling Play leaves its explicit build request in place
                std::optional<protocol_response> answer = std::nullopt;
            };

            struct waiting_play {
                std::function<void()> then = {};
                f64 since = 0.0;
            };

            struct failed_build {
                u64 inputs = 0;
                std::vector<scripting::build_diagnostic> errors = {};
                protocol_response answer = {};
                bool isShown = false;       // the menu asked for it and lists the errors in a dialog
            };

            /// <summary>
            /// Builds in a row that succeeded and yet don't belong to the files on disk, because an input changed while
            /// they ran.
            /// </summary>
            struct unused_builds {
                u32 count = 0;
                u64 inputs = 0;                                 // as the last one left them
                std::vector<std::filesystem::path> files = {};  // the ones written during each of them
                std::string message = "";                       // once there were MAX_UNUSED_BUILDS
            };

            bool mCompilesByItself = false;
            bool mGuardsNullHost = false;

            // The open project, null between two.
            scripting::script_runtime *mRuntime = nullptr;
            const assets::asset_database *mDatabase = nullptr;
            editor_context *mContext = nullptr;             // null while the engine starts
            std::filesystem::path mRoot = {};
            std::filesystem::path mAssets = {};
            std::string mAssetsFolder = "";                 // relative to mRoot, for a sentence
            std::filesystem::path mManaged = {};            // the folder of Conjure's DLLs in use
            bool mCanRun = false;
            bool mIsDotnet = false;

            // The files as the last full check found them. A set of files is known by one hash over all of them.
            std::vector<engine::project_script> mScripts = {};
            engine::script_build_changes mChanges = {};
            u64 mInputs = 0;
            std::optional<u64> mOnDisk = std::nullopt;      // the build's assembly
            bool mIsFresh = false;                          // checked just now, for the load that follows

            // The database's list alone, and those in it whose changes the database misses.
            std::vector<engine::project_script> mList = {};
            std::vector<usize> mUnwatched = {};
            u64 mListed = 0;                                // at the last full check

            u64 mSeen = 0;                                  // the list at the last look
            f64 mSeenAt = -QUIET_SECONDS;                   // when it first was as it is; long ago at the start
            f64 mNextLook = 0.0;
            u64 mRevision = 0;
            bool mWasPlaying = false;                       // since the last look
            bool mWasAutomatic = false;                     // when last editing, including a settings Undo

            u64 mBuilding = 0;
            std::optional<u64> mTried = std::nullopt;       // the inputs of the last build, whatever came of it
            unused_builds mUnused = {};
            std::vector<engine::script_build_input> mWritten = {};  // inputs written during the last build, after it
            std::vector<std::filesystem::path> mTouched = {};       // of these, the ones that build doesn't have
            bool mIsBuiltElsewhere = false;                 // another editor was compiling the project
            std::optional<failed_build> mFailure = std::nullopt;
            bool mNeedsSdk = false;                         // of the last build
            std::set<std::string> mWarnings = {};           // of the last build that succeeded
            std::vector<std::filesystem::path> mToldStrays = {};
            std::optional<u64> mToldUpdate = std::nullopt;  // the inputs the updated Conjure was named for
            std::optional<u64> mCheckedAssembly = std::nullopt;
            std::optional<u64> mLoadedAssembly = std::nullopt;  // the bytes loaded through the check
            std::optional<u64> mFailedLoad = std::nullopt;      // the bytes that could not be loaded
            std::string mLoadProblem = "";                  // of the load while the engine started

            std::unique_ptr<own_compile> mOwn = nullptr;
            std::optional<waiting_play> mPlay = std::nullopt;
            std::optional<protocol_response> mPlayFailure = std::nullopt;
            std::weak_ptr<void> mNextBuild = {};
            scripting::script_class_registry mNotedClasses = {};

            struct declaration {
                std::string name = "";
                usize file = 0;                  // in mScripts
                bool namesBase = false;
            };

            struct cached_section {
                script_section display = {};
                bool loaded = false;
            };

            std::map<u64, declaration> mDeclarations = {};
            std::map<u64, std::filesystem::path> mLastFiles = {};
            std::set<u64> mWithoutFile = {};     // classes the compiler alone found
            std::set<std::filesystem::path> mLeftOut = {};
            bool mListComplete = false;
            bool mHasUnverifiedSources = false;
            std::optional<u64> mIndexedInputs = std::nullopt;
            std::map<u64, cached_section> mSections = {};
            bool mShowsCompile = false;
            bool mShowsRuntime = false;
            bool mShowsHotReloadOff = false;
            std::set<u64> mToldMissing = {};     // until a declaration returns, even across a failed build
            std::optional<u64> mWarnedRevision = std::nullopt;
            u64 mWarnedScene = 0;
            const core::clock *mClock = nullptr;

        public:
            /// <summary>
            /// 'compilesByItself': changed scripts are compiled without being asked. 'guardsNullHost': the null host
            /// takes part like the .NET one, for a test; otherwise it neither compiles nor holds Play back.
            /// </summary>
            script_build(bool compilesByItself, bool guardsNullHost);
            ~script_build();

            script_build(const script_build &) = delete;
            script_build &operator=(const script_build &) = delete;

        public:
            /*---------------------------------------------------------------*/
            // The engine's life

            /// <summary>
            /// The engine has scanned the project's assets and opens no scene yet: loads the scripts' build when it is
            /// current, and from now on lets the runtime load nothing else.
            /// </summary>
            void attach(engine::engine_context &engine);

            /// <summary>
            /// The editor runs on that engine now: the Console says what attach() did.
            /// </summary>
            void bind(editor_context &context);

            /// <summary>
            /// The engine stops. A Play that waits is dropped.
            /// </summary>
            void detach();

            /// <summary>
            /// Once per frame: notices changed scripts, compiles and loads them, and carries on a Play that waits.
            /// </summary>
            void tick();

            /// <summary>
            /// The clock the waits are measured with, which outlives this; null for the engine's.
            /// </summary>
            void set_clock(const core::clock *clock) noexcept {
                mClock = clock;
            }

            /*---------------------------------------------------------------*/
            // State

            [[nodiscard]] script_build_state state() const;

            /// <summary>
            /// A source choice can beat the watcher. Check the files without authorising a later assembly load.
            /// </summary>
            [[nodiscard]] u64 attachment_inputs() {
                check_inputs();
                return mInputs;
            }

            /// <summary>Only show diagnostics from a build of these exact inputs.</summary>
            [[nodiscard]] const protocol_response *attachment_failure() const noexcept {
                return mFailure && mFailure->inputs == mInputs ? &mFailure->answer : nullptr;
            }

            /// <summary>
            /// The project's scripts at the last full check.
            /// </summary>
            [[nodiscard]] std::span<const engine::project_script> scripts() const noexcept {
                return mScripts;
            }

            [[nodiscard]] const engine::script_build_changes &changes() const noexcept {
                return mChanges;
            }

            /// <summary>
            /// Empty unless state() is FAILED, and then too when the build failed without a compiler error.
            /// </summary>
            [[nodiscard]] std::span<const scripting::build_diagnostic> errors() const noexcept;

            /// <summary>
            /// The class with this hash and its fields: the loaded one or, when it is not loaded, as the last loaded
            /// build of the project had it. Null when neither knows it.
            /// </summary>
            [[nodiscard]] const scripting::script_class_info *class_info(u64 classHash) const;

            /// <summary>
            /// Another number each time class_info() may answer differently.
            /// </summary>
            [[nodiscard]] u64 class_revision() const noexcept;

            /// <summary>
            /// The section for a component entry. The reference lasts until the build or list changes.
            /// </summary>
            [[nodiscard]] const script_section &section(u64 hash, std::string_view storedName);

            /// <summary>
            /// The assets folder relative to the project's, for a sentence.
            /// </summary>
            [[nodiscard]] const std::string &assets_folder() const noexcept {
                return mAssetsFolder;
            }

            /// <summary>Whether this editor and the live project both allow automatic script builds.</summary>
            [[nodiscard]] bool compiles_by_itself() const noexcept;

            /// <summary>
            /// Whether the build is current and the runtime has it, by the last full check.
            /// </summary>
            [[nodiscard]] bool is_loaded() const;

            /*---------------------------------------------------------------*/
            // Builds (script.compile, script.reload)

            /// <summary>
            /// script.compile starts a build of 'inputs'.
            /// </summary>
            void build_started(const engine::script_build_inputs &inputs);

            /// <summary>
            /// dotnet has succeeded, and 'inputs' are what its build was made from. One that it writes itself (it did
            /// so in the build before too, and nothing changed it in between) gets its state of now, unless it is a
            /// script or project file with another text: that build doesn't have it. False when an input is left that
            /// was written during the build.
            /// </summary>
            [[nodiscard]] bool settle_inputs(engine::script_build_inputs &inputs);
            void build_finished(const scripting::build_report &report);

            /// <summary>
            /// What script.compile answers the client that asked for the build.
            /// </summary>
            void build_answered(const protocol_response &answer, u32 clientId);

            /// <summary>
            /// The runtime could not load the build. It is not tried again without being asked.
            /// </summary>
            void load_failed() noexcept {
                mFailedLoad = mOnDisk;
            }

            /// <summary>
            /// Whether script.compile names these scripts outside the assets folder: always for a client that asked,
            /// and for the editor's own builds when one of them was not named yet.
            /// </summary>
            [[nodiscard]] bool tells_strays(std::span<const std::filesystem::path> strays, u32 clientId);
            void strays_told(std::vector<std::filesystem::path> strays) {
                mToldStrays = std::move(strays);
            }

            /// <summary>
            /// Why a build that succeeded while the scene plays is not loaded.
            /// </summary>
            [[nodiscard]] std::string why_game_keeps_scripts() const;

            /// <summary>
            /// The build failed because the machine has no usable .NET SDK (after build_finished()).
            /// </summary>
            void sdk_missing() noexcept {
                mNeedsSdk = true;
            }

            /// <summary>
            /// A place for a script.compile that arrives during a build the editor started by itself; it is held as
            /// long as the pointer. Null when that is not what runs, or when another one waits already.
            /// </summary>
            [[nodiscard]] std::shared_ptr<void> reserve_next_build();

            /// <summary>
            /// The file a build of the configuration compiled last writes.
            /// </summary>
            [[nodiscard]] std::filesystem::path assembly() const;

            /// <summary>
            /// Success when the build is current; otherwise STALE_STATE with what changed and script.compile as the
            /// way on.
            /// </summary>
            [[nodiscard]] core::result<void> require_current();

            /*---------------------------------------------------------------*/
            // Play

            /// <summary>
            /// Whether Play may start now, and an assembly of scripts that are all deleted leaves. BUSY while the
            /// scripts are compiled, STALE_STATE when they changed since or are not loaded yet. Without a .NET SDK and
            /// without loaded scripts it may, and the Console says that no script runs.
            /// </summary>
            [[nodiscard]] core::result<void> allow_play();

            /// <summary>
            /// Calls 'then' once the scripts are compiled and loaded, at once when they are. A build that fails drops
            /// it (take_play_failure). Nothing happens while another Play waits.
            /// </summary>
            void request_play(std::function<void()> then);

            /// <summary>
            /// Drops the Play that waits. The build goes on.
            /// </summary>
            void cancel_play() noexcept {
                mPlay.reset();
            }

            [[nodiscard]] bool has_waiting_play() const noexcept {
                return mPlay.has_value();
            }

            /// <summary>
            /// How many scripts the Play that waits has compiled, once it waits for PANEL_SECONDS.
            /// </summary>
            [[nodiscard]] std::optional<usize> shown_play_wait() const;

            /// <summary>
            /// Why the last Play did not start, once: the answer of the build that failed.
            /// </summary>
            [[nodiscard]] std::optional<protocol_response> take_play_failure();

        private:
            [[nodiscard]] bool takes_part() const noexcept;
            [[nodiscard]] f64 now() const;

            void list_scripts();        // mList and mUnwatched
            void check_inputs();
            void look_for_changes();

            /// <summary>
            /// Whether the editor may compile or load now without being asked.
            /// </summary>
            [[nodiscard]] bool allows_automatic_work() const;
            [[nodiscard]] bool is_free() const;
            [[nodiscard]] bool must_compile() const;
            [[nodiscard]] bool must_load() const;

            /// <summary>
            /// Every build of the files as they are wrote one of them anew, so another one would not help.
            /// </summary>
            [[nodiscard]] bool is_given_up() const noexcept {
                return mUnused.count >= MAX_UNUSED_BUILDS && mUnused.inputs == mInputs;
            }
            [[nodiscard]] core::result<void> check_load(const std::filesystem::path &assembly);
            void loaded();
            void drop_deleted_scripts();

            void compile();
            void take_answer();

            /// <summary>
            /// Loads the build that is there and says in the Console what was done: 'done', or that it is loaded.
            /// </summary>
            void load_build(std::string_view done = {});
            [[nodiscard]] protocol_response ask(std::string_view command);
            void go_on_with_play();
            void start_play();
            void refuse_play(protocol_response answer);

            /// <summary>
            /// The scripts of the Play that waits don't compile: it starts without them when only the SDK is missing.
            /// 'isShown': the menu tells the person, so nothing else does.
            /// </summary>
            void end_play_wait(protocol_response answer, bool isShown);

            void index_sources();
            [[nodiscard]] bool list_is_unread() const noexcept;
            void refresh_sections();
            [[nodiscard]] script_section describe_section(u64 hash, std::string_view storedName, bool loaded) const;
            void warn_missing_scripts();

            void note_classes();
            void read_noted_classes();
            void tell_errors(const protocol_response &answer) const;

            /// <summary>
            /// Writes the warnings of a build that succeeded to the Console, as far as the build before didn't have
            /// them. 'isTold': its client has them already.
            /// </summary>
            void take_warnings(const protocol_response &answer, bool isTold);

            /// <summary>
            /// Writes 'diagnostic' of script.compile's answer to the Console, unless 'told' has it.
            /// </summary>
            void tell_diagnostic(const core::json::value &diagnostic, std::set<std::string> &told) const;
            void tell_loaded() const;
            void tell_about_components() const;
            void tell_about_other_assembly() const;

            /// <summary>
            /// "assets/scripts/Swing.cs changed; assets/scripts/Door.cs is new", for a sentence.
            /// </summary>
            [[nodiscard]] std::string describe_changes() const;

            /// <summary>
            /// Why no build of the files as they are can be used (is_given_up()).
            /// </summary>
            [[nodiscard]] std::string describe_unused_build() const;
            [[nodiscard]] std::string project_path(const std::filesystem::path &file) const;
    };
}
#else
namespace conjure::editor {

    /// <summary>
    /// A build without the scripting module has no scripts to look after.
    /// </summary>
    class script_build {};
}
#endif
