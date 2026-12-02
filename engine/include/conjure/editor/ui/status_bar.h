#pragma once

#include "conjure/editor/editor_context.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <array>
#include <string>
#include <string_view>

// The status bar (docs/design/04_editor.md 3.14, drawn with the widget kit: 04b_editor_widget_kit.md 3.16.3, 3.16.11):
// a fixed bar along the bottom of the editor window, not a dock node. It is the mockup's status strip (24 px on the
// theme's status fill, no separators): the leading segments from the left, the trailing ones from the right, 16 px
// apart.
//
//   AI state   scene, unsaved changes (statusDim)   pin icon + pins          ...   dot + AI port, clients   build,
//   backend and GPU   fps and ms (monospace)
//
// The AI state is the mockup's "Ready": "Ready" while the AI port listens and no agent is connected, "Connected" while
// at least one is (protocol_server::agent_count: TCP and stdio clients once authenticated, never the in-process AI
// session panel; a TCP client always presents a token in its session.hello, a stdio one only when --ai-token or
// --ai-inspect-token set one, and counts at once otherwise). The play state is not repeated here: the toolbar's lit
// play controls show it. The AI port segment adds the agents to the port ("AI port 47820, 1 client") and leads with
// the fixed "online" green dot; a stdio agent without the TCP server shows as "AI stdio, 1 client". While the port is
// off and no agent is connected neither AI segment exists (the owner: "If that was not active, it would not appear";
// 3.16.12).
// The pins segment exists only while playing or paused (pins belong to a play session, 3.13) with something pinned:
// with nothing pinned it would repeat the toolbar's lit Persist pill.
//
// The texts are rebuilt into the same strings every frame, so after the first frames drawing it allocates nothing.
// The bar draws with the kit alone (the kit-only rule of tools/check_style.py), inside a stock_canary_scope, and needs
// a current kit context to paint; without one draw() still refreshes the texts.

namespace conjure::editor::ui {

    /// <summary>
    /// One segment of the status bar, in drawing order.
    /// </summary>
    enum class status_segment : u8 {
        AI_STATE = 0,       // "Connected" with an agent, "Ready" while the AI port listens without one; "" (no
                            // segment) while there is neither
        SCENE,              // "scenes/main.scene.json", then ", unsaved changes" while it has some; "No scene"
        PERSIST,            // "3 changes persist on Stop" while playing or paused with pins ("1 change persists ...");
                            // "" while editing or with nothing pinned
        AI_PORT,            // "AI port 47820", then ", 1 client" or ", 3 clients" with agents; "AI stdio, 1 client" for
                            // a stdio agent without the TCP server; "" (no segment) with neither
        BUILD,              // "Debug · D3D12 · <GPU adapter>", or "Debug · no GPU"
        FPS,                // "60 fps · 16.7 ms" over the last 60 frames, "-- fps" before the first frame was measured
        COUNT
    };

    class CONJURE_API status_bar final {
        public:
            /// <summary>
            /// The ImGui window name of the strip.
            /// </summary>
            static constexpr const char *WINDOW_NAME = "##conjure_status";

            /// <summary>
            /// The kit key of the strip in the frame record (its segments are LABEL items inside it).
            /// </summary>
            static constexpr std::string_view STRIP_KEY = "status";

            /// <summary>
            /// How many of the latest frames the fps segment averages.
            /// </summary>
            static constexpr usize FPS_FRAMES = 60;

        private:
            std::array<std::string, static_cast<usize>(status_segment::COUNT)> mSegments = {};
            std::string mAdapter = "";      // read once: the adapter does not change while this engine runs
            std::string_view mBackend = {};
            usize mAgents = 0;              // the protocol server's connected agents
            bool mAdapterKnown = false;
            bool mListening = false;        // the protocol server listens on a TCP port

        public:
            status_bar();
            ~status_bar();

            status_bar(const status_bar &) = delete;
            status_bar &operator=(const status_bar &) = delete;

        public:
            /// <summary>
            /// Rebuilds every segment's text from the context (draw() calls it first).
            /// </summary>
            void refresh(editor_context &context);

            /// <summary>
            /// Refreshes the texts and draws the strip across the bottom of the main viewport. Does nothing outside an
            /// ImGui frame; refreshes without painting when no kit context is current.
            /// </summary>
            void draw(editor_context &context);

            /// <summary>
            /// The text of a segment as the last refresh() built it ("" for COUNT).
            /// </summary>
            [[nodiscard]] std::string_view segment(status_segment which) const noexcept;

            /// <summary>
            /// True when the last refresh() found the AI protocol server listening on a TCP port.
            /// </summary>
            [[nodiscard]] bool listening() const noexcept {
                return mListening;
            }

            /// <summary>
            /// The agents the last refresh() found connected (protocol_server::agent_count; 0 without a server).
            /// </summary>
            [[nodiscard]] usize agents() const noexcept {
                return mAgents;
            }

            /// <summary>
            /// True when the last refresh() found the AI protocol reachable by an agent, so the AI port segment exists,
            /// led by its online dot: the TCP port listens, or an agent (a stdio one) is connected.
            /// </summary>
            [[nodiscard]] bool online() const noexcept {
                return mListening || mAgents > 0;
            }

            /// <summary>
            /// The strip's height at the current kit context's scale (24 px at 100 %). 0 without a current kit
            /// context.
            /// </summary>
            [[nodiscard]] static f32 height() noexcept;
    };
}
