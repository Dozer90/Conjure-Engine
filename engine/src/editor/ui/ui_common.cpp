#include "editor/ui/ui_common.h"

#include "editor/core/play_placement.h"
#include "editor/core/script_build.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_layer.h"
#include "conjure/editor/ui/prompt.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/assert.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/window.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/device.h"
#endif

#include <format>
#include <memory>
#include <utility>

namespace conjure::editor::ui::support {

    namespace {
        // The number of the next tracked request ("ui-<command>-<n>"); main thread only, as the dispatcher is.
        u64 sNextTrackedRequest = 1;
    }

    std::string import_problem(editor_context &context, std::string_view message) {
        // write_asset_meta names the database path. The native replacement repeats it and names a
        // second, temporary file before the OS reason. Neither path is the one shown in Properties.
        constexpr std::string_view WRITE = "cannot write meta '";
        constexpr std::string_view READ = "cannot read meta '";
        const auto write = message.find(WRITE);
        const auto start = write != std::string_view::npos ? write : message.find(READ);
        if (start == std::string_view::npos) {
            return std::string(message);
        }
        const bool saving = write != std::string_view::npos;
        const auto detail = message.substr(start + (saving ? WRITE : READ).size());
        constexpr std::string_view END = ".meta': ";
        const auto end = detail.find(END);
        if (end == std::string_view::npos) {
            return std::string(message);
        }
        auto file = detail.substr(0, end + std::string_view(".meta").size());
        if (const auto *database = context.asset_database()) {
            for (const auto &mount : database->mounts()) {
                if (mount.name == "assets" && !mount.rootPath.empty() && file.starts_with(mount.rootPath + "/")) {
                    file.remove_prefix(mount.rootPath.size() + 1);
                    break;
                }
            }
        }
        std::string reason(core::str::trim(detail.substr(detail.rfind("': ") + 3)));
        if (!reason.empty()) {
            reason.front() = core::str::to_upper(reason.front());
            if (!reason.ends_with('.')) {
                reason += '.';
            }
            reason += ' ';
        }
        const auto scheme = file.starts_with("assets://") ? "" : "assets://";
        return std::format(
          "Could not {} '{}{}'. {}Check that you can {} this file and try again.",
          saving ? "save" : "read", scheme, file, reason, saving ? "write to" : "read"
        );
    }

    core::result<core::json::document> run_request(editor_context &context, const protocol_request &request) {
        std::optional<protocol_response> response = context.dispatcher().dispatch(request);
        if (!response.has_value()) {
            return core::json::document::object();
        }
        if (response->ok) {
            return std::move(response->result);
        }
        if (request.command == "asset.import" || request.command == "asset.reimport") {
            response->errorMessage = import_problem(context, response->errorMessage);
        }
        if (!response->asked) {
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: {} failed: {}", request.command, response->errorMessage);
        }
        return core::make_error(response->errorCode, response->errorMessage);
    }

    core::result<core::json::document> run_command(
      editor_context &context,
      std::string_view name,
      core::json::document args,
      u64 coalesceKey
    ) {
        protocol_request request = {};
        request.command = std::string(name);
        request.args = std::move(args);
        request.clientId = 0;
        request.coalesceKey = coalesceKey;
        return run_request(context, request);
    }

    void fire_command(editor_context &context, std::string_view name, core::json::document args) {
        (void) run_command(context, name, std::move(args), 0);
    }

    namespace {
        struct play_origin {
            scene_moment scene = {};
            play_placement::target subject = {};
            editor_context::view_mode mode = {};
            core::json::document view = {};
            math::mat4 basis = math::mat4(1.0f);

            [[nodiscard]] bool current(editor_context &context) const {
                const auto choice = play_placement::choose(context);
                return scene == context.moment() && choice && choice.value() == subject &&
                  mode == context.current_view_mode() && view == context.camera().to_json() &&
                  basis == context.camera().view_matrix();
            }
        };

        void start_when_ready(editor_context &context, const std::shared_ptr<const play_origin> &origin) {
            const auto import = [&context, origin]() {
                if (origin && !origin->current(context)) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "The view or start object changed. Choose Play from Here again.");
                    return;
                }
                background_imports &imports = context.imports();
                if (!imports.running()) {
                    auto args = core::json::document::object();
                    if (origin) {
                        args.set("fromHere", true);
                    }
                    fire_command(context, "play.start", std::move(args));
                    return;
                }
                // Check scripts again after import. Only this request owns the temporary start.
                (void) imports.wait_for("Importing assets before Play", {}, [&context, origin]() {
                    start_when_ready(context, origin);
                });
            };
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (script_build *scripts = context.scripts(); scripts != nullptr) {
                scripts->request_play(import);
                return;
            }
#endif
            import();
        }
    }

    void start_play(editor_context &context) {
        start_when_ready(context, {});
    }

    void start_play_from_here(editor_context &context) {
        const auto choice = play_placement::choose(context);
        if (!choice.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", choice.get_error().message());
            return;
        }
        start_when_ready(context, std::make_shared<play_origin>(play_origin{
          context.moment(), choice.value(), context.current_view_mode(), context.camera().to_json(),
          context.camera().view_matrix(),
        }));
    }

    bool game_holds_cursor(const editor_context &context) noexcept {
        const platform::window *window = context.engine_context().window;
        if (context.play().state() != play_state::PLAYING || window == nullptr || context.editor_holds_pointer()) {
            return false;
        }
        const platform::cursor_mode mode = window->current_cursor_mode();
        return mode == platform::cursor_mode::DISABLED || mode == platform::cursor_mode::CAPTURED;
    }

    void release_game_cursor(editor_context &context) {
        // Hidden does not take F5 from the editor, but Shift+F1 can still give up a custom cursor.
        if (!game_holds_cursor(context) && (context.play().state() != play_state::PLAYING ||
              context.editor_holds_pointer() || context.engine().game_cursor_mode() != platform::cursor_mode::HIDDEN)) {
            return;
        }
        const core::result<void> released = context.engine().release_game_cursor();
        if (!released.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              failure_text("The game still has the mouse.", released.get_error().message())
            );
        }
    }

    core::result<void> run_status(editor_context &context, std::string_view name, core::json::document args) {
        const core::result<core::json::document> ran = run_command(context, name, std::move(args), 0);
        if (!ran.has_value()) {
            return ran.get_error();
        }
        return core::result<void>::success();
    }

    bool succeeded(const core::result<void> &outcome, std::string &problem) {
        if (outcome.has_value()) {
            return true;
        }
        problem = outcome.get_error().message();
        return false;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // tracked_command

    tracked_command::tracked_command() {}

    tracked_command::~tracked_command() {}

    core::result<void> tracked_command::start(
      editor_context &context,
      std::string_view name,
      core::json::document args
    ) {
        protocol_request request = {};
        request.command = std::string(name);
        request.args = std::move(args);
        return start(context, std::move(request));
    }

    core::result<void> tracked_command::start(editor_context &context, protocol_request request) {
        CONJURE_ASSERT(!mWaiting, "tracked_command::start: '{}' is still waiting for its answer", mId);
        if (mWaiting) {
            return core::make_error(
              protocol_error_code::BUSY,
              std::format("the tracked request '{}' is still waiting for its answer", mId)
            );
        }
        const u64 number = sNextTrackedRequest;
        ++sNextTrackedRequest;
        mId = std::format("ui-{}-{}", request.command, number);
        mAnswer.reset();
        request.id = make_id(std::string_view(mId));
        std::optional<protocol_response> answered = context.dispatcher().dispatch(request);
        if (answered.has_value()) {
            mAnswer = std::move(answered);
            return core::result<void>::success();
        }

        // Parked: the reply comes through resolve_completed() in a later frame, never inside dispatch(), so the
        // subscription made now hears it.
        mSubscription = context.dispatcher().on_local_response().subscribe([this](const protocol_response &response) {
            const core::json::value &id = response.id.root();
            if (!id.is_string() || id.as_string() != mId) {
                return;
            }
            // The event hands out a const reference the dispatcher passes on afterwards: the answer is a copy.
            mAnswer = response;
            mWaiting = false;
            mSubscription.release();
        });
        mWaiting = true;
        return core::result<void>::success();
    }

    std::optional<protocol_response> tracked_command::take() {
        std::optional<protocol_response> answer = std::move(mAnswer);
        mAnswer.reset();
        return answer;
    }

    u64 coalesce_key(std::string_view guid, std::string_view path) {
        const u64 drag = kit::drag_of_frame();
        if (drag == 0) {
            return 0;
        }
        const u64 hash = core::hash::combine(core::hash::fnv1a64(path, core::hash::fnv1a64(guid)), drag);
        return hash == 0 ? 1 : hash;
    }

    std::string failure_text(std::string_view action, std::string_view reason, std::string_view consequence) {
        std::string text(action);
        reason = core::str::trim(reason);
        if (!reason.empty()) {
            if (!text.empty()) {
                text += ' ';
            }
            // Prompts can link a short asset name. Plain labels and logs have no link or tooltip, so keep
            // the whole path. Don't capitalise a file name, setting path, or command at the start either.
            const auto first = reason.substr(0, reason.find_first_of(" \t\n"));
            const bool path = first.find_first_of("/\\") != std::string_view::npos ||
              first.substr(0, first.size() - 1).find('.') != std::string_view::npos;
            if (!path && reason.find("'assets://") == std::string_view::npos) {
                text += message_line(reason).text();
            } else {
                const usize start = text.size();
                text += reason;
                if (!path) {
                    text[start] = core::str::to_upper(text[start]);
                }
                if (std::string_view(".!?:").find(text.back()) == std::string_view::npos) {
                    text += '.';
                }
            }
        }
        if (!consequence.empty()) {
            if (!text.empty()) {
                text += ' ';
            }
            text += consequence;
        }
        return text;
    }

    std::string scene_save_problem(std::string_view path, const core::error &error, std::string_view consequence) {
        auto name = core::str::trim(path.substr(path.find_last_of("/\\") + 1));
        constexpr std::string_view SUFFIX = ".scene.json";
        if (core::str::iends_with(name, SUFFIX)) {
            name.remove_suffix(SUFFIX.size());
        }
        const auto action = name.empty() ? "Couldn't save the scene." : std::format("Couldn't save '{}'.", name);
        if (error.is(protocol_error_code::WRONG_PLAY_STATE)) {
            return failure_text(action, "Stop the game before saving the scene.", consequence);
        }
        // "cannot save '<path>': replace '<file>' with '<temporary file>': <the system's reason> (error 32)"
        std::string_view reason = error.message();
        if (reason.starts_with("cannot save '")) {
            constexpr std::string_view END = "': ";
            if (const auto end = reason.rfind(END); end != std::string_view::npos) {
                reason.remove_prefix(end + END.size());
            }
            if (const auto code = reason.rfind(" (error "); code != std::string_view::npos && reason.ends_with(')')) {
                reason = reason.substr(0, code);
            }
        }
        return failure_text(action, reason, consequence);
    }

    bool frame_is_open() noexcept {
        return kit::frame_is_open();
    }

    const theme &shown_theme(const editor_context &context) noexcept {
        // The UI host is the attached editor_layer in the windowed editor; anything else (a test's host, none) has no
        // preview to show.
        const editor_layer *layer = dynamic_cast<const editor_layer *>(context.ui_host());
        if (layer == nullptr) {
            return context.themes().active();
        }
        return layer->themes().shown(context);
    }

    theme_applier *theme_applier_of(editor_context &context) noexcept {
        editor_layer *layer = dynamic_cast<editor_layer *>(context.ui_host());
        return layer != nullptr ? &layer->themes() : nullptr;
    }

    std::filesystem::path path_from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    std::string utf8_from_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    std::string native_path_text(const std::filesystem::path &path) {
        std::filesystem::path native = path;
        const std::u8string text = native.make_preferred().u8string();
        return std::string(text.begin(), text.end());
    }

    std::string_view trim_path_text(std::string_view text) noexcept {
        std::string_view trimmed = core::str::trim(text);
        if (trimmed.size() >= 2 && trimmed.front() == '"' && trimmed.back() == '"') {
            trimmed = core::str::trim(trimmed.substr(1, trimmed.size() - 2));
        }
        return trimmed;
    }

    std::string gpu_adapter_name(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const renderer::renderer *renderer = context.renderer();
        if (renderer == nullptr) {
            return {};
        }
        return renderer->device().capabilities().adapterName;
#else
        (void) context;
        return {};
#endif
    }

    std::string_view gpu_backend_name(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const renderer::renderer *renderer = context.renderer();
        if (renderer == nullptr) {
            return {};
        }
        switch (renderer->device().capabilities().backend) {
            case rhi::graphics_backend::D3D12:
                return "D3D12";
            case rhi::graphics_backend::VULKAN:
                return "Vulkan";
            case rhi::graphics_backend::NULL_DEVICE:
                return "Null";
            default:
                return {};
        }
#else
        (void) context;
        return {};
#endif
    }
}
