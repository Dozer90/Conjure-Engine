#pragma once

#include "conjure/editor/editor_context.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <array>
#include <string>
#include <string_view>

// The status bar (docs/design/04_editor.md 3.14, drawn with the widget kit: 04b_editor_widget_kit.md 3.16.3, 3.16.11):
// a fixed bar along the bottom of the editor window, not a dock node. It is the mockup's status strip (24 px on the
// theme's status fill, no separators): the leading segment from the left, the trailing ones from the right, 16 px
// apart.
//
//   dot + AI port, clients   imports   ...   build, backend and GPU   fps and ms (monospace)
//
// The bar shows no state text: no "Ready" or "Connected", no scene name or unsaved
// changes (the menu bar's title area marks unsaved changes with its dot), no pins (the Persist panel lists them). The
// AI port segment leads, with the fixed "online" green dot, only while an AI transport is open: the TCP port listens
// ("AI port 47820") or a stdio agent is connected without it ("AI stdio"), with the agents after it ("AI port 47820,
// 1 client"; protocol_server::agent_count: TCP and stdio clients once authenticated, never the in-process AI session
// panel). While no transport is open nothing leads (the owner: "If that was not active, it would not appear"; 3.16.12).
//
// While a windowed editor imports what its start put off (background_imports), a segment counts it: "Importing 1220 /
// 3400", with the name and size of a file large enough to hold the window up. It is gone once the list is done.
//
// The texts are rebuilt into the same strings every frame, so after the first frames drawing it allocates nothing.
// The bar draws with the kit alone (the kit-only rule of tools/check_style.py), inside a stock_canary_scope, and needs
// a current kit context to paint; without one draw() still refreshes the texts.

namespace conjure::editor::ui {

    /// <summary>
    /// One segment of the status bar, in drawing order.
    /// </summary>
    enum class status_segment : u8 {
        AI_PORT = 0,        // "AI port 47820", then ", 1 client" or ", 3 clients" with agents; "AI stdio, 1 client" for
                            // a stdio agent without the TCP server; "" (no segment) with neither
        IMPORTS,            // "Importing 1220 of 3400", then ": city.fbx (240 MB)" before a large file; "" (no segment)
                            // when nothing is left to import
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
            /// True when the last refresh() found an AI transport open, so the AI port segment leads the bar with its
            /// online dot: the TCP port listens, or an agent (a stdio one) is connected.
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
