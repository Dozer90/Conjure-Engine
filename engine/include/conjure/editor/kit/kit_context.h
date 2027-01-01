#pragma once

#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The kit context (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.7): what every kit widget draws with. It owns
// the tokens of the shown theme, the typography of the type roles, the icon registry with its mesh cache, the one
// edit session text fields share and the frame record. editor_layer owns one and makes it current while it draws
// (set_current, current_kit_scope); modules reach the same one through the shared library (3.16.9).
//
// apply_theme() is the kit's half of 3.15: theme_applier keeps the preview, the library revisions and the font
// scheduling and hands the styling here. It resolves the tokens and writes the ImGui style through the stock colour
// table, which names every ImGuiCol once in one of three groups:
//
// - PRIMITIVE colours are drawn by ImGui's own primitives everywhere (text, windows, borders, separators and dock
//   splitters, scrollbars, tab and title bars, the docking preview, selection, navigation, the modal dim) and take a
//   token;
// - HIDDEN colours are always transparent (child and table-row backgrounds, the resize grip, the border shadow);
// - STOCK_WIDGET colours are read only by ImGui's stock widgets, which the kit replaces. In the CANARY style they are
//   magenta (CANARY_COLOUR), so a stock widget that slipped through shows and end_frame() counts it; in the COMPAT
//   style they take the nearest kit look, for legacy module panels (3.16.9).
//
// Every surface draws with the kit, so the global style is CANARY in Debug builds and tests (DEFAULT_STOCK_STYLE; the
// test kit sets it), and a legacy module panel draws inside a scope that pushes COMPAT. Release keeps COMPAT, where no
// one looks for the canary. A surface may still draw inside a stock_canary_scope, which pushes the canary on its own
// when canary_enabled() (by default in Debug builds; tests turn it on), whatever the global style.
//
// Nothing here includes ImGui; ImGui types are forward-declared. Main thread only.

struct ImDrawListSplitter;
struct ImGuiStyle;

namespace conjure::editor::kit {

    class edit_session;
    class layout_host;
    class typography;
    class typography_metrics;

    /*-----------------------------------------------------------------------*/
    // The stock colour table

    /// <summary>
    /// How the kit treats one ImGui colour.
    /// </summary>
    enum class stock_group : u8 {
        PRIMITIVE = 0,      // a token, read by ImGui's primitives
        HIDDEN,             // always transparent
        STOCK_WIDGET        // read only by stock widgets: the canary, or the COMPAT look
    };

    /// <summary>
    /// "primitive", "hidden", "stock_widget"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(stock_group group) noexcept;

    /// <summary>
    /// What the STOCK_WIDGET colours show.
    /// </summary>
    enum class stock_style : u8 {
        CANARY = 0,         // CANARY_COLOUR, so stock widgets show and are counted
        COMPAT              // the nearest kit look, for legacy module panels
    };

    /// <summary>
    /// The global style a kit context starts with (kit_context::stock()): CANARY in Debug builds, so a stock widget
    /// anywhere outside a legacy module panel shows magenta and is counted, COMPAT in the others.
    /// </summary>
    inline constexpr stock_style DEFAULT_STOCK_STYLE = CONJURE_DEBUG != 0 ? stock_style::CANARY : stock_style::COMPAT;

    /// <summary>
    /// The canary: magenta with alpha 254, so a deliberate opaque magenta is never mistaken for it.
    /// </summary>
    inline constexpr theme_colour CANARY_COLOUR = {255, 0, 255, 254};

    /// <summary>
    /// The alpha the docking preview colour gets: ImGui multiplies it by 0.4 for the target area, so the area shows
    /// accent at 25 % (phase 0 memo, correction 3).
    /// </summary>
    inline constexpr f32 DOCKING_PREVIEW_ALPHA = 0.625f;

    /// <summary>
    /// One row of the stock colour table: the ImGui colour, its group and its colour. A PRIMITIVE row is 'token'; a
    /// STOCK_WIDGET row's COMPAT look is 'token' moved towards 'mixWith' by 'mix' (readable_mix with the text token
    /// when 'readable', so ImGui's one text colour stays legible on it); either is then faded by 'alpha'. Two rows
    /// are stepped instead (3.16.12): HeaderHovered and HeaderActive are the hovered and held steps of Header's
    /// colour through derive_state_steps, so they stay MIN_STATE_STEP apart and move as the kit's families do.
    /// HeaderHovered's 'mix' gives the part of the way left after Header's mix that its step asks for (0.6 is a third
    /// of the way on from Header's 0.4); HeaderActive's row holds Header's own mix, and its step is the selected
    /// family's held step, SELECTED_HELD_MIX towards the pole away from the text.
    /// </summary>
    struct stock_colour {
        i32 index = 0;                                  // the ImGuiCol_ value
        std::string_view name = {};                     // ImGui's name without "ImGuiCol_" ("WindowBg")
        stock_group group = stock_group::PRIMITIVE;
        colour_token token = colour_token::CLEAR;
        colour_token mixWith = colour_token::CLEAR;     // used when mix is above 0
        f32 mix = 0.0f;
        f32 alpha = 1.0f;
        bool readable = false;
    };

    /// <summary>
    /// Every ImGuiCol entry once, in ImGui's order (checked by a static_assert against ImGuiCol_COUNT).
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const stock_colour> stock_colours() noexcept;

    /// <summary>
    /// The colour one row takes for these tokens in a style: transparent for HIDDEN, CANARY_COLOUR for STOCK_WIDGET in
    /// the CANARY style, otherwise the row's token, mix and alpha (for HeaderHovered and HeaderActive, the steps from
    /// Header's colour through derive_state_steps, as stock_colour says, then the alpha).
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour resolve_stock_colour(
      const stock_colour &entry,
      const token_set &tokens,
      stock_style style
    ) noexcept;

    /// <summary>
    /// Replaces 'target' with the theme's ImGui style: a fresh ImGuiStyle scaled by the kit's scale
    /// (kit_scale(fonts.size, 'uiScale')), its paddings, spacings and indent multiplied by the density's factor and
    /// rounded to whole pixels, the window, child, popup, frame and grab rounding at metrics.rounding times the scale,
    /// square tabs, the 6 px scrollbar (rounded fully), 1 px dock splitters (3.16.3), no tab borders, and neither
    /// ImGui's tab-bar line nor its tab overline (the dock chrome paints its own, 3.16.8), and every colour from
    /// stock_colours() in 'style'. Nothing of the old style survives, so the result depends on the arguments alone.
    /// </summary>
    CONJURE_API void apply_stock_style(const theme &value, f32 uiScale, stock_style style, ImGuiStyle &target);

    /// <summary>
    /// The factor a theme density applies to ImGui's paddings and spacings: compact three quarters, comfortable
    /// ImGui's own, spacious one and a half.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 density_factor(theme_density density) noexcept;

    /*-----------------------------------------------------------------------*/
    // The context

    /// <summary>
    /// Where grids and tables given a persist scope keep dragged widths (#352), in pixels at 100 %: 'find' is asked
    /// once per key and window; 'remember' hears once at a drag's release, and nullopt at a double click's reset.
    /// </summary>
    struct width_store {
        std::function<std::optional<f32>(std::string_view key)> find = {};
        std::function<void(std::string_view key, std::optional<f32> width)> remember = {};
    };

    /// <summary>
    /// What a path field's "..." asks the system's dialog for.
    /// </summary>
    enum class path_kind : u8 {
        OPEN_FILE = 0,      // an existing file
        PICK_FOLDER         // an existing folder
    };

    /// <summary>
    /// A path field's question to the picker: the kind, one file type (its name and its extensions without dots, a
    /// space apart; none when 'extensions' is empty) and the folder the dialog opens in (empty: the system's choice).
    /// </summary>
    struct path_request {
        path_kind kind = path_kind::OPEN_FILE;
        std::string_view filterName = {};
        std::string_view extensions = {};
        std::string_view folder = {};
    };

    /// <summary>
    /// The system's picker behind the path fields, so the kit knows no platform: 'pick' waits for the person and
    /// gives the chosen path or nullopt; 'unavailable' says why there is none. A path field's "..." is enabled only
    /// with a 'pick' and no 'unavailable'.
    /// </summary>
    struct path_picker {
        std::function<std::optional<std::string>(const path_request &request)> pick = {};
        std::string unavailable = {};
    };

    /// <summary>
    /// What one end_frame() found.
    /// </summary>
    struct canary_report {
        u32 vertices = 0;           // canary vertices in every draw list the frame drew
        u32 windows = 0;            // windows (or the foreground and background lists) holding any
        u32 newWarnings = 0;        // windows warned about for the first time this frame

        [[nodiscard]] bool operator==(const canary_report &) const = default;
    };

    /// <summary>
    /// The tokens, typography, icons, edit session and frame record of the kit.
    /// </summary>
    class CONJURE_API kit_context final {
        friend class tile_drop_scope;

        private:
            bool mTileTaken = false;
            token_set mTokens = {};
            std::optional<theme> mTheme = std::nullopt;             // the last applied theme
            f32 mUiScale = 1.0f;
            std::unique_ptr<typography> mTypography{};
            std::unique_ptr<typography_metrics> mTypographyMetrics{};
            const text_metrics *mMetricsOverride = nullptr;
            std::unique_ptr<icon_registry> mIcons = nullptr;
            std::unique_ptr<edit_session> mEdits{};
            frame_record mRecord = {};
            std::vector<u32> mWarnedWindows = {};                   // ImGui ids of windows warned about the canary
            std::vector<std::unique_ptr<ImDrawListSplitter>> mSplitters{};      // draw layers, one per depth
            usize mSplitterDepth = 0;
            layout_host *mHost = nullptr;                           // the container placing measured widgets
            width_store mWidths = {};
            path_picker mPicker = {};                               // what a path field's "..." asks
            std::function<bool(std::string_view)> mLinkCheck = {};  // whether the file a name stands for is there
            std::string mLink = {};                                 // the name that was clicked, until it is taken
            item_state_flags mPreviewLook = item_state_flags::NONE; // what a state_preview_scope shows
            u64 mFrame = 0;
            stock_style mStockStyle = DEFAULT_STOCK_STYLE;
            // The tooltip rule (tooltip_allowed): what begin_frame() noted of ImGui's input.
            u64 mNavKeyFrame = 0;                   // the kit frame a navigation key last went down in (0: never)
            f64 mKeyboardTooltipSince = 0.0;        // ImGui's time when the keyboard was moved to mKeyboardTooltipId
            u32 mKeyboardTooltipId = 0;             // the item a navigation key moved the keyboard to (0: none)
            u32 mNavIdSeen = 0;                     // ImGui's keyboard focus as the last frame began
            i32 mPopupsSeen = 0;                    // ImGui's open popups as the last frame began
            f32 mPointerHeldX = 0.0f;               // where the pointer was when a popup closed or a button was down
            f32 mPointerHeldY = 0.0f;
            bool mPointerTooltipsHeld = false;      // a popup closed or a button went down, and the pointer has not
                                                    // moved since the button went up
            bool mKeyboardTooltipsHeld = false;     // a popup closed and no navigation key went down since
            std::string mDragRefusal = {};          // why the target under the pointer takes no drag (refuse_drag)
            u64 mDragRefusalFrame = 0;              // the kit frame it was said in
            bool mCanary = false;

        public:
            /// <summary>
            /// A context with Midnight's tokens at 100 %, the built-in icons registered, DEFAULT_STOCK_STYLE and the
            /// canary on in Debug builds.
            /// </summary>
            kit_context();
            ~kit_context();

            kit_context(const kit_context &) = delete;
            kit_context &operator=(const kit_context &) = delete;
            kit_context(kit_context &&) = delete;
            kit_context &operator=(kit_context &&) = delete;

        public:
            /// <summary>
            /// Resolves the theme's tokens at 'uiScale' and, when an ImGui context is current, writes its global style
            /// (apply_stock_style with stock()) at the theme's own scale, fonts.size / 13, without 'uiScale': that
            /// style serves stock widgets (a legacy module panel's), whose fonts ignore the UI scale too
            /// (typography.h), while kit widgets size themselves from the tokens. Cached icon meshes are dropped when
            /// the tokens' scale changes.
            /// Inside or outside a frame; the fonts are rebuilt separately, outside a frame (typography).
            /// </summary>
            void apply_theme(const theme &value, f32 uiScale = 1.0f);

            /// <summary>
            /// The tokens resolved by the last apply_theme() (Midnight's at 100 % before it).
            /// </summary>
            [[nodiscard]] const token_set &tokens() const noexcept {
                return mTokens;
            }

            /// <summary>
            /// The last applied theme; nullopt before the first apply_theme().
            /// </summary>
            [[nodiscard]] const std::optional<theme> &applied_theme() const noexcept {
                return mTheme;
            }

            /// <summary>
            /// The UI scale the last apply_theme() resolved the tokens at (1 before it).
            /// </summary>
            [[nodiscard]] f32 ui_scale() const noexcept {
                return mUiScale;
            }

            /// <summary>
            /// The typography of the twelve type roles.
            /// </summary>
            [[nodiscard]] typography &type() noexcept;
            [[nodiscard]] const typography &type() const noexcept;

            /// <summary>
            /// The icon registry, the built-in icons registered.
            /// </summary>
            [[nodiscard]] icon_registry &icons() noexcept;
            [[nodiscard]] const icon_registry &icons() const noexcept;

            /// <summary>
            /// The one edit session the text fields share (only one item is active at a time).
            /// </summary>
            [[nodiscard]] edit_session &edits() noexcept;

            /// <summary>
            /// The frame record of the widgets submitted since begin_frame().
            /// </summary>
            [[nodiscard]] frame_record &record() noexcept {
                return mRecord;
            }
            [[nodiscard]] const frame_record &record() const noexcept {
                return mRecord;
            }

            /// <summary>
            /// The text metrics widgets measure with: an injected one (set_metrics) or the typography's.
            /// </summary>
            [[nodiscard]] const text_metrics &metrics() const noexcept;

            /// <summary>
            /// Injects text metrics (tests, an embedder without fonts); nullptr restores the typography's. The object
            /// must outlive its use.
            /// </summary>
            void set_metrics(const text_metrics *metrics) noexcept {
                mMetricsOverride = metrics;
            }

            /// <summary>
            /// Starts a kit frame: the frame record forgets the last frame, and the tooltip rule (tooltip_allowed)
            /// notes ImGui's input: whether a popup closed since the last frame, a mouse button is down, a navigation
            /// key went down or the keyboard's focus moved. Inside the ImGui frame, before any kit widget.
            /// </summary>
            void begin_frame();

            /// <summary>
            /// Whether the item 'item' (an ImGui id) may show its tooltip now, by the tooltip rule (3.16.12; ImGui's
            /// own delay and stationary pointer come on top). For the keyboard's focus ('keyboard': ImGui's keyboard
            /// cursor shows, and ImGui shows the focused item's tooltip rather than the hovered one's), only an item a
            /// navigation key (an arrow, Tab, Home, End, Page Up or Down) moved the focus to, once it has rested there
            /// KEYBOARD_TOOLTIP_DELAY: never one a closing popup or menu gave the focus back to, or an opening window
            /// put it on, which covered what the user was reading (the real-window run). For the pointer, unless a
            /// popup or menu closed since the pointer last moved, or a mouse button is down or was since it last
            /// moved: one left resting on an item as its menu closed, or where a press left it, shows nothing until it
            /// moves. False without an ImGui context.
            /// </summary>
            [[nodiscard]] bool tooltip_allowed(u32 item, bool keyboard) const;

            /// <summary>
            /// Says why the target under the pointer does not take what is being dragged, in one short line; a target
            /// says it in every frame it refuses. The drag's source shows it under the dragged name (drag_refusal).
            /// </summary>
            void refuse_drag(std::string_view reason);

            /// <summary>
            /// What refuse_drag() said in this frame, or in the last one, for a source drawn before the target; ""
            /// otherwise. Valid until the next refuse_drag().
            /// </summary>
            [[nodiscard]] std::string_view drag_refusal() const noexcept;

            /// <summary>
            /// Ends a kit frame. When canary_enabled(), counts the canary vertices in the current ImGui context's draw
            /// lists drawn this frame (every window begun in it, plus the foreground and background lists used in it;
            /// a window or list left alone still holds an earlier frame's vertices, which are not counted again) and
            /// logs one WARN for each window that shows any for the first time. Inside the ImGui frame (or after
            /// Render, before the next NewFrame); an empty report without an ImGui context or with the canary off.
            /// </summary>
            canary_report end_frame();

            /// <summary>
            /// How many kit frames begin_frame() has started.
            /// </summary>
            [[nodiscard]] u64 frame() const noexcept {
                return mFrame;
            }

            /// <summary>
            /// The style the STOCK_WIDGET colours take globally (DEFAULT_STOCK_STYLE: CANARY in Debug builds).
            /// Setting it rewrites the current ImGui context's style when a theme was applied.
            /// </summary>
            [[nodiscard]] stock_style stock() const noexcept {
                return mStockStyle;
            }

            /// <summary>
            /// Sets the style the STOCK_WIDGET colours take and, when a theme was applied and an ImGui context is
            /// current, rewrites its global style as apply_theme() does (at the theme's own scale), so only the
            /// colours change.
            /// </summary>
            void set_stock_style(stock_style style);

            /// <summary>
            /// Whether stock_canary_scope pushes the canary and end_frame() counts it: on by default in Debug builds.
            /// </summary>
            [[nodiscard]] bool canary_enabled() const noexcept {
                return mCanary;
            }

            /// <summary>
            /// Turns the canary on or off (canary_enabled()).
            /// </summary>
            void set_canary_enabled(bool enabled) noexcept {
                mCanary = enabled;
            }

            /// <summary>
            /// How many windows have been warned about the canary since the context was made.
            /// </summary>
            [[nodiscard]] usize canary_warnings() const noexcept {
                return mWarnedWindows.size();
            }

            /// <summary>
            /// The container that places the widgets of a measured size (widget.h, layout_host); nullptr: they go at
            /// ImGui's cursor. Containers set themselves and restore the previous host when they close.
            /// </summary>
            [[nodiscard]] layout_host *host() const noexcept {
                return mHost;
            }

            /// <summary>
            /// Sets the container that places measured widgets (host()); nullptr: ImGui's cursor.
            /// </summary>
            void set_host(layout_host *host) noexcept {
                mHost = host;
            }

            /// <summary>
            /// Where dragged widths are kept beyond the session (width_store); empty: nowhere.
            /// </summary>
            [[nodiscard]] const width_store &widths() const noexcept {
                return mWidths;
            }
            void set_widths(const width_store &store) {
                mWidths = store;
            }

            /// <summary>
            /// The system's picker the path fields ask (path_picker); empty: none, "..." is disabled.
            /// </summary>
            [[nodiscard]] const path_picker &picker() const noexcept {
                return mPicker;
            }

            void set_picker(path_picker picker) {
                mPicker = std::move(picker);
            }

            /// <summary>
            /// The states widgets are drawn in on top of their own (state_preview_scope); NONE outside one.
            /// </summary>
            [[nodiscard]] item_state_flags preview_look() const noexcept {
                return mPreviewLook;
            }

            /// <summary>
            /// Sets the states widgets are drawn in on top of their own (preview_look()); state_preview_scope calls it.
            /// </summary>
            void set_preview_look(item_state_flags look) noexcept {
                mPreviewLook = look;
            }

            /// <summary>
            /// A draw-list splitter for a container that paints behind what it holds once it knows its size
            /// (toolbar_strip's group backgrounds): one per nesting depth, reused every frame, so steady frames
            /// allocate nothing. Each acquire_splitter() is paired with release_splitter(), innermost first. Main
            /// thread, inside an ImGui frame.
            /// </summary>
            [[nodiscard]] ImDrawListSplitter &acquire_splitter();

            /// <summary>
            /// Gives back the innermost splitter acquire_splitter() handed out; it stays allocated for the next frame.
            /// </summary>
            void release_splitter() noexcept;

            /// <summary>
            /// How many splitters are acquired now.
            /// </summary>
            [[nodiscard]] usize splitter_depth() const noexcept {
                return mSplitterDepth;
            }

            /// <summary>
            /// Sets how a text finds out whether the file or folder it names is still there.
            /// </summary>
            void set_link_check(std::function<bool(std::string_view target)> check) {
                mLinkCheck = std::move(check);
            }

            /// <summary>
            /// False for a file or folder that is gone. Without a check everything counts as there.
            /// </summary>
            [[nodiscard]] bool link_exists(std::string_view target) const {
                return !mLinkCheck || mLinkCheck(target);
            }

            /// <summary>
            /// Notes that the person clicked the name of a file or folder. Whoever owns the panels takes the note and
            /// shows the file there. A second click before that replaces the first.
            /// </summary>
            void follow_link(std::string target) noexcept {
                mLink = std::move(target);
            }

            /// <summary>
            /// What was clicked since the last call. Empty for nothing.
            /// </summary>
            [[nodiscard]] std::string take_link() noexcept {
                return std::exchange(mLink, {});
            }

        private:
            void note_tooltip_input();
    };

    /// <summary>
    /// The kit context the free functions and widgets use; nullptr when none is current.
    /// </summary>
    [[nodiscard]] CONJURE_API kit_context *current() noexcept;

    /// <summary>
    /// Makes a context current (nullptr: none).
    /// </summary>
    CONJURE_API void set_current(kit_context *context) noexcept;

    /// <summary>
    /// Makes a context current for the scope's lifetime and restores the previous one.
    /// </summary>
    class CONJURE_API current_kit_scope final {
        private:
            kit_context *mPrevious = nullptr;

        public:
            /// <summary>
            /// Makes 'context' current until the scope ends.
            /// </summary>
            explicit current_kit_scope(kit_context &context) noexcept;
            ~current_kit_scope();

            current_kit_scope(const current_kit_scope &) = delete;
            current_kit_scope &operator=(const current_kit_scope &) = delete;
            current_kit_scope(current_kit_scope &&) = delete;
            current_kit_scope &operator=(current_kit_scope &&) = delete;
    };

    /// <summary>
    /// Pushes the canary on every STOCK_WIDGET colour for its lifetime when the current kit context's canary is enabled
    /// (and nothing otherwise), so a stock widget inside a migrated surface shows magenta and end_frame() counts it.
    /// Inside an ImGui frame.
    /// </summary>
    class CONJURE_API stock_canary_scope final {
        private:
            u32 mPushed = 0;

        public:
            stock_canary_scope();
            ~stock_canary_scope();

            stock_canary_scope(const stock_canary_scope &) = delete;
            stock_canary_scope &operator=(const stock_canary_scope &) = delete;
            stock_canary_scope(stock_canary_scope &&) = delete;
            stock_canary_scope &operator=(stock_canary_scope &&) = delete;

        public:
            /// <summary>
            /// How many colours it pushed (0 with the canary off or without a kit context).
            /// </summary>
            [[nodiscard]] u32 pushed() const noexcept {
                return mPushed;
            }
    };
}
