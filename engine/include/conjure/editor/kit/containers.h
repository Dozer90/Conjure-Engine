#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct ImDrawListSplitter;
struct ImFont;
struct ImGuiContext;
struct ImGuiWindow;

// The kit's containers (docs/design/04b_editor_widget_kit.md 3.16.5): the viewport bars and the screen, the toolbar
// strip with its groups, the status strip, the panel shell with the dock chrome, the property containers (grid,
// section, row, group), the overlay cards and banners, and the picture. Containers are scopes that cannot be copied
// or moved.
//
// A toolbar_strip is a bar across the width left on the line (MAIN 40 with the toolbar's chrome fill, SUB 32 and
// TOOL 30 on the panel), with a 1 px line2 below. While it is open it is the kit's layout_host: the widgets submitted
// inside it go left to right at their measured sizes, centred vertically, a gap apart, after the padding.
//
//   {
//       kit::toolbar_strip strip("toolbar", kit::strip_size::MAIN);
//       {
//           kit::toolbar_group tools(strip, kit::group_look::SEGMENTED);
//           for (const tool &each : TOOLS) { if (kit::toggle(each.key, {...})) { ... } }
//       }
//       {
//           kit::toolbar_group space(strip, kit::group_look::SEGMENTED);
//           (void) kit::icon_button("space", {.icon = "space.local", .label = "Local space"});
//       }
//       strip.spacer();
//       ... the play group ...
//       strip.spacer();
//       (void) kit::button("layout", {.label = "Layout", .detail = "Default", .dropdown = true});
//   }
//
// spacer() takes a share of the free space, and the free space needs the width of everything after it, which an
// immediate-mode strip learns only at its end: the strip keeps the last frame's total (ImGui's window state storage),
// so a centred cluster lands exactly and a width change shows one frame late (3.16.1, graft 3: the one previous-frame
// cache of the kit). In the first frame a strip has no total, what follows its first spacer is hidden.
//
// A toolbar_group is a cluster inside a strip: PLAIN, or SEGMENTED on a sunken track (radius RADIUS_GROUP, padding
// PAD_SEGMENT, gap GAP_SEGMENT, SEGMENT_HEIGHT tall). The strip paints a group's track behind its widgets once the
// group closes and its width is known, in a draw layer under the strip's widgets (an ImDrawListSplitter of the kit
// context, reused every frame).
//
// A status_strip is declarative: its segments are data, measured and arranged by the pure arrange_status() when it
// closes, then painted on the theme's status fill (24 tall, padding PAD_CONTROL, gap GAP_STATUS, no separators;
// trailing segments after a flexible space). Main thread, inside an ImGui frame and window, with a current kit
// context.
//
// A viewport_bar is the window a fixed bar of the editor lives in (the toolbar under the menu bar, the status bar
// along the bottom): a borderless window without padding across the main viewport, at one edge, that reserves its
// strip of the viewport's work area from the next frame on, so the dockspace and the other bars keep clear of it. It
// opens in an ImGui frame (no window needed) and holds a strip:
//
//   {
//       const kit::viewport_bar bar("##conjure_status", kit::bar_edge::BOTTOM, tokens.px(kit::metric::STATUS_BAR));
//       if (bar.visible()) { kit::status_strip status("status"); ... }
//   }
//
// A screen is the window over the rest of the work area, behind every other window (the start screen), whose content
// is one column its padding centres:
//
//   if (const kit::screen start("Start###start", {.columnWidth = 560.0f}); start.visible()) { kit::label(...); }
//
// A panel_shell is the body of every docked panel (3.16.5) and the dock chrome is what its tab looks like (3.16.8,
// path 1, with the eight corrections of phase 0). ImGui's docking keeps its behaviour (layout, reorder, undock, the
// docking preview, the layout file) and draws no ink of its own in a tab bar:
//
// - a panel's window is begun as "<spacers>###<registry name>" in the chrome font (typography: zero-ink glyphs whose
//   advances spell the tab's width as the kit measured it), so the tab is exactly as wide as the kit's decoration and
//   the part from "###" on stays the window's identity, which the layout file keeps;
// - the chrome font and the chrome metrics (FramePadding (0, (TAB_BAR - chrome size) / 2), ItemInnerSpacing.x 0,
//   WindowBorderSize 0, so a bar is exactly TAB_BAR tall and tabs touch from the node's edge) are pushed around each
//   panel's Begin and around the dockspace (dockspace_scope), and made ImGui's own while NewFrame updates the floating
//   nodes (dock_chrome's context hooks); everything else in the frame keeps its fonts;
// - every panel window is Begin(name, nullptr) with NoCollapse and a window class that sets NoWindowMenuButton,
//   NoCloseButton, the tab's NoTooltip and DockingAlwaysTabBar, so ImGui adds no button, no tooltip and no title bar;
//   closing goes through the Window menu or the tab's context menu, which the workspace opens where a right click on
//   the tab asked for it (tab_menu_requested(), tab_menu_at()) and which undocks a panel through dock_chrome::undock;
// - at the end of the workspace draw dock_chrome::paint() draws the decoration into each dock host's draw list: in a
//   node of several panels each tab's 12 px icon, its label in BODY (muted, strong when selected, ellipsised by the
//   kit), badge pill, connected dot and unsaved dot, its 1 px line2 divider and the selected tab's crisp 2 px accent
//   overline; a panel alone in its node shows a header instead (head, its title in HEADING strong) with its header
//   actions at the bar's trailing edge; under every bar runs a 1 px line2 line; and the one frame a panel spends loose
//   while it is undocked shows the same header over its title bar.
//
// A panel publishes its decoration before its window begins (editor_panel::decorate()): it shows in the same frame and
// sizes its tab from the next (ImGui lays the tab bar out before the panels begin); a setter called after begin()
// asserts and is ignored, since the window name, which spells the tab's width, is spelt by then. Header actions are
// plain kit items in the dock host's tab bar (DockNodeBeginAmendTabBar), submitted after the bar, so they win the
// hover over it, and each shows its label in a tooltip.
//
//   kit::panel_shell shell(chrome);               // editor_panel::draw does this for every panel
//   shell.set_badge("4", kit::tone::PERSIST);
//   if (shell.begin()) {
//       if (shell.header_action("add", "action.add", "Add an entity")) { ... }
//       {
//           kit::toolbar_strip tools("tools", kit::strip_size::TOOL);  // the strips first...
//       }
//       shell.footer("67 entities", "1 selected");
//       if (shell.begin_content()) { ... }                              // ...then the content, which scrolls
//   }                                                                   // the shell ends the window

namespace conjure::editor::kit {

    /*-----------------------------------------------------------------------*/
    // Viewport bars

    /// <summary>
    /// The edge of the main viewport a viewport_bar runs along.
    /// </summary>
    enum class bar_edge : u8 {
        TOP = 0,        // under the bars submitted before it this frame (the menu bar)
        BOTTOM
    };

    /// <summary>
    /// "top", "bottom"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(bar_edge edge) noexcept;

    /// <summary>
    /// The longest window name a viewport_bar or a screen takes, in bytes (ImGui needs it NUL-terminated, so it is
    /// copied).
    /// </summary>
    inline constexpr usize MAX_BAR_NAME = 63;

    /// <summary>
    /// A fixed bar across the main viewport (ImGui's viewport side bar): a window that cannot be moved, resized,
    /// docked or scrolled, keeps no settings, has no padding and no border, and takes 'height' pixels at 'edge'.
    /// 'navigable' false keeps keyboard navigation out of it (the status bar). Cannot be copied or moved.
    /// </summary>
    class CONJURE_API viewport_bar final {
        private:
            std::array<char, MAX_BAR_NAME + 1> mName = {};
            bool mVisible = false;

        public:
            /// <summary>
            /// Opens the bar's window named 'name' (an ImGui window name such as "##conjure_toolbar"). Asserts when it
            /// is empty or longer than MAX_BAR_NAME; a build without asserts names an empty one "##kit_viewport_bar"
            /// and cuts a long one. Inside an ImGui frame.
            /// </summary>
            viewport_bar(std::string_view name, bar_edge edge, f32 height, bool navigable = true);

            /// <summary>
            /// Closes the window (whether or not it was visible).
            /// </summary>
            ~viewport_bar();

            viewport_bar(const viewport_bar &) = delete;
            viewport_bar &operator=(const viewport_bar &) = delete;
            viewport_bar(viewport_bar &&) = delete;
            viewport_bar &operator=(viewport_bar &&) = delete;

        public:
            /// <summary>
            /// False when ImGui skips the window's contents this frame (collapsed or clipped): draw nothing then.
            /// </summary>
            [[nodiscard]] bool visible() const noexcept {
                return mVisible;
            }

            /// <summary>
            /// The window's name as ImGui knows it.
            /// </summary>
            [[nodiscard]] std::string_view name() const noexcept {
                return std::string_view(mName.data());
            }
    };

    /*-----------------------------------------------------------------------*/
    // Screens

    /// <summary>
    /// How a screen lays out its content, in pixels at 100 % (scaled and snapped as the metrics are): one column at
    /// most 'columnWidth' wide (0: the whole width), centred in the work area, 'margin' below the work area's top and,
    /// when the work area is narrower than the column and two margins, from its sides. A size that is not finite or
    /// not positive is none.
    /// </summary>
    struct screen_props {
        f32 columnWidth = 0.0f;
        f32 margin = 24.0f;
    };

    /// <summary>
    /// A window over the main viewport's work area, behind every other window (the start screen): no title bar, no
    /// border, no move, resize or docking, no saved settings, never brought to the front by a click. Its content is one
    /// column, centred by the window's padding so every widget in it fills the column's width, its widgets GAP_ROW
    /// apart. A column taller than the work area scrolls, and the screen's scrollbar (the 6 px PRIMITIVE one) shows
    /// that it does. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API screen final {
        private:
            std::array<char, MAX_BAR_NAME + 1> mName = {};
            f32 mColumnWidth = 0.0f;
            f32 mHeight = 0.0f;
            bool mVisible = false;

        public:
            /// <summary>
            /// Opens the screen's window named 'name' (an ImGui window name such as "Start###conjure_start_screen").
            /// Asserts when it is empty or longer than MAX_BAR_NAME (a build without asserts names an empty one
            /// "##kit_screen" and cuts a long one), and without a current kit context (whose tokens size the column).
            /// Inside an ImGui frame.
            /// </summary>
            explicit screen(std::string_view name, const screen_props &props = {});

            /// <summary>
            /// Closes the window (whether or not it was visible).
            /// </summary>
            ~screen();

            screen(const screen &) = delete;
            screen &operator=(const screen &) = delete;
            screen(screen &&) = delete;
            screen &operator=(screen &&) = delete;

        public:
            /// <summary>
            /// False when ImGui skips the window's contents this frame: draw nothing then.
            /// </summary>
            [[nodiscard]] bool visible() const noexcept {
                return mVisible;
            }

            /// <summary>
            /// The column's width in pixels, the same with and without the scrollbar, which stands in the margin.
            /// available_width() gives way to it, so what is centred or right-aligned by that moves when it shows.
            /// </summary>
            [[nodiscard]] f32 column_width() const noexcept {
                return mColumnWidth;
            }

            /// <summary>
            /// The work area's height in pixels: what is taller scrolls.
            /// </summary>
            [[nodiscard]] f32 height() const noexcept {
                return mHeight;
            }

            /// <summary>
            /// The window's name as ImGui knows it.
            /// </summary>
            [[nodiscard]] std::string_view name() const noexcept {
                return std::string_view(mName.data());
            }
    };

    /*-----------------------------------------------------------------------*/
    // Toolbar strips

    /// <summary>
    /// A strip's size (3.16.5): MAIN 40 (the toolbar: chrome fill, padding PAD_CONTROL, gap GAP_TOOLBAR), SUB 32 (the
    /// view-options strip: padding PAD_SEARCH, gap GAP_HEADER), TOOL 30 (a panel's tool row: padding PAD_CONTROL, gap
    /// GAP_HEADER). SUB and TOOL are not filled: they show the panel behind them.
    /// </summary>
    enum class strip_size : u8 {
        MAIN = 0,
        SUB,
        TOOL
    };

    /// <summary>
    /// "main", "sub", "tool"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(strip_size size) noexcept;

    /// <summary>
    /// A strip's height in pixels at the tokens' scale, without its bottom line.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 height_of(strip_size size, const token_set &tokens) noexcept;

    /// <summary>
    /// A bar of widgets placed left to right. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API toolbar_strip final : public layout_host {
        private:
            kit_context *mKit = nullptr;
            layout_host *mPreviousHost = nullptr;
            ImDrawListSplitter *mSplitter = nullptr;    // the draw layers once a group asked for one (track behind)
            rect mBounds = {};                  // the strip without its bottom line
            layout_state mAfter = {};           // the window's layout below the strip
            u32 mId = 0;
            u32 mItems = 0;                     // items placed so far (widgets, groups, spacers, separators, slots)
            f32 mCursor = 0.0f;                 // where the next item's gap begins
            f32 mGap = 0.0f;
            f32 mPadding = 0.0f;
            f32 mFixedWidth = 0.0f;             // this frame: every item but the spacers, with every gap
            f32 mWeights = 0.0f;                // this frame: the spacers' weights
            f32 mLastFixedWidth = 0.0f;         // the last frame's, from the window's state storage
            f32 mLastWeights = 0.0f;
            bool mKnown = false;                // the last frame's totals exist
            bool mHidden = false;               // the items after the first spacer are clipped (first frame)
            bool mInGroup = false;

        public:
            /// <summary>
            /// Opens a strip at the layout cursor across the width left on the line, paints its fill (MAIN) and its
            /// bottom line, and makes it the kit's layout host. 'key' names it in the frame record and keys its state.
            /// </summary>
            explicit toolbar_strip(std::string_view key, strip_size size = strip_size::MAIN);

            /// <summary>
            /// Closes the strip: merges the draw layers, records this frame's totals for the spacers, restores the
            /// previous host and puts the layout cursor below the strip.
            /// </summary>
            ~toolbar_strip() override;

        public:
            /// <summary>
            /// The next widget's rectangle: after a gap (from the second item on), its measured width, its height
            /// centred in the strip.
            /// </summary>
            [[nodiscard]] rect place(const math::vec2 &size) override;

            /// <summary>
            /// A flexible space: its share by 'weight' (at or below 0: 1) of what the last frame's items left free.
            /// Returns its rectangle (the strip's full height), so a filling widget may be placed in it.
            /// </summary>
            rect spacer(f32 weight = 1.0f);

            /// <summary>
            /// A 1 x 20 separator in controlLine (.sep), centred vertically.
            /// </summary>
            void separator();

            /// <summary>
            /// A fixed-width slot of the strip's full height (a column of a row, a label), placed like a widget.
            /// </summary>
            rect slot(f32 width);

            /// <summary>
            /// The strip without its bottom line.
            /// </summary>
            [[nodiscard]] const rect &bounds() const noexcept {
                return mBounds;
            }

            /// <summary>
            /// Where the next item would start, its gap included.
            /// </summary>
            [[nodiscard]] f32 next_start() const noexcept;

            /// <summary>
            /// True in a frame whose items after the first spacer are hidden (the strip has no last frame yet).
            /// </summary>
            [[nodiscard]] bool hidden() const noexcept {
                return mHidden;
            }

        private:
            friend class toolbar_group;

            [[nodiscard]] rect take(f32 width, f32 height, bool counts);
            void open_layers();
            void paint_behind(const rect &area, colour_token colour, f32 radius);
    };

    /// <summary>
    /// How a toolbar group looks: PLAIN only clusters its widgets (the strip's gap between them), SEGMENTED puts them
    /// on a sunken track 30 tall.
    /// </summary>
    enum class group_look : u8 {
        PLAIN = 0,
        SEGMENTED
    };

    /// <summary>
    /// A cluster of widgets inside a strip, itself one item of the strip. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API toolbar_group final : public layout_host {
        private:
            toolbar_strip *mStrip = nullptr;
            layout_host *mPreviousHost = nullptr;
            group_look mLook = group_look::SEGMENTED;
            f32 mStart = 0.0f;
            f32 mCursor = 0.0f;
            f32 mGap = 0.0f;
            f32 mPadding = 0.0f;
            f32 mHeight = 0.0f;
            u32 mItems = 0;

        public:
            /// <summary>
            /// Opens a group at the strip's next position and makes it the layout host. A strip holds one group at a
            /// time (asserts otherwise).
            /// </summary>
            explicit toolbar_group(toolbar_strip &strip, group_look look = group_look::SEGMENTED);

            /// <summary>
            /// Closes the group: the strip takes its width as one item and, for SEGMENTED, paints its track behind it.
            /// </summary>
            ~toolbar_group() override;

        public:
            /// <summary>
            /// The next widget's rectangle inside the group, centred vertically on the group's track.
            /// </summary>
            [[nodiscard]] rect place(const math::vec2 &size) override;

            /// <summary>
            /// The group's extent so far (its padding included).
            /// </summary>
            [[nodiscard]] rect bounds() const noexcept;
    };

    /*-----------------------------------------------------------------------*/
    // Status strip

    /// <summary>
    /// The most segments a status_strip holds.
    /// </summary>
    inline constexpr usize MAX_STATUS_SEGMENTS = 16;

    /// <summary>
    /// One segment of the status bar: an optional leading dot (STATUS_DOT in online, GAP_CHECK before the text) or
    /// icon (ICON_STATUS in the text's colour, GAP_ICON_TEXT before the text), then the text in a role and colour.
    /// Trailing segments come after the flexible space, right-aligned, in their order.
    /// </summary>
    struct status_segment {
        std::string_view text = {};
        std::string_view icon = {};
        colour_token colour = colour_token::STATUS_TEXT;   // STATUS_DIM for secondary text
        type_role role = type_role::CAPTION;               // MONO_SMALL for numbers (fps, ms)
        bool dot = false;
        bool trailing = false;
    };

    /// <summary>
    /// A segment's size: its parts and their gap, by the status bar's height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const status_segment &segment,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Where a status strip's segments landed: one box per segment, in order, and how much too narrow the strip was.
    /// </summary>
    struct status_arrangement {
        std::array<slot_box, MAX_STATUS_SEGMENTS> boxes = {};
        usize count = 0;
        f32 overflow = 0.0f;
    };

    /// <summary>
    /// Where a status strip's segments land (pure): one box per segment in order along the strip from 'origin' over
    /// 'width' (padding PAD_CONTROL at both ends, GAP_STATUS between segments and around the flexible space that
    /// separates the leading segments from the trailing ones). Too narrow, the leading segments keep their sizes and
    /// 'overflow' says by how much.
    /// </summary>
    [[nodiscard]] CONJURE_API status_arrangement arrange_status(
      std::span<const status_segment> segments,
      f32 origin,
      f32 width,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// The status bar's strip: collects segments and, when it closes, arranges and paints them at the layout cursor
    /// across the width left on the line. The segments' texts must outlive the strip. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API status_strip final {
        private:
            std::array<status_segment, MAX_STATUS_SEGMENTS> mSegments = {};
            std::string_view mKey = {};
            usize mCount = 0;

        public:
            /// <summary>
            /// Opens a status strip named 'key' in the frame record.
            /// </summary>
            explicit status_strip(std::string_view key);

            /// <summary>
            /// Arranges and paints the strip and its segments (widget_kind::CONTAINER with one LABEL per segment).
            /// </summary>
            ~status_strip();

            status_strip(const status_strip &) = delete;
            status_strip &operator=(const status_strip &) = delete;
            status_strip(status_strip &&) = delete;
            status_strip &operator=(status_strip &&) = delete;

        public:
            /// <summary>
            /// Adds a segment. Asserts past MAX_STATUS_SEGMENTS; in a build without asserts the segment is dropped.
            /// </summary>
            void segment(const status_segment &segment);

            /// <summary>
            /// The segments added so far, in the order they were added (at most MAX_STATUS_SEGMENTS). Their texts and
            /// icons are views the caller keeps alive until the strip closes.
            /// </summary>
            [[nodiscard]] std::span<const status_segment> segments() const noexcept {
                return std::span<const status_segment>(mSegments.data(), mCount);
            }
    };

    /*-----------------------------------------------------------------------*/
    // Panel shells and the dock chrome

    /// <summary>
    /// What a panel's dock tab shows besides its title (3.16.8): a 12 px icon of the kit's registry before the title
    /// (in a colour of its own on a file's tab, in the title's otherwise), then a badge pill in a tone (a count: the
    /// Persist panel's pins), the 7 px connected dot in online (an agent is connected) and the 6 px unsaved dot in play
    /// (unsaved changes). A panel publishes it every frame through its panel_shell; what a frame does not set is not
    /// shown.
    /// </summary>
    struct tab_decoration {
        std::string icon = {};
        std::optional<colour_token> iconColour = {};
        std::string badge = {};
        tone badgeTone = tone::PERSIST;
        bool statusDot = false;
        bool unsaved = false;

        [[nodiscard]] bool operator==(const tab_decoration &) const = default;
    };

    /// <summary>
    /// The width of a dock tab showing 'title' and 'decoration' (3.16.3: 12 + [12 icon + 6] + title + [6 + badge] +
    /// [6 + dot] + [6 + unsaved dot] + 12 + the 1 px divider), its title in BODY, at the tokens' scale, rounded up to
    /// whole pixels. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 tab_width(
      std::string_view title,
      const tab_decoration &decoration,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// The window name that gives a dock tab 'width' pixels: chrome spacer glyphs whose advances add up to the label
    /// width ImGui lays such a tab out for (the width less 1: the chrome's FramePadding.x is 0 and ImGui adds 1),
    /// followed by "###<registryName>", which is the window's identity. 'width' is taken in whole pixels; below 1 it
    /// gives no spacers. Written into 'name', whose memory is reused.
    /// </summary>
    CONJURE_API void spell_window_name(std::string &name, f32 width, std::string_view registryName);

    /// <summary>
    /// One header action as the frame that submitted it registered it: its key, icon, place at the bar's trailing edge
    /// and the state it is drawn in.
    /// </summary>
    struct header_action_state {
        std::string key = {};
        std::string icon = {};
        std::string label = {};
        std::optional<bool> checked = std::nullopt;
        std::optional<bool> dropdownOpen = std::nullopt;
        rect bounds = {};
        item_state_flags look = item_state_flags::NONE;
        u64 frame = 0;              // the ImGui frame that submitted it (0: never)
        bool disabled = false;
    };

    /// <summary>
    /// What the dock chrome keeps of one panel between frames: its title and registry name, the name its window is
    /// begun with, the decoration and header actions it published, the footer's texts and the window it was drawn in.
    /// editor_panel owns one; panel_shell writes it and dock_chrome::paint reads it. Cannot be copied or moved (a
    /// shell keeps its address while it lives).
    /// </summary>
    class CONJURE_API panel_chrome final {
        private:
            std::string mTitle = {};
            std::string mRegistryName = {};
            std::string mWindowName = {};       // what ImGui::Begin receives
            tab_decoration mDecoration = {};
            std::vector<header_action_state> mActions = {};
            std::string mFooterStart = {};
            std::string mFooterEnd = {};
            math::vec2 mTabMenuAt = math::vec2(0.0f);   // where the right button was released for the tab's menu
            u64 mFrame = 0;                     // the ImGui frame of the last begin (0: never)
            u32 mWindowId = 0;                  // the window of the last begin
            u32 mDockNode = 0;                  // the dock node the window was docked in at the last begin (0: none)
            f32 mTabWidth = 0.0f;               // the width the spacers spell; 0 while the name is the plain one
            bool mSpacerName = false;           // mWindowName is spacers and "###<registry name>"
            bool mFooterShown = false;          // the last frame had a footer (begin_content keeps its height free)
            bool mTabMenuRequested = false;     // the last begin saw a right click on the tab or header
            bool mCanUndock = false;            // at the last begin, undocking would take the window out of its node
            bool mKeysTaken = false;            // the last frame ended with a popup open or a field being typed in

            friend class panel_shell;
            friend class dock_chrome;

        public:
            /// <summary>
            /// The chrome of a panel titled 'title', registered as 'registryName' ("" for a panel drawn on its own).
            /// </summary>
            explicit panel_chrome(std::string_view title = {}, std::string_view registryName = {});
            ~panel_chrome();

            panel_chrome(const panel_chrome &) = delete;
            panel_chrome &operator=(const panel_chrome &) = delete;
            panel_chrome(panel_chrome &&) = delete;
            panel_chrome &operator=(panel_chrome &&) = delete;

        public:
            /// <summary>
            /// Sets the title and the registry name; the window name becomes the plain one (window_name()) until the
            /// next begin with the dock chrome spells it.
            /// </summary>
            void set_identity(std::string_view title, std::string_view registryName);

            [[nodiscard]] std::string_view title() const noexcept {
                return mTitle;
            }

            [[nodiscard]] std::string_view registry_name() const noexcept {
                return mRegistryName;
            }

            /// <summary>
            /// The ImGui window name: with the dock chrome, spacers and "###<registry name>" (spell_window_name);
            /// without it, "<title>###<registry name>", or the title while there is no registry name. ImGui identifies
            /// the window by the part from "###" on, so the layout file never sees the spacers.
            /// </summary>
            [[nodiscard]] std::string_view window_name() const noexcept {
                return mWindowName;
            }

            /// <summary>
            /// True while the window name is spelt in the chrome's spacers (the last begin had the dock chrome).
            /// </summary>
            [[nodiscard]] bool spacer_name() const noexcept {
                return mSpacerName;
            }

            /// <summary>
            /// The tab width the window name spells (tab_width() of the title and decoration); 0 while the name is
            /// the plain one.
            /// </summary>
            [[nodiscard]] f32 tab_width() const noexcept {
                return mTabWidth;
            }

            /// <summary>
            /// The decoration the current or last frame published.
            /// </summary>
            [[nodiscard]] const tab_decoration &decoration() const noexcept {
                return mDecoration;
            }

            /// <summary>
            /// Every header action the panel has submitted; those of the frame that drew them have that frame's
            /// number in 'frame'.
            /// </summary>
            [[nodiscard]] std::span<const header_action_state> header_actions() const noexcept {
                return mActions;
            }

            /// <summary>
            /// The ImGui id of the window of the last begin (0 before the first).
            /// </summary>
            [[nodiscard]] u32 window_id() const noexcept {
                return mWindowId;
            }

            /// <summary>
            /// The ImGui frame of the last begin (0 before the first).
            /// </summary>
            [[nodiscard]] u64 frame() const noexcept {
                return mFrame;
            }

            /// <summary>
            /// True after a begin that saw the right mouse button released over the panel's tab, its header, or its
            /// title bar while it is loose, with nothing above them: the tab's context menu (Close, Close others,
            /// Undock, Reset layout) is asked for, and the workspace opens it. Also without the dock chrome, for a
            /// panel with a registry name (ImGui's own tab or title bar then). Holds until the next begin.
            /// </summary>
            [[nodiscard]] bool tab_menu_requested() const noexcept {
                return mTabMenuRequested;
            }

            /// <summary>
            /// Where the right mouse button was released for the tab's context menu, in screen pixels: where the menu
            /// opens. Meaningful while tab_menu_requested() is true.
            /// </summary>
            [[nodiscard]] const math::vec2 &tab_menu_at() const noexcept {
                return mTabMenuAt;
            }

            /// <summary>
            /// The ImGui id of the dock node the panel's window was docked in at its last begin (its tab, or its header
            /// when alone, in that node's bar); 0 when it was not docked then (loose: a window of its own, or the one
            /// frame of an undock) or never began. Panels of one node share it.
            /// </summary>
            [[nodiscard]] u32 dock_node() const noexcept {
                return mDockNode;
            }

            /// <summary>
            /// True when, at the panel's last begin, undocking (dock_chrome::undock) would take its window out of its
            /// node: docked in the dockspace, or in a floating node that holds other windows (as tabs or in a split).
            /// False for a panel alone in a floating node, a loose one and one that never began.
            /// </summary>
            [[nodiscard]] bool can_undock() const noexcept {
                return mCanUndock;
            }

        private:
            void use_plain_name();
    };

    /// <summary>
    /// The size a panel first opened floating takes, in pixels at 100 % (the kit's scale applies), unless the panel
    /// names its own (panel_shell::set_floating_size): a usable window, never the size of its first frame's contents.
    /// </summary>
    inline constexpr f32 FLOATING_PANEL_WIDTH = 480.0f;
    inline constexpr f32 FLOATING_PANEL_HEIGHT = 560.0f;

    /// <summary>
    /// The soft shadow around a floating panel, in pixels at 100 % (as a popup's, POPUP_SHADOW).
    /// </summary>
    inline constexpr f32 FLOATING_PANEL_SHADOW = 8.0f;

    /// <summary>
    /// The least size of a window of its own (panel_shell::set_window), in pixels at 100 %.
    /// </summary>
    inline constexpr math::vec2 OWN_WINDOW_LEAST = math::vec2(640.0f, 360.0f);

    /// <summary>
    /// The keys of a window of its own in the frame record: its header (a CONTAINER with the title as its text) and
    /// the close button at the header's right.
    /// </summary>
    inline constexpr std::string_view WINDOW_HEADER_KEY = "window_header";
    inline constexpr std::string_view WINDOW_CLOSE_KEY = "window_close";

    /// <summary>
    /// The size and place a panel first opened floating takes (no layout file places its window): 'size' (at 100 %)
    /// at the tokens' scale, held to the work area less a tab bar's height (TAB_BAR) on each side and at least one tab
    /// bar square, centred in the work area. 'workMin' and 'workSize' are the work area's corner and size. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API rect first_floating_place(
      const math::vec2 &size,
      const math::vec2 &workMin,
      const math::vec2 &workSize,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// The body of a panel for one frame (3.16.5): it publishes the tab decoration, begins and ends the panel's window
    /// with the dock chrome, adds header actions, wraps the content below the panel's strips in a scrolling child and
    /// shows a footer. A shell without a current kit context, without the chrome font in the atlas or for a panel
    /// without a registry name begins a plain window ("<title>###<registry name>", NoCollapse, no close button), adds
    /// header actions as icon buttons at the layout cursor and draws no chrome. Main thread, inside an ImGui frame.
    /// Cannot be copied or moved.
    /// </summary>
    class CONJURE_API panel_shell final {
        private:
            panel_chrome *mChrome = nullptr;
            kit_context *mKit = nullptr;
            ImGuiWindow *mWindow = nullptr;     // the panel's window, once begun
            ImGuiWindow *mOverlaid = nullptr;   // a flush body's content child, whose scrollbar lies over it
            f32 mActionWidth = 0.0f;            // header actions submitted this frame, from the right edge
            bool mBegun = false;
            bool mVisible = false;
            bool mChromeOn = false;
            bool mPrompt = false;
            bool mContentOpen = false;
            bool mFooter = false;
            bool mFlush = false;                // the window begins without padding (set_flush)
            bool mScrollable = true;            // the window may scroll (set_scrollable)
            bool mOwnWindow = false;            // a window of its own, never docked (set_window)
            bool mSideOpen = false;             // begin_side() ran and end_side() has not
            bool mFromTop = false;              // the content is shown from its top (content_from_top)
            bool mCloseRequested = false;
            math::vec2 mSideCorner = math::vec2(0.0f);  // where the body goes on, right of the side column
            math::vec2 mFloatingSize = math::vec2(FLOATING_PANEL_WIDTH, FLOATING_PANEL_HEIGHT);
            std::string_view mPromptContent = {};
            f32 mPromptHeight = 0.0f;
            std::optional<id_scope> mSubject = std::nullopt;    // what the body shows (set_subject)

        public:
            /// <summary>
            /// Starts a frame of the panel: the decoration is cleared (each frame publishes its own) and nothing is
            /// begun yet. The chrome must outlive the shell.
            /// </summary>
            explicit panel_shell(panel_chrome &chrome);

            /// <summary>
            /// Ends what begin() opened: the content child, the footer under it, then the window (End is due whatever
            /// begin() returned).
            /// </summary>
            ~panel_shell();

            panel_shell(const panel_shell &) = delete;
            panel_shell &operator=(const panel_shell &) = delete;
            panel_shell(panel_shell &&) = delete;
            panel_shell &operator=(panel_shell &&) = delete;

        public:
            /// <summary>
            /// The 12 px icon of the kit's registry before the title ("" for none), drawn in 'colour' or, without one,
            /// as the title is. Before begin() (this and the other decoration setters assert after it, and the call is
            /// ignored).
            /// </summary>
            void set_icon(std::string_view icon, std::optional<colour_token> colour = {});

            /// <summary>
            /// A badge pill after the title in a tone's soft fill and text ("" for none): a count, such as the Persist
            /// panel's pins. Before begin().
            /// </summary>
            void set_badge(std::string_view text, tone emphasis = tone::PERSIST);

            /// <summary>
            /// The 7 px connected dot in online after the title (the AI session while an agent is connected). Before
            /// begin().
            /// </summary>
            void set_status_dot(bool shown) noexcept;

            /// <summary>
            /// The 6 px unsaved dot in play after the title (a panel holding changes not saved yet). Before begin().
            /// </summary>
            void set_unsaved(bool unsaved) noexcept;

            /// <summary>
            /// Begins the window without ImGui's window padding, so the body (begin_content) spans the panel from edge
            /// to edge: a panel drawn with the kit alone, whose containers keep their own padding (the Inspector's
            /// sections fill their headers across the panel, 3.16.3). With the dock chrome the body starts under the
            /// 1 px line the chrome paints below the tab bar or header, as the window's first row. A flush body's
            /// scrollbar takes no gutter: it lies over the body's right edge, in the padding its containers keep, its
            /// grab painted over them, as a tree view's does (3.16.12), so the body keeps the panel's whole width while
            /// it scrolls (a 340 px inspector's rows keep their whole 211 px values slot, scrolled or not: 3.16.3). The
            /// padding ImGui would add to unmigrated stock widgets stays for every other panel. Before begin(), as the
            /// decoration (it asserts after, and is ignored).
            /// </summary>
            void set_flush(bool flush) noexcept;

            /// <summary>
            /// False begins the window with neither a scrollbar nor wheel scrolling: a body that fills the panel to
            /// its edges and takes the wheel itself (the Scene view's picture zooms its camera with it), where a
            /// rounding or an overlay past the edge must never scroll the window. Every other panel scrolls. Before
            /// begin(), as the decoration (it asserts after, and is ignored).
            /// </summary>
            void set_scrollable(bool scrollable) noexcept;

            /// <summary>
            /// The size, in pixels at 100 %, the panel's window takes when it is first opened floating (no layout file
            /// places it): FLOATING_PANEL_WIDTH by FLOATING_PANEL_HEIGHT unless set, held to the work area and centred
            /// in it (first_floating_place). A window the caller already sized or placed this frame keeps that, and a
            /// window the layout knows keeps its place. Before begin(), as the decoration (it asserts after, and is
            /// ignored).
            /// </summary>
            void set_floating_size(const math::vec2 &size) noexcept;

            /// <summary>
            /// A floating, non-dockable window with the width and insets of a prompt, inside the work area. Its body
            /// supplies the heading and actions and may change in place while a command runs: 'content' names what it
            /// shows, and the window is centred again when that is another one. 'height' is the body's, in pixels. When
            /// only the body knows it (0), the window is hidden for the one frame that finds it out. The name lives
            /// until begin().
            /// </summary>
            void set_prompt(std::string_view content, f32 height = 0.0f) noexcept {
                mPrompt = true;
                mPromptContent = content;
                mPromptHeight = height;
            }

            /// <summary>
            /// How tall the body of a prompt can be in the work area, in pixels, before its window scrolls.
            /// </summary>
            [[nodiscard]] static f32 prompt_room();

            /// <summary>
            /// A window of its own instead of a panel: never docked and without a tab, 'size' pixels at 100 % when it
            /// first opens, centred in the work area, then where the person puts it and as large as they make it (never
            /// under OWN_WINDOW_LEAST, never past the work area). No layout file keeps its place. begin() draws its
            /// header: HEADER high on head, the panel's title, and a close button at its right, over a line2. The body
            /// below has no padding of its own: begin_side() opens its column at the left, begin_content() the page
            /// right of it. Without a kit context it stays an ordinary panel. Before begin(), as the decoration (it
            /// asserts after, and is ignored).
            /// </summary>
            void set_window(const math::vec2 &size) noexcept;

            /// <summary>
            /// After begin(), true in the frame a window of its own (set_window) asks to be closed: its close button,
            /// or Escape while it has the keyboard, no popup is open and no field is being typed in.
            /// </summary>
            [[nodiscard]] bool close_requested() const noexcept {
                return mCloseRequested;
            }

            /// <summary>
            /// Begins the panel's window: with the dock chrome, under the name that spells the tab's width (rebuilt
            /// only when the width changes, so a badge of the same width keeps it) in the chrome font and metrics, with
            /// the panel window class; a node whose tab bar a layout file hid gets it back. True when the window's
            /// contents are visible: draw the body then, and nothing otherwise. Once per shell (asserts otherwise).
            /// </summary>
            [[nodiscard]] bool begin();

            /// <summary>
            /// True after a begin() whose contents are visible.
            /// </summary>
            [[nodiscard]] bool visible() const noexcept {
                return mVisible;
            }

            /// <summary>
            /// After begin(), the room the body has, before anything is laid out in it: under the bar's line, inside
            /// the window's padding. Also of a window whose tab is behind another one of its node, which has the
            /// node's size: the room it will have once it shows. Empty for a window that is neither visible nor
            /// docked, whose size says nothing.
            /// </summary>
            [[nodiscard]] rect body() const noexcept;

            /// <summary>
            /// True after a begin() with the dock chrome.
            /// </summary>
            [[nodiscard]] bool chrome() const noexcept {
                return mChromeOn;
            }

            /// <summary>
            /// A header action: a 22 px icon button at the trailing edge of the panel's bar (from the edge inwards in
            /// the order they are added, the first one outermost), its icon 12 px, 'label' its accessible name and its
            /// tooltip (shown while the pointer rests on it, also when it is disabled). It is registered in the dock
            /// host's tab bar after the bar's own items, so it wins the hover over them, and painted with the
            /// decoration. Shown while the panel's tab is the one its node shows; a panel without the dock chrome gets
            /// an icon button at the layout cursor instead (with the same tooltip), and a panel loose for its undock
            /// frame none. True in the frame it is pressed (never while disabled). After a visible begin(), before
            /// begin_content(); a key is unique within the panel.
            /// </summary>
            [[nodiscard]] bool header_action(std::string_view key, std::string_view icon, std::string_view label);

            /// <summary>A dock bar checkbox. True on a press. Hidden without a bar.</summary>
            [[nodiscard]] bool header_checkbox(std::string_view key, std::string_view label, bool checked);

            /// <summary>
            /// A field dropdown to the left of earlier header actions. Returns a press and gives the popup its
            /// anchor in window coordinates. An empty anchor means the tabs left no room for the dropdown.
            /// </summary>
            [[nodiscard]] bool header_dropdown(std::string_view key, std::string_view value, bool open, rect &anchor);

            /// <summary>
            /// Gives the body, its content included, ids of its own for the thing it shows, such as one of several open
            /// prefabs: two of them share no scroll position, open row or edited field. An id_scope around
            /// begin_content() would end inside the content child, so the shell holds this one. Once per frame, after a
            /// visible begin() and before anything of the body.
            /// </summary>
            void set_subject(u64 subject);

            /// <summary>
            /// Opens the scrolling child the rest of the body goes in, below what was submitted so far (the panel's
            /// strips) and, when the panel shows a footer (footer() this frame or the last), above its height.
            /// Keyboard navigation crosses into it; a flush panel's scrollbar lies over it (set_flush). True when its
            /// contents are visible; the shell ends it. Once per frame, after a visible begin().
            /// </summary>
            [[nodiscard]] bool begin_content();

            /// <summary>
            /// As begin_content(), keeping 'bottomReserve' screen pixels free at the bottom of body() for pinned
            /// actions. Draw them there first inside a layout_guard, then open the content after the guard ends.
            /// A footer goes above the actions. A non-positive or non-finite reserve keeps no space. Returns false
            /// when the actions leave no room for the scrolling child.
            /// </summary>
            [[nodiscard]] bool begin_content(f32 bottomReserve);

            /// <summary>
            /// Opens the column at the left of a window of its own (set_window), 'width' pixels at 100 % wide and as
            /// tall as the body, on sunken with a line2 at its right. It scrolls by itself and pads its contents by
            /// 'padding' pixels at 100 %; what is submitted inside stacks without a gap. True when its contents are
            /// visible. Once per frame, after a visible begin() and before begin_content(); end_side() closes it, also
            /// when this returned false.
            /// </summary>
            [[nodiscard]] bool begin_side(f32 width, const math::vec2 &padding);

            /// <summary>
            /// Ends the column begin_side() opened. The body goes on at its right.
            /// </summary>
            void end_side();

            /// <summary>
            /// Shows this frame's content from its top, however far it was scrolled down: for a body that shows
            /// something else than in the last frame. Before begin_content().
            /// </summary>
            void content_from_top() noexcept;

            /// <summary>
            /// The panel's footer (3.16.3): 24 px with a 1 px line2 line above, padding 0 10, 'start' at the left and
            /// 'end' at the right in CAPTION faint, ellipsised. Drawn when the shell ends, under the content child
            /// (begin_content), so call it before begin_content() in the frame it first appears; the texts are copied.
            /// </summary>
            void footer(std::string_view start, std::string_view end = {});

        private:
            /// <summary>
            /// True while the decoration may still be set (before begin()); asserts otherwise.
            /// </summary>
            [[nodiscard]] bool decorating() const noexcept;

            [[nodiscard]] bool submit_action(
              std::string_view key,
              std::string_view icon,
              std::string_view label,
              std::optional<bool> checked,
              rect *anchor = nullptr,
              bool open = false
            );
            [[nodiscard]] bool action_bar(rect &bar) const;
            void draw_footer();
            void draw_window_header();
    };

    /// <summary>
    /// The dock chrome of the ImGui context the workspace draws in (3.16.8): while NewFrame updates the floating dock
    /// nodes (two context hooks), the chrome font is ImGui's default font, the chrome metrics are its style's and the
    /// tab items count as the kit's (the stock-item counter); Ctrl+Tab window switching, whose list shows window names,
    /// is off; paint() draws the decoration; and undock() takes a panel out of its node. Main thread. Cannot be copied
    /// or moved (the hooks hold its address).
    /// </summary>
    class CONJURE_API dock_chrome final {
        private:
            struct hook_bridge;

            /// <summary>
            /// A window undock() took out of its node, and the centred rectangle for its first floating frame.
            /// </summary>
            struct pending_undock {
                u32 window = 0;
                rect place = {};
            };

            std::vector<pending_undock> mUndocks = {};  // carried out at the next NewFrame (the memory is reused)
            ImGuiContext *mContext = nullptr;   // where the hooks are installed
            ImFont *mSavedFont = nullptr;       // ImGui's default font while NewFrame runs with the chrome's
            math::vec2 mSavedFramePadding = math::vec2(0.0f);
            math::vec2 mSavedItemInnerSpacing = math::vec2(0.0f);
            f32 mSavedWindowBorderSize = 0.0f;
            f32 mBarHeight = 0.0f;              // TAB_BAR at the last begin_frame's tokens (0: none yet)
            u32 mPreHook = 0;
            u32 mPostHook = 0;
            u32 mShutdownHook = 0;
            bool mSwapped = false;              // NewFrame runs with the chrome's font and metrics

        public:
            dock_chrome();

            /// <summary>
            /// Takes the hooks off the context they are installed on, when it is still alive.
            /// </summary>
            ~dock_chrome();

            dock_chrome(const dock_chrome &) = delete;
            dock_chrome &operator=(const dock_chrome &) = delete;
            dock_chrome(dock_chrome &&) = delete;
            dock_chrome &operator=(dock_chrome &&) = delete;

        public:
            /// <summary>
            /// Installs the hooks on the current ImGui context (once; a new context moves them there), turns Ctrl+Tab
            /// window switching off on it, and takes the bar height of the current kit context's tokens for the next
            /// NewFrame. Each frame, inside it, before the dockspace.
            /// </summary>
            void begin_frame();

            /// <summary>
            /// Paints the decoration of these panels (those begun this frame with the dock chrome) into their dock
            /// hosts' draw lists and their own: tabs, headers and their actions, the line under each bar, and the
            /// header of a panel loose for its undock frame. Records each tab or header as a CONTAINER keyed by its
            /// registry name, with its title and badge as text. At the end of the workspace draw, with a current kit
            /// context (nothing without one).
            /// </summary>
            void paint(std::span<const panel_chrome *const> panels) const;

            /// <summary>
            /// Takes the panel's window out of its dock node into a floating node of its own (the tab context menu's
            /// Undock). At the next NewFrame the chrome centres and focuses it, keeping its size up to the normal
            /// floating panel size at this scale, with room for the work area margins (first_floating_place).
            /// False, doing nothing, when the window is gone or undocking would not take it out of a node
            /// (alone in a floating node, or loose: panel_chrome::can_undock() says so for the last begin). Inside a
            /// frame, on the context begin_frame() installed the hooks on (elsewhere the window undocks in place).
            /// </summary>
            bool undock(const panel_chrome &chrome);

            /// <summary>
            /// Takes a closed panel's tab out of its dock node's bar at once (ImGui's SetTabItemClosed for a docked
            /// window): the node lets go of the window at its next update, before it lays its bar out, so no frame
            /// shows the tab undecorated (ImGui keeps the tab of a window that stops being begun one more frame, and
            /// the chrome paints only panels begun in the frame). The window keeps its dock id, so the panel opens
            /// again in its place. Call it once the panel is hidden and its window will not begin again before the
            /// next frame (editor_workspace does, for every hidden panel, as each frame ends). False, doing nothing,
            /// when the window is gone, not docked, or its tab is not in its node's bar.
            /// </summary>
            bool close(const panel_chrome &chrome);

            /// <summary>
            /// True while the hooks are installed on the current ImGui context.
            /// </summary>
            [[nodiscard]] bool installed() const noexcept;

            /// <summary>
            /// The bar height NewFrame lays floating nodes out with (TAB_BAR at the last begin_frame's scale).
            /// </summary>
            [[nodiscard]] f32 bar_height() const noexcept {
                return mBarHeight;
            }

        private:
            void release() noexcept;
            void place_undocked();
    };

    /// <summary>
    /// Pushes the dock chrome's font and metrics, and counts the items submitted as the kit's, around the dockspace's
    /// submission (where ImGui lays out and submits the docked nodes' tab bars). Nothing without a current kit context
    /// or the chrome font. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API dockspace_scope final {
        private:
            bool mActive = false;

        public:
            dockspace_scope();
            ~dockspace_scope();

            dockspace_scope(const dockspace_scope &) = delete;
            dockspace_scope &operator=(const dockspace_scope &) = delete;
            dockspace_scope(dockspace_scope &&) = delete;
            dockspace_scope &operator=(dockspace_scope &&) = delete;

        public:
            /// <summary>
            /// True when the chrome's font and metrics are pushed.
            /// </summary>
            [[nodiscard]] bool active() const noexcept {
                return mActive;
            }
    };

    /*-----------------------------------------------------------------------*/
    // Property containers
    //
    // The inspector's body (3.16.5): a property_grid holds property_sections (a component each: a 28 px header with a
    // chevron, an icon, the title and trailing marks, then a body of rows), and a section holds property_rows (a
    // status column, a label and values: [status 11][label 78][values...], 6 px after the status and 14 px after the
    // label) and property_groups (a nested struct or list that collapses its rows). Sections and groups keep their open
    // state per id in the window's state storage, as ImGui's tree nodes do. Each container is a scope that cannot be
    // copied or moved, and a section and a row are the kit's layout_host while they are open: a widget submitted in a
    // section without a rectangle goes on the next line of its body, one submitted in a row into what is left of the
    // row's values.
    //
    //   kit::property_grid grid("inspector", {.reveal = &mReveal, .pinColumn = playing});
    //   if (kit::property_section transform(grid, "transform", {.title = "Transform", .icon = "component.transform"});
    //       transform.open()) {
    //       const kit::property_row row(transform, "position", {.label = "Position", .marks = marks});
    //       changed |= kit::vector_field("value", position, {.marks = row.field_marks()}).committed;
    //   }
    //
    // A row's status column shows its pin while anything in it is pinned, otherwise its play change dot; while the
    // pointer is on a row that can be pinned, the column offers the pin instead, and a click on it pins the row
    // (pin_pressed()). An Alt + left click anywhere on the row does the same, and its values never see the click. A
    // property_reveal sends the inspector to a section or a row (the Persist panel's list, 3.16.11): the grid that
    // meets the target opens its section (and the groups on the way), scrolls it into view and highlights it in the
    // persist tone for a moment.

    /// <summary>
    /// What a pin shows about what the play session keeps of its target (3.13; the inspector's pins): OFF nothing
    /// (the outline pin in faint; pressing pins it), PINNED a pin names exactly this target (the filled pin in persist
    /// on persistSoft; pressing unpins it), COVERED a wider pin keeps it (its component's, its entity's: the outline
    /// pin in persist on persistSoft, never pressed), PARTIAL pins inside keep part of it (the outline pin in persist;
    /// pressing pins the whole).
    /// </summary>
    enum class pin_state : u8 {
        OFF = 0,
        PINNED,
        COVERED,
        PARTIAL
    };

    /// <summary>
    /// "off", "pinned", "covered", "partial"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(pin_state state) noexcept;

    /// <summary>
    /// The marks a property row (or a section's header, or a group's row) shows during play, which replace the field
    /// hooks the stock inspector drew them with: the 6 px change dot in play when play changed the value, the
    /// persisted mark on its values (field_mark_flags::PERSISTED through property_row::field_marks()), and its pin. A
    /// row or group row shows the pin in its status column while 'pin' is not OFF, and while it is 'pinnable' and the
    /// pointer is on it (in place of the dot both times); a click on that pin or an Alt + left click on the row pins
    /// it. A section's header shows its pin at its right edge while 'pinnable' in
    /// a grid where pins exist (property_grid_props::pinColumn).
    /// </summary>
    struct row_marks {
        bool changedByPlay = false;
        bool persisted = false;
        bool pinnable = false;
        pin_state pin = pin_state::OFF;
        bool differs = false;                   // the value is not its default: the label takes the text colour
        bool pinDisabled = false;               // leave the pin visible with its explanation

        [[nodiscard]] bool operator==(const row_marks &) const = default;
    };

    /// <summary>
    /// How long a revealed row stays highlighted at full strength, in seconds of ImGui's clock.
    /// </summary>
    inline constexpr f32 REVEAL_HOLD_SECONDS = 1.0f;

    /// <summary>
    /// How long the highlight then takes to fade out, in seconds.
    /// </summary>
    inline constexpr f32 REVEAL_FADE_SECONDS = 0.6f;

    /// <summary>
    /// How many frames of a grid a reveal request waits for its target before it is dropped (the target's entity may
    /// be selected in the frame the request is made and shown from the next).
    /// </summary>
    inline constexpr u32 REVEAL_PATIENCE = 3;

    /// <summary>
    /// The strength of a reveal's highlight 'elapsed' seconds after it started: 1 for REVEAL_HOLD_SECONDS, then down
    /// to 0 over REVEAL_FADE_SECONDS; 1 before it started (a negative time), 0 for a time that is not a number. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 reveal_strength(f64 elapsed) noexcept;

    /// <summary>
    /// A request to show a section or a row of a property grid, and the highlight that follows (the Persist
    /// panel's "go to the pin", 3.16.11). The owner of the grid keeps one and hands it to the grid every frame
    /// (property_grid_props::reveal). A request names a section's key and, optionally, a row's key: the grid that
    /// meets the section opens it, opens each group on the way (a group whose key the row's key extends, as a path
    /// does: the group "/material" for the row "/material/colour", or "material" for "material.colour" or
    /// "material[0]"; a row whose key the request's extends is met for a part of its value: "/position" for
    /// "/position/0"), scrolls the row (or, without one, the section's header) into view and highlights it in the
    /// persist tone for REVEAL_HOLD_SECONDS, fading over REVEAL_FADE_SECONDS. A custom block of the grid is revealed
    /// by its own key through property_grid::reveal(). A request whose target the grid does not meet in
    /// REVEAL_PATIENCE of its frames is dropped. Main thread.
    /// </summary>
    class CONJURE_API property_reveal final {
        private:
            std::string mSection = {};
            std::string mRow = {};
            f64 mStart = 0.0;               // ImGui's time when the highlight started
            u32 mHighlight = 0;             // the id of what is highlighted (0: nothing)
            u32 mMisses = 0;                // grid frames that did not meet the target
            bool mPending = false;

            friend class property_grid;
            friend class property_section;
            friend class property_group;
            friend class property_row;

        public:
            property_reveal();
            ~property_reveal();

            property_reveal(const property_reveal &) = delete;
            property_reveal &operator=(const property_reveal &) = delete;
            property_reveal(property_reveal &&) = delete;
            property_reveal &operator=(property_reveal &&) = delete;

        public:
            /// <summary>
            /// Asks the grid to show the section of key 'section' and, when 'row' is not empty, its row of that key.
            /// Replaces a request still pending (the texts are copied).
            /// </summary>
            void request(std::string_view section, std::string_view row = {});

            /// <summary>
            /// Drops a pending request and the highlight.
            /// </summary>
            void cancel() noexcept;

            /// <summary>
            /// True while a request waits for its target.
            /// </summary>
            [[nodiscard]] bool pending() const noexcept {
                return mPending;
            }

            /// <summary>
            /// The section key of the pending (or last) request.
            /// </summary>
            [[nodiscard]] std::string_view section() const noexcept {
                return mSection;
            }

            /// <summary>
            /// The row key of the pending (or last) request; empty for a section or a block.
            /// </summary>
            [[nodiscard]] std::string_view row() const noexcept {
                return mRow;
            }

            /// <summary>
            /// The ImGui id of the header, row or block highlighted since the request was met (0: none).
            /// </summary>
            [[nodiscard]] u32 highlighted() const noexcept {
                return mHighlight;
            }

            /// <summary>
            /// The strength of the highlight of 'id' at ImGui's time 'now' (reveal_strength); 0 for any other id.
            /// </summary>
            [[nodiscard]] f32 strength(u32 id, f64 now) const noexcept;

        private:
            [[nodiscard]] bool wants_section(std::string_view key) const noexcept;
            [[nodiscard]] bool wants_row(std::string_view key) const noexcept;
            [[nodiscard]] bool passes_through(std::string_view groupKey) const noexcept;
            void meet(u32 id) noexcept;
    };

    /// <summary>
    /// A property grid's options.
    /// </summary>
    struct property_grid_props {
        property_reveal *reveal = nullptr;  // the request to resolve and the highlight to show (nullptr: none)
        f32 width = 0.0f;                   // the grid's width in pixels; 0 (or not a finite size) takes the width
                                            // left on the line (an inspector's panel; the Widget gallery's sample
                                            // inspector is the mockup's 340 at the kit's scale)
        bool pinColumn = true;              // pins exist (play): section headers show their pins (false while no
                                            // pin can exist: editing); rows reserve no pin slot either way
        f32 labelWidth = 0.0f;              // the rows' label slot in pixels at 100 % (the kit's scale applies);
                                            // 0, under LABEL_WIDTH or not finite keeps LABEL_WIDTH (78): a grid of
                                            // long labels (the Themes panel) widens it to its widest
        bool firstRule = true;              // the first section draws its line2 above its header; false for a grid
                                            // right under a rule already (a tool row's): one rule, not two
        bool resizable = false;             // each open section of rows has its own label width and its own 1 px
                                            // line2 line down its rows' label gap, from just below its header to its
                                            // bottom (never in a header; a full-width note's box covers it), line2
                                            // at rest, under the pointer and while dragged; dragging it from anywhere
                                            // resizes that section's rows, a double click puts it back on the grid's
                                            // width. The window keeps the choice per width key for the session
                                            // (property_section_props::widthKey; 48 px minimum, 3.16.12)
        std::string_view persistScope = {}; // resizable: the width store keeps each choice as "<scope>:<width key>"
                                            // (#352); empty: the session only. Must outlive the grid
        bool page = false;                  // a page of a settings window instead of a panel's grid: sections have no
                                            // band, no chevron and no rule and are always open, the first one's title
                                            // is the page's (PAGE_TITLE) and each later one's a subheading; rows are
                                            // PAGE_ROW tall and PAGE_ROW_GAP apart with no status column, their label
                                            // PAGE_LABEL wide; a group is a strong title with a chevron whose rows
                                            // are not indented. Neither pins nor a dragged label width. The records
                                            // and their keys are the grid's
    };

    /// <summary>
    /// The sizes of a page (property_grid_props::page), in pixels at 100 %: a row's height and the gap under it, the
    /// label column and the gap after it, the line of the page's title, and the gap between the page's blocks (its
    /// title, its rows, a subheading).
    /// </summary>
    inline constexpr f32 PAGE_ROW = 26.0f;
    inline constexpr f32 PAGE_ROW_GAP = 9.0f;
    inline constexpr f32 PAGE_LABEL = 200.0f;
    inline constexpr f32 PAGE_LABEL_GAP = 14.0f;
    inline constexpr f32 PAGE_TITLE_LINE = 20.0f;
    inline constexpr f32 PAGE_BLOCK_GAP = 14.0f;

    /// <summary>
    /// The space where the slots of a property row land: the status column (the row's pin or its change dot), the
    /// label and the values.
    /// </summary>
    struct property_row_slots {
        rect status = {};
        rect label = {};
        rect values = {};

        [[nodiscard]] bool operator==(const property_row_slots &) const = default;
    };

    /// <summary>
    /// The label slot of a property row in pixels at the tokens' scale: 'labelWidth' (pixels at 100 %) times the
    /// scale, rounded to whole pixels, where that is wider than LABEL_WIDTH; LABEL_WIDTH otherwise, and for a width
    /// that is not finite. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 property_label_width(f32 labelWidth, const token_set &tokens) noexcept;

    /// <summary>
    /// The least values slot, at 100 %, that a grid of long labels keeps for its rows (property_label_room): room for a
    /// vector's three fields, each after its 15 px tag (3.16.12). An inspector 340 px wide gives its rows' values 211.
    /// </summary>
    inline constexpr f32 PROPERTY_VALUES_WIDTH = 190.0f;

    /// <summary>
    /// The widest label slot, in pixels at 100 % as property_grid_props::labelWidth takes it, that a grid 'gridWidth'
    /// pixels wide gives its rows while their values keep PROPERTY_VALUES_WIDTH at the tokens' scale: the rows' width
    /// (the grid's less PAD_CONTROL at each side) less the status column, the values and the gaps between them, whole
    /// pixels; never under LABEL_WIDTH, and LABEL_WIDTH for a width that is not finite. A grid of long labels takes
    /// the smaller of its widest label and this, so its values never shrink for them. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 property_label_room(f32 gridWidth, const token_set &tokens) noexcept;

    /// <summary>
    /// The slots of a property row at 'row' (the body's width, 3.16.3): [status ICON_STATUS][label][values, the rest],
    /// the label GAP_ROW after the status column and property_label_width(labelWidth) wide (LABEL_WIDTH by default).
    /// From the label to the values are half of GAP_ROW, the section's divider line and PAD_CONTROL, the values' room
    /// at the row's end too: 3 | line | 10 at 100 %, whether the grid draws a line or not. The status column is on
    /// every row, in edit and in play, so a label starts at the same x whatever the column shows; no row keeps a pin
    /// slot at its end. Every slot is the row's height (a dot or pin is centred in the status column by the row).
    /// At 320 px (a 340 px inspector less its padding) the slots are 11 | 78 | 211 at x 10, 27 and 119. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API property_row_slots arrange_property_row(
      const rect &row,
      const token_set &tokens,
      f32 labelWidth = 0.0f
    ) noexcept;

    /// <summary>
    /// The inspector's body for one frame: the sections and blocks submitted inside stack below the layout cursor
    /// across the width left on the line, or props.width (no spacing of ImGui's own between them: ItemSpacing is 0
    /// inside). It scopes the ids of what is inside under its key and resolves its reveal request: a request whose
    /// target was not met counts a miss when the grid closes. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API property_grid final {
        private:
            kit_context *mKit = nullptr;
            property_reveal *mReveal = nullptr;
            f32 mLeft = 0.0f;
            f32 mWidth = 0.0f;
            f32 mLabelWidth = 0.0f;         // a section's label width until it is dragged, in screen pixels
            f32 mLeastLabel = 0.0f;         // a dragged label width's bounds, in screen pixels (resizable)
            f32 mMostLabel = 0.0f;
            f32 mTop = 0.0f;                // the layout cursor at the grid's top
            u32 mClickedKey = 0;
            u32 mHoldKey = 0;
            bool mResizable = false;
            bool mPinColumn = true;
            bool mMet = false;              // the reveal's target was met this frame
            bool mRuleNext = true;          // the next section draws its line above (property_grid_props::firstRule)
            bool mPage = false;             // a settings window's page (property_grid_props::page)
            bool mTitled = false;           // the page's title was drawn: the next section is a subheading
            std::string_view mPersistScope = {};

            friend class property_section;
            friend class property_group;
            friend class property_row;

        public:
            /// <summary>
            /// Opens a grid at the layout cursor; 'key' scopes the ids inside.
            /// </summary>
            explicit property_grid(std::string_view key, const property_grid_props &props = {});

            /// <summary>
            /// Closes the grid: a pending request not met counts a miss (dropped at REVEAL_PATIENCE).
            /// </summary>
            ~property_grid();

            property_grid(const property_grid &) = delete;
            property_grid &operator=(const property_grid &) = delete;
            property_grid(property_grid &&) = delete;
            property_grid &operator=(property_grid &&) = delete;

        public:
            /// <summary>
            /// The grid's left edge, in screen pixels.
            /// </summary>
            [[nodiscard]] f32 left() const noexcept {
                return mLeft;
            }

            /// <summary>
            /// The grid's width, in pixels.
            /// </summary>
            [[nodiscard]] f32 width() const noexcept {
                return mWidth;
            }

            /// <summary>
            /// True while pins exist (play, property_grid_props::pinColumn): section headers show their pins.
            /// </summary>
            [[nodiscard]] bool pin_column() const noexcept {
                return mPinColumn;
            }

            /// <summary>
            /// The rows' label slot in pixels at the kit's scale of a section not dragged (a section's own is its
            /// label_width()). A label wider than this is cut at a character (property_row).
            /// </summary>
            [[nodiscard]] f32 label_width() const noexcept;

            /// <summary>
            /// A custom block of the grid (the inspector's entity block) at 'bounds', revealed by its key: when the
            /// pending request names 'key' as its section with no row, the block is scrolled into view and its
            /// highlight starts. Paints the block's highlight while it lasts, behind what is drawn after this call
            /// (call it before the block's contents). True while a highlight is painted.
            /// </summary>
            bool reveal(std::string_view key, const rect &bounds);

            /// <summary>
            /// True when the section 'key' of this grid opens in this frame: its open state as kept ('defaultOpen'
            /// until it is first toggled) or a pending reveal of it. Read before the section, to skip the work of a
            /// closed one (the inspector reads a component's value only for an open section).
            /// </summary>
            [[nodiscard]] bool section_open(std::string_view key, bool defaultOpen = true) const;

        private:
            void scroll_to(const rect &bounds) const;
            void paint_highlight(const rect &bounds, u32 id) const;

            /// <summary>
            /// After a click folded a section near the end of a scrolled window, room below the grid that keeps the
            /// window from scrolling while the click may still become a double click.
            /// </summary>
            void hold_height();

            /// <summary>
            /// Notes a click on the header 'section', which the click 'folded' or opened; true when it is the second of
            /// a double click whose first was on the same header.
            /// </summary>
            [[nodiscard]] bool note_header_click(u32 section, bool folded);

            /// <summary>
            /// True while the reveal's highlight of 'id' shows (its band lies under what the header or row draws).
            /// </summary>
            [[nodiscard]] bool lit(u32 id) const;
    };

    /// <summary>
    /// The longest change-dot tooltip an open section keeps for its late dot, in bytes (a longer one is cut at a
    /// character boundary).
    /// </summary>
    inline constexpr usize MAX_CHANGE_LABEL = 127;

    /// <summary>
    /// The most pieces a section's divider line keeps between the notes that cover it; past them, the rest of the
    /// section draws no line.
    /// </summary>
    inline constexpr usize MAX_DIVIDER_PIECES = 16;

    /// <summary>
    /// A property section's icon, optional checkbox, and title. Off mutes the icon and title only. From the right:
    /// the pin (marks.pinnable, in a grid where pins exist), the change dot (marks.changedByPlay), and a MONO
    /// tag in accent ("Game"), each only when given. The header repeats what its rows
    /// show only while they are hidden (3.16.12): the change dot shows on a collapsed section, and on an open one only
    /// when none of its rows or groups drew a change dot of their own (a section of no rows, a change of a value no row
    /// shows), drawn as the section ends; its place is kept either way (a row's dot counts only where the row drew it,
    /// not where its pin took the status column). A PARTIAL pin is drawn plain, as OFF, on an open section (its press
    /// still pins the whole), where the rows' own pins show. The pin sits at the header's right edge; rows reserve no
    /// pin slot of their own. The trailing parts are keyed under a scope of their own, so no row of the section shares
    /// their ids whatever its key.
    /// </summary>
    struct property_section_props {
        std::string_view title = {};
        std::string_view icon = {};             // ICON (14) before the title in strong (an icon's own tokens kept)
        std::string_view tag = {};
        std::optional<bool> checked = std::nullopt;
        std::string_view checkLabel = {};       // the checkbox's accessible name
        std::string_view checkHint = {};        // tooltip, or checkLabel when empty
        row_marks marks = {};                   // the change dot and the pin; 'persisted' is unused
        std::string_view pinLabel = {};         // the pin's accessible name and tooltip
        std::string_view changeLabel = {};      // the change dot's tooltip
        bool defaultOpen = true;                // the open state of a section never toggled
        std::string_view widthKey = {};         // in a resizable grid, what keeps the section's label width (empty:
                                                // its key): sections of one width key share one width, so an
                                                // Inspector's component keeps its width by its type and a script by
                                                // its class whichever entity shows it
        std::string_view hint = {};             // the header's tooltip, including over the tag
        bool keepTitle = false;                 // cut the tag first so the title can use at least half of their space
        bool problem = false;                   // tint the header and put an error sign beside the title
        bool partlyChecked = false;             // show a tick for a partially enabled group
        std::optional<u64> checkScope = {};     // end a press when its targets change, keeping the section open state
        f32 initialLabelWidth = 0.0f;           // resizable grid only, at 100 % scale. Zero uses the grid's label slot.
                                                // A width chosen by the user always takes precedence.
        bool checkDisabled = false;             // lock the switch without locking the fold
    };

    /// <summary>
    /// One section of a grid (a component): a 1 px line2 line above, the header (HEADER 28, head, PAD_CONTROL in, gap
    /// GAP_HEADER: the chevron (ICON_TINY, chevron.down, a quarter turn while collapsed) at 10, the icon at 28, the
    /// switch if given, then the HEADING title, and marks at the trailing edge), then, while open, the body: padding 8
    /// at the top, PAD_CONTROL at the sides, 10 at the bottom, and its lines (rows, groups, notes, placed widgets)
    /// GAP_SECTION_ROW apart. In a resizable grid an open section of rows or groups draws its divider: one 1 px line2
    /// line down its label gap from just below the header to its bottom, in pieces around the full-width notes and
    /// placed widgets across it, which a drag moves for this section's rows alone (property_grid_props::resizable). A
    /// click, Enter or Space on the header (anywhere on it, the gap's x too) toggles it, Left closes it and Right opens
    /// it while the keyboard is on it; its open state is kept per id in the window's state storage. The right button
    /// released over the header asks for its context menu (menu_requested()). Recorded as a SECTION (the header,
    /// interactive) keyed by 'key', its title as text. While it is open it is the kit's layout host. Cannot be copied
    /// or moved.
    /// </summary>
    class CONJURE_API property_section final : public layout_host {
        private:
            property_grid *mGrid = nullptr;
            kit_context *mKit = nullptr;
            layout_host *mPreviousHost = nullptr;
            layout_state mTop = {};             // the layout cursor at the section's top
            rect mHeader = {};
            f32 mBodyLeft = 0.0f;               // the body's lines, inside its padding
            f32 mBodyRight = 0.0f;
            f32 mCursor = 0.0f;                 // where the next line starts
            f32 mBottom = 0.0f;                 // where the section ends (its last line, then the bottom padding)
            math::vec2 mMenuAt = math::vec2(0.0f);
            u32 mId = 0;
            u32 mLines = 0;
            u32 mDepth = 0;                     // groups open around the next line
            bool mOpen = false;
            bool mPinPressed = false;
            bool mCheckPressed = false;
            bool mMenuRequested = false;
            bool mOpenRequested = false;
            bool mRowOpen = false;
            bool mRevealHere = false;           // the grid's pending reveal names this section
            bool mEndsInHeading = false;        // the last line is a subheading, which leaves a block's gap under it
            // An open section's change dot waits for its rows (drawn at the end when none drew one): its place, its
            // tooltip (cut at MAX_CHANGE_LABEL bytes, so the section keeps it whatever the caller's text lives in) and
            // the dots its rows and groups drew.
            bool mLateDot = false;
            rect mChange = {};
            std::array<char, MAX_CHANGE_LABEL> mChangeLabel = {};
            usize mChangeLabelLength = 0;
            u32 mChangeDots = 0;
            // The divider (a resizable grid's open section): the label width, the window's storage key that keeps it
            // (0: not resizable), the line's left edge and its pieces' tops and bottoms this frame, from the piece's
            // top while one is open; a piece with no row or group in it is dropped.
            f32 mLabelWidth = 0.0f;
            u32 mWidthKey = 0;
            f32 mDividerX = 0.0f;
            std::array<f32, MAX_DIVIDER_PIECES> mPieceTops = {};
            std::array<f32, MAX_DIVIDER_PIECES> mPieceBottoms = {};
            usize mPieceCount = 0;
            f32 mPieceTop = 0.0f;
            bool mPieceHasRow = false;
            bool mPiecesFull = false;

            friend class property_group;
            friend class property_row;

        public:
            /// <summary>
            /// Submits the line above and the header at the layout cursor and, when the section is open, makes it the
            /// layout host. A pending reveal of this section opens it.
            /// </summary>
            property_section(property_grid &grid, std::string_view key, const property_section_props &props);

            /// <summary>
            /// Ends the body (its bottom padding) and puts the layout cursor below the section.
            /// </summary>
            ~property_section() override;

        public:
            /// <summary>
            /// True while the section is open: submit its rows then (a row of a closed section asserts).
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            /// <summary>
            /// True in the frame the header's pin was pressed (never while covered).
            /// </summary>
            [[nodiscard]] bool pin_pressed() const noexcept {
                return mPinPressed;
            }

            /// <summary>
            /// True in the frame the header's checkbox was pressed (the caller turns 'checked' over).
            /// </summary>
            [[nodiscard]] bool check_pressed() const noexcept {
                return mCheckPressed;
            }

            /// <summary>
            /// True in the frame the right button was released over the header after going down there, with no item
            /// active: open the section's context menu (Remove, Copy as JSON) at menu_at().
            /// </summary>
            [[nodiscard]] bool menu_requested() const noexcept {
                return mMenuRequested;
            }

            /// <summary>
            /// True in the frame a double click on the header ended, both clicks on this header outside its trailing
            /// parts: open what the section stands for (a script's file). Each click folds or unfolds the section as
            /// one alone does, so it ends as it was.
            /// </summary>
            [[nodiscard]] bool open_requested() const noexcept {
                return mOpenRequested;
            }

            /// <summary>
            /// Where the right button was released for the context menu, in screen pixels.
            /// </summary>
            [[nodiscard]] const math::vec2 &menu_at() const noexcept {
                return mMenuAt;
            }

            /// <summary>
            /// The header's rectangle (without the line above).
            /// </summary>
            [[nodiscard]] const rect &header() const noexcept {
                return mHeader;
            }

            /// <summary>
            /// The header's ImGui id (its key in the grid's id scope).
            /// </summary>
            [[nodiscard]] u32 id() const noexcept {
                return mId;
            }

            /// <summary>
            /// How many groups are open around the next line.
            /// </summary>
            [[nodiscard]] u32 depth() const noexcept {
                return mDepth;
            }

            /// <summary>
            /// The rows' label slot in pixels at the kit's scale: in a resizable grid this section's own (its width
            /// key's) as dragged, initialLabelWidth or the grid's label_width() until then. A label wider than this
            /// is cut at a character (property_row).
            /// </summary>
            [[nodiscard]] f32 label_width() const noexcept {
                return mLabelWidth;
            }

            /// <summary>
            /// How wide a row's values are (property_row::values()), in pixels, for a caller that has to know it
            /// before the row: what wraps to it sets the row's height (property_row_props::height).
            /// </summary>
            [[nodiscard]] f32 values_width() const noexcept;

            /// <summary>True if a pending reveal in this section targets the row or one of its values.</summary>
            [[nodiscard]] bool revealing(std::string_view key) const noexcept;

            /// <summary>
            /// The next line of the body for a widget of 'size': at the body's left (past the indent of the groups
            /// around it), 'size.x' wide (0 or more than the body: the body's width), 'size.y' tall; the body advances
            /// past it and GAP_SECTION_ROW. A line across the divider's x covers the divider: its line stops at the
            /// line's top and goes on below it, so it never crosses what is drawn there.
            /// </summary>
            [[nodiscard]] rect place(const math::vec2 &size) override;

            /// <summary>
            /// An inline note on a line of its own: CAPTION in 'colour' (faint: "(no editable data)"; error: a read
            /// that failed), ellipsised at the body's width. Placed as place() places it, so its box covers the
            /// divider.
            /// </summary>
            void note(std::string_view text, colour_token colour = colour_token::FAINT);

            /// <summary>
            /// A heading inside the body: a 1 px line across it, then 'text' in HEADING strong ("Advanced"). Under it
            /// the rows go on as before.
            /// </summary>
            void subheading(std::string_view text);

        private:
            void open_page(std::string_view key, const property_section_props &props);
            [[nodiscard]] rect heading_line(std::string_view text, f32 top);
            [[nodiscard]] f32 row_height() const noexcept;
            [[nodiscard]] f32 row_gap() const noexcept;
            [[nodiscard]] property_row_slots slots_of(const rect &row) const noexcept;
            [[nodiscard]] f32 indent() const noexcept;
            [[nodiscard]] rect take_line(f32 height);
            void resolve_width(u32 widthScope, std::string_view widthName);
            void divider_strip(std::string_view widthName);
            void note_row() noexcept;
            void cover(const rect &area) noexcept;
            void end_piece(f32 bottom) noexcept;
            void paint_divider();
    };

    /// <summary>
    /// A movable list row. Its owner sets moving on the row being carried and reads a grip press or removal.
    /// </summary>
    struct property_list_item {
        std::string_view owner = {};
        bool moving = false;
        bool takeFocus = false;
        u32 grip = 0;
        bool remove = false;
    };

    /// <summary>
    /// A property row's label, marks and shape.
    /// </summary>
    struct property_row_props {
        std::string_view label = {};
        std::string_view hint = {};             // the row's tooltip (what the property does), shown over its label
                                                // and its values; empty: none
        std::string_view valuesHint = {};       // shown over the values instead of 'hint' (what is wrong with the
                                                // value); empty: 'hint' there too
        row_marks marks = {};                   // the status column's pin or change dot, the persisted mark
        std::string_view pinLabel = {};         // the status pin's accessible name and tooltip
        std::string_view changeLabel = {};      // the change dot's tooltip
        u32 lines = 1;                          // value lines (a matrix's four), ROW each, GAP_SECTION_ROW apart
        f32 height = 0.0f;                      // the values' height in pixels where it is no number of lines (a row of
                                                // cards), instead of 'lines'; the label is then beside its middle
        bool readOnly = false;                  // the values take READ_ONLY (field_marks())
        property_list_item *item = nullptr;     // list controls at either end, outside the value
        bool mixed = false;                     // the values take MIXED (field_marks())
        bool valueClicks = false;               // Shift + right click asks to copy the value (copy_requested())
                                                // instead of the menu, Shift + left click to paste over it
                                                // (paste_requested()); off, both stay the values' own
        std::string_view pasteScope = {};       // the owner the press and release must share
    };

    /// <summary>
    /// One property of a section: its slots (arrange_property_row) on the body's next line, ROW tall per value line:
    /// the status column, the label in BODY muted (indented under the groups around it, always one line), and the
    /// values (the caller's widgets: given values() or line(), or placed by the row, which is the layout host while it
    /// lives, left to right in what is left of the values, a widget of width 0 taking the rest). The status column
    /// shows, by the first line: while marks.pin is not OFF, the pin (ICON_STATUS in persist: the filled persist.pin
    /// PINNED or COVERED, the outline persist.pin.outline PARTIAL; recorded as a PIN_TOGGLE keyed "pin", named and
    /// tipped by pinLabel), which a click
    /// or the keyboard presses (pin_pressed()) unless COVERED, where it is passive, and the label then takes persist;
    /// while it is OFF, marks.pinnable is set and the pointer is on the row, the outline pin in faint, muted under the
    /// pointer, for a click that pins the row (its tooltip pinLabel, with changeLabel under it on a changed row; not
    /// while something else is held or dragged, under a popup or disabled, and never a stop of the keyboard's);
    /// otherwise the play change dot (DOT, centred) when marks.changedByPlay; otherwise nothing. The label starts at
    /// the same x whatever the column shows, and keeps its ink while the pin is only offered.
    ///
    /// A label its slot cuts (cuts_text) ends in an ellipsis after the last full character that fits,
    /// and shows whole while the pointer rests on the slot: in place, on the same line from the same x, over the
    /// values, on a popup's surface with its edge and shadow, past the panel's edge where it needs to but never past
    /// the display's. It shows at once and is gone once the pointer leaves the slot, never takes the pointer, and does
    /// not show while a mouse button is down, a popup is open, something is dragged or it would cover the field being
    /// typed in. Where the slot is too narrow for even the ellipsis, the row's whole label column is where the pointer
    /// rests. The row's tooltip keeps clear of it.
    ///
    /// Alt + left click on a row whose marks.pinnable is set (play) pins it: the row claims the left button in its
    /// constructor, before its values are submitted (ImGui's key ownership, held until the button is released), so its
    /// values start no edit, drag or popup and do not act on the release; pin_pressed() reports it and alt_pin_at()
    /// gives the click's point. The click lands anywhere on the row as it was the frame before (every value line;
    /// the first line in a row's first frame). The Alt press and release around it do not move the keyboard to a menu
    /// bar. Without marks.pinnable an Alt + left click is an ordinary click.
    ///
    /// A right click on the row right of its status column asks for the row's own menu (menu_requested()), unless the
    /// value under the pointer opened one (a colour swatch's Copy and Paste).
    ///
    /// The ids of what is submitted inside are scoped under the row's key, so a row's own value may be keyed "value".
    /// A pending reveal of this row, or of a part of its value (a key that extends the row's as a path does:
    /// "/position/0" of the row "/position"; a row draws its value whole), scrolls it into view and starts its
    /// highlight: a persistSoft band behind the row, fading, on which the label takes text (a pinned row's label keeps
    /// persist where persist reads on persistSoft at MIN_TEXT_CONTRAST, text otherwise), so it reads there. Recorded as
    /// a PROPERTY_ROW (passive, hoverable for its tooltip) keyed by 'key', its label as text in the ink it was drawn
    /// in. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API property_row final : public layout_host {
        private:
            property_section *mSection = nullptr;
            layout_host *mPreviousHost = nullptr;
            property_row_slots mSlots = {};
            rect mBounds = {};
            f32 mCursor = 0.0f;                 // where the next placed value starts
            f32 mLineHeight = 0.0f;
            u32 mPlaced = 0;
            field_mark_flags mFieldMarks = field_mark_flags::NONE;
            std::optional<math::vec2> mAltPinAt = std::nullopt;
            bool mPinPressed = false;
            bool mValueClicks = false;
            bool mPasteRequested = false;

        public:
            /// <summary>
            /// Submits the row on the section's next line (the section must be open; a row inside another asserts) and
            /// makes it the layout host.
            /// </summary>
            property_row(property_section &section, std::string_view key, const property_row_props &props);

            /// <summary>
            /// Gives the layout host back to the section.
            /// </summary>
            ~property_row() override;

        public:
            /// <summary>
            /// The whole row (every value line).
            /// </summary>
            [[nodiscard]] const rect &bounds() const noexcept {
                return mBounds;
            }

            /// <summary>
            /// The row's slots.
            /// </summary>
            [[nodiscard]] const property_row_slots &slots() const noexcept {
                return mSlots;
            }

            /// <summary>
            /// The values' slot across every line.
            /// </summary>
            [[nodiscard]] const rect &values() const noexcept {
                return mSlots.values;
            }

            /// <summary>
            /// The values' slot of value line 'index' (ROW tall); the last line for an index past the end.
            /// </summary>
            [[nodiscard]] rect line(u32 index) const noexcept;

            /// <summary>
            /// The marks the row's fields take: PERSISTED when marks.persisted, READ_ONLY for a read-only row, MIXED
            /// for a mixed one. Pass them in the fields' props (or with others: marks | INVALID).
            /// </summary>
            [[nodiscard]] field_mark_flags field_marks() const noexcept {
                return mFieldMarks;
            }

            /// <summary>
            /// True in the frame the row's status pin was pressed (never while covered) or the row was Alt + clicked
            /// while pinnable.
            /// </summary>
            [[nodiscard]] bool pin_pressed() const noexcept {
                return mPinPressed;
            }

            /// <summary>
            /// Where the Alt + left click that pinned the row landed this frame, in screen pixels (a vector's
            /// component is found from it); nullopt in every other frame, and for a press of the status pin.
            /// </summary>
            [[nodiscard]] std::optional<math::vec2> alt_pin_at() const noexcept {
                return mAltPinAt;
            }

            /// <summary>
            /// True in the frame the right button is released over the row (its label and its values, the indent of a
            /// row in a group too, but not the status column) after it went down there too, with no item active but a
            /// text being typed and nothing opened over the row by a value of it: open the row's context menu
            /// (open_popup() and a context_menu of the same key whose target is NONE), which ends the typing as a
            /// click elsewhere does. Ask after the row's values are submitted, so a value with a menu of its own keeps
            /// the click. With property_row_props::valueClicks a click with Shift held is copy_requested() instead.
            /// </summary>
            [[nodiscard]] bool menu_requested() const;

            /// <summary>
            /// True in the frame a right click with Shift held asks to copy the row's value (valueClicks): where
            /// menu_requested() would report it without Shift, but not in the field being typed in, which keeps the
            /// menu. Ask after the row's values are submitted.
            /// </summary>
            [[nodiscard]] bool copy_requested() const;

            /// <summary>
            /// True in the frame the left button is released over the row, right of its status column, after it went
            /// down there with Shift alone held and did not move past the drag threshold (valueClicks): paste over the
            /// row's value. No value acts on such a click, but a drag from a number field scrubs it as ever. Never for
            /// a press in the field being typed in, nor in a disabled scope.
            /// </summary>
            [[nodiscard]] bool paste_requested() const noexcept {
                return mPasteRequested;
            }

            /// <summary>
            /// The next value's rectangle on the first value line: after GAP_ROW (from the second value on), 'size.x'
            /// wide (0: the rest of the line), 'size.y' tall centred on the line.
            /// </summary>
            [[nodiscard]] rect place(const math::vec2 &size) override;

            /// <summary>
            /// An inline note after the values placed so far ("changed by play"): CAPTION in 'colour', in the rest of
            /// the first value line, ellipsised.
            /// </summary>
            void note(std::string_view text, colour_token colour = colour_token::FAINT);

        private:
            /// <summary>
            /// The right click menu_requested() and copy_requested() share.
            /// </summary>
            [[nodiscard]] bool right_clicked() const;
    };

    /// <summary>
    /// A group's label, marks and summary.
    /// </summary>
    struct property_group_props {
        std::string_view label = {};
        std::string_view detail = {};           // a summary in the values, BODY muted ("3 items"); empty: none
        std::string_view hint = {};             // the row's tooltip; empty: none
        row_marks marks = {};                   // the status column's pin or change dot of the whole
        std::string_view pinLabel = {};         // the status pin's accessible name and tooltip
        std::string_view changeLabel = {};      // the change dot's tooltip
        bool defaultOpen = false;
        bool valueClicks = false;               // as a property_row's, for the whole group
        std::string_view pasteScope = {};       // as a property_row's
        bool canAdd = false;                    // reserve an Add button in the values
        std::string_view addLabel = {};         // a named action in place of the standard Add button
        bool emptyList = false;                 // no rows to fold yet
        std::string_view actionScope = {};      // a press on Add must end on the same owner
        bool category = false;                  // a heading whose change dot moves to the rows while open
        bool revealChild = false;               // an enclosed row needs revealing but does not share the group's path
    };

    /// <summary>The half-open range of rows to submit for a property list.</summary>
    struct property_list_range {
        usize first = 0;
        usize end = 0;
        std::optional<usize> editing = {};   // one additional row outside the range, until its text is collected
    };

    /// <summary>
    /// A nested struct, list or JSON object of a section: a row whose label slot holds a chevron (ICON_TINY, a quarter
    /// turn while collapsed) and the label after GAP_ICON_TEXT (cut and shown whole as a property_row's), and while
    /// open, the rows submitted after it (until it closes) one depth further in, their labels indented by the chevron
    /// and its gap so they line up with the group's label. Its status column shows the pin or the change dot as a
    /// property_row's does (the label in persist while it is pinned), and offers its pin under the pointer as a row
    /// does; a click on the pin never toggles the group. An Alt + left click on it while
    /// marks.pinnable pins the whole (pin_pressed(), alt_pin_at()) without toggling it, as on a row. A right click on
    /// it, right of that column, asks for its menu (menu_requested()). A click, Enter or Space toggles it, Left closes
    /// and Right opens it; its open state is kept per id. A pending reveal of a row inside opens it. Its key scopes the
    /// ids of what is inside. Recorded as a PROPERTY_GROUP (interactive) keyed by 'key', its label as text. Cannot be
    /// copied or moved.
    /// </summary>
    class CONJURE_API property_group final {
        private:
            property_section *mSection = nullptr;
            rect mHeader = {};
            std::optional<math::vec2> mAltPinAt = std::nullopt;
            bool mOpen = false;
            bool mIndents = false;              // its rows are one depth in (open, and not on a page)
            bool mAdded = false;
            rect mAddArea = {};
            f32 mListTop = 0.0f;
            f32 mStride = 0.0f;
            usize mCount = 0;
            bool mPinPressed = false;
            bool mMenuRequested = false;
            bool mCopyRequested = false;
            bool mPasteRequested = false;

        public:
            /// <summary>
            /// Submits the group's row on the section's next line (the section must be open).
            /// </summary>
            property_group(property_section &section, std::string_view key, const property_group_props &props);

            /// <summary>
            /// Ends the group: what follows is one depth out again.
            /// </summary>
            ~property_group();

            property_group(const property_group &) = delete;
            property_group &operator=(const property_group &) = delete;
            property_group(property_group &&) = delete;
            property_group &operator=(property_group &&) = delete;

        public:
            /// <summary>Whether the user pressed Add.</summary>
            [[nodiscard]] bool added() const noexcept {
                return mAdded;
            }

            /// <summary>True while the pointer is over the visible part of Add during a drop.</summary>
            [[nodiscard]] bool over_add() const;

            /// <summary>
            /// For an accepted drag over Add, show its outline while held and take the drop on release.
            /// Call after over_add() and the caller's type and availability checks.
            /// </summary>
            [[nodiscard]] bool take_add_drop() const;

            /// <summary>
            /// Reserve the space for the whole list and return the visible and editing rows. Each item takes 'lines'
            /// value lines. A new last item or a pending reveal scrolls into view before its editor takes focus.
            /// </summary>
            [[nodiscard]] property_list_range list_rows(std::string_view key, usize count, u32 lines, bool focusLast);

            /// <summary>Position a list row in its own slot, even when it is outside the visible range.</summary>
            void place_list_row(usize index);

            /// <summary>Keep this row submitted while editing and through collection of its final text.</summary>
            void keep_list_edit(usize index);

            /// <summary>
            /// Carry the grabbed row, scrolling at the edges. On release return the insertion boundary in the
            /// original list, from zero through count. Clear 'grip' when cancelled or released.
            /// </summary>
            [[nodiscard]] std::optional<usize> carry(
              u32 &grip,
              std::string_view title,
              std::string_view icon
            ) const;

            /// <summary>
            /// The group's heading, including when collapsed, for drops that add an element.
            /// </summary>
            [[nodiscard]] const rect &header() const noexcept {
                return mHeader;
            }

            /// <summary>
            /// True while the group is open: submit its rows then.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            /// <summary>
            /// True in the frame the group's status pin was pressed (never while covered) or the group's row was
            /// Alt + clicked while pinnable.
            /// </summary>
            [[nodiscard]] bool pin_pressed() const noexcept {
                return mPinPressed;
            }

            /// <summary>
            /// Where the Alt + left click that pinned the group landed this frame, in screen pixels; nullopt in every
            /// other frame, and for a press of the status pin.
            /// </summary>
            [[nodiscard]] std::optional<math::vec2> alt_pin_at() const noexcept {
                return mAltPinAt;
            }

            /// <summary>
            /// True in the frame the right button is released over the group's row, right of its status column, after
            /// it went down there too, with no item active but a text being typed: open the group's context menu, as a
            /// property_row's. Never of a disabled group.
            /// </summary>
            [[nodiscard]] bool menu_requested() const noexcept {
                return mMenuRequested;
            }

            /// <summary>
            /// property_row::copy_requested() for the whole group.
            /// </summary>
            [[nodiscard]] bool copy_requested() const noexcept {
                return mCopyRequested;
            }

            /// <summary>
            /// property_row::paste_requested() for the whole group; the click does not open or close it.
            /// </summary>
            [[nodiscard]] bool paste_requested() const noexcept {
                return mPasteRequested;
            }
    };

    /*-----------------------------------------------------------------------*/
    // Overlays
    //
    // What the Scene view draws over its picture (3.16.3 Scene overlays): overlay cards (the stats chip at the top
    // left, the cursor chip at the bottom left), anchored to a corner of the picture; and banners in the flow of a
    // panel (the inspector's prefab banner). Cards and banners are declarative, as the status strip: their spans are
    // collected, then measured, arranged by the pure arrange_overlay() and painted when the scope closes (after what
    // the caller drew over the picture in between), one LABEL per span.

    /// <summary>
    /// The corner of a rectangle an overlay is anchored to.
    /// </summary>
    enum class overlay_corner : u8 {
        TOP_LEFT = 0,
        TOP_RIGHT,
        BOTTOM_LEFT,
        BOTTOM_RIGHT
    };

    /// <summary>
    /// "top_left", "top_right", "bottom_left", "bottom_right"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(overlay_corner corner) noexcept;

    /// <summary>
    /// Where an overlay goes: 'offset' (pixels at 100 %, scaled and rounded as the metrics are) in from 'corner' of
    /// 'area' on both axes (the mockup's stats chip 12, 12 from the top left; its cursor chip 12 across, 10 up from
    /// the bottom left).
    /// </summary>
    struct overlay_anchor {
        rect area = {};
        overlay_corner corner = overlay_corner::TOP_LEFT;
        math::vec2 offset = math::vec2(12.0f, 12.0f);
    };

    /// <summary>
    /// The rectangle of 'size' at an anchor, its corner on whole pixels. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API rect place_overlay(
      const overlay_anchor &anchor,
      const math::vec2 &size,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// One span of an overlay card or a banner: an optional leading icon (ICON_STATUS in the span's colour,
    /// GAP_ICON_TEXT before the text) and the text in a role and colour. In a card, 'lineBreak' starts a new line with
    /// the span; 'trailing' spans go right-aligned after a flexible space, in their order.
    /// </summary>
    struct overlay_span {
        std::string_view text = {};
        std::string_view icon = {};
        type_role role = type_role::MONO_SMALL;
        colour_token colour = colour_token::BODY_TEXT;
        bool lineBreak = false;
        bool trailing = false;
    };

    /// <summary>
    /// The most spans one card or banner holds.
    /// </summary>
    inline constexpr usize MAX_OVERLAY_SPANS = 16;

    /// <summary>
    /// The gap between a card's lines, in pixels at 100 % (the stats chip's gap 3).
    /// </summary>
    inline constexpr f32 OVERLAY_LINE_GAP = 3.0f;

    /// <summary>
    /// Where an overlay's spans landed, relative to its top-left corner: one rectangle per span in order, and the
    /// overlay's size with its padding.
    /// </summary>
    struct overlay_arrangement {
        std::array<rect, MAX_OVERLAY_SPANS> spans = {};
        usize count = 0;
        math::vec2 size = math::vec2(0.0f, 0.0f);
    };

    /// <summary>
    /// Arranges spans (at most MAX_OVERLAY_SPANS) from the origin: 'padding' (x, y, at the tokens' scale already)
    /// inside, a line's spans GAP_ROW apart (an icon and its text counted as one span), lines 'lineGap' apart, each
    /// line as tall as its tallest role and its spans centred on it. 'width' 0 sizes the overlay to its widest line;
    /// a larger one keeps that width, each line's trailing spans then right-aligned before the padding (a banner
    /// across a panel). The size is rounded up to whole pixels. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API overlay_arrangement arrange_overlay(
      std::span<const overlay_span> spans,
      const math::vec2 &padding,
      f32 lineGap,
      f32 width,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// How an overlay card is drawn on the picture's overlay fill: CHIP padding 4 8 and RADIUS_CONTROL (the cursor
    /// chip), CARD padding 8 10, RADIUS_GROUP and OVERLAY_LINE_GAP between lines (the stats chip).
    /// </summary>
    enum class overlay_look : u8 {
        CHIP = 0,
        CARD
    };

    /// <summary>
    /// The longest key an overlay card or a banner takes, in bytes: the key is copied, so it need not outlive the scope
    /// (a key made with std::format for the view it is drawn in).
    /// </summary>
    inline constexpr usize MAX_OVERLAY_KEY = 63;

    /// <summary>
    /// An overlay card's anchor and look.
    /// </summary>
    struct overlay_card_props {
        overlay_anchor anchor = {};
        overlay_look look = overlay_look::CARD;
    };

    /// <summary>
    /// A card over a picture (widget_kind::OVERLAY, passive, keyed 'key'): the overlay fill inside a 1 px LINE edge at
    /// its anchor with its spans (the edge keeps it apart from an empty picture: High contrast's overlay is black on a
    /// black backdrop). The key is copied (at most MAX_OVERLAY_KEY bytes); the span texts must outlive the card. Main
    /// thread, inside an ImGui frame and window, with a current kit context. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API overlay_card final {
        private:
            std::array<overlay_span, MAX_OVERLAY_SPANS> mSpans = {};
            std::array<char, MAX_OVERLAY_KEY> mKey = {};
            overlay_card_props mProps = {};
            usize mKeyLength = 0;
            usize mCount = 0;

        public:
            /// <summary>
            /// Starts a card keyed 'key' (copied; a longer one asserts and is cut at MAX_OVERLAY_KEY bytes).
            /// </summary>
            overlay_card(std::string_view key, const overlay_card_props &props);

            /// <summary>
            /// Arranges and paints the card and its spans.
            /// </summary>
            ~overlay_card();

            overlay_card(const overlay_card &) = delete;
            overlay_card &operator=(const overlay_card &) = delete;
            overlay_card(overlay_card &&) = delete;
            overlay_card &operator=(overlay_card &&) = delete;

        public:
            /// <summary>
            /// Adds a span. Asserts past MAX_OVERLAY_SPANS; in a build without asserts the span is dropped.
            /// </summary>
            void span(const overlay_span &span);
    };

    /// <summary>
    /// A banner's tone and place: PREFAB (prefabSoft with a prefabLine edge, padding 5 8: the inspector's prefab
    /// banner) or PLAY (playSoft, no edge, padding 4 10: a banner in the play tone), RADIUS_CONTROL, spans GAP_ROW
    /// apart. Without an anchor it goes in the flow across the width left on the line (or where the layout host puts
    /// it), its trailing spans right-aligned; spans wider than that are cut to lie inside it, the trailing ones kept
    /// whole first and the last leading ones cut first, with an ellipsis. With an anchor it is as wide as its spans,
    /// at the anchor. Other tones count as PREFAB.
    /// </summary>
    struct banner_props {
        tone emphasis = tone::PREFAB;
        std::optional<overlay_anchor> anchor = std::nullopt;
    };

    /// <summary>
    /// The padding inside a banner of a tone, at the tokens' scale (x across, y down). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 banner_padding(tone emphasis, const token_set &tokens) noexcept;

    /// <summary>
    /// The least height of a PREFAB banner in the flow, in pixels at 100 % (the mockup's prefab banner, 3.16.3: its
    /// CSS line box with the padding and the edge): its spans are centred in it.
    /// </summary>
    inline constexpr f32 PREFAB_BANNER_HEIGHT = 28.0f;

    /// <summary>
    /// The height a banner of a tone takes for its spans: their arranged height with the tone's padding, and for a
    /// PREFAB banner at least PREFAB_BANNER_HEIGHT at the tokens' scale (rounded). Reserve this for a banner in the
    /// flow. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 banner_height(
      tone emphasis,
      std::span<const overlay_span> spans,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A banner (widget_kind::OVERLAY, passive, keyed 'key') of one line of spans. The key is copied (at most
    /// MAX_OVERLAY_KEY bytes); the span texts must outlive the banner. Main thread, inside an ImGui frame and window,
    /// with a current kit context. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API banner final {
        private:
            std::array<overlay_span, MAX_OVERLAY_SPANS> mSpans = {};
            std::array<char, MAX_OVERLAY_KEY> mKey = {};
            banner_props mProps = {};
            usize mKeyLength = 0;
            usize mCount = 0;

        public:
            /// <summary>
            /// Starts a banner keyed 'key' (copied; a longer one asserts and is cut at MAX_OVERLAY_KEY bytes).
            /// </summary>
            banner(std::string_view key, const banner_props &props = {});

            /// <summary>
            /// Arranges and paints the banner and its spans (line breaks are ignored: a banner is one line).
            /// </summary>
            ~banner();

            banner(const banner &) = delete;
            banner &operator=(const banner &) = delete;
            banner(banner &&) = delete;
            banner &operator=(banner &&) = delete;

        public:
            /// <summary>
            /// Adds a span. Asserts past MAX_OVERLAY_SPANS; in a build without asserts the span is dropped.
            /// </summary>
            void span(const overlay_span &span);
    };

    /*-----------------------------------------------------------------------*/
    // Pictures

    /// <summary>
    /// What a picture shows where its texture draws nothing (a render target is transparent where the scene drew
    /// nothing): NONE nothing (the window shows through), VIEWPORT the theme's viewport backdrop (fill_token::VIEWPORT:
    /// the Scene view), BLACK opaque black (the Game view: what a shipped game shows behind its picture; data, not a
    /// theme colour).
    /// </summary>
    enum class picture_backdrop : u8 {
        NONE = 0,
        VIEWPORT,
        BLACK
    };

    /// <summary>
    /// How a picture takes input: NONE passive and never hovered (the gizmo has the pointer), SURFACE an input surface
    /// that every mouse button holds and presses, out of keyboard navigation, which a later item may overlap (the
    /// camera drags, a pick, the game's mouse).
    /// </summary>
    enum class picture_input : u8 {
        NONE = 0,
        SURFACE
    };

    /// <summary>
    /// A picture: a texture of the ImGui renderer over its backdrop, with the play border.
    /// </summary>
    struct picture_props {
        u64 texture = 0;                        // the ImTextureID (0: the backdrop alone)
        math::vec2 uvMin = math::vec2(0.0f, 0.0f);
        math::vec2 uvMax = math::vec2(1.0f, 1.0f);
        picture_backdrop backdrop = picture_backdrop::VIEWPORT;
        picture_input input = picture_input::NONE;
        bool takesPress = false;                // a SURFACE drawn first in the frame of a press takes it all the same
        bool playBorder = false;                // OVERLINE (2 px) of play inside its edge: what it shows is play's
    };

    /// <summary>
    /// What a picture reported in its frame, and where it went.
    /// </summary>
    struct picture_reply {
        rect bounds = {};
        bool hovered = false;
        bool held = false;                      // a button went down on it and is still down (ImGui's active item)
        bool pressed = false;
    };

    /// <summary>
    /// A picture (widget_kind::PICTURE, keyed 'key'; a SURFACE needs a key) in 'bounds', or at the layout cursor across
    /// the width and height left in the window's content region: its backdrop, the texture stretched over it (only a
    /// texture the caller knows the ImGui renderer holds: an unknown one draws the font atlas), then the play border.
    /// Replaces ImGui::Image for the Scene and Game views; overlays go over it after it. Main thread, inside an ImGui
    /// frame and window, with a current kit context.
    /// </summary>
    CONJURE_API picture_reply picture(
      std::string_view key,
      const picture_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );
}
