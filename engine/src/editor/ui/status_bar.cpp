#include "conjure/editor/ui/status_bar.h"

#include "editor/ui/object_clipboard.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/protocol/protocol_server.h"

#include "conjure/core/platform_detect.h"
#include "conjure/engine/application.h"
#include "conjure/engine/frame_stats.h"

#include <format>
#include <iterator>
#include <string_view>

// The status bar, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.3 E34, 3.16.11).

namespace conjure::editor::ui {

    namespace {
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

        // While no transport is open there is no AI segment at all (the owner: "If that was not active, it would not
        // appear"), so the port segment is left empty then. No state, scene or pins text (editor UX round 2, item 17).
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

        std::string &importing = slot(mSegments, status_segment::IMPORTS);
        importing.clear();
        const background_imports &imports = context.imports();
        if (imports.running()) {
            const assets::deferred_import_progress progress = imports.progress();
            const u32 done = progress.total - progress.remaining;
            std::format_to(std::back_inserter(importing), "Importing {} of {}", done, progress.total);
            if (!imports.large_source().empty()) {
                std::format_to(std::back_inserter(importing), ": {}", imports.large_source());
            }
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
        if (const auto notice = object_clipboard::notice(context); !notice.empty()) {
            strip.segment({.text = notice});
        }
        // The AI port segment exists only while a transport is open, and then leads with the online dot; nothing leads
        // otherwise (editor UX round 2, item 17).
        if (online()) {
            strip.segment({.text = segment(status_segment::AI_PORT), .dot = true});
        }
        if (!segment(status_segment::IMPORTS).empty()) {
            strip.segment({.text = segment(status_segment::IMPORTS)});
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
