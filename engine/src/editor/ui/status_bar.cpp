#include "conjure/editor/ui/status_bar.h"

#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_server.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/application.h"
#include "conjure/engine/frame_stats.h"

#include <format>
#include <iterator>
#include <string_view>

// The status bar, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.3 E34, 3.16.11).

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view ASSETS_SCHEME = "assets://";
        constexpr std::string_view SEPARATOR = " \xc2\xb7 ";      // a middle dot between the parts of one segment

        [[nodiscard]] std::string &slot(
          std::array<std::string, static_cast<usize>(status_segment::COUNT)> &segments,
          status_segment which
        ) noexcept {
            return segments[static_cast<usize>(which)];
        }
    }

    status_bar::status_bar() = default;

    status_bar::~status_bar() = default;

    void status_bar::refresh(editor_context &context) {
        // Every segment is cleared and rewritten in place: the strings keep their capacity from frame to frame.
        const protocol_server *server = context.server();
        mListening = server != nullptr && server->bound_port() != 0;
        mAgents = server != nullptr ? server->agent_count() : 0;

        // The mockup's "Ready": the AI port's state, left out while nothing can reach the editor.
        std::string &state = slot(mSegments, status_segment::AI_STATE);
        if (mAgents > 0) {
            state.assign("Connected");
        } else if (mListening) {
            state.assign("Ready");
        } else {
            state.clear();
        }

        std::string &scene = slot(mSegments, status_segment::SCENE);
        scene.clear();
        if (!context.has_scene()) {
            scene.assign("No scene");
        } else if (!context.scene_path().empty()) {
            std::string_view path = context.scene_path();
            if (core::str::starts_with(path, ASSETS_SCHEME)) {
                path.remove_prefix(ASSETS_SCHEME.size());
            }
            scene.assign(path);
        } else {
            const std::string_view name = context.scene().name();
            scene.assign(name.empty() ? std::string_view("Untitled") : name);
        }
        if (context.has_scene() && context.scene_dirty()) {
            scene.append(", unsaved changes");
        }

        // Pins belong to a play session: the segment exists while playing or paused, and only while something is
        // pinned. With nothing pinned it would only repeat the toolbar's lit "Persist 0" (the minimal-chrome rule,
        // 3.16.12; the real-window run).
        std::string &persist = slot(mSegments, status_segment::PERSIST);
        persist.clear();
        const usize pins = context.play().is_editing() ? 0 : context.play().persisted().size();
        if (pins == 1) {
            persist.assign("1 change persists on Stop");
        } else if (pins > 1) {
            std::format_to(std::back_inserter(persist), "{} changes persist on Stop", pins);
        }

        // While no agent can reach the editor there is no AI segment at all (the owner: "If that was not active, it
        // would not appear"), so the port segment is left empty then, as the AI state is.
        std::string &port = slot(mSegments, status_segment::AI_PORT);
        port.clear();
        if (mListening) {
            std::format_to(std::back_inserter(port), "AI port {}", server->bound_port());
        } else if (mAgents > 0) {
            // TCP clients exist only while the TCP server listens: an agent without it is the stdio client.
            port.assign("AI stdio");
        }
        if (mAgents == 1) {
            port.append(", 1 client");
        } else if (mAgents > 1) {
            std::format_to(std::back_inserter(port), ", {} clients", mAgents);
        }

        if (!mAdapterKnown) {
            mAdapter = support::gpu_adapter_name(context);
            mBackend = support::gpu_backend_name(context);
            mAdapterKnown = true;
        }
        std::string &build = slot(mSegments, status_segment::BUILD);
        build.assign(CONJURE_CONFIGURATION_NAME);
        if (!mBackend.empty()) {
            build.append(SEPARATOR);
            build.append(mBackend);
        }
        build.append(SEPARATOR);
        build.append(mAdapter.empty() ? std::string_view("no GPU") : std::string_view(mAdapter));

        std::string &fps = slot(mSegments, status_segment::FPS);
        fps.clear();
        const engine::frame_stats &stats = context.engine().stats();
        const f32 milliseconds = stats.sample_count() > 0 ? stats.average_frame_milliseconds(FPS_FRAMES) : 0.0f;
        if (milliseconds > 0.0f) {
            const f32 rate = 1000.0f / milliseconds;
            std::format_to(std::back_inserter(fps), "{:.0f} fps{}{:.1f} ms", rate, SEPARATOR, milliseconds);
        } else {
            fps.assign("-- fps");
        }
    }

    void status_bar::draw(editor_context &context) {
        if (!support::frame_is_open()) {
            return;
        }
        refresh(context);
        if (kit::current() == nullptr) {
            return;
        }
        // A stock ImGui widget here would show the canary (3.16.7): the status bar is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        const kit::viewport_bar bar(WINDOW_NAME, kit::bar_edge::BOTTOM, height(), false);
        if (!bar.visible()) {
            return;
        }
        kit::status_strip strip(STRIP_KEY);
        if (const std::string_view state = segment(status_segment::AI_STATE); !state.empty()) {
            strip.segment({.text = state});
        }
        strip.segment({.text = segment(status_segment::SCENE), .colour = kit::colour_token::STATUS_DIM});
        if (const std::string_view pins = segment(status_segment::PERSIST); !pins.empty()) {
            strip.segment({.text = pins, .icon = "persist.pin"});
        }
        // The AI port segment exists only while an agent can reach the editor, so it always leads with the online dot.
        if (online()) {
            strip.segment({.text = segment(status_segment::AI_PORT), .dot = true, .trailing = true});
        }
        strip.segment({.text = segment(status_segment::BUILD), .trailing = true});
        strip.segment({.text = segment(status_segment::FPS), .role = kit::type_role::MONO_SMALL, .trailing = true});
    }

    std::string_view status_bar::segment(status_segment which) const noexcept {
        const usize index = static_cast<usize>(which);
        if (index >= mSegments.size()) {
            return {};
        }
        return mSegments[index];
    }

    f32 status_bar::height() noexcept {
        const kit::kit_context *kit = kit::current();
        if (kit == nullptr) {
            return 0.0f;
        }
        return kit->tokens().px(kit::metric::STATUS_BAR);
    }
}
