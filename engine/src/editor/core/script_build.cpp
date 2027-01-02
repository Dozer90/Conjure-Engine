#include "editor/core/script_build.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/commands/script_files.h"
    #include "editor/core/prefab_follow.h"
    #include "editor/core/script_source.h"

    #include "conjure/editor/command_dispatcher.h"
    #include "conjure/editor/editor_context.h"
    #include "conjure/editor/editor_error.h"
    #include "conjure/editor/event_broadcaster.h"
    #include "conjure/editor/log_category.h"
    #include "conjure/editor/play_controller.h"

    #include "conjure/assets/asset_database.h"
    #include "conjure/core/delegate.h"
    #include "conjure/core/error.h"
    #include "conjure/core/hash.h"
    #include "conjure/core/json/document.h"
    #include "conjure/core/json/value.h"
    #include "conjure/core/native_path.h"
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/chunk_view.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/serialization.h"
    #include "conjure/ecs/world.h"
    #include "conjure/engine/application.h"
    #include "conjure/engine/engine_config.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/engine/export.h"
    #include "conjure/engine/project.h"
    #include "conjure/scene/entity_label.h"
    #include "conjure/scene/scene.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_host.h"
    #include "conjure/scripting/script_runtime.h"

    #include <algorithm>
    #include <format>
    #include <iterator>
    #include <map>
    #include <set>
    #include <system_error>
    #include <utility>

namespace conjure::editor {

    namespace {
        constexpr std::string_view CLASSES_FILE_NAME = "classes.json";
        constexpr u32 CLASSES_FILE_VERSION = 1;
        constexpr usize NAMED_FILES = 5;    // in a sentence; the rest is counted

        [[nodiscard]] std::string utf8(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        [[nodiscard]] std::string hash_text(u64 hash) {
            return std::format("{:016x}", hash);
        }

        [[nodiscard]] std::string counted(usize count, std::string_view one, std::string_view many) {
            return std::format("{} {}", count, count == 1 ? one : many);
        }

        [[nodiscard]] std::optional<u64> hash_of_file(const std::filesystem::path &file) {
            const core::result<std::vector<engine::script_build_input>> hashed =
              engine::hash_script_build_inputs(std::span(&file, 1));
            return hashed.has_value() ? std::optional<u64>(hashed.value().front().hash) : std::nullopt;
        }

        /// <summary>
        /// One hash over all these files, whatever their order.
        /// </summary>
        [[nodiscard]] u64 hash_of_files(std::span<const engine::script_build_input> files) {
            std::map<std::string, u64> sorted = {};
            for (const engine::script_build_input &file : files) {
                sorted[utf8(file.path)] = file.hash;
            }
            u64 hash = core::hash::fnv1a64(std::string_view());
            for (const auto &[path, content] : sorted) {
                hash = core::hash::fnv1a64(std::format("{}\n{:016x}\n", path, content), hash);
            }
            return hash;
        }

        [[nodiscard]] u64 hash_of_inputs(const engine::script_build_inputs &inputs) {
            std::vector<engine::script_build_input> files = inputs.scripts;
            files.insert(files.end(), inputs.projectFiles.begin(), inputs.projectFiles.end());
            return hash_of_files(files);
        }

        [[nodiscard]] u64 hash_of_list(std::span<const engine::project_script> scripts) {
            std::vector<engine::script_build_input> files = {};
            for (const engine::project_script &script : scripts) {
                files.push_back({script.file, script.hash});
            }
            return hash_of_files(files);
        }

        /// <summary>
        /// The files with their hashes; 0 for one that cannot be read, which then differs from any build's.
        /// </summary>
        [[nodiscard]] std::vector<engine::script_build_input> hash_files(
          std::span<const std::filesystem::path> files
        ) {
            std::vector<engine::script_build_input> inputs = {};
            for (const std::filesystem::path &file : files) {
                inputs.push_back({file, hash_of_file(file).value_or(0)});
            }
            return inputs;
        }

        [[nodiscard]] usize compiled_count(std::span<const engine::project_script> scripts) {
            return static_cast<usize>(std::ranges::count(
              scripts,
              engine::script_use::COMPILED,
              &engine::project_script::use
            ));
        }

        /// <summary>
        /// True for a DLL that comes with Conjure.
        /// </summary>
        [[nodiscard]] bool is_own_library(const std::filesystem::path &file) {
            return utf8(file.filename()).starts_with("Conjure.") && file.extension() == std::filesystem::path(".dll");
        }

        [[nodiscard]] core::json::document field_document(const scripting::script_field_info &field) {
            core::json::document document = core::json::object({
              {"name", std::string_view(field.name)},
              {"kind", scripting::to_string(field.kind)},
              {"elementKind", scripting::to_string(field.elementKind)},
            });
            if (field.defaultValue.root().is_valid()) {
                document.set("default", field.defaultValue);
            }
            if (field.meta.root().is_valid()) {
                document.set("meta", field.meta);
            }
            return document;
        }

        /// <summary>
        /// The class field_document() described; nullopt for anything else.
        /// </summary>
        [[nodiscard]] std::optional<scripting::script_class_info> class_of(const core::json::value &described) {
            scripting::script_class_info info = {};
            info.fullName = std::string(described["name"].as_string());
            if (info.fullName.empty()) {
                return std::nullopt;
            }
            info.hash = scripting::script_name_hash(info.fullName);
            for (const core::json::value value : described["fields"]) {
                scripting::script_field_info field = {};
                field.name = std::string(value["name"].as_string());
                field.hash = scripting::script_name_hash(field.name);
                field.kind = scripting::parse_script_field_kind(value["kind"].as_string());
                field.elementKind = scripting::parse_script_field_kind(value["elementKind"].as_string());
                if (field.name.empty() || field.kind == scripting::script_field_kind::COUNT ||
                    field.elementKind == scripting::script_field_kind::COUNT) {
                    return std::nullopt;
                }
                if (value["default"].is_valid()) {
                    field.defaultValue = core::json::document::from_value(value["default"]);
                }
                if (value["meta"].is_valid()) {
                    field.meta = core::json::document::from_value(value["meta"]);
                }
                info.fields.push_back(std::move(field));
            }
            return info;
        }

        [[nodiscard]] protocol_response refusal(protocol_error_code code, std::string message) {
            protocol_response answer = {};
            answer.errorCode = code;
            answer.errorMessage = std::move(message);
            return answer;
        }
    }

    protocol_response answer_of_build(const scripting::build_report &report) {
        core::json::document diagnostics = core::json::document::array();
        for (const scripting::build_diagnostic &diagnostic : report.diagnostics) {
            diagnostics.push_back(core::json::object({
              {"file", std::string_view(diagnostic.file)},
              {"line", diagnostic.line},
              {"column", diagnostic.column},
              {"severity", diagnostic.isError ? "error" : "warning"},
              {"code", std::string_view(diagnostic.code)},
              {"message", std::string_view(diagnostic.message)},
            }));
        }
        core::json::document result = core::json::object({
          {"succeeded", report.succeeded},
          {"timedOut", report.timedOut},
          {"exitCode", report.exitCode},
          {"diagnostics", diagnostics},
          {"errors", report.error_count()},
          {"warnings", report.warning_count()},
          {"durationMs", report.elapsedSeconds * 1000.0},
        });
        protocol_response answer = {};
        answer.ok = report.succeeded;
        if (answer.ok) {
            answer.result = std::move(result);
            return answer;
        }
        answer.errorCode = protocol_error_code::COMPILE_FAILED;
        answer.errorDetails = std::move(result);
        if (report.timedOut && !report.launch.has_value()) {
            answer.errorMessage =
              std::format("The scripts were not compiled: {}.", report.launch.get_error().message());
        } else if (report.exitCode == 0 && !report.diagnostics.empty()) {
            // dotnet succeeded, and its build is not used: script.compile put the reason last.
            answer.errorMessage = report.diagnostics.back().message;
        } else {
            answer.errorMessage = std::format(
              "dotnet build exited with {} ({} error(s))",
              report.exitCode,
              report.error_count()
            );
        }
        return answer;
    }

    script_build::script_build(bool compilesByItself, bool guardsNullHost) :
        mCompilesByItself(compilesByItself),
        mGuardsNullHost(guardsNullHost) {}

    script_build::~script_build() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // The engine's life

    void script_build::attach(engine::engine_context &engine) {
        detach();
        if (engine.scripting == nullptr || engine.project == nullptr) {
            return;
        }
        mRuntime = engine.scripting;
        mDatabase = engine.assetDatabase;
        mRoot = engine.project->root_directory();
        mAssets = engine.project->assets_directory();
        mAssetsFolder = engine::script_assets_folder(mRoot, mAssets).value_or(std::string("assets"));
        mManaged = engine.app != nullptr ? engine.app->managed_directory() : std::filesystem::path();
        mIsDotnet = mRuntime->backend() == scripting::script_backend::DOTNET;
        // A null host nobody asked for stands in for a missing .NET and runs no script. In Safe Mode none may run:
        // neither the build that is there is loaded nor a new one made, whatever happens to the files.
        const bool mayRun = engine.config == nullptr || engine.config->runsProjectCode;
        mCanRun = mayRun && mRuntime->status() == scripting::script_host_status::READY &&
          (mIsDotnet || (engine.config != nullptr && engine.config->scripting.useNullHost));
        mRuntime->on_reloaded = core::delegate<void()>::bind([this]() {
            loaded();
        });
        mRuntime->set_load_check([this](const std::filesystem::path &assembly) {
            return check_load(assembly);
        });
        if (mDatabase == nullptr) {
            return;     // an exported game: nothing in it can be compiled
        }
        read_noted_classes();
        mRevision = mDatabase->revision();
        check_inputs();
        mSeen = mListed;
        if (!mCanRun || compiled_count(mScripts) == 0 || !mChanges.is_current()) {
            return;
        }
        mIsFresh = true;
        const core::result<void> outcome = mRuntime->load_game_assembly(assembly());
        if (!outcome.has_value()) {
            mLoadProblem = outcome.get_error().message();
            load_failed();
        }
    }

    void script_build::bind(editor_context &context) {
        mContext = &context;
        mWasAutomatic = compiles_by_itself();
        warn_missing_scripts();
        if (mCanRun && mDatabase != nullptr) {
            tell_about_other_assembly();
        }
        if (!takes_part()) {
            return;
        }
        if (!mLoadProblem.empty()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "The compiled scripts could not be loaded: {}", mLoadProblem);
        } else if (mLoadedAssembly.has_value()) {
            tell_loaded();
        } else if (compiled_count(mScripts) != 0 && !mCompilesByItself) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "The scripts are not loaded: {}. Run script.compile, then script.reload.",
              describe_changes()
            );
        }
    }

    void script_build::detach() {
        if (mContext != nullptr && mOwn != nullptr) {
            mContext->unregister_response_sink(mOwn->clientId);
            mContext->events().unregister_client(mOwn->clientId);
        }
        if (mRuntime != nullptr) {
            mRuntime->set_load_check({});
            mRuntime->on_reloaded = {};
        }
        mRuntime = nullptr;
        mDatabase = nullptr;
        mContext = nullptr;
        mRoot.clear();
        mAssets.clear();
        mAssetsFolder.clear();
        mManaged.clear();
        mCanRun = false;
        mIsDotnet = false;
        mScripts.clear();
        mChanges = {};
        mInputs = 0;
        mOnDisk.reset();
        mIsFresh = false;
        mList.clear();
        mUnwatched.clear();
        mListed = 0;
        mSeen = 0;
        mSeenAt = -QUIET_SECONDS;
        mNextLook = 0.0;
        mWasPlaying = false;
        mWasAutomatic = false;
        mTried.reset();
        mUnused = {};
        mWritten.clear();
        mTouched.clear();
        mIsBuiltElsewhere = false;
        mFailure.reset();
        mNeedsSdk = false;
        mWarnings.clear();
        mToldStrays.clear();
        mToldUpdate.reset();
        mCheckedAssembly.reset();
        mLoadedAssembly.reset();
        mFailedLoad.reset();
        mLoadProblem.clear();
        mOwn.reset();
        mPlay.reset();
        mPlayFailure.reset();
        mNextBuild.reset();
        mNotedClasses.clear();
        mDeclarations.clear();
        mLastFiles.clear();
        mWithoutFile.clear();
        mLeftOut.clear();
        mListComplete = false;
        mIndexedInputs.reset();
        mSections.clear();
        mToldMissing.clear();
        mWarnedRevision.reset();
    }

    void script_build::tick() {
        mIsFresh = false;
        if (mContext == nullptr || mDatabase == nullptr) {
            return;
        }
        take_answer();
        look_for_changes();
        if (!takes_part()) {
            warn_missing_scripts();
            return;
        }
        if (mPlay.has_value()) {
            go_on_with_play();
        } else if (must_compile()) {
            compile();
        } else if (must_load()) {
            load_build();
        }
        warn_missing_scripts();
    }

    bool script_build::takes_part() const noexcept {
        return mCanRun && mDatabase != nullptr && (mIsDotnet || mGuardsNullHost);
    }

    bool script_build::compiles_by_itself() const noexcept {
        const auto *project = mContext != nullptr ? mContext->project() : nullptr;
        return mCompilesByItself && takes_part() && project != nullptr && project->description().scripting.hotReload;
    }

    f64 script_build::now() const {
        if (mClock != nullptr) {
            return mClock->now_seconds();
        }
        return mContext != nullptr ? mContext->engine().clock().now_seconds() : 0.0;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // State

    script_build_state script_build::state() const {
        if (!mCanRun || mDatabase == nullptr) {
            return script_build_state::UNAVAILABLE;
        }
        if (mContext != nullptr && mContext->script_compile_pending()) {
            return script_build_state::COMPILING;
        }
        if (compiled_count(mScripts) == 0) {
            return script_build_state::NO_SCRIPTS;
        }
        if (mChanges.is_current()) {
            return script_build_state::CURRENT;
        }
        const bool isFailed = mFailure.has_value() && mFailure->inputs == mInputs;
        return isFailed ? script_build_state::FAILED : script_build_state::OUTDATED;
    }

    std::span<const scripting::build_diagnostic> script_build::errors() const noexcept {
        if (!mFailure.has_value() || mFailure->inputs != mInputs) {
            return {};
        }
        return mFailure->errors;
    }

    const scripting::script_class_info *script_build::class_info(u64 classHash) const {
        const scripting::script_class_info *active =
          mRuntime != nullptr ? mRuntime->classes().find(classHash) : nullptr;
        return active != nullptr ? active : mNotedClasses.find(classHash);
    }

    u64 script_build::class_revision() const noexcept {
        // Neither goes down, so the sum changes with each of them.
        return mNotedClasses.revision() + (mRuntime != nullptr ? mRuntime->classes().revision() : 0);
    }

    void script_build::list_scripts() {
        mList = engine::find_project_scripts(*mDatabase, mAssets);
        // The database reads no script whose .meta is damaged or a copy, so its revision stays when one is edited.
        mUnwatched.clear();
        for (usize index = 0; index < mList.size(); ++index) {
            const std::optional<assets::asset_record> record = mDatabase->find(mList[index].id);
            if (!record.has_value() || record->sourceHash == 0) {
                mUnwatched.push_back(index);
            }
        }
    }

    void script_build::check_inputs() {
        mIsFresh = false;
        if (mDatabase == nullptr) {
            return;
        }
        list_scripts();
        mListed = hash_of_list(mList);
        mScripts = mList;
        // A file that was just deleted may still have its record. An inaccessible file is not evidence of loss.
        std::erase_if(mScripts, [](const engine::project_script &script) {
            std::error_code error = {};
            const bool regular = std::filesystem::is_regular_file(core::native_path(script.file), error);
            return !regular && (!error || error == std::errc::no_such_file_or_directory);
        });
        std::vector<std::filesystem::path> files = {};
        for (const engine::project_script &script : mScripts) {
            files.push_back(script.file);
        }
        engine::script_build_inputs inputs = {};
        inputs.scripts = hash_files(files);
        // A manual check can beat the watcher. Index precisely the bytes whose hash the build check used.
        for (usize index = 0; index < mScripts.size(); ++index) {
            mScripts[index].hash = inputs.scripts[index].hash;
        }
        inputs.projectFiles = hash_files(engine::find_script_project_files(mRoot));
        mInputs = hash_of_inputs(inputs);
        mChanges = engine::compare_script_build(mRoot, assembly(), inputs.scripts, mManaged);
        mOnDisk = hash_of_file(assembly());
        index_sources();
    }

    void script_build::look_for_changes() {
        if (!mContext->play().is_editing()) {
            mWasPlaying = true;     // nothing is compiled or loaded before Stop
            return;
        }
        const bool hasStopped = std::exchange(mWasPlaying, false);
        // A setting edit and its Undo both replace the editor's project settings. The startup configuration
        // does not follow them. Enabling the switch also catches edits made before the next database look.
        const bool automatic = compiles_by_itself();
        const bool enabled = automatic && !mWasAutomatic;
        mWasAutomatic = automatic;
        if (enabled) {
            mRevision = mDatabase->revision();
            check_inputs();
            mSeen = mListed;
            mSeenAt = -QUIET_SECONDS;
            mSections.clear();
            mWarnedRevision.reset();
            mIsBuiltElsewhere = false;
            return;
        }
        // The database's list is read only when it has changed, and at most twice a second: during an import it
        // changes all the time.
        const f64 time = now();
        const u64 revision = mDatabase->revision();
        if ((revision != mRevision || !mUnwatched.empty()) && (hasStopped || time >= mNextLook)) {
            mNextLook = time + LOOK_SECONDS;
            if (revision != mRevision) {
                mRevision = revision;
                list_scripts();
                // A section read before this look could not establish absence, even if only a texture changed.
                mSections.clear();
                mWarnedRevision.reset();
            } else {
                for (const usize index : mUnwatched) {
                    mList[index].hash = hash_of_file(mList[index].file).value_or(0);
                }
            }
            const u64 listed = hash_of_list(mList);
            if (listed != mSeen) {
                mSeen = listed;
                mSeenAt = hasStopped ? -QUIET_SECONDS : time;   // what was saved in Play waits no longer
            }
        }
        if ((mSeen == mListed && !mIsBuiltElsewhere) || time - mSeenAt < QUIET_SECONDS) {
            return;
        }
        check_inputs();
        mSeen = mListed;
        if (mIsBuiltElsewhere) {
            // The other editor's build may be just the one that is needed; without it, must_compile() tries again.
            mIsBuiltElsewhere = false;
            if (must_load()) {
                load_build("Compiled by another editor");
            }
        }
    }

    bool script_build::must_compile() const {
        return !mChanges.is_current() && mTried != mInputs && !is_given_up() && is_free();
    }

    bool script_build::must_load() const {
        return mChanges.is_current() && !is_loaded() && mOnDisk != mFailedLoad && is_free();
    }

    bool script_build::is_free() const {
        return mOwn == nullptr && allows_automatic_work() && now() - mSeenAt >= QUIET_SECONDS &&
          compiled_count(mScripts) != 0;
    }

    bool script_build::allows_automatic_work() const {
        if (!compiles_by_itself()) {
            return false;
        }
        const editor_host *host = mContext->host();
        const bool isAsked = mContext->trust_prompt().has_value() || mContext->unrecorded_prompt().has_value() ||
          mContext->script_move_prompt() != nullptr;
        // An export builds the same scripts in the same folders.
        return mContext->play().is_editing() && !mContext->script_compile_pending() && !isAsked &&
          (host == nullptr || !host->has_pending_project_open()) && mContext->export_cancel_flag() == nullptr;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Loading

    std::filesystem::path script_build::assembly() const {
        return engine::built_game_assembly(
          mRoot,
          mContext != nullptr ? std::string_view(mContext->last_script_configuration()) : std::string_view("Debug")
        );
    }

    core::result<void> script_build::require_current() {
        check_inputs();
        if (!mChanges.is_current()) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              is_given_up() ? mUnused.message : std::format("{}: run script.compile first", describe_changes())
            );
        }
        mIsFresh = true;
        return core::result<void>::success();
    }

    core::result<void> script_build::check_load(const std::filesystem::path &assembly) {
        const bool isFresh = std::exchange(mIsFresh, false);
        mCheckedAssembly.reset();
        if (assembly.empty()) {
            return core::result<void>::success();   // no file: only the null host takes that
        }
        const std::optional<u64> hash = hash_of_file(assembly);
        if (!hash.has_value()) {
            return core::result<void>::success();   // the runtime says what is wrong with it
        }
        if (hash != mLoadedAssembly) {
            if (assembly.lexically_normal() != this->assembly().lexically_normal()) {
                return core::make_error(
                  protocol_error_code::STALE_STATE,
                  std::format("'{}' is not the build of this project's scripts", utf8(assembly))
                );
            }
            if (!isFresh) {
                CONJURE_TRY(require_current());
                mIsFresh = false;
            }
        }
        mCheckedAssembly = hash;
        return core::result<void>::success();
    }

    bool script_build::is_loaded() const {
        return mChanges.is_current() && mLoadedAssembly.has_value() && mRuntime->is_assembly_loaded() &&
          mOnDisk == mLoadedAssembly;
    }

    void script_build::loaded() {
        mLoadedAssembly = std::exchange(mCheckedAssembly, std::nullopt);
        if (is_loaded()) {
            for (const scripting::script_class_info &info : mRuntime->classes().classes()) {
                mToldMissing.erase(info.hash);
            }
        }
        mSections.clear();
        mWarnedRevision.reset();
        if (mLoadedAssembly.has_value() && takes_part()) {
            note_classes();
        }
        // Whether a struct can be switched may have changed, which counts like a change of every prefab that holds
        // it: the open scene's text is taken against what its copies show, and they are joined again.
        if (mContext != nullptr) {
            mContext->prefab_following().note_types_changed();
        }
        tell_about_components();
    }

    void script_build::drop_deleted_scripts() {
        // An assembly that did not come through the check belongs to whoever loaded it.
        if (mLoadedAssembly.has_value()) {
            mRuntime->unload_game_assembly();
            mSections.clear();
            mWarnedRevision.reset();
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Builds

    void script_build::build_started(const engine::script_build_inputs &inputs) {
        mBuilding = hash_of_inputs(inputs);
        mTried = mBuilding;
        mNeedsSdk = false;
        mTouched.clear();
        if (mUnused.inputs != mBuilding) {
            mUnused = {};
        }
    }

    bool script_build::settle_inputs(engine::script_build_inputs &inputs) {
        const std::vector<engine::script_build_input> before = std::exchange(mWritten, {});
        const auto settle = [&](std::vector<engine::script_build_input> &group, bool takesNewText) {
            for (engine::script_build_input &input : group) {
                std::optional<engine::script_build_input> now = engine::rewritten_script_build_input(input);
                if (!now.has_value()) {
                    continue;
                }
                const bool isOwnWork = std::ranges::any_of(before, [&input](const engine::script_build_input &last) {
                    return last.path == input.path && last.state.has_value() && input.state.has_value() &&
                      last.state->same_file_and_time(*input.state);
                });
                mWritten.push_back(*now);
                if (isOwnWork && (takesNewText || now->hash == input.hash)) {
                    input = std::move(*now);
                } else {
                    mTouched.push_back(input.path);
                }
            }
        };
        settle(inputs.scripts, false);
        settle(inputs.projectFiles, false);
        settle(inputs.references, true);
        return mTouched.empty();
    }

    void script_build::build_finished(const scripting::build_report &report) {
        mNeedsSdk = false;
        mSeenAt = now();    // the usual second for the client that asked, to load the build itself
        mFailure.reset();
        check_inputs();
        if (!report.succeeded) {
            mFailure = failed_build{.inputs = mBuilding, .answer = answer_of_build(report)};
            std::ranges::copy_if(
              report.diagnostics,
              std::back_inserter(mFailure->errors),
              &scripting::build_diagnostic::isError
            );
            return;
        }
        if (mDatabase == nullptr || mChanges.is_current()) {
            mUnused = {};
            return;
        }
        // An input changed during the build, so it is made again: by itself in a window, else by who asks next.
        mTried.reset();
        std::vector<std::filesystem::path> files = mTouched;
        std::erase_if(files, [this](const std::filesystem::path &file) {
            return mUnused.count != 0 && std::ranges::find(mUnused.files, file) == mUnused.files.end();
        });
        if (files.empty() && !mTouched.empty()) {
            mUnused = {};       // other files than last time: people save, and no build writes these
            files = mTouched;
        }
        ++mUnused.count;
        mUnused.inputs = mInputs;
        mUnused.files = std::move(files);
        if (is_given_up()) {
            mUnused.message = describe_unused_build();
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", mUnused.message);
        }
    }

    void script_build::build_answered(const protocol_response &answer, u32 clientId) {
        const bool isOwn = mOwn != nullptr && clientId == mOwn->clientId;
        const bool isFromWindow = clientId == 0;
        if (answer.ok) {
            if (!isOwn) {
                take_warnings(answer, true);
            }
            return;
        }
        if (mFailure.has_value()) {
            mFailure->answer = answer;
            mFailure->isShown = isFromWindow;
        }
        if (!isOwn && !isFromWindow && mCompilesByItself) {
            tell_errors(answer);
        }
    }

    bool script_build::tells_strays(std::span<const std::filesystem::path> strays, u32 clientId) {
        const bool isOwn = mOwn != nullptr && clientId == mOwn->clientId;
        const bool isNew = std::ranges::any_of(strays, [this](const std::filesystem::path &file) {
            return std::ranges::find(mToldStrays, file) == mToldStrays.end();
        });
        if (isOwn && !isNew) {
            return false;
        }
        mToldStrays.assign(strays.begin(), strays.end());
        return true;
    }

    std::shared_ptr<void> script_build::reserve_next_build() {
        if (mOwn == nullptr || !mNextBuild.expired()) {
            return nullptr;
        }
        std::shared_ptr<void> place = std::make_shared<int>(0);
        mNextBuild = place;
        return place;
    }

    void script_build::compile() {
        const auto isOwn = [](const std::vector<std::filesystem::path> &files) {
            return std::ranges::any_of(files, is_own_library);
        };
        // Once for these files: while another editor compiles the project, this one asks again every second.
        if (mToldUpdate != mInputs && (isOwn(mChanges.changed) || isOwn(mChanges.removed))) {
            mToldUpdate = mInputs;
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "Conjure was updated since your scripts were compiled. Compiling them again."
            );
        }
        mTried = mInputs;
        mNeedsSdk = false;
        mOwn = std::make_unique<own_compile>();
        mOwn->forPlay = mPlay.has_value();
        mOwn->clientId = mContext->events().register_client({});
        mContext->register_response_sink(mOwn->clientId, [this](const protocol_response &answer) {
            if (mOwn != nullptr) {
                mOwn->answer = answer;
            }
        });
        protocol_request request = {};
        request.id = make_id(0);
        request.command = "script.compile";
        request.args = core::json::object({
          {"configuration", std::string_view(mContext->last_script_configuration())},
        });
        request.clientId = mOwn->clientId;
        std::optional<protocol_response> refused = mContext->dispatcher().dispatch(request);
        if (refused.has_value()) {
            mOwn->answer = std::move(refused);
        }
    }

    void script_build::take_answer() {
        if (mOwn == nullptr || !mOwn->answer.has_value()) {
            return;
        }
        const bool requested = mOwn->forPlay || mPlay.has_value();
        protocol_response answer = std::move(*mOwn->answer);
        mContext->unregister_response_sink(mOwn->clientId);
        mContext->events().unregister_client(mOwn->clientId);
        mOwn.reset();
        if (answer.ok) {
            take_warnings(answer, false);
            // Always report diagnostics. Only the automatic load waits for Hot reload or a question
            // to be settled. must_load() checks again without starting another build.
            if (!requested && !allows_automatic_work()) {
                return;
            }
            load_build(
              std::format("Scripts compiled in {:.1f} s", answer.result.root()["durationMs"].as_f64() / 1000.0)
            );
            return;
        }
        if (answer.errorCode == protocol_error_code::BUSY) {
            mTried.reset();
            mIsBuiltElsewhere = true;
            mSeenAt = now();
            if (mPlay.has_value()) {
                refuse_play(std::move(answer));
            }
            return;
        }
        if (answer.errorCode == protocol_error_code::CANCELLED) {
            mPlay.reset();
            return;
        }
        if (!mPlay.has_value()) {
            tell_errors(answer);
        } else if (mTried == mInputs) {
            end_play_wait(std::move(answer), false);
        }
        // Otherwise a script was saved during the build, and go_on_with_play() compiles what is there now.
    }

    void script_build::load_build(std::string_view done) {
        const protocol_response reloaded = ask("script.reload");
        if (reloaded.ok && done.empty()) {
            tell_loaded();
        } else if (reloaded.ok) {
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "{}: {} loaded.",
              done,
              counted(mRuntime->classes().size(), "class", "classes")
            );
        } else if (reloaded.errorCode != protocol_error_code::STALE_STATE) {
            // Stale: an input changed during the build, and build_finished() has seen to it.
            CONJURE_LOG_WARN(LOG_EDITOR, "The compiled scripts could not be loaded: {}", reloaded.errorMessage);
        }
    }

    protocol_response script_build::ask(std::string_view command) {
        protocol_request request = {};
        request.command = std::string(command);
        const std::optional<protocol_response> answer = mContext->dispatcher().dispatch(request);
        return answer.value_or(refusal(protocol_error_code::INTERNAL, "no answer"));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Play

    core::result<void> script_build::allow_play() {
        if (mContext == nullptr || !takes_part()) {
            return core::result<void>::success();
        }
        if (mOwn != nullptr || mContext->script_compile_pending()) {
            return core::make_error(
              protocol_error_code::BUSY,
              "play.start: the scripts are being compiled; play once they are done"
            );
        }
        check_inputs();
        if (compiled_count(mScripts) == 0) {
            drop_deleted_scripts();
            return core::result<void>::success();
        }
        if (mNeedsSdk && mRuntime->classes().size() == 0) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "Playing without scripts: they are not compiled, and compiling needs the .NET {} SDK.",
              engine::required_dotnet_sdk_version()
            );
            return core::result<void>::success();
        }
        if (!mChanges.is_current()) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              is_given_up()
                ? mUnused.message
                : std::format("play.start: {}: run script.compile, then script.reload", describe_changes())
            );
        }
        if (!is_loaded()) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              "play.start: the scripts were compiled but not loaded: run script.reload first"
            );
        }
        return core::result<void>::success();
    }

    void script_build::request_play(std::function<void()> then) {
        if (mPlay.has_value()) {
            return;
        }
        if (mContext == nullptr || !takes_part()) {
            then();
            return;
        }
        mPlayFailure.reset();
        mFailure.reset();       // from here on: a build that fails while this Play waits
        mPlay = waiting_play{.then = std::move(then), .since = now()};
        go_on_with_play();
    }

    void script_build::go_on_with_play() {
        if (mOwn != nullptr || mContext->script_compile_pending()) {
            return;
        }
        check_inputs();
        if (compiled_count(mScripts) == 0) {
            drop_deleted_scripts();
            start_play();
            return;
        }
        if (!mChanges.is_current()) {
            if (mFailure.has_value() && mFailure->inputs == mInputs) {
                // A client's or the menu's build of these files.
                end_play_wait(mFailure->answer, mFailure->isShown);
            } else if (is_given_up()) {
                refuse_play(refusal(protocol_error_code::STALE_STATE, mUnused.message));
            } else {
                compile();
            }
            return;
        }
        if (!is_loaded()) {
            protocol_response reloaded = ask("script.reload");
            if (!reloaded.ok) {
                refuse_play(std::move(reloaded));
                return;
            }
        }
        start_play();
    }

    void script_build::start_play() {
        const std::function<void()> then = std::move(mPlay->then);
        mPlay.reset();
        then();
    }

    void script_build::refuse_play(protocol_response answer) {
        mPlay.reset();
        mPlayFailure = std::move(answer);
    }

    void script_build::end_play_wait(protocol_response answer, bool isShown) {
        if (mNeedsSdk && mRuntime->classes().size() == 0) {
            start_play();       // allow_play() says that no script runs
        } else if (isShown) {
            mPlay.reset();
        } else if (mNeedsSdk) {
            refuse_play(refusal(
              protocol_error_code::NOT_AVAILABLE,
              std::format(
                "Scripts changed since they were compiled, and compiling needs the .NET {} SDK.",
                engine::required_dotnet_sdk_version()
              )
            ));
        } else {
            refuse_play(std::move(answer));
        }
    }

    std::optional<usize> script_build::shown_play_wait() const {
        if (!mPlay.has_value() || now() - mPlay->since < PANEL_SECONDS) {
            return std::nullopt;
        }
        return compiled_count(mScripts);
    }

    std::optional<protocol_response> script_build::take_play_failure() {
        return std::exchange(mPlayFailure, std::nullopt);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Script sections and the Console

    void script_build::index_sources() {
        mSections.clear();
        mWarnedRevision.reset();
        if (mIndexedInputs != mInputs || !mListComplete) {
            mIndexedInputs = mInputs;
            mDeclarations.clear();
            mListComplete = true;
            for (usize index = 0; index < mScripts.size(); ++index) {
                const engine::project_script &script = mScripts[index];
                const csharp::source_file file = csharp::read_project_source(script);
                mListComplete = mListComplete && file.isComplete;
                for (const csharp::class_declaration &type : file.classes) {
                    if (type.isFileLocal) {
                        continue;
                    }
                    const u64 hash = scripting::script_name_hash(type.fullName);
                    // For a partial class prefer the part that names its base over a separate file of fields.
                    const auto found = mDeclarations.find(hash);
                    if (found == mDeclarations.end() || (!found->second.namesBase && !type.baseNames.empty())) {
                        mDeclarations[hash] = {type.fullName, index, !type.baseNames.empty()};
                        mLastFiles[hash] = script.file;
                    }
                    mToldMissing.erase(hash);
                }
            }
        }

        // A file can move and be edited at once. Until the resulting build is loaded it might hold the old
        // class in a form only the compiler recognises. A pure deletion needs no build to show the loss.
        const auto sourceChanged = [this](const std::filesystem::path &path) {
            return std::ranges::find(mScripts, path, &engine::project_script::file) != mScripts.end();
        };
        mHasUnverifiedSources = std::ranges::any_of(mChanges.added, sourceChanged) ||
          std::ranges::any_of(mChanges.changed, sourceChanged);

        // The actual Compile list wins even for bin/, obj/ and .CS. A customised Game.csproj can include them.
        mLeftOut.clear();
        if (mChanges.is_current()) {
            const auto list = engine::read_script_build_list(engine::script_artifacts_folder(mRoot) / "compiled.txt");
            if (list.has_value()) {
                const auto compared = engine::compare_compiled_scripts(
                  list.value().scripts, mScripts, mAssets, mAssetsFolder
                );
                if (compared.has_value()) {
                    for (const engine::project_script &left : compared.value().leftOut) {
                        mLeftOut.insert(left.file);
                    }
                    return;
                }
            }
        }
        for (const engine::project_script &script : mScripts) {
            if (script.use != engine::script_use::COMPILED) {
                mLeftOut.insert(script.file);
            }
        }
    }

    bool script_build::list_is_unread() const noexcept {
        return mDatabase != nullptr && (mDatabase->revision() != mRevision || mSeen != mListed);
    }

    void script_build::refresh_sections() {
        const bool running = mContext != nullptr && mContext->can_run_scripts();
        const bool compiling = mContext != nullptr && mContext->script_compile_pending();
        const auto *project = mContext != nullptr ? mContext->project() : nullptr;
        const bool hotReloadOff = project != nullptr && !project->description().scripting.hotReload;
        if (compiling != mShowsCompile || running != mShowsRuntime || hotReloadOff != mShowsHotReloadOff) {
            mShowsCompile = compiling;
            mShowsRuntime = running;
            mShowsHotReloadOff = hotReloadOff;
            mSections.clear();
            mWarnedRevision.reset();
        }
    }

    const script_section &script_build::section(u64 hash, std::string_view storedName) {
        // A client on the requested null host can write, attach and inspect before any frame. An editor without
        // .NET takes the usual timed looks. Unrelated imports never warrant reading the build inputs again.
        if (mCanRun && !takes_part() && mDatabase != nullptr && mDatabase->revision() != mRevision &&
            mContext != nullptr && mContext->play().is_editing()) {
            mRevision = mDatabase->revision();
            list_scripts();
            if (hash_of_list(mList) != mListed) {
                check_inputs();
            }
            mSeen = mListed;
        }
        refresh_sections();
        const bool active = mRuntime != nullptr && mRuntime->classes().find(hash) != nullptr;
        const auto found = mSections.find(hash);
        if (found != mSections.end() && found->second.loaded == active &&
            (!found->second.display.name.empty() || storedName.empty())) {
            return found->second.display;
        }
        cached_section &cached = mSections[hash];
        cached = {describe_section(hash, storedName, active), active};
        return cached.display;
    }

    script_section script_build::describe_section(u64 hash, std::string_view storedName, bool loaded) const {
        script_section result = {};
        const auto declared = mDeclarations.find(hash);
        const auto last = mLastFiles.find(hash);
        const scripting::script_class_info *known = class_info(hash);
        const engine::project_script *source =
          declared != mDeclarations.end() ? &mScripts[declared->second.file] : nullptr;
        if (source != nullptr) {
            result.name = declared->second.name;
            result.lastFile = source->file;
        } else {
            result.name = known != nullptr ? std::string_view(known->fullName) : storedName;
            if (last != mLastFiles.end()) {
                result.lastFile = last->second;
            }
        }
        if (!result.name.empty()) {
            result.widthKey = std::format("script:{}", result.name);
        }

        const std::filesystem::path &file = result.lastFile;
        const bool oldFileHere = !file.empty() && std::ranges::find(mScripts, file, &engine::project_script::file)
          != mScripts.end();
        const bool current = is_loaded();
        const bool compilerOnly = (loaded && mNotedClasses.find(hash) == nullptr) || mWithoutFile.contains(hash);
        const bool uncertain = !current && source == nullptr && !compilerOnly &&
          (oldFileHere || (mHasUnverifiedSources && mChanges.hasNote));
        const bool buildFailed = mFailure.has_value() && mFailure->inputs == mInputs;
        // A script that used the lost class can itself fail to compile. If the only source changes were
        // deletions we already know the class is gone, and Locate is how the person can repair the build.
        const bool read = !list_is_unread();
        const bool failedAfterLoss = buildFailed && read && mListComplete && source == nullptr && !compilerOnly &&
          mChanges.hasNote && !mHasUnverifiedSources;
        const bool reliable = mListComplete || (current && !loaded);
        const auto diagnostics = errors();
        const auto error = std::ranges::find_if(diagnostics, [&file, this](const scripting::build_diagnostic &item) {
            if (file.empty() || item.file.empty()) {
                return false;
            }
            const std::filesystem::path path = support::path_from(item.file);
            return path == file || path == file.filename() || (mRoot / path).lexically_normal() == file;
        });
        const bool changed = std::ranges::find(mChanges.changed, file) != mChanges.changed.end();
        const engine::script_section_facts facts = {
          .isDeclared = source != nullptr,
          .mayBeMissing = failedAfterLoss || (read && reliable && !compilerOnly && !uncertain && !buildFailed),
          .hasRuntime = mShowsRuntime,
          .isCompiling = mShowsCompile,
          .hasFileError = !failedAfterLoss && error != diagnostics.end(),
          .hasBuildError = !failedAfterLoss && !diagnostics.empty(),
          .isLeftOut = source != nullptr && mLeftOut.contains(file),
          .isCompiled = current,
          .isUsable = loaded,
          .isChanged = changed,
          .isLoaded = loaded && !uncertain && (!buildFailed || source != nullptr),
        };
        result.state = engine::script_section_status(facts);
        const std::string filename = utf8(file.filename());
        using state_type = engine::script_section_state;
        switch (result.state) {
            case state_type::MISSING:
                result.tooltip = std::format(
                  "No script in {}/ declares {}.",
                  mAssetsFolder,
                  result.name.empty() ? "this class" : result.name
                );
                break;
            case state_type::NO_RUNTIME:
                if (mContext != nullptr && mContext->safe_mode()) {
                    result.lines = {"Scripts can't run:", "Safe Mode"};
                    result.tooltip = "Trust and Reload turns them on.";
                    break;
                }
                result.lines = {"Scripts can't run:", "no .NET found"};
                result.tooltip = "Install the .NET 10 SDK and start Conjure again.";
                break;
            case state_type::COMPILING:
                result.lines[0] = "Compiling scripts...";
                break;
            case state_type::FILE_ERROR:
                result.lines[0] = std::format("{} has an error", filename);
                result.tooltip = std::format("{}: {}: {}", result.lines[0], error->code, error->message);
                break;
            case state_type::BUILD_ERROR: {
                const scripting::build_diagnostic &first = diagnostics.front();
                const std::string other = utf8(support::path_from(first.file).filename());
                result.lines = {"Not compiled:", other.empty() ? "The build failed." :
                  std::format("{} has an error", other)};
                result.tooltip = std::format(
                  "{} {}. {}: {}", result.lines[0], result.lines[1], first.code, first.message
                );
                break;
            }
            case state_type::LEFT_OUT:
                result.tooltip = project_path(file);
                if (source->use == engine::script_use::IN_BUILD_FOLDER) {
                    result.lines = {"In a bin or obj folder:", "not compiled"};
                } else if (source->use == engine::script_use::ENDING_NOT_LOWER_CASE) {
                    result.lines[0] = "The name must end in .cs";
                } else {
                    result.lines[0] = "Left out by Game.csproj";
                }
                break;
            case state_type::UNUSABLE:
                result.lines[0] = "Can't be used as a script";
                result.tooltip = std::format(
                  "{} was compiled, but {} must derive from ScriptBehaviour, not be abstract or generic, "
                  "and have a public constructor without parameters.",
                  filename,
                  result.name
                );
                break;
            case state_type::CHANGED:
                result.lines = {"Changed since it", "was compiled"};
                result.tooltip = std::format("{} changed.", filename);
                break;
            case state_type::NOT_COMPILED:
                result.lines[0] = "Not compiled yet";
                result.tooltip = "Use Assets > Compile scripts.";
                break;
            case state_type::NOT_RUNNING:    // per instance, decided in Play by the Inspector
            case state_type::LOADED:
                break;
        }
        if (mShowsHotReloadOff && !mChanges.is_current() &&
            (result.state == state_type::CHANGED || result.state == state_type::NOT_COMPILED)) {
            result.tooltip += " Hot reload is off. Choose Compile scripts or Play to use your changes.";
        }
        return result;
    }

    void script_build::warn_missing_scripts() {
        if (mRuntime == nullptr || list_is_unread() || !mContext->has_scene() || !mContext->play().is_editing() ||
            !mRuntime->script_component_id().is_valid()) {
            return;
        }
        refresh_sections();
        if (mWarnedRevision == mContext->revision() && mWarnedScene == mContext->scene_generation()) {
            return;
        }
        mWarnedRevision = mContext->revision();
        mWarnedScene = mContext->scene_generation();
        struct lost_class {
            ecs::entity first = {};
            ecs::entity last = {};
            usize objects = 0;
        };
        std::map<u64, lost_class> missing = {};
        const ecs::component_id id = mRuntime->script_component_id();
        ecs::query_desc desc = {};
        desc.with.set(id);
        mContext->world().create_query(desc).for_each_chunk([&](ecs::chunk_view &view) {
            const auto *components = static_cast<const scripting::script_component *>(view.column_data(id, false));
            for (u32 row = 0; row < view.count(); ++row) {
                const scripting::script_set *set = mRuntime->store().find(components[row].setHandle);
                if (set == nullptr) {
                    continue;
                }
                for (const scripting::script_entry &entry : set->entries) {
                    const u64 hash = entry.classHash;
                    if (mToldMissing.contains(hash) ||
                        section(hash, entry.className).state != engine::script_section_state::MISSING) {
                        continue;
                    }
                    lost_class &lost = missing[hash];
                    const ecs::entity object = view.entities()[row];
                    if (lost.objects == 0) {
                        lost.first = object;
                    }
                    if (lost.objects == 0 || lost.last != object) {
                        lost.last = object;
                        ++lost.objects;
                    }
                }
            }
        });
        for (const auto &[hash, lost] : missing) {
            mToldMissing.insert(hash);
            const std::string &name = section(hash, {}).name;
            core::log_label object = scene::name_label_of(mContext->world(), lost.first);
            if (mContext->scene().name_of(lost.first).view().empty()) {
                object.text = "unnamed object";
            }
            const std::string others = lost.objects == 1 ? "" :
              std::format(" and {} more {}", lost.objects - 1, lost.objects == 2 ? "object" : "objects");
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "Missing Script: {} on '{}'{}. No script in {}/ declares this class. "
              "Select one of them and use Locate or Remove.",
              name.empty() ? "unknown class" : name,
              object,
              others,
              mAssetsFolder
            );
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The classes of the last build that was loaded

    void script_build::note_classes() {
        const std::filesystem::path file =
          engine::script_artifacts_folder(mRoot) / std::filesystem::path(CLASSES_FILE_NAME);
        const std::string assemblyHash = hash_text(*mLoadedAssembly);
        const core::result<core::json::document> noted = core::json::document::parse_file(file);
        if (noted.has_value() && noted.value().root()["assembly"].as_string() == assemblyHash) {
            return;
        }
        core::json::document classes = core::json::document::array();
        for (const scripting::script_class_info &info : mRuntime->classes().classes()) {
            core::json::document fields = core::json::document::array();
            // In the order of the C# code: the registry takes a field's place from where it is listed.
            for (const scripting::script_field_info *field : info.fields_in_order()) {
                fields.push_back(field_document(*field));
            }
            core::json::document entry = core::json::object({{"name", std::string_view(info.fullName)}});
            if (const auto declared = mDeclarations.find(info.hash); declared != mDeclarations.end()) {
                const engine::project_script &source = mScripts[declared->second.file];
                entry.set("file", source.assetPath);
                entry.set("hash", hash_text(source.hash));
            }
            entry.set("fields", fields);
            classes.push_back(entry);
        }
        core::json::document document = core::json::document::object();
        document.set("schema_version", CLASSES_FILE_VERSION);
        document.set("assembly", assemblyHash);
        document.set("classes", classes);
        const core::result<void> written = document.write_file(file, true);
        if (!written.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "'{}' was not written: {}", utf8(file), written.get_error().message());
        }
        read_noted_classes();
    }

    void script_build::read_noted_classes() {
        const core::result<core::json::document> noted = core::json::document::parse_file(
          engine::script_artifacts_folder(mRoot) / std::filesystem::path(CLASSES_FILE_NAME)
        );
        if (!noted.has_value() || noted.value().root()["schema_version"].as_u64() != CLASSES_FILE_VERSION) {
            return;
        }
        mNotedClasses.begin_staging();
        std::map<u64, std::filesystem::path> files = {};
        std::set<u64> withoutFile = {};
        for (const core::json::value described : noted.value().root()["classes"]) {
            std::optional<scripting::script_class_info> info = class_of(described);
            if (!info.has_value() || !mNotedClasses.stage_class(std::move(*info)).has_value()) {
                mNotedClasses.discard_staging();
                return;
            }
            const u64 hash = scripting::script_name_hash(described["name"].as_string());
            constexpr std::string_view MOUNT = "assets://";
            const std::string_view path = described["file"].as_string();
            if (path.starts_with(MOUNT)) {
                const std::filesystem::path relative = support::path_from(path.substr(MOUNT.size())).lexically_normal();
                if (!relative.empty() && !relative.has_root_path() && *relative.begin() != "..") {
                    files.emplace(hash, mAssets / relative);
                    continue;
                }
            }
            withoutFile.insert(hash);
        }
        mNotedClasses.commit_staging();
        mWithoutFile = std::move(withoutFile);
        for (const auto &[hash, path] : files) {
            mLastFiles[hash] = path;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Sentences

    void script_build::tell_errors(const protocol_response &answer) const {
        const core::json::value report = answer.errorDetails.root();
        std::set<std::string> told = {};
        for (const core::json::value diagnostic : report["diagnostics"]) {
            if (diagnostic["severity"].as_string() == "error") {
                tell_diagnostic(diagnostic, told);
            }
        }
        if (report["timedOut"].as_bool()) {
            CONJURE_LOG_ERROR(LOG_EDITOR, "{}", answer.errorMessage);
        } else if (told.empty()) {
            CONJURE_LOG_ERROR(LOG_EDITOR, "The scripts were not compiled: {}", answer.errorMessage);
        }
    }

    void script_build::take_warnings(const protocol_response &answer, bool isTold) {
        std::set<std::string> warnings = {};
        std::set<std::string> told = {};
        for (const core::json::value diagnostic : answer.result.root()["diagnostics"]) {
            if (diagnostic["severity"].as_string() != "warning") {
                continue;
            }
            // Without its line, which moves with every edit above it.
            std::string warning = std::format(
              "{} {} {}",
              diagnostic["file"].as_string(),
              diagnostic["code"].as_string(),
              diagnostic["message"].as_string()
            );
            if (!isTold && !mWarnings.contains(warning)) {
                tell_diagnostic(diagnostic, told);
            }
            warnings.insert(std::move(warning));
        }
        mWarnings = std::move(warnings);
    }

    void script_build::tell_diagnostic(const core::json::value &diagnostic, std::set<std::string> &told) const {
        const std::string_view code = diagnostic["code"].as_string();
        const std::string_view message = diagnostic["message"].as_string();
        const std::string_view source = diagnostic["file"].as_string();
        const bool isError = diagnostic["severity"].as_string() == "error";
        std::string text = "";
        if (!source.empty()) {
            const std::filesystem::path file(std::u8string(source.begin(), source.end()));
            const u64 line = diagnostic["line"].as_u64();
            const std::string place = line == 0
              ? project_path(file)
              : std::format("{}({},{})", project_path(file), line, diagnostic["column"].as_u64());
            text = std::format("{}: {}: {}", place, code, message);
        } else {
            text = isError ? std::format("The scripts were not compiled: {}", message) : std::string(message);
        }
        // NuGet repeats what went wrong for every package.
        if (!told.insert(code.starts_with("NU") ? std::string(code) : text).second) {
            return;
        }
        if (isError) {
            CONJURE_LOG_ERROR(LOG_EDITOR, "{}", text);
        } else {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", text);
        }
    }

    void script_build::tell_loaded() const {
        CONJURE_LOG_INFO(
          LOG_EDITOR,
          "Scripts loaded: {} from {} in {}/.",
          counted(mRuntime->classes().size(), "class", "classes"),
          counted(compiled_count(mScripts), "script", "scripts"),
          mAssetsFolder
        );
    }

    void script_build::tell_about_other_assembly() const {
        const std::filesystem::path &named = mContext->project()->description().scripting.gameAssembly;
        if (named.empty()) {
            return;
        }
        const std::filesystem::path file = (mRoot / named).lexically_normal();
        // The project's own build is meant whatever its configuration, which is the name of the folder it lies in.
        const bool isOwnBuild =
          file == engine::built_game_assembly(mRoot, utf8(file.parent_path().filename())).lexically_normal();
        if (!isOwnBuild) {
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "{} names {} for its scripts. The editor runs the scripts in {}/ and doesn't load that file.",
              mContext->project()->file_name(),
              utf8(named),
              mAssetsFolder
            );
        }
    }

    void script_build::tell_about_components() const {
        if (mContext == nullptr || !mContext->has_scene()) {
            return;
        }
        const ecs::component_registry &registry = mContext->components();
        const ecs::component_id unresolved = registry.find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
        ecs::query_desc desc = {};
        desc.with.set(unresolved);
        bool isKnownNow = false;
        mContext->world().create_query(desc).for_each_chunk([&](ecs::chunk_view &view) {
            const auto *components =
              static_cast<const ecs::unresolved_components *>(view.column_data(unresolved, false));
            for (u32 row = 0; components != nullptr && row < view.count(); ++row) {
                isKnownNow = isKnownNow || std::ranges::any_of(
                  components[row].entries,
                  [&registry](const ecs::unresolved_component &entry) {
                      return registry.find(core::string_id(entry.name)).is_valid();
                  }
                );
            }
        });
        if (isKnownNow) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Open the scene again to load its C# components.");
        }
    }

    std::string script_build::describe_unused_build() const {
        if (mUnused.files.empty()) {
            return std::format("The scripts were compiled, but they don't match the build: {}.", describe_changes());
        }
        const std::string first = project_path(mUnused.files.front());
        if (mUnused.files.size() == 1) {
            return std::format(
              "{} is written by every build, so the scripts can't be loaded. Let the build write it only when its text "
              "changes.",
              first
            );
        }
        return std::format(
          "{} and {} more are written by every build, so the scripts can't be loaded. Let the build write them only "
          "when their text changes.",
          first,
          mUnused.files.size() - 1
        );
    }

    std::string script_build::why_game_keeps_scripts() const {
        if (is_given_up()) {
            return mUnused.message;
        }
        std::vector<std::filesystem::path> files = mTouched;
        if (files.empty()) {
            for (const auto *changed : {&mChanges.changed, &mChanges.added, &mChanges.removed}) {
                files.insert(files.end(), changed->begin(), changed->end());
            }
        }
        return std::format(
          "{} {} saved while the scripts were compiled, so the game keeps its scripts. Choose Compile scripts again.",
          files.empty() ? std::string("A file of the scripts") : engine::name_files(files),
          files.size() > 1 ? "were" : "was"
        );
    }

    std::string script_build::describe_changes() const {
        if (!mChanges.hasNote) {
            return "the scripts were not compiled yet";
        }
        std::string text = {};
        usize left = 0;
        usize named = 0;
        const auto add = [&](const std::vector<std::filesystem::path> &files, std::string_view what) {
            for (const std::filesystem::path &file : files) {
                if (named == NAMED_FILES) {
                    ++left;
                    continue;
                }
                ++named;
                text += std::format("{}{} {}", text.empty() ? "" : "; ", project_path(file), what);
            }
        };
        add(mChanges.changed, "changed");
        add(mChanges.added, "is new");
        add(mChanges.removed, "is gone");
        if (left != 0) {
            text += std::format("; and {} more", left);
        }
        if (text.empty()) {
            return std::format("{} is not the file that was compiled", project_path(assembly()));
        }
        return text;
    }

    std::string script_build::project_path(const std::filesystem::path &file) const {
        const std::filesystem::path relative = file.lexically_relative(mRoot);
        const bool isBelow = !relative.empty() && *relative.begin() != std::filesystem::path("..");
        return utf8(isBelow ? relative : file);
    }
}
#endif
