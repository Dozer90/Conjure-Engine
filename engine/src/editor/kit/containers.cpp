#include "conjure/editor/kit/containers.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/item_probe.h"
#include "editor/kit/typography.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <optional>

// The kit's containers (docs/design/04b_editor_widget_kit.md 3.16.5): the viewport bars, the toolbar and status strips,
// and the panel shell with the dock chrome of 3.16.8 (path 1).

namespace conjure::editor::kit {

    namespace {
        // The window state storage keys of a strip's last-frame totals, under the strip's id.
        constexpr const char *FIXED_WIDTH_KEY = "toolbar_strip.fixed_width";
        constexpr const char *WEIGHTS_KEY = "toolbar_strip.weights";
        constexpr f32 NO_TOTAL = -1.0f;
        constexpr std::string_view FALLBACK_BAR_NAME = "##kit_viewport_bar";
        constexpr std::string_view FALLBACK_SCREEN_NAME = "##kit_screen";

        // The most floating dock nodes one frame frames (dock_chrome::paint): far above any layout's.
        constexpr usize MOST_FLOATING_NODES = 32;

        // A screen is the window behind every other one: it takes no part in docking, layouts or the window order. It
        // has no title bar, but keeps its vertical scrollbar, which shows when the column runs past the work area.
        constexpr ImGuiWindowFlags SCREEN_FLAGS = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus;

        /// <summary>
        /// Copies a window name into a NUL-terminated buffer: 'fallback' for an empty one, cut at MAX_BAR_NAME bytes.
        /// </summary>
        void copy_window_name(
          std::string_view name,
          std::string_view fallback,
          std::array<char, MAX_BAR_NAME + 1> &out
        ) {
            // ImGui refuses an empty window name: a build without asserts gets the kit's own.
            const std::string_view shown = name.empty() ? fallback : name;
            const usize length = std::min(shown.size(), MAX_BAR_NAME);
            std::copy_n(shown.data(), length, out.data());
            out[length] = '\0';
        }

        /// <summary>
        /// The current window's draw list, read without GetWindowDrawList: that marks the window written, and painting
        /// never does (layers opened right after Begin() would make IsItemHovered() say no for its title bar or tab).
        /// </summary>
        [[nodiscard]] ImDrawList &window_draw_list() {
            ImGuiWindow *window = ImGui::GetCurrentWindowRead();
            CONJURE_ASSERT(window != nullptr, "a toolbar_strip paints inside an ImGui window");
            return *window->DrawList;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Viewport bars

    std::string_view to_string(bar_edge edge) noexcept {
        switch (edge) {
            case bar_edge::TOP:
                return "top";
            case bar_edge::BOTTOM:
                return "bottom";
            default:
                return {};
        }
    }

    viewport_bar::viewport_bar(std::string_view name, bar_edge edge, f32 height, bool navigable) {
        CONJURE_ASSERT(ImGui::GetCurrentContext() != nullptr, "a viewport_bar opens inside an ImGui frame");
        CONJURE_ASSERT(!name.empty() && name.size() <= MAX_BAR_NAME, "a viewport_bar needs a name of 1 to 63 bytes");
        copy_window_name(name, FALLBACK_BAR_NAME, mName);

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
        if (!navigable) {
            flags |= ImGuiWindowFlags_NoNav;
        }
        // The strips inside draw their own edges: no padding and no border around them.
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        mVisible = ImGui::BeginViewportSideBar(
          mName.data(),
          ImGui::GetMainViewport(),
          edge == bar_edge::BOTTOM ? ImGuiDir_Down : ImGuiDir_Up,
          std::max(0.0f, height),
          flags
        );
        ImGui::PopStyleVar(2);
    }

    viewport_bar::~viewport_bar() {
        // BeginViewportSideBar is a Begin: End is due whatever it returned.
        ImGui::End();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Screens

    screen::screen(std::string_view name, const screen_props &props) {
        CONJURE_ASSERT(ImGui::GetCurrentContext() != nullptr, "a screen opens inside an ImGui frame");
        CONJURE_ASSERT(!name.empty() && name.size() <= MAX_BAR_NAME, "a screen needs a name of 1 to 63 bytes");
        copy_window_name(name, FALLBACK_SCREEN_NAME, mName);
        const token_set &tokens = require_kit().tokens();
        // A size that is not finite or not positive is none.
        const auto scaled = [&tokens](f32 base) {
            return std::isfinite(base) ? std::round(std::max(0.0f, base) * tokens.scale) : 0.0f;
        };
        const f32 margin = scaled(props.margin);
        const f32 column = scaled(props.columnWidth);
        const f32 gap = tokens.px(metric::GAP_ROW);
        const ImGuiViewport *viewport = ImGui::GetMainViewport();
        // The column is centred by the window's padding, so every widget in it fills the column's width; a work area
        // narrower than the column and two margins keeps the margins.
        const f32 side = column > 0.0f ? std::max(margin, std::floor((viewport->WorkSize.x - column) * 0.5f)) : margin;
        // A margin narrower than the scrollbar takes the rest of its room from the column's right end.
        const f32 end = std::max(side, tokens.px(metric::SCROLLBAR));
        mColumnWidth = std::max(0.0f, viewport->WorkSize.x - side - end);
        mHeight = viewport->WorkSize.y;
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        // The spacing stays pushed while the content is laid out (the destructor pops it); the padding and the border
        // only for Begin, which takes both into the window. A screen has no frame: the global WindowBorderSize would
        // draw a 1 px line2 border around the work area, a second rule under the menu bar's (the phase 2 checkpoint).
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(side, margin));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        mVisible = ImGui::Begin(mName.data(), nullptr, SCREEN_FLAGS);
        ImGui::PopStyleVar(2);
    }

    screen::~screen() {
        // A Begin: End is due whatever it returned.
        ImGui::End();
        ImGui::PopStyleVar();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Toolbar strips

    std::string_view to_string(strip_size size) noexcept {
        switch (size) {
            case strip_size::MAIN:
                return "main";
            case strip_size::SUB:
                return "sub";
            case strip_size::TOOL:
                return "tool";
            default:
                return {};
        }
    }

    f32 height_of(strip_size size, const token_set &tokens) noexcept {
        switch (size) {
            case strip_size::SUB:
                return tokens.px(metric::SUB_STRIP);
            case strip_size::TOOL:
                return tokens.px(metric::TOOL_ROW);
            case strip_size::MAIN:
            default:
                return tokens.px(metric::TOOLBAR);
        }
    }

    toolbar_strip::toolbar_strip(std::string_view key, strip_size size) :
        mKit(&require_kit()) {
        const token_set &tokens = mKit->tokens();
        const f32 height = height_of(size, tokens);
        const f32 line = tokens.px(metric::LINE_WIDTH);
        mGap = tokens.px(size == strip_size::MAIN ? metric::GAP_TOOLBAR : metric::GAP_HEADER);
        mPadding = tokens.px(size == strip_size::SUB ? metric::PAD_SEARCH : metric::PAD_CONTROL);

        // The strip's own registration and record: a passive frame across the line, its bottom line included, at
        // the cursor even inside another host (strips are rows of a window, never items of a container).
        const math::vec2 extent(std::max(0.0f, available_width()), height + line);
        {
            widget_scope scope(key, rect::at(layout_cursor(), extent), detail::frame_options(widget_kind::CONTAINER));
            mId = scope.id();
            mBounds = rect{scope.bounds().min, math::vec2(scope.bounds().max.x, scope.bounds().min.y + height)};
            scope.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::CLEAR, type_role::CONTROL);
            if (scope.visible()) {
                const painter paint = scope.paint();
                if (size == strip_size::MAIN) {
                    (void) paint.fill(mBounds, fill_token::TOOLBAR);
                }
                const rect bottom{math::vec2(mBounds.min.x, mBounds.max.y), scope.bounds().max};
                paint.fill(bottom, colour_token::LINE2);
            }
        }
        mAfter = save_layout_state();
        mCursor = mBounds.min.x + mPadding;

        // The last frame's totals, for the spacers (graft 3: the kit's one previous-frame cache).
        const ImGuiStorage *storage = ImGui::GetStateStorage();
        mLastFixedWidth = storage->GetFloat(ImHashStr(FIXED_WIDTH_KEY, 0, mId), NO_TOTAL);
        mLastWeights = storage->GetFloat(ImHashStr(WEIGHTS_KEY, 0, mId), NO_TOTAL);
        mKnown = mLastFixedWidth >= 0.0f && mLastWeights >= 0.0f;

        mPreviousHost = mKit->host();
        mKit->set_host(this);
    }

    toolbar_strip::~toolbar_strip() {
        CONJURE_ASSERT(!mInGroup, "a toolbar_group outlives its strip");
        if (mHidden) {
            ImGui::PopClipRect();
        }
        if (mSplitter != nullptr) {
            mSplitter->Merge(&window_draw_list());
            mKit->release_splitter();
        }
        ImGuiStorage *storage = ImGui::GetStateStorage();
        storage->SetFloat(ImHashStr(FIXED_WIDTH_KEY, 0, mId), mFixedWidth);
        storage->SetFloat(ImHashStr(WEIGHTS_KEY, 0, mId), mWeights);
        mKit->set_host(mPreviousHost);
        restore_layout_state(mAfter);
    }

    rect toolbar_strip::place(const math::vec2 &size) {
        CONJURE_ASSERT(!mInGroup, "a widget is placed in a strip while one of its groups is open");
        return take(size.x, size.y, true);
    }

    rect toolbar_strip::spacer(f32 weight) {
        CONJURE_ASSERT(!mInGroup, "a spacer is added to a strip while one of its groups is open");
        const f32 share = weight > 0.0f ? weight : 1.0f;
        mWeights += share;
        f32 width = 0.0f;
        if (mKnown && mLastWeights > 0.0f) {
            const f32 free = mBounds.width() - mPadding * 2.0f - mLastFixedWidth;
            width = std::max(0.0f, free) * share / mLastWeights;
        }
        const rect area = take(width, mBounds.height(), false);
        if (!mKnown && !mHidden) {
            // Without the last frame's totals the items after the spacer would land wrong for one frame: they are
            // laid out and measured, but clipped, so they never show out of place.
            ImGui::PushClipRect(ImVec2(mBounds.min.x, mBounds.min.y), ImVec2(mBounds.min.x, mBounds.min.y), true);
            mHidden = true;
        }
        return area;
    }

    void toolbar_strip::separator() {
        CONJURE_ASSERT(!mInGroup, "a separator is added to a strip while one of its groups is open");
        const separator_props props = {};
        const math::vec2 size = measure(props, mKit->metrics(), mKit->tokens());
        kit::separator(props, take(size.x, size.y, true));
    }

    rect toolbar_strip::slot(f32 width) {
        CONJURE_ASSERT(!mInGroup, "a slot is added to a strip while one of its groups is open");
        return take(std::max(0.0f, width), mBounds.height(), true);
    }

    f32 toolbar_strip::next_start() const noexcept {
        return mCursor + (mItems > 0 ? mGap : 0.0f);
    }

    rect toolbar_strip::take(f32 width, f32 height, bool counts) {
        const f32 start = next_start();
        if (mItems > 0) {
            mFixedWidth += mGap;
        }
        if (counts) {
            mFixedWidth += width;
        }
        ++mItems;
        mCursor = start + width;
        const f32 top = centre_in(mBounds.min.y, mBounds.height(), height);
        return rect{math::vec2(start, top), math::vec2(start + width, top + height)};
    }

    void toolbar_strip::open_layers() {
        if (mSplitter != nullptr) {
            return;
        }
        // Everything drawn so far stays in layer 0 and what follows goes to layer 1, so a track painted into layer 0
        // when its group closes lies under the group's widgets.
        mSplitter = &mKit->acquire_splitter();
        mSplitter->Split(&window_draw_list(), 2);
        mSplitter->SetCurrentChannel(&window_draw_list(), 1);
    }

    void toolbar_strip::paint_behind(const rect &area, colour_token colour, f32 radius) {
        open_layers();
        ImDrawList &drawList = window_draw_list();
        mSplitter->SetCurrentChannel(&drawList, 0);
        painter(drawList, *mKit).fill(area, colour, radius);
        mSplitter->SetCurrentChannel(&drawList, 1);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Toolbar groups

    toolbar_group::toolbar_group(toolbar_strip &strip, group_look look) :
        mStrip(&strip),
        mLook(look) {
        CONJURE_ASSERT(!strip.mInGroup, "a toolbar_strip holds one toolbar_group at a time");
        strip.mInGroup = true;
        const token_set &tokens = strip.mKit->tokens();
        if (look == group_look::SEGMENTED) {
            mPadding = tokens.px(metric::PAD_SEGMENT);
            mGap = tokens.px(metric::GAP_SEGMENT);
            mHeight = tokens.px(metric::SEGMENT_HEIGHT);
            strip.open_layers();
        } else {
            mGap = strip.mGap;
            mHeight = strip.mBounds.height();
        }
        mStart = strip.next_start();
        mCursor = mStart + mPadding;
        mPreviousHost = strip.mKit->host();
        strip.mKit->set_host(this);
    }

    toolbar_group::~toolbar_group() {
        kit_context &kit = *mStrip->mKit;
        kit.set_host(mPreviousHost);
        mStrip->mInGroup = false;
        const f32 width = (mCursor - mStart) + mPadding;
        const rect area = mStrip->take(width, mHeight, true);
        if (mLook == group_look::SEGMENTED) {
            mStrip->paint_behind(area, colour_token::SUNKEN, kit.tokens().px(metric::RADIUS_GROUP));
        }
    }

    rect toolbar_group::place(const math::vec2 &size) {
        const f32 start = mCursor + (mItems > 0 ? mGap : 0.0f);
        ++mItems;
        mCursor = start + size.x;
        const rect &strip = mStrip->mBounds;
        const f32 top = centre_in(strip.min.y, strip.height(), size.y);
        return rect{math::vec2(start, top), math::vec2(start + size.x, top + size.y)};
    }

    rect toolbar_group::bounds() const noexcept {
        const rect &strip = mStrip->mBounds;
        const f32 top = centre_in(strip.min.y, strip.height(), mHeight);
        return rect{math::vec2(mStart, top), math::vec2(mCursor + mPadding, top + mHeight)};
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Status strip

    namespace {
        /// <summary>
        /// The width of a segment's lead (its dot or icon and the gap after it); 0 without one.
        /// </summary>
        [[nodiscard]] f32 lead_width(const status_segment &segment, const token_set &tokens) noexcept {
            if (segment.dot) {
                return tokens.px(metric::STATUS_DOT) + tokens.px(metric::GAP_CHECK);
            }
            if (!segment.icon.empty()) {
                return tokens.px(metric::ICON_STATUS) + tokens.px(metric::GAP_ICON_TEXT);
            }
            return 0.0f;
        }
    }

    math::vec2 measure(const status_segment &segment, const text_metrics &metrics, const token_set &tokens) {
        const f32 text = metrics.measure(segment.role, segment.text).x;
        return math::vec2(lead_width(segment, tokens) + text, tokens.px(metric::STATUS_BAR));
    }

    status_arrangement arrange_status(
      std::span<const status_segment> segments,
      f32 origin,
      f32 width,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        status_arrangement placed = {};
        const usize count = std::min(segments.size(), MAX_STATUS_SEGMENTS);
        const f32 padding = tokens.px(metric::PAD_CONTROL);
        row_layout row(tokens.px(metric::GAP_STATUS), padding, padding);

        // The leading segments, the flexible space, the trailing ones, each kind in its own order.
        std::array<usize, MAX_STATUS_SEGMENTS> slots = {};
        for (usize index = 0; index < count; ++index) {
            if (!segments[index].trailing) {
                slots[index] = row.fit(measure(segments[index], metrics, tokens).x);
            }
        }
        (void) row.fill();
        for (usize index = 0; index < count; ++index) {
            if (segments[index].trailing) {
                slots[index] = row.fit(measure(segments[index], metrics, tokens).x);
            }
        }
        const row_arrangement arranged = row.arrange(origin, width);
        for (usize index = 0; index < count; ++index) {
            placed.boxes[index] = arranged.box(slots[index]);
        }
        placed.count = count;
        placed.overflow = arranged.overflow;
        return placed;
    }

    status_strip::status_strip(std::string_view key) :
        mKey(key) {}

    status_strip::~status_strip() {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const math::vec2 extent(std::max(0.0f, available_width()), tokens.px(metric::STATUS_BAR));
        widget_scope scope(mKey, rect::at(layout_cursor(), extent), detail::frame_options(widget_kind::CONTAINER));
        scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STATUS_TEXT, type_role::CAPTION);
        const layout_guard layout;
        const rect &strip = scope.bounds();
        const painter paint = scope.paint();
        if (scope.visible()) {
            (void) paint.fill(strip, fill_token::STATUS);
        }
        const std::span<const status_segment> all = segments();
        const status_arrangement placed = arrange_status(all, strip.min.x, strip.width(), kit.metrics(), tokens);
        for (usize index = 0; index < placed.count; ++index) {
            const status_segment &segment = all[index];
            const slot_box box = placed.boxes[index];
            const f32 lead = lead_width(segment, tokens);
            if (scope.visible() && segment.dot) {
                const f32 dot = tokens.px(metric::STATUS_DOT);
                paint.dot(math::vec2(box.start + dot * 0.5f, strip.centre().y), dot, colour_token::ONLINE);
            } else if (scope.visible() && !segment.icon.empty()) {
                const f32 icon = tokens.px(metric::ICON_STATUS);
                const math::vec2 corner(box.start, centre_in(strip.min.y, strip.height(), icon));
                paint.icon(segment.icon, corner, icon, segment.colour);
            }
            const rect text{math::vec2(box.start + lead, strip.min.y), math::vec2(box.end(), strip.max.y)};
            label({segment.text, segment.role, segment.colour}, text);
        }
    }

    void status_strip::segment(const status_segment &segment) {
        CONJURE_ASSERT(mCount < MAX_STATUS_SEGMENTS, "a status_strip holds at most MAX_STATUS_SEGMENTS segments");
        if (mCount >= MAX_STATUS_SEGMENTS) {
            return;
        }
        mSegments[mCount] = segment;
        ++mCount;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Panel shells and the dock chrome

    namespace {
        // The part of a window name from which ImGui takes the window's identity.
        constexpr std::string_view WINDOW_ID_MARKER = "###";
        constexpr const char *CONTENT_CHILD = "##panel_content";
        constexpr const char *SIDE_CHILD = "##panel_side";

        // The space around the page of a window of its own, in pixels at 100 %.
        constexpr math::vec2 OWN_WINDOW_PADDING = math::vec2(22.0f, 18.0f);
        constexpr std::string_view FOOTER_KEY = "panel_footer";

        // The widest tab a window name spells: far wider than any dock node, so a runaway measure cannot fill the name
        // with spacers.
        constexpr f32 MAX_SPELT_WIDTH = 65536.0f;

        [[nodiscard]] rect to_rect(const ImRect &value) noexcept {
            return rect{math::vec2(value.Min.x, value.Min.y), math::vec2(value.Max.x, value.Max.y)};
        }

        /// <summary>
        /// The chrome font of the current ImGui context's atlas with its spacer glyphs; nullptr when there is none.
        /// </summary>
        [[nodiscard]] ImFont *current_chrome_font() {
            const ImGuiContext *context = ImGui::GetCurrentContext();
            if (context == nullptr || context->IO.Fonts == nullptr) {
                return nullptr;
            }
            ImFont *font = find_chrome_font(*context->IO.Fonts);
            if (font == nullptr || !ensure_chrome_glyphs(*font)) {
                return nullptr;
            }
            return font;
        }

        /// <summary>
        /// Asks ImGui for a window's first size and place (ImGuiCond_FirstUseEver: only a window it has no settings
        /// for, one no layout file and no dock builder placed) from first_floating_place, unless the caller set them
        /// this frame. Never undocks: ImGui would take a position set for a window as a request to undock it.
        /// </summary>
        void place_first_float(const token_set &tokens, const math::vec2 &size) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            const ImGuiViewport &viewport = *ImGui::GetMainViewport();
            const rect place = first_floating_place(
              size,
              math::vec2(viewport.WorkPos.x, viewport.WorkPos.y),
              math::vec2(viewport.WorkSize.x, viewport.WorkSize.y),
              tokens
            );
            if (place.empty()) {
                return;
            }
            ImGuiNextWindowData &next = context.NextWindowData;
            if ((next.HasFlags & ImGuiNextWindowDataFlags_HasSize) == 0) {
                ImGui::SetNextWindowSize(ImVec2(place.width(), place.height()), ImGuiCond_FirstUseEver);
            }
            if ((next.HasFlags & ImGuiNextWindowDataFlags_HasPos) == 0) {
                ImGui::SetNextWindowPos(ImVec2(place.min.x, place.min.y), ImGuiCond_FirstUseEver);
                next.PosUndock = false;
            }
        }

        /// <summary>
        /// The room a prompt's window keeps free around its body.
        /// </summary>
        [[nodiscard]] f32 prompt_inset(const token_set &tokens) {
            return std::round(16.0f * tokens.scale);
        }

        /// <summary>
        /// Places a prompt's window (panel_shell::set_prompt) in the frame it is drawn in: in the middle when it
        /// appears or 'content' is another one, else where it is, and always inside the work area. 'body' is the
        /// window's width and the height of what it holds, 0 when nobody knows it yet. After its size constraints.
        /// </summary>
        void place_prompt(const char *name, std::string_view content, const math::vec2 &body, f32 inset) {
            const ImGuiViewport &viewport = *ImGui::GetMainViewport();
            const bool known = body.y > 0.0f;
            if (known) {
                ImGui::SetNextWindowContentSize(ImVec2(0.0f, body.y));
            }
            ImGuiWindow *window = ImGui::FindWindowByName(name);
            if (window == nullptr) {
                return;     // a new window's first frame is hidden, and it gets its place in the second
            }
            const ImGuiID key = ImHashStr("prompt_content");
            const int shown = static_cast<int>(ImHashStr(content.data(), content.size()));
            const bool changed = !window->WasActive || window->StateStorage.GetInt(key, shown) != shown;
            window->StateStorage.SetInt(key, shown);
            const bool wasHidden = window->HiddenFramesCannotSkipItems > 0;
            if (changed && !known) {
                // ImGui learns the height of what a window holds by drawing it. Begin takes one of these off at once.
                window->HiddenFramesCannotSkipItems = 2;
                return;
            }
            const ImVec2 size(
              body.x,
              known ? std::min(body.y + 2.0f * inset, viewport.WorkSize.y) : ImGui::CalcWindowNextAutoFitSize(window).y
            );
            ImVec2 corner = window->Pos;
            if (changed || wasHidden) {
                const ImVec2 middle = viewport.GetCenter();
                corner = ImVec2(std::floor(middle.x - size.x * 0.5f), std::floor(middle.y - size.y * 0.5f));
            }
            const ImVec2 low = viewport.WorkPos;
            corner.x = std::max(low.x, std::min(corner.x, low.x + viewport.WorkSize.x - size.x));
            corner.y = std::max(low.y, std::min(corner.y, low.y + viewport.WorkSize.y - size.y));
            ImGui::SetNextWindowPos(corner);
        }

        /// <summary>
        /// Hides the focus mark when the item with the keyboard is no longer in this prompt, whose content or buttons
        /// have changed. Tab finds no next item from one that is gone; without the mark it begins at the first one.
        /// After the window's last item.
        /// </summary>
        void forget_gone_item(const ImGuiWindow &window) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            const ImGuiWindow *focused = context.NavWindow;
            if (focused == nullptr || focused->RootWindow != &window || context.NavId == 0 || context.NavIdIsAlive) {
                return;
            }
            // The keyboard has just come back from a popup: its item was here before that, and ImGui sees it again in
            // the next frame.
            if (focused->LastFrameJustFocused != context.FrameCount) {
                ImGui::SetNavCursorVisible(false);
            }
        }

        /// <summary>
        /// The FramePadding.y that makes a bar of 'barHeight' pixels in 'font' (ImGui's bar is the font's size plus
        /// twice it).
        /// </summary>
        [[nodiscard]] f32 bar_padding(f32 barHeight, const ImFont &font) noexcept {
            return std::max(0.0f, (barHeight - font.FontSize) * 0.5f);
        }

        /// <summary>
        /// Pushes the chrome font and metrics and counts what is submitted as the kit's (the tab items' labels are
        /// spacers, phase 0 memo section 3); nothing without a font. Paired with pop_chrome.
        /// </summary>
        void push_chrome(ImFont *font, f32 barHeight) {
            if (font == nullptr) {
                return;
            }
            ImGui::PushFont(font);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, bar_padding(barHeight, *font)));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(0.0f, ImGui::GetStyle().ItemInnerSpacing.y));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            detail::enter_kit_submission();
        }

        void pop_chrome() {
            detail::leave_kit_submission();
            ImGui::PopStyleVar(3);
            ImGui::PopFont();
        }

        /// <summary>
        /// The bar of a node with a tab bar: across the node's width, as tall as ImGui laid the tab bar out this frame.
        /// False for a node without one (hidden, or none yet).
        /// </summary>
        [[nodiscard]] bool bar_of(const ImGuiDockNode &node, rect &bar) noexcept {
            if (node.TabBar == nullptr || node.IsHiddenTabBar() || node.IsNoTabBar()) {
                return false;
            }
            const ImRect &tabs = node.TabBar->BarRect;
            bar = rect{math::vec2(node.Pos.x, tabs.Min.y), math::vec2(node.Pos.x + node.Size.x, tabs.Max.y)};
            return !bar.empty();
        }

        /// <summary>
        /// True when the window is docked in a node whose tab bar ImGui submitted this frame.
        /// </summary>
        [[nodiscard]] bool docked_with_bar(const ImGuiWindow &window, rect &bar) noexcept {
            const ImGuiDockNode *node = window.DockNode;
            if (!window.DockIsActive || node == nullptr || node->HostWindow == nullptr) {
                return false;
            }
            return bar_of(*node, bar);
        }

        /// <summary>
        /// The dock node the window is docked in this frame; nullptr while it is loose.
        /// </summary>
        [[nodiscard]] const ImGuiDockNode *docked_node(const ImGuiWindow &window) noexcept {
            return window.DockIsActive ? window.DockNode : nullptr;
        }

        /// <summary>
        /// True when undocking would take the window out of a node: one of the dockspace, or a floating one that holds
        /// other windows (as tabs, or in another part of a split). Alone in a floating node, it would only float again.
        /// </summary>
        [[nodiscard]] bool undockable(const ImGuiWindow &window) noexcept {
            const ImGuiDockNode *node = docked_node(window);
            if (node == nullptr) {
                return false;
            }
            const ImGuiDockNode *root = node;
            while (root->ParentNode != nullptr) {
                root = root->ParentNode;
            }
            return root->IsDockSpace() || root != node || node->Windows.Size > 1;
        }

        /// <summary>
        /// True when the chrome paints its 1 px line under a bar as the window's first row (paint_bar_line): docked in
        /// a node with a tab bar or a header, or loose under its title bar.
        /// </summary>
        [[nodiscard]] bool under_bar_line(const ImGuiWindow &window) noexcept {
            rect bar = {};
            if (docked_with_bar(window, bar)) {
                return true;
            }
            const bool titled = (window.Flags & ImGuiWindowFlags_NoTitleBar) == 0;
            return !window.DockIsActive && titled && !to_rect(window.TitleBarRect()).empty();
        }

        /// <summary>
        /// Starts a window's layout 'offset' pixels lower: its cursor and the origin its content size is measured from
        /// move together, so the rows given up count as no content and never make the window scroll.
        /// </summary>
        void start_lower(ImGuiWindow &window, f32 offset) noexcept {
            window.DC.CursorPos.y += offset;
            window.DC.CursorPosPrevLine.y += offset;
            window.DC.CursorStartPos.y += offset;
            window.DC.CursorMaxPos.y += offset;
            window.DC.IdealMaxPos.y += offset;
        }

        /// <summary>
        /// Gives a node whose tab bar a layout file hid (the stock window menu could hide it) its tab bar back, before
        /// its window begins: a hidden bar shows ImGui's unhide triangle, and the dock chrome has no menu to hide one.
        /// </summary>
        void reveal_tab_bar(const std::string &windowName) {
            ImGuiWindow *window = ImGui::FindWindowByName(windowName.c_str());
            if (window == nullptr || window->DockNode == nullptr || !window->DockNode->IsHiddenTabBar()) {
                return;
            }
            ImGuiDockNode &node = *window->DockNode;
            node.SetLocalFlags(node.LocalFlags & ~ImGuiDockNodeFlags_HiddenTabBar);
        }

        /// <summary>
        /// True when the right mouse button was released this frame over the window's tab, its header (a node of its
        /// own) or, loose, its title bar, with nothing over them (a popup, another window), after it went down there
        /// too, and with no item active: as ImGui's context menus (IsItemHovered without AllowWhenBlockedByActiveItem),
        /// a drag that began elsewhere (the Scene view's orbit, released over a bar) asks for nothing.
        /// </summary>
        [[nodiscard]] bool tab_menu_clicked(const ImGuiWindow &window) {
            if (!ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                return false;
            }
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            if (context.ActiveId != 0) {
                return false;
            }
            rect area = {};
            const ImGuiWindow *owner = nullptr;
            if (rect bar = {}; docked_with_bar(window, bar)) {
                owner = window.DockNode->HostWindow;
                area = window.DockNode->Windows.Size == 1 ? bar : to_rect(window.DC.DockTabItemRect);
            } else if (!window.DockIsActive && (window.Flags & ImGuiWindowFlags_NoTitleBar) == 0) {
                owner = &window;
                area = to_rect(window.TitleBarRect());
            }
            const ImGuiWindow *hovered = context.HoveredWindow;
            if (owner == nullptr || hovered == nullptr || hovered->RootWindowDockTree != owner->RootWindowDockTree) {
                return false;
            }
            const ImVec2 mouse = context.IO.MousePos;
            const ImVec2 pressed = context.IO.MouseClickedPos[ImGuiMouseButton_Right];
            return area.contains(math::vec2(mouse.x, mouse.y)) && area.contains(math::vec2(pressed.x, pressed.y));
        }

        /// <summary>
        /// The width of what follows the title in a tab or header: the badge, the connected dot and the unsaved dot,
        /// each after a gap.
        /// </summary>
        [[nodiscard]] f32 trailing_width(
          const tab_decoration &decoration,
          f32 gap,
          const text_metrics &metrics,
          const token_set &tokens
        ) {
            f32 width = 0.0f;
            if (!decoration.badge.empty()) {
                width += gap + measure(badge_props{decoration.badge, decoration.badgeTone}, metrics, tokens).x;
            }
            if (decoration.statusDot) {
                width += gap + tokens.px(metric::STATUS_DOT);
            }
            if (decoration.unsaved) {
                width += gap + tokens.px(metric::DOT);
            }
            return width;
        }

        /// <summary>
        /// Paints a decoration's title and what follows it, from 'left' to at most 'right', centred on the bar: an icon
        /// first when there is one (in the title's colour), the title in its role (ellipsised where the trailing parts
        /// need its room), then the badge, the connected dot and the unsaved dot, each left out where it would cross
        /// 'right' (a clip would cut it).
        /// </summary>
        void paint_title_row(
          const painter &paint,
          const rect &bar,
          f32 left,
          f32 right,
          f32 gap,
          const panel_chrome &chrome,
          type_role role,
          colour_token colour
        ) {
            const kit_context &kit = *paint.kit();
            const token_set &tokens = kit.tokens();
            const text_metrics &metrics = kit.metrics();
            const tab_decoration &decoration = chrome.decoration();
            f32 x = left;
            if (!decoration.icon.empty()) {
                const f32 icon = tokens.px(metric::ICON_SMALL);
                paint.icon(
                  decoration.icon, math::vec2(x, centre_in(bar.min.y, bar.height(), icon)), icon,
                  decoration.iconColour.value_or(colour)
                );
                x += icon + gap;
            }
            const f32 trailing = trailing_width(decoration, gap, metrics, tokens);
            const f32 room = std::max(0.0f, right - trailing - x);
            const f32 title = std::min(metrics.measure(role, chrome.title()).x, room);
            const rect titleArea{math::vec2(x, bar.min.y), math::vec2(x + title, bar.max.y)};
            paint.text_in(role, titleArea, colour, chrome.title());
            x += title;
            if (!decoration.badge.empty()) {
                const badge_props badge = {decoration.badge, decoration.badgeTone};
                const math::vec2 size = measure(badge, metrics, tokens);
                const rect pill = rect::at(math::vec2(x + gap, centre_in(bar.min.y, bar.height(), size.y)), size);
                if (pill.max.x <= right) {
                    const tone_colours toned = colours_of(decoration.badgeTone);
                    const colour_token ink = decoration.badgeTone == tone::NONE ? colour_token::MUTED : toned.text;
                    paint.fill(pill, toned.fill, tokens.px(metric::RADIUS_BADGE));
                    paint.text_in(type_role::BADGE, pill, ink, decoration.badge, text_align::CENTRE);
                }
                x = pill.max.x;
            }
            if (decoration.statusDot) {
                const f32 dot = tokens.px(metric::STATUS_DOT);
                if (x + gap + dot <= right) {
                    paint.dot(math::vec2(x + gap + dot * 0.5f, bar.centre().y), dot, colour_token::ONLINE);
                }
                x += gap + dot;
            }
            if (decoration.unsaved) {
                const f32 dot = tokens.px(metric::DOT);
                if (x + gap + dot <= right) {
                    paint.dot(math::vec2(x + gap + dot * 0.5f, bar.centre().y), dot, colour_token::PLAY);
                }
            }
        }

        /// <summary>
        /// The left edge of the header actions 'chrome' submitted in 'frame'; 'fallback' when it submitted none.
        /// </summary>
        [[nodiscard]] f32 actions_left(const panel_chrome &chrome, u64 frame, f32 fallback) noexcept {
            f32 left = fallback;
            for (const header_action_state &action : chrome.header_actions()) {
                if (action.frame == frame) {
                    left = std::min(left, action.bounds.min.x);
                }
            }
            return left;
        }

        /// <summary>
        /// Paints the header actions 'chrome' submitted in 'frame' as header icon buttons (3.16.3 .ib, 22 x 22): the
        /// ghost's fills by their look, the icon in text (wholly in the disabled text while disabled), the focus ring.
        /// </summary>
        void paint_actions(const painter &paint, const panel_chrome &chrome, u64 frame) {
            const token_set &tokens = paint.tokens();
            const f32 radius = tokens.px(metric::RADIUS_CONTROL);
            const f32 icon = tokens.px(metric::ICON_SMALL);
            for (const header_action_state &action : chrome.header_actions()) {
                if (action.frame != frame) {
                    continue;
                }
                if (action.dropdownOpen.has_value()) {
                    const dropdown_props field = {
                      .value = action.label, .look = dropdown_look::FIELD, .open = *action.dropdownOpen
                    };
                    detail::paint_field_dropdown(paint, action.bounds, field, action.look, action.disabled, nullptr);
                    continue;
                }
                if (action.checked.has_value()) {
                    const checkbox_props box = {.label = action.label, .checked = *action.checked};
                    detail::paint_checkbox(paint, action.bounds, box, action.look, action.disabled, nullptr);
                    continue;
                }
                const colour_token fill = action.disabled ? colour_token::CLEAR : detail::GHOST_FILLS.pick(action.look);
                const colour_token ink = action.disabled ? colour_token::DISABLED_TEXT : colour_token::BODY_TEXT;
                paint.fill(action.bounds, fill, radius);
                {
                    // Every paint of a disabled icon takes the ink, as a disabled icon button's does.
                    const disabled_scope dimmed(action.disabled);
                    const math::vec2 corner(
                      centre_in(action.bounds.min.x, action.bounds.width(), icon),
                      centre_in(action.bounds.min.y, action.bounds.height(), icon)
                    );
                    paint.icon(action.icon, corner, icon, ink);
                }
                detail::focus_ring(paint, action.look, action.bounds, radius);
            }
        }

        /// <summary>
        /// Records a tab or a header in the frame record (a CONTAINER keyed by the registry name); returns its index.
        /// </summary>
        [[nodiscard]] u32 record_bar_item(
          kit_context &kit,
          const panel_chrome &chrome,
          u32 id,
          const rect &bounds,
          colour_token fill,
          colour_token text,
          type_role role
        ) {
            record_item item = {};
            item.kind = widget_kind::CONTAINER;
            item.id = id;
            item.bounds = bounds;
            item.state = item_state_flags::VISIBLE;
            item.fill = fill;
            item.text = text;
            item.role = role;
            return kit.record().add(item, chrome.registry_name());
        }

        /// <summary>
        /// A header across 'bar' (a panel alone in its node, or loose for its undock frame): head, the title row in
        /// HEADING strong after PAD_CONTROL, and, with 'actions', the header actions at the trailing edge.
        /// </summary>
        void paint_header(
          kit_context &kit,
          ImDrawList &drawList,
          const rect &bar,
          const panel_chrome &chrome,
          u32 id,
          u64 frame,
          bool actions
        ) {
            const token_set &tokens = kit.tokens();
            const f32 padding = tokens.px(metric::PAD_CONTROL);
            const f32 gap = tokens.px(metric::GAP_HEADER);
            const colour_token ink = colour_token::STRONG;
            const u32 item = record_bar_item(kit, chrome, id, bar, colour_token::HEAD, ink, type_role::HEADING);
            const painter paint(drawList, kit, item);
            drawList.PushClipRect(ImVec2(bar.min.x, bar.min.y), ImVec2(bar.max.x, bar.max.y), false);
            paint.fill(bar, colour_token::HEAD);
            f32 right = bar.max.x - padding;
            if (actions) {
                const f32 left = actions_left(chrome, frame, right + gap);
                right = left - gap;
            }
            paint_title_row(paint, bar, bar.min.x + padding, right, gap, chrome, type_role::HEADING, ink);
            if (actions) {
                // Each action already recorded its label at submission. Keep it out of the title's record.
                paint_actions(painter(drawList, kit), chrome, frame);
            }
            drawList.PopClipRect();
        }

        /// <summary>
        /// One tab of a node of several panels: clipped to 'visible' (the tab within the bar, left of the node's header
        /// actions), the selected one's 2 px accent overline, the title row in BODY (strong when selected, muted
        /// otherwise) inside PAD_TAB of the tab, and of the visible part where the actions cut the tab (the title is
        /// ellipsised there, never cut by the clip), and the 1 px line2 divider at its right edge.
        /// </summary>
        void paint_tab(
          kit_context &kit,
          ImDrawList &drawList,
          const rect &tab,
          const rect &visible,
          const panel_chrome &chrome,
          u32 id,
          bool selected
        ) {
            if (visible.empty()) {
                return;
            }
            const token_set &tokens = kit.tokens();
            const f32 line = tokens.px(metric::LINE_WIDTH);
            const f32 padding = tokens.px(metric::PAD_TAB);
            const colour_token ink = selected ? colour_token::STRONG : colour_token::MUTED;
            const colour_token fill = selected ? colour_token::PANEL : colour_token::TABBAR;
            const u32 item = record_bar_item(kit, chrome, id, tab, fill, ink, type_role::BODY);
            const painter paint(drawList, kit, item);
            drawList.PushClipRect(ImVec2(visible.min.x, visible.min.y), ImVec2(visible.max.x, visible.max.y), false);
            if (selected) {
                const rect overline{tab.min, math::vec2(tab.max.x - line, tab.min.y + tokens.px(metric::OVERLINE))};
                paint.fill(overline, colour_token::ACCENT);
            }
            const f32 left = tab.min.x + padding;
            const f32 right = std::min(tab.max.x - line - padding, visible.max.x - padding);
            const f32 gap = tokens.px(metric::GAP_ROW);
            paint_title_row(paint, tab, left, right, gap, chrome, type_role::BODY, ink);
            paint.fill(rect{math::vec2(tab.max.x - line, tab.min.y), tab.max}, colour_token::LINE2);
            drawList.PopClipRect();
        }

        /// <summary>
        /// The 1 px line2 line under a bar, the first row of the window below it (its own draw list: the window covers
        /// the dock host there).
        /// </summary>
        void paint_bar_line(kit_context &kit, ImDrawList &drawList, const rect &bar) {
            const f32 line = kit.tokens().px(metric::LINE_WIDTH);
            const rect under{math::vec2(bar.min.x, bar.max.y), math::vec2(bar.max.x, bar.max.y + line)};
            drawList.PushClipRect(ImVec2(under.min.x, under.min.y), ImVec2(under.max.x, under.max.y), false);
            painter(drawList, kit).fill(under, colour_token::LINE2);
            drawList.PopClipRect();
        }

        /// <summary>
        /// The window (among 'panels') a node shows; nullptr when none of them is.
        /// </summary>
        [[nodiscard]] const panel_chrome *shown_panel(
          const ImGuiDockNode &node,
          std::span<const panel_chrome *const> panels
        ) noexcept {
            if (node.VisibleWindow == nullptr) {
                return nullptr;
            }
            for (const panel_chrome *chrome : panels) {
                if (chrome != nullptr && chrome->window_id() == node.VisibleWindow->ID) {
                    return chrome;
                }
            }
            return nullptr;
        }

        /// <summary>
        /// The draw list ImGui renders last of a window and the windows docked or begun inside it (sorted as ImGui
        /// sorts them to render: by begin order, popups and tooltips last, which are left out: they open over the
        /// window): an edge painted there lies over everything the window's tree drew this frame.
        /// </summary>
        [[nodiscard]] ImDrawList *topmost_list(ImGuiWindow &window) noexcept {
            constexpr ImGuiWindowFlags OVER = ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip;
            constexpr u32 MOST_DEPTH = 64;
            ImGuiWindow *current = &window;
            for (u32 depth = 0; depth < MOST_DEPTH; ++depth) {
                ImGuiWindow *last = nullptr;
                for (ImGuiWindow *child : current->DC.ChildWindows) {
                    if (!child->Active || child->Hidden || (child->Flags & OVER) != 0 || child->DrawList == nullptr) {
                        continue;
                    }
                    if (last == nullptr || child->BeginOrderWithinParent > last->BeginOrderWithinParent) {
                        last = child;
                    }
                }
                if (last == nullptr) {
                    break;
                }
                current = last;
            }
            return current->DrawList;
        }

        /// <summary>
        /// The work area of the viewport a window is on (the main one's without a viewport): the rectangle the fixed
        /// bars (the menu bar, the toolbar, the status bar) leave, as ImGui's WorkPos and WorkSize give it.
        /// </summary>
        [[nodiscard]] rect work_area_of(const ImGuiWindow &window) {
            const ImGuiViewport *viewport = window.Viewport != nullptr ? window.Viewport : ImGui::GetMainViewport();
            return rect::at(
              math::vec2(viewport->WorkPos.x, viewport->WorkPos.y),
              math::vec2(viewport->WorkSize.x, viewport->WorkSize.y)
            );
        }

        /// <summary>
        /// A floating dock node's frame (3.16.12): a soft SHADE shadow outside it, on its host window's list (under
        /// the node's windows, over every window behind it), and a 1 px POPUP_LINE edge inside it over everything its
        /// windows drew, as a popup's, so a floating panel stands apart from the docked ones under it in every theme
        /// (High contrast's black on black by its edge). The shadow stays inside its viewport's work area: the fixed
        /// bars around it are chrome a floating panel lies over, not beside, and a panel held to the work area's edge
        /// darkened the status bar's fill in a band under it (the v12 images).
        /// </summary>
        void paint_floating_frame(kit_context &kit, const ImGuiDockNode &root) {
            ImGuiWindow *host = root.HostWindow;
            if (host == nullptr || host->DrawList == nullptr || !host->Active || host->Hidden) {
                return;
            }
            const rect area = rect::at(math::vec2(root.Pos.x, root.Pos.y), math::vec2(root.Size.x, root.Size.y));
            if (area.empty()) {
                return;
            }
            const token_set &tokens = kit.tokens();
            const f32 shadow = std::round(FLOATING_PANEL_SHADOW * tokens.scale);
            if (shadow > 0.0f) {
                // Only outside the node and inside the work area: four bands around it, each held to the work area,
                // clipping the shadow's layers (which grow by its size and sit half of it lower).
                ImDrawList &list = *host->DrawList;
                const f32 reach = shadow * 2.0f;
                const rect work = work_area_of(*host);
                const std::array<rect, 4> bands = {
                    rect{area.min - math::vec2(reach, reach), math::vec2(area.max.x + reach, area.min.y)},
                    rect{math::vec2(area.min.x - reach, area.max.y), area.max + math::vec2(reach, reach)},
                    rect{math::vec2(area.min.x - reach, area.min.y), math::vec2(area.min.x, area.max.y)},
                    rect{math::vec2(area.max.x, area.min.y), math::vec2(area.max.x + reach, area.max.y)},
                };
                const painter paint(list, kit);
                for (const rect &band : bands) {
                    const rect held{
                      math::vec2(std::max(band.min.x, work.min.x), std::max(band.min.y, work.min.y)),
                      math::vec2(std::min(band.max.x, work.max.x), std::min(band.max.y, work.max.y)),
                    };
                    if (!(held.max.x > held.min.x) || !(held.max.y > held.min.y)) {
                        continue;
                    }
                    list.PushClipRect(ImVec2(held.min.x, held.min.y), ImVec2(held.max.x, held.max.y), false);
                    paint.shadow(area, 0.0f, shadow);
                    list.PopClipRect();
                }
            }
            ImDrawList &top = *topmost_list(*host);
            top.PushClipRect(ImVec2(area.min.x, area.min.y), ImVec2(area.max.x, area.max.y), false);
            painter(top, kit).stroke(area, colour_token::POPUP_LINE);
            top.PopClipRect();
        }

        /// <summary>
        /// Paints one panel's decoration for this frame (dock_chrome::paint).
        /// </summary>
        void paint_panel(
          kit_context &kit,
          ImGuiWindow &window,
          const panel_chrome &chrome,
          std::span<const panel_chrome *const> panels,
          u64 frame
        ) {
            rect bar = {};
            if (docked_with_bar(window, bar)) {
                ImGuiDockNode &node = *window.DockNode;
                const ImGuiTabItem *tab = ImGui::TabBarFindTabByID(node.TabBar, window.TabId);
                if (tab == nullptr || static_cast<u64>(tab->LastFrameVisible) != frame) {
                    return;
                }
                const bool shown = node.VisibleWindow == &window;
                ImDrawList &host = *node.HostWindow->DrawList;
                if (node.Windows.Size == 1) {
                    if (shown) {
                        paint_header(kit, host, bar, chrome, window.TabId, frame, true);
                    }
                } else {
                    // The node's actions (its shown panel's) sit over the bar's end: no tab paints under them.
                    const panel_chrome *front = shown_panel(node, panels);
                    const f32 gap = kit.tokens().px(metric::GAP_HEADER);
                    const f32 limit = front != nullptr ? actions_left(*front, frame, bar.max.x + gap) - gap : bar.max.x;
                    const rect drawn = to_rect(window.DC.DockTabItemRect);
                    const rect visible{
                      math::vec2(std::max(drawn.min.x, bar.min.x), std::max(drawn.min.y, bar.min.y)),
                      math::vec2(std::min({drawn.max.x, bar.max.x, limit}), std::min(drawn.max.y, bar.max.y))
                    };
                    paint_tab(kit, host, drawn, visible, chrome, window.TabId, shown);
                    if (shown) {
                        const painter paint(host, kit);
                        host.PushClipRect(ImVec2(bar.min.x, bar.min.y), ImVec2(bar.max.x, bar.max.y), false);
                        paint_actions(paint, chrome, frame);
                        host.PopClipRect();
                    }
                }
                if (shown && window.DrawList != nullptr) {
                    paint_bar_line(kit, *window.DrawList, bar);
                }
                return;
            }
            // Loose: the frame between an undock (or a panel's first frame afloat) and its own node shows a title bar,
            // which ImGui fills in the bar colour and labels with spacers. The header goes over it.
            const bool titled = (window.Flags & ImGuiWindowFlags_NoTitleBar) == 0;
            if (window.DockIsActive || !titled || window.DrawList == nullptr) {
                return;
            }
            const rect title = to_rect(window.TitleBarRect());
            if (title.empty()) {
                return;
            }
            paint_header(kit, *window.DrawList, title, chrome, window.ID, frame, false);
            paint_bar_line(kit, *window.DrawList, title);
        }
    }

    /*-----------------------------------------------------------------------*/
    // Tab widths and window names

    f32 tab_width(
      std::string_view title,
      const tab_decoration &decoration,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        const f32 gap = tokens.px(metric::GAP_ROW);
        f32 width = tokens.px(metric::PAD_TAB) * 2.0f + tokens.px(metric::LINE_WIDTH);
        if (!decoration.icon.empty()) {
            width += tokens.px(metric::ICON_SMALL) + gap;
        }
        width += metrics.measure(type_role::BODY, title).x;
        width += trailing_width(decoration, gap, metrics, tokens);
        return std::ceil(width);
    }

    void spell_window_name(std::string &name, f32 width, std::string_view registryName) {
        name.clear();
        // ImGui lays a tab out as its label plus FramePadding.x on each side plus 1 (TabItemCalcSize), and the
        // chrome's FramePadding.x is 0.
        const f32 whole = std::isfinite(width) ? std::clamp(std::floor(width), 0.0f, MAX_SPELT_WIDTH) : 0.0f;
        u32 label = whole >= 1.0f ? static_cast<u32>(whole) - 1 : 0;
        const auto append_spacer = [&name](u32 index) {
            // The spacer's codepoint in UTF-8 (three bytes: every spacer lies in U+0800 to U+FFFF).
            const u32 codepoint = CHROME_SPACER_FIRST + index;
            name.push_back(static_cast<char>(0xE0u | (codepoint >> 12)));
            name.push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
            name.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        };
        const u32 largest = 1u << (CHROME_SPACER_COUNT - 1);
        while (label >= largest) {
            append_spacer(CHROME_SPACER_COUNT - 1);
            label -= largest;
        }
        for (u32 index = CHROME_SPACER_COUNT - 1; index > 0; --index) {
            if ((label & (1u << (index - 1))) != 0) {
                append_spacer(index - 1);
            }
        }
        name.append(WINDOW_ID_MARKER);
        name.append(registryName);
    }

    /*-----------------------------------------------------------------------*/
    // panel_chrome

    panel_chrome::panel_chrome(std::string_view title, std::string_view registryName) {
        set_identity(title, registryName);
    }

    panel_chrome::~panel_chrome() = default;

    void panel_chrome::set_identity(std::string_view title, std::string_view registryName) {
        mTitle.assign(title);
        mRegistryName.assign(registryName);
        use_plain_name();
    }

    void panel_chrome::use_plain_name() {
        mWindowName.assign(mTitle);
        if (!mRegistryName.empty()) {
            mWindowName.append(WINDOW_ID_MARKER);
            mWindowName.append(mRegistryName);
        }
        mSpacerName = false;
        mTabWidth = 0.0f;
    }

    /*-----------------------------------------------------------------------*/
    // panel_shell

    panel_shell::panel_shell(panel_chrome &chrome) :
        mChrome(&chrome) {
        // Each frame publishes its own decoration (the strings keep their memory).
        tab_decoration &decoration = chrome.mDecoration;
        decoration.icon.clear();
        decoration.iconColour.reset();
        decoration.badge.clear();
        decoration.badgeTone = tone::PERSIST;
        decoration.statusDot = false;
        decoration.unsaved = false;
    }

    panel_shell::~panel_shell() {
        if (!mBegun) {
            return;
        }
        if (mSideOpen) {
            end_side();
        }
        if (mOwnWindow) {
            // What Escape means in the next frame: a popup or a field that took it is gone by the time begin() asks.
            mChrome->mKeysTaken = ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() ||
              ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        }
        if (mContentOpen) {
            if (mOverlaid != nullptr) {
                // A flush body's grab, over its contents: the child's clip rectangle covers the bar, which no gutter
                // took from it.
                detail::paint_overlay_scrollbar(*mOverlaid);
            }
            ImGui::EndChild();
        }
        if (mVisible) {
            if (mFooter) {
                draw_footer();
            }
            mChrome->mFooterShown = mFooter;
        }
        mSubject.reset();
        if (mPrompt && mVisible) {
            forget_gone_item(*mWindow);
        }
        // Begin is always paired with End, whatever it returned.
        ImGui::End();
        if (mPrompt) {
            ImGui::PopStyleVar(2);
        }
        if (mOwnWindow) {
            ImGui::PopStyleVar(3);
        }
    }

    void panel_shell::set_icon(std::string_view icon, std::optional<colour_token> colour) {
        if (!decorating()) {
            return;
        }
        mChrome->mDecoration.icon.assign(icon);
        mChrome->mDecoration.iconColour = colour;
    }

    void panel_shell::set_badge(std::string_view text, tone emphasis) {
        if (!decorating()) {
            return;
        }
        mChrome->mDecoration.badge.assign(text);
        mChrome->mDecoration.badgeTone = emphasis;
    }

    void panel_shell::set_status_dot(bool shown) noexcept {
        if (!decorating()) {
            return;
        }
        mChrome->mDecoration.statusDot = shown;
    }

    void panel_shell::set_unsaved(bool unsaved) noexcept {
        if (!decorating()) {
            return;
        }
        mChrome->mDecoration.unsaved = unsaved;
    }

    void panel_shell::set_flush(bool flush) noexcept {
        if (!decorating()) {
            return;
        }
        mFlush = flush;
    }

    void panel_shell::set_scrollable(bool scrollable) noexcept {
        if (!decorating()) {
            return;
        }
        mScrollable = scrollable;
    }

    void panel_shell::set_floating_size(const math::vec2 &size) noexcept {
        if (!decorating()) {
            return;
        }
        mFloatingSize = size;
    }

    void panel_shell::set_window(const math::vec2 &size) noexcept {
        if (!decorating()) {
            return;
        }
        mOwnWindow = true;
        mFloatingSize = size;
    }

    rect first_floating_place(
      const math::vec2 &size,
      const math::vec2 &workMin,
      const math::vec2 &workSize,
      const token_set &tokens
    ) noexcept {
        const f32 margin = tokens.px(metric::TAB_BAR);
        const f32 scale = tokens.scale;
        const auto held = [margin, scale](f32 wanted, f32 room) noexcept {
            const f32 scaled = std::isfinite(wanted) && wanted > 0.0f ? std::round(wanted * scale) : margin;
            const f32 most = std::isfinite(room) ? room - margin * 2.0f : scaled;
            return std::max(margin, std::min(scaled, most));
        };
        const math::vec2 extent(held(size.x, workSize.x), held(size.y, workSize.y));
        const math::vec2 corner(
          std::round(workMin.x + (workSize.x - extent.x) * 0.5f),
          std::round(workMin.y + (workSize.y - extent.y) * 0.5f)
        );
        return rect::at(corner, extent);
    }

    bool panel_shell::begin() {
        CONJURE_ASSERT(!mBegun, "a panel_shell begins its window once");
        CONJURE_ASSERT(ImGui::GetCurrentContext() != nullptr, "a panel_shell begins inside an ImGui frame");
        if (mBegun || ImGui::GetCurrentContext() == nullptr) {
            return mVisible;
        }
        mBegun = true;
        panel_chrome &chrome = *mChrome;
        chrome.mTabMenuRequested = false;
        mKit = current();
        mPrompt = mPrompt && mKit != nullptr;
        mOwnWindow = mOwnWindow && !mPrompt && mKit != nullptr;
        const bool docks = !mPrompt && !mOwnWindow;
        ImFont *chromeFont = docks && mKit != nullptr && !chrome.mRegistryName.empty()
          ? current_chrome_font() : nullptr;
        mChromeOn = chromeFont != nullptr;
        f32 barHeight = 0.0f;
        if (mChromeOn) {
            // A new name only when the width changes: a badge or title of the same width keeps it.
            const f32 width = tab_width(chrome.mTitle, chrome.mDecoration, mKit->metrics(), mKit->tokens());
            if (!chrome.mSpacerName || width != chrome.mTabWidth) {
                spell_window_name(chrome.mWindowName, width, chrome.mRegistryName);
                chrome.mTabWidth = width;
                chrome.mSpacerName = true;
            }
            barHeight = mKit->tokens().px(metric::TAB_BAR);
            reveal_tab_bar(chrome.mWindowName);
            ImGuiWindowClass windowClass = {};
            windowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton |
              ImGuiDockNodeFlags_NoCloseButton;
            // A clipped tab's tooltip would show its label, which is spacers: an empty box.
            windowClass.TabItemFlagsOverrideSet = ImGuiTabItemFlags_NoTooltip;
            // A lone floating panel gets a node, and with it the chrome's bar, instead of ImGui's title bar.
            windowClass.DockingAlwaysTabBar = true;
            ImGui::SetNextWindowClass(&windowClass);
        } else if (chrome.mSpacerName) {
            chrome.use_plain_name();
        }

        // A panel first opened floating (no layout file places its window): a usable size, centred in the work area,
        // never the size of its first frame's contents (the Theme editor's tool row alone, 234 x 67, the v11 images).
        // A window its caller sized or placed this frame (a test's) keeps that; ImGui applies these only to a window
        // it has no settings for, so a docked or saved window keeps its place.
        if (mPrompt) {
            const ImGuiViewport *viewport = ImGui::GetMainViewport();
            const auto scale = mKit->tokens().scale;
            const f32 width = std::min(viewport->WorkSize.x, std::round(420.0f * scale));
            const f32 inset = prompt_inset(mKit->tokens());
            const f32 gap = std::round(12.0f * scale);
            ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, viewport->WorkSize.y));
            place_prompt(chrome.mWindowName.c_str(), mPromptContent, {width, mPromptHeight}, inset);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(inset, inset));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        } else if (mKit != nullptr) {
            place_first_float(mKit->tokens(), mFloatingSize);
        }
        if (mOwnWindow) {
            // Its own frame, as a popup's: a line2 edge around the panel surface, held to a size its two columns read
            // at. A small display wins over the least size.
            const token_set &tokens = mKit->tokens();
            const ImVec2 most = ImGui::GetMainViewport()->WorkSize;
            const ImVec2 least(
              std::min(std::round(OWN_WINDOW_LEAST.x * tokens.scale), most.x),
              std::min(std::round(OWN_WINDOW_LEAST.y * tokens.scale), most.y)
            );
            ImGui::SetNextWindowSizeConstraints(least, most);
            // A layout saved while the panel still had a tab can name its node: it never goes back into one.
            ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, tokens.px(metric::LINE_WIDTH));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, tokens.px(metric::RADIUS_GROUP));
        }

        // The window's bar height and the offset of its contents under the bar are taken at Begin, and so is its
        // padding (none for a flush panel; the windows and popups its body opens keep the global padding).
        if (mFlush) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        }
        push_chrome(chromeFont, barHeight);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
        if (mPrompt) {
            flags |= ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
              ImGuiWindowFlags_NoSavedSettings;
        }
        if (mOwnWindow) {
            // Its side column and its page scroll, each by itself.
            flags |= ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        }
        if (!mScrollable) {
            flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        }
        mVisible = ImGui::Begin(chrome.mWindowName.c_str(), nullptr, flags);
        // GetCurrentWindowRead: GetCurrentWindow marks the window written, and IsItemHovered() then fails for its tab.
        mWindow = ImGui::GetCurrentWindowRead();
        if (mChromeOn) {
            pop_chrome();
            // Begin took the window's reference font size from the chrome font, and ImGui scrolls a wheel notch, the
            // keyboard and a page by it: the body's font, current again, is the reference.
            if (mWindow != nullptr) {
                mWindow->FontRefSize = ImGui::GetFontSize();
            }
        }
        if (mFlush) {
            // Pushed before the chrome's, popped after them.
            ImGui::PopStyleVar();
            // The bar's line is the window's first row: a flush body starts under it (3.16.3: a tab strip or header
            // 28 tall plus its 1 px line), so its first row is never hidden by the line painted over it.
            // A tab behind another one too, so body() is the room it has once it shows.
            if (mChromeOn && mWindow != nullptr && under_bar_line(*mWindow)) {
                start_lower(*mWindow, mKit->tokens().px(metric::LINE_WIDTH));
            }
        }
        chrome.mWindowId = mWindow != nullptr ? mWindow->ID : 0;
        chrome.mFrame = static_cast<u64>(ImGui::GetFrameCount());
        // What the tab's context menu acts on: the node the panel is docked in and whether it can leave it.
        const ImGuiDockNode *node = mWindow != nullptr ? docked_node(*mWindow) : nullptr;
        chrome.mDockNode = node != nullptr ? node->ID : 0;
        chrome.mCanUndock = mWindow != nullptr && undockable(*mWindow);
        // ImGui's own tabs and title bars ask for the menu too: without the chrome font the panel still closes there.
        chrome.mTabMenuRequested = mWindow != nullptr && !chrome.mRegistryName.empty() && tab_menu_clicked(*mWindow);
        if (chrome.mTabMenuRequested) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            chrome.mTabMenuAt = math::vec2(mouse.x, mouse.y);
        }
        if (mOwnWindow && mVisible) {
            draw_window_header();
        }
        return mVisible;
    }

    f32 panel_shell::prompt_room() {
        // ImGui keeps a window that fits its content this far from the edges.
        const f32 edge = ImGui::GetStyle().DisplaySafeAreaPadding.y;
        return ImGui::GetMainViewport()->WorkSize.y - 2.0f * (edge + prompt_inset(require_kit().tokens()));
    }

    void panel_shell::draw_window_header() {
        const token_set &tokens = mKit->tokens();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 height = tokens.px(metric::HEADER);
        const math::vec2 corner = layout_cursor();
        const rect header = rect::at(corner, math::vec2(std::max(0.0f, available_width()), height));
        // Painted and recorded, no item of its own: a press on it is the window's, which it moves.
        record_item item = {};
        item.kind = widget_kind::CONTAINER;
        item.id = widget_id(WINDOW_HEADER_KEY);
        item.bounds = header;
        item.fill = colour_token::HEAD;
        item.text = colour_token::STRONG;
        item.state = item_state_flags::VISIBLE;
        const painter paint = painter::window(mKit->record().add(item, WINDOW_HEADER_KEY));
        paint.fill(header, colour_token::HEAD, tokens.px(metric::RADIUS_GROUP), corner_flags::TOP);
        paint.fill(
          rect{math::vec2(header.min.x, header.max.y), math::vec2(header.max.x, header.max.y + line)},
          colour_token::LINE2
        );
        const f32 padding = tokens.px(metric::PAD_TAB);
        const math::vec2 closeSize = size_of(icon_button_size::HEADER, tokens);
        const f32 inset = std::floor((height - closeSize.y) * 0.5f);
        const rect close = rect::at(
          math::vec2(header.max.x - closeSize.x - inset, centre_in(header.min.y, height, closeSize.y)),
          closeSize
        );
        const rect title{
          math::vec2(header.min.x + padding, header.min.y),
          math::vec2(std::max(header.min.x + padding, close.min.x - tokens.px(metric::GAP_HEADER)), header.max.y)
        };
        paint.text_in(type_role::HEADING, title, colour_token::STRONG, mChrome->mTitle);
        {
            const layout_guard layout;
            const icon_button_props props = {
              .icon = "window.close",
              .label = "Close",
              .size = icon_button_size::HEADER,
              .iconSize = metric::ICON_TINY,
            };
            mCloseRequested = icon_button(WINDOW_CLOSE_KEY, props, close);
        }
        if (mWindow != nullptr) {
            start_lower(*mWindow, height + line);
        }
        // Escape closes the window unless something in it, or a popup, took the key: they are asked as the last frame
        // left them, since ImGui ends both before the window begins.
        const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        if (!mChrome->mKeysTaken && !popup && !ImGui::GetIO().WantTextInput &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            mCloseRequested = true;
        }
    }

    bool panel_shell::begin_side(f32 width, const math::vec2 &padding) {
        CONJURE_ASSERT(mBegun && mVisible && mOwnWindow, "begin_side runs in a visible window of its own");
        CONJURE_ASSERT(!mSideOpen && !mContentOpen, "a window's side column opens once, before its content");
        if (!mBegun || !mVisible || !mOwnWindow || mSideOpen || mContentOpen) {
            return false;
        }
        const token_set &tokens = mKit->tokens();
        const math::vec2 corner = layout_cursor();
        const math::vec2 extent(
          std::min(std::round(width * tokens.scale), std::max(1.0f, available_width())),
          std::max(1.0f, available_size().y)
        );
        const rect column = rect::at(corner, extent);
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const painter paint = painter::window();
        paint.fill(column, colour_token::SUNKEN, tokens.px(metric::RADIUS_GROUP), corner_flags::BOTTOM_LEFT);
        paint.fill(
          rect{math::vec2(column.max.x - line, column.min.y), column.max},
          colour_token::LINE2
        );
        mSideCorner = math::vec2(column.max.x, column.min.y);
        mSideOpen = true;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        const math::vec2 inset(std::round(padding.x * tokens.scale), std::round(padding.y * tokens.scale));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(inset.x, inset.y));
        const bool visible = ImGui::BeginChild(
          SIDE_CHILD,
          ImVec2(extent.x, extent.y),
          ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding,
          ImGuiWindowFlags_NoScrollbar
        );
        ImGui::PopStyleVar();
        if (ImGuiWindow *child = ImGui::GetCurrentWindowRead(); visible && child != nullptr) {
            detail::run_overlay_scrollbar(*child);
        }
        return visible;
    }

    void panel_shell::end_side() {
        CONJURE_ASSERT(mSideOpen, "end_side closes the column begin_side opened");
        if (!mSideOpen) {
            return;
        }
        mSideOpen = false;
        if (ImGuiWindow *child = ImGui::GetCurrentWindowRead(); child != nullptr && !child->SkipItems) {
            detail::paint_overlay_scrollbar(*child);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::SetCursorScreenPos(ImVec2(mSideCorner.x, mSideCorner.y));
    }

    void panel_shell::content_from_top() noexcept {
        mFromTop = true;
    }

    rect panel_shell::body() const noexcept {
        if (mWindow == nullptr || (!mVisible && docked_node(*mWindow) == nullptr)) {
            return {};
        }
        const ImVec2 start = mWindow->DC.CursorStartPos;
        const ImVec2 end = mWindow->ContentRegionRect.Max;
        return rect{math::vec2(start.x, start.y), math::vec2(end.x, end.y)};
    }

    bool panel_shell::header_action(std::string_view key, std::string_view icon, std::string_view label) {
        CONJURE_ASSERT(mBegun && mVisible, "header actions are added to a visible panel_shell");
        CONJURE_ASSERT(!mContentOpen, "header actions are added before begin_content");
        if (!mBegun || !mVisible || mContentOpen || mWindow == nullptr) {
            return false;
        }
        if (!mChromeOn) {
            // Without the dock chrome the action is an icon button in the body, so the panel keeps it.
            if (current() == nullptr) {
                return false;
            }
            icon_button_props props = {};
            props.icon = icon;
            props.label = label;
            props.size = icon_button_size::HEADER;
            props.iconSize = metric::ICON_SMALL;
            const bool pressed = icon_button(key, props);
            (void) tooltip(label);
            return pressed;
        }
        return submit_action(key, icon, label, std::nullopt);
    }

    bool panel_shell::header_checkbox(std::string_view key, std::string_view label, bool checked) {
        return mChromeOn && mVisible && submit_action(key, {}, label, checked);
    }

    bool panel_shell::header_dropdown(std::string_view key, std::string_view value, bool open, rect &anchor) {
        anchor = {};
        return mChromeOn && mVisible && submit_action(key, {}, value, std::nullopt, &anchor, open);
    }

    bool panel_shell::submit_action(
      std::string_view key,
      std::string_view icon,
      std::string_view label,
      std::optional<bool> checked,
      rect *anchor,
      bool open
    ) {
        rect bar = {};
        if (!action_bar(bar)) {
            return false;
        }
        const token_set &tokens = mKit->tokens();
        const f32 size = tokens.px(metric::HEADER_ACTION);
        math::vec2 extent = checked.has_value() ?
          measure(checkbox_props{.label = label}, mKit->metrics(), tokens) : math::vec2(size, size);
        const f32 right = bar.max.x - tokens.px(metric::PAD_CONTROL) - mActionWidth;
        const bool field = anchor != nullptr;
        if (field) {
            const f32 room = right - bar.min.x - mWindow->DockNode->TabBar->WidthAllTabs - tokens.px(metric::GAP_ROW);
            if (room < 64.0f * tokens.scale) {
                return false;
            }
            extent.x = std::min(room, std::round(188.0f * tokens.scale));
        }
        const math::vec2 corner(right - extent.x, centre_in(bar.min.y, bar.height(), extent.y));
        if (checked.has_value() && corner.x < bar.min.x + mWindow->DockNode->TabBar->WidthAllTabs) {
            return false;   // Keep the tab usable in a very narrow dock. The tab menu still has this choice.
        }
        const rect bounds = rect::at(corner, extent);
        mActionWidth += extent.x + tokens.px(metric::GAP_HEADER);

        header_action_state *state = nullptr;
        for (header_action_state &existing : mChrome->mActions) {
            if (existing.key == key) {
                state = &existing;
                break;
            }
        }
        if (state == nullptr) {
            state = &mChrome->mActions.emplace_back();
            state->key.assign(key);
        }
        state->checked = checked;
        state->dropdownOpen = field ? std::optional<bool>(open) : std::nullopt;
        if (checked.has_value() || field) {
            state->label.assign(label);
        }
        if (state->icon != icon) {
            state->icon.assign(icon);
        }

        // Into the dock host's tab bar, after its tabs and its title bar's own button: the action wins the hover by
        // ImGui's overlap rule. The host's layout is left as it was.
        ImGuiDockNode *node = mWindow->DockNode;
        if (!ImGui::DockNodeBeginAmendTabBar(node)) {
            return false;
        }
        bool pressed = false;
        {
            const layout_guard layout;
            const id_scope panel(mChrome->mRegistryName);
            const widget_kind kind = field ? widget_kind::DROPDOWN :
              (checked.has_value() ? widget_kind::CHECKBOX : widget_kind::ICON_BUTTON);
            widget_scope scope(key, bounds, detail::options_of(kind));
            detail::pointer_cursor(scope);
            mKit->record().append_text(scope.record_index(), label);
            pressed = scope.pressed();
            state->bounds = scope.bounds();
            state->look = scope.look();
            state->disabled = scope.disabled();
            state->frame = static_cast<u64>(ImGui::GetFrameCount());
            const colour_token fill = state->disabled ? colour_token::CLEAR : detail::GHOST_FILLS.pick(state->look);
            const colour_token ink = state->disabled ? colour_token::DISABLED_TEXT : colour_token::BODY_TEXT;
            if (anchor != nullptr) {
                *anchor = state->bounds;
                scope.describe(colour_token::SUNKEN, colour_token::CONTROL_LINE, colour_token::STRONG, type_role::BODY);
            } else if (checked.has_value()) {
                const auto background = *checked ? colour_token::ACCENT_FILL : colour_token::SUNKEN;
                scope.describe(background, colour_token::CONTROL_LINE, ink, type_role::BODY);
            } else {
                scope.describe(fill, colour_token::CLEAR, ink, type_role::CONTROL);
            }
        }
        // An icon alone says what it does in a tooltip, also while disabled, as each icon of the toolbar does: asked
        // here, while the action is the last item (ending the amend gives the panel's last item back).
        if (!checked.has_value()) {
            (void) tooltip(label);
        }
        ImGui::DockNodeEndAmendTabBar();
        return pressed;
    }

    void panel_shell::set_subject(u64 subject) {
        CONJURE_ASSERT(mBegun && mVisible && !mSideOpen, "a body is told its subject in a visible panel_shell");
        CONJURE_ASSERT(!mSubject && !mContentOpen, "a body has one subject, set before its content");
        if (!mBegun || !mVisible || mSideOpen || mContentOpen || mSubject) {
            return;
        }
        mSubject.emplace(subject);
    }

    bool panel_shell::begin_content() {
        return begin_content(0.0f);
    }

    bool panel_shell::begin_content(f32 bottomReserve) {
        CONJURE_ASSERT(mBegun && mVisible, "begin_content runs in a visible panel_shell");
        CONJURE_ASSERT(!mContentOpen, "a panel_shell opens its content once");
        if (!mBegun || !mVisible || mContentOpen) {
            return false;
        }
        f32 footer = 0.0f;
        if (const kit_context *kit = current(); kit != nullptr && (mFooter || mChrome->mFooterShown)) {
            footer = kit->tokens().px(metric::FOOTER) + kit->tokens().px(metric::LINE_WIDTH);
        }
        f32 height = -footer;
        if (std::isfinite(bottomReserve) && bottomReserve > 0.0f) {
            // A negative child size keeps at least four pixels, which would overlap a bar in a short panel.
            height = std::floor(ImGui::GetContentRegionAvail().y - footer - bottomReserve);
            if (height < 1.0f) {
                return false;
            }
        }
        mContentOpen = true;
        // A flush body keeps the panel's width while it scrolls: its scrollbar is the kit's, over its right edge
        // (ImGui reserves no gutter for a scrollbar it does not draw, and the wheel scrolls the child still).
        const bool overlaid = mFlush || mOwnWindow;
        const ImGuiWindowFlags flags = overlaid ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_None;
        ImGuiChildFlags childFlags = ImGuiChildFlags_NavFlattened;
        if (mOwnWindow) {
            // A window's page keeps its own space around what it shows.
            const f32 scale = mKit->tokens().scale;
            const ImVec2 padding(std::round(OWN_WINDOW_PADDING.x * scale), std::round(OWN_WINDOW_PADDING.y * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
            childFlags |= ImGuiChildFlags_AlwaysUseWindowPadding;
        }
        if (mFromTop) {
            ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
        }
        const bool visible = ImGui::BeginChild(CONTENT_CHILD, ImVec2(0.0f, height), childFlags, flags);
        if (mOwnWindow) {
            ImGui::PopStyleVar();
        }
        if (visible && overlaid) {
            mOverlaid = ImGui::GetCurrentWindowRead();
            if (mOverlaid != nullptr) {
                detail::run_overlay_scrollbar(*mOverlaid);
            }
        }
        return visible;
    }

    void panel_shell::footer(std::string_view start, std::string_view end) {
        mFooter = true;
        mChrome->mFooterStart.assign(start);
        mChrome->mFooterEnd.assign(end);
    }

    bool panel_shell::decorating() const noexcept {
        // begin() spells the window name, the tab's width, from the decoration: one set after it would be painted in
        // a tab never sized for it, frame after frame (the shell clears the decoration each frame).
        CONJURE_ASSERT(!mBegun, "a panel's tab decoration is published before panel_shell::begin (decorate())");
        return !mBegun;
    }

    bool panel_shell::action_bar(rect &bar) const {
        if (mWindow == nullptr || !docked_with_bar(*mWindow, bar)) {
            return false;
        }
        return mWindow->DockNode->VisibleWindow == mWindow;
    }

    void panel_shell::draw_footer() {
        kit_context *kit = current();
        if (kit == nullptr) {
            return;
        }
        const token_set &tokens = kit->tokens();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 padding = tokens.px(metric::PAD_CONTROL);
        // Under the content child, which kept the footer's height free (not where the cursor went after it, which is
        // an item spacing lower); otherwise after the body.
        math::vec2 origin = layout_cursor();
        f32 width = std::max(0.0f, available_width());
        if (mContentOpen) {
            const ImVec2 childMin = ImGui::GetItemRectMin();
            const ImVec2 childMax = ImGui::GetItemRectMax();
            origin = math::vec2(childMin.x, childMax.y);
            width = std::max(0.0f, childMax.x - childMin.x);
        }
        const rect area = rect::at(origin, math::vec2(width, tokens.px(metric::FOOTER) + line));
        widget_scope scope(FOOTER_KEY, area, detail::frame_options(widget_kind::CONTAINER));
        scope.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::FAINT, type_role::CAPTION);
        if (scope.visible()) {
            scope.paint().fill(rect{area.min, math::vec2(area.max.x, area.min.y + line)}, colour_token::LINE2);
        }
        // 'end' keeps its width, up to the whole footer; 'start' takes what is left and gives way with an ellipsis.
        const math::vec2 innerMin(area.min.x + padding, area.min.y + line);
        const rect inner{innerMin, math::vec2(area.max.x - padding, area.max.y)};
        const std::string_view start = mChrome->mFooterStart;
        const std::string_view end = mChrome->mFooterEnd;
        const f32 endText = end.empty() ? 0.0f : kit->metrics().measure(type_role::CAPTION, end).x;
        const f32 endWidth = std::min(endText, std::max(0.0f, inner.width()));
        const f32 startRight = end.empty() ? inner.max.x : inner.max.x - endWidth - tokens.px(metric::GAP_HEADER);
        label({start, type_role::CAPTION, colour_token::FAINT}, rect{inner.min, math::vec2(startRight, inner.max.y)});
        if (!end.empty()) {
            const rect endArea{math::vec2(inner.max.x - endWidth, inner.min.y), inner.max};
            label({end, type_role::CAPTION, colour_token::FAINT, text_align::RIGHT}, endArea);
        }
    }

    /*-----------------------------------------------------------------------*/
    // dock_chrome

    struct dock_chrome::hook_bridge {
        static void pre_new_frame(ImGuiContext *context, ImGuiContextHook *hook) {
            dock_chrome &chrome = *static_cast<dock_chrome *>(hook->UserData);
            chrome.mSwapped = false;
            ImGuiIO &io = context->IO;
            if (io.Fonts == nullptr || !io.Fonts->IsBuilt() || !(chrome.mBarHeight > 0.0f)) {
                return;
            }
            ImFont *font = find_chrome_font(*io.Fonts);
            if (font == nullptr || !ensure_chrome_glyphs(*font) || io.FontDefault == font) {
                // No chrome font, or another dock chrome on this context swapped it in first.
                return;
            }
            ImGuiStyle &style = context->Style;
            chrome.mSavedFont = io.FontDefault;
            chrome.mSavedFramePadding = math::vec2(style.FramePadding.x, style.FramePadding.y);
            chrome.mSavedItemInnerSpacing = math::vec2(style.ItemInnerSpacing.x, style.ItemInnerSpacing.y);
            chrome.mSavedWindowBorderSize = style.WindowBorderSize;
            io.FontDefault = font;
            style.FramePadding = ImVec2(0.0f, bar_padding(chrome.mBarHeight, *font));
            style.ItemInnerSpacing.x = 0.0f;
            style.WindowBorderSize = 0.0f;
            detail::enter_kit_submission();
            chrome.mSwapped = true;
        }

        static void post_new_frame(ImGuiContext *context, ImGuiContextHook *hook) {
            dock_chrome &chrome = *static_cast<dock_chrome *>(hook->UserData);
            // NewFrame carried out the undock requests: the windows are out of their nodes now.
            chrome.place_undocked();
            if (!chrome.mSwapped) {
                return;
            }
            chrome.mSwapped = false;
            detail::leave_kit_submission();
            ImGuiStyle &style = context->Style;
            context->IO.FontDefault = chrome.mSavedFont;
            style.FramePadding = ImVec2(chrome.mSavedFramePadding.x, chrome.mSavedFramePadding.y);
            style.ItemInnerSpacing = ImVec2(chrome.mSavedItemInnerSpacing.x, chrome.mSavedItemInnerSpacing.y);
            style.WindowBorderSize = chrome.mSavedWindowBorderSize;
            // NewFrame made the chrome font current: the rest of the frame starts on the default font.
            ImGui::SetCurrentFont(ImGui::GetDefaultFont());
        }

        static void shutdown(ImGuiContext *context, ImGuiContextHook *hook) {
            (void) context;
            // The context dies with its hooks: nothing is left to take off.
            dock_chrome &chrome = *static_cast<dock_chrome *>(hook->UserData);
            chrome.mContext = nullptr;
            chrome.mPreHook = 0;
            chrome.mPostHook = 0;
            chrome.mShutdownHook = 0;
            chrome.mSwapped = false;
            chrome.mUndocks.clear();
        }
    };

    dock_chrome::dock_chrome() = default;

    dock_chrome::~dock_chrome() {
        release();
    }

    void dock_chrome::begin_frame() {
        ImGuiContext *context = ImGui::GetCurrentContext();
        if (context == nullptr) {
            return;
        }
        if (const kit_context *kit = current(); kit != nullptr) {
            mBarHeight = kit->tokens().px(metric::TAB_BAR);
        }
        if (context == mContext) {
            return;
        }
        // A context of an earlier attach (a project switch makes a new one) lets go of the hooks first.
        release();
        ImGuiContextHook hook = {};
        hook.UserData = this;
        hook.Type = ImGuiContextHookType_NewFramePre;
        hook.Callback = &hook_bridge::pre_new_frame;
        mPreHook = ImGui::AddContextHook(context, &hook);
        hook.Type = ImGuiContextHookType_NewFramePost;
        hook.Callback = &hook_bridge::post_new_frame;
        mPostHook = ImGui::AddContextHook(context, &hook);
        hook.Type = ImGuiContextHookType_Shutdown;
        hook.Callback = &hook_bridge::shutdown;
        mShutdownHook = ImGui::AddContextHook(context, &hook);
        mContext = context;
        // Ctrl+Tab's window list shows window names, which are spacers (3.16.8).
        context->ConfigNavWindowingKeyNext = 0;
        context->ConfigNavWindowingKeyPrev = 0;
    }

    void dock_chrome::paint(std::span<const panel_chrome *const> panels) const {
        kit_context *kit = current();
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (kit == nullptr || context == nullptr) {
            return;
        }
        const u64 frame = static_cast<u64>(context->FrameCount);
        // The floating nodes the panels drawn this frame are in, each framed once (a node may hold several panels).
        std::array<const ImGuiDockNode *, MOST_FLOATING_NODES> floating = {};
        usize floatingCount = 0;
        for (const panel_chrome *chrome : panels) {
            if (chrome == nullptr || !chrome->spacer_name() || chrome->frame() != frame) {
                continue;
            }
            ImGuiWindow *window = ImGui::FindWindowByID(chrome->window_id());
            if (window == nullptr || window->LastFrameActive != context->FrameCount) {
                continue;
            }
            paint_panel(*kit, *window, *chrome, panels, frame);
            const ImGuiDockNode *node = docked_node(*window);
            const ImGuiDockNode *root = node != nullptr ? ImGui::DockNodeGetRootNode(const_cast<ImGuiDockNode *>(node))
                                                        : nullptr;
            if (root == nullptr || !root->IsFloatingNode()) {
                continue;
            }
            const auto end = floating.begin() + static_cast<std::ptrdiff_t>(floatingCount);
            if (std::find(floating.begin(), end, root) == end && floatingCount < floating.size()) {
                floating[floatingCount] = root;
                ++floatingCount;
            }
        }
        for (usize index = 0; index < floatingCount; ++index) {
            paint_floating_frame(*kit, *floating[index]);
        }
    }

    bool dock_chrome::undock(const panel_chrome &chrome) {
        ImGuiContext *context = ImGui::GetCurrentContext();
        if (context == nullptr || chrome.window_id() == 0) {
            return false;
        }
        ImGuiWindow *window = ImGui::FindWindowByID(chrome.window_id());
        if (window == nullptr || !undockable(*window)) {
            return false;
        }
        // A tab against two edges can land exactly over the tab it left. Use the same centre and
        // margins as a newly floated panel. Measure now, before ImGui limits the undocked size.
        ImGui::DockContextQueueUndockWindow(context, window);
        const kit_context *kit = current();
        const token_set fallback = {};
        const token_set &tokens = kit != nullptr ? kit->tokens() : fallback;
        const ImGuiViewport &viewport = *ImGui::GetMainViewport();
        const math::vec2 size(
          std::min(window->SizeFull.x / tokens.scale, FLOATING_PANEL_WIDTH),
          std::min(window->SizeFull.y / tokens.scale, FLOATING_PANEL_HEIGHT)
        );
        const rect place = first_floating_place(
          size,
          math::vec2(viewport.WorkPos.x, viewport.WorkPos.y),
          math::vec2(viewport.WorkSize.x, viewport.WorkSize.y),
          tokens
        );
        mUndocks.push_back({window->ID, place});
        return true;
    }

    bool dock_chrome::close(const panel_chrome &chrome) {
        if (ImGui::GetCurrentContext() == nullptr || chrome.window_id() == 0) {
            return false;
        }
        ImGuiWindow *window = ImGui::FindWindowByID(chrome.window_id());
        if (window == nullptr || window->DockNode == nullptr || window->DockNode->TabBar == nullptr) {
            return false;
        }
        ImGuiTabBar &tabs = *window->DockNode->TabBar;
        if (ImGui::TabBarFindTabByID(&tabs, window->TabId) == nullptr) {
            return false;
        }
        // ImGui's SetTabItemClosed for a docked window, by id (the name is spacers): the tab leaves the bar now, and
        // the node lets go of the window at its next update, before it lays the bar out, keeping the window's dock id.
        // A window that only stops being begun stays a tab for one more frame, which nothing decorates.
        ImGui::TabBarRemoveTab(&tabs, window->TabId);
        window->DockTabWantClose = true;
        return true;
    }

    bool dock_chrome::installed() const noexcept {
        return mContext != nullptr && mContext == ImGui::GetCurrentContext();
    }

    void dock_chrome::release() noexcept {
        mUndocks.clear();
        if (mContext == nullptr) {
            return;
        }
        ImGui::RemoveContextHook(mContext, mPreHook);
        ImGui::RemoveContextHook(mContext, mPostHook);
        ImGui::RemoveContextHook(mContext, mShutdownHook);
        mContext = nullptr;
        mPreHook = 0;
        mPostHook = 0;
        mShutdownHook = 0;
        mSwapped = false;
    }

    void dock_chrome::place_undocked() {
        if (mUndocks.empty()) {
            return;
        }
        for (const pending_undock &pending : mUndocks) {
            ImGuiWindow *window = ImGui::FindWindowByID(pending.window);
            // Still in a node (the request was dropped, or a dock came after it): the node places the window.
            if (window == nullptr || window->DockNode != nullptr) {
                continue;
            }
            const rect &place = pending.place;
            ImGui::SetWindowSize(window, ImVec2(place.width(), place.height()), ImGuiCond_Always);
            ImGui::SetWindowPos(window, ImVec2(place.min.x, place.min.y), ImGuiCond_Always);
            ImGui::FocusWindow(window, ImGuiFocusRequestFlags_UnlessBelowModal);
        }
        mUndocks.clear();
    }

    /*-----------------------------------------------------------------------*/
    // dockspace_scope

    dockspace_scope::dockspace_scope() {
        const kit_context *kit = current();
        ImFont *font = kit != nullptr ? current_chrome_font() : nullptr;
        if (font == nullptr) {
            return;
        }
        push_chrome(font, kit->tokens().px(metric::TAB_BAR));
        mActive = true;
    }

    dockspace_scope::~dockspace_scope() {
        if (!mActive) {
            return;
        }
        pop_chrome();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Property containers

    namespace {
        // A section's body padding at the top and the bottom, in pixels at 100 % (3.16.3: 8 10 10; the sides are
        // PAD_CONTROL).
        constexpr f32 SECTION_BODY_TOP = 8.0f;
        constexpr f32 SECTION_BODY_BOTTOM = 10.0f;

        // A subheading, in pixels at 100 %: the room between its line and its text, and the text's own line. A page's
        // group title is a line of its own height too, shorter than a row.
        constexpr f32 HEADING_TOP = 8.0f;
        constexpr f32 HEADING_LINE = 16.0f;
        constexpr f32 PAGE_GROUP_LINE = 20.0f;

        // How far a revealed row's highlight reaches past the row, in pixels at 100 %: across into the body's padding,
        // and down and up into half of the gap to its neighbours (which is 5).
        constexpr f32 REVEAL_BAND_ACROSS = 4.0f;
        constexpr f32 REVEAL_BAND_DOWN = 2.0f;

        // The id scopes of a section header's trailing parts and of a row's or group's marks, inside the section's,
        // row's or group's own. Row keys are member names or paths, which never start with '#', so no row meets them.
        constexpr std::string_view HEADER_PARTS_KEY = "#header";
        constexpr std::string_view MARKS_KEY = "#marks";
        constexpr std::string_view GRIP_KEY = "#label_grip";

        // What a property_grid keeps under its own id: the header the last single click landed on (0 for none), the
        // grid's height in the last frame, and whether a click that folded a section holds that height.
        constexpr std::string_view CLICKED_HEADER = "#clicked_header";
        constexpr std::string_view GRID_HEIGHT = "#grid_height";
        constexpr std::string_view HOLDS_HEIGHT = "#holds_height";

        // A section's chosen label width, under its width key's id (property_section_props::widthKey) in the grid's
        // scope: never the section's own id, which keeps its open state. The drag belongs to the strip that started
        // it; its starting width, like the chosen width, to the width key, so sections that share one drag together.
        constexpr const char *LABEL_WIDTH_KEY = "#label_width";
        constexpr const char *DRAG_OWNER = "#drag_owner";
        constexpr const char *DRAG_START = "#drag_start";
        // Whether the drag moved the width (#352).
        constexpr const char *DRAG_MOVED = "#drag_moved";

        // The pieces a section's divider line ran in, in the frame noted, under the section's id: how many, and each
        // one's top and bottom as offsets from the header's bottom (so a scroll, or a section above that opens or
        // closes, moves them with it). The next frame's strip lies over them.
        constexpr const char *ROWS_FRAME = "#rows_frame";
        constexpr const char *PIECE_COUNT = "#piece_count";
        constexpr const char *PIECE_TOP = "#piece_top";
        constexpr const char *PIECE_BOTTOM = "#piece_bottom";

        // A manual split allows shorter labels and three 40 px fields with their 15 px axis tags (3.16.12).
        constexpr f32 MIN_DRAG_LABEL = 48.0f;
        constexpr f32 MIN_DRAG_VALUES = 165.0f;

        /// <summary>
        /// A constant given at 100 % in pixels at the tokens' scale, rounded to whole pixels as the metrics are.
        /// </summary>
        [[nodiscard]] f32 scaled_px(f32 base, const token_set &tokens) noexcept {
            return std::round(base * tokens.scale);
        }

        /// <summary>
        /// The window's storage key of an edge ('name': PIECE_TOP or PIECE_BOTTOM) of a section's line piece 'index'.
        /// </summary>
        [[nodiscard]] u32 piece_key(const char *name, u32 sectionId, usize index) noexcept {
            const u32 at = static_cast<u32>(index);
            return ImHashStr(name, 0, ImHashData(&at, sizeof(at), sectionId));
        }

        /// <summary>
        /// From a row's label to its values in screen pixels: half of GAP_ROW, the divider's line, then PAD_CONTROL, as
        /// much room as the values have at the row's other end. Rows of a grid without a line keep it too.
        /// </summary>
        [[nodiscard]] f32 value_gap_px(const token_set &tokens) noexcept {
            return std::floor(tokens.px(metric::GAP_ROW) * 0.5f) + tokens.px(metric::LINE_WIDTH) +
              tokens.px(metric::PAD_CONTROL);
        }

        /// <summary>
        /// Where the divider's line stands after a label: half of GAP_ROW on, on a whole pixel.
        /// </summary>
        [[nodiscard]] f32 divider_x(const property_row_slots &slots, const token_set &tokens) noexcept {
            return std::floor(slots.label.max.x + tokens.px(metric::GAP_ROW) * 0.5f);
        }

        /// <summary>
        /// The room for a label in screen pixels after reserving the status, padding, gaps and values.
        /// </summary>
        [[nodiscard]] f32 label_room_px(f32 gridWidth, f32 values, const token_set &tokens) noexcept {
            return gridWidth - 2.0f * tokens.px(metric::PAD_CONTROL) - tokens.px(metric::ICON_STATUS) -
              tokens.px(metric::GAP_ROW) - value_gap_px(tokens) - scaled_px(values, tokens);
        }

        /// <summary>
        /// The row's slots given the resolved label width in screen pixels, including a user's narrower choice.
        /// </summary>
        [[nodiscard]] property_row_slots row_slots(const rect &row, const token_set &tokens, f32 width) noexcept {
            row_layout layout(tokens.px(metric::GAP_ROW));
            (void) layout.fixed(tokens.px(metric::ICON_STATUS));
            (void) layout.fixed(width);
            (void) layout.fill();
            const row_arrangement placed = layout.arrange(row.min.x, row.width());
            const auto box = [&placed, &row](usize index) noexcept {
                const slot_box slot = placed.box(index);
                return rect{math::vec2(slot.start, row.min.y), math::vec2(slot.end(), row.max.y)};
            };
            property_row_slots slots = {};
            slots.status = box(0);
            slots.label = box(1);
            slots.values = box(2);
            // Further from the label than the status column is, for the line between them.
            slots.values.min.x = std::min(slots.label.max.x + value_gap_px(tokens), slots.values.max.x);
            return slots;
        }

        /// <summary>
        /// Pushes a container's key on ImGui's id stack, as id_scope does: an empty key pushes what ImGui's empty label
        /// does, the current seed (ImGui would read an empty range as a zero-terminated string). Paired with PopID.
        /// </summary>
        void push_key(std::string_view key) {
            if (key.empty()) {
                ImGui::PushOverrideID(ImGui::GetCurrentWindowRead()->IDStack.back());
                return;
            }
            ImGui::PushID(key.data(), key.data() + key.size());
        }

        /// <summary>
        /// The open state of a section or group, kept in the window's state storage under its id as ImGui's tree
        /// nodes keep theirs; 'defaultOpen' until it is first toggled.
        /// </summary>
        [[nodiscard]] bool stored_open(u32 id, bool defaultOpen) {
            return ImGui::GetStateStorage()->GetInt(id, defaultOpen ? 1 : 0) != 0;
        }

        void store_open(u32 id, bool open) {
            ImGui::GetStateStorage()->SetInt(id, open ? 1 : 0);
        }

        /// <summary>
        /// True when an arrow key toggles the header the keyboard is on: Left closes an open one, Right opens a closed
        /// one, and the move is cancelled so the arrow does not also move the focus (ImGui's tree nodes).
        /// </summary>
        [[nodiscard]] bool arrow_toggles(u32 id, bool open) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            if (id == 0 || context.NavId != id) {
                return false;
            }
            const bool closes = context.NavMoveDir == ImGuiDir_Left && open;
            const bool opens = context.NavMoveDir == ImGuiDir_Right && !open;
            if (!closes && !opens) {
                return false;
            }
            ImGui::NavClearPreferredPosForAxis(ImGuiAxis_X);
            ImGui::NavMoveRequestCancel();
            return true;
        }

        /// <summary>
        /// The fills of a header or group row, ghosts on their surface ('rest'): the ghost's hovered fill under the
        /// pointer or the keyboard (as a menu row's), its held fill pressed (the one state rule, 3.16.12).
        /// </summary>
        [[nodiscard]] colour_token header_fill(colour_token rest, item_state_flags look) noexcept {
            if (has_flag(look, item_state_flags::HELD)) {
                return colour_token::GHOST_HELD;
            }
            if (has_flag(look, item_state_flags::HOVERED) || has_flag(look, item_state_flags::FOCUSED)) {
                return colour_token::GHOST_HOVERED;
            }
            return rest;
        }

        /// <summary>
        /// A pin toggle's props for a pin_state; 'highlighted' over a reveal's band (its faint outline takes muted).
        /// </summary>
        [[nodiscard]] pin_toggle_props pin_props_of(
          pin_state state,
          std::string_view label,
          bool highlighted
        ) noexcept {
            pin_toggle_props props = {};
            props.label = label;
            props.on = state == pin_state::PINNED;
            props.covered = state == pin_state::COVERED;
            props.partial = state == pin_state::PARTIAL;
            props.highlighted = highlighted;
            return props;
        }

        /// <summary>
        /// A square of 'size' centred in 'area', on whole pixels.
        /// </summary>
        [[nodiscard]] rect centred_square(const rect &area, f32 size) noexcept {
            const math::vec2 corner(
              centre_in(area.min.x, area.width(), size),
              centre_in(area.min.y, area.height(), size)
            );
            return rect::at(corner, math::vec2(size, size));
        }

        /// <summary>
        /// The longest default name of a pin (DEFAULT_PIN_PREFIX and what it names), in bytes: a longer one is cut at
        /// a character boundary, so a steady frame builds it without allocating.
        /// </summary>
        constexpr usize MAX_DEFAULT_PIN_NAME = 127;

        // The bytes of an offered pin's tooltip, which also says what the change dot in its place would.
        constexpr usize MAX_PIN_TOOLTIP = 512;

        /// <summary>
        /// What a pin given no label is called before the name of what it pins ("Persist Position").
        /// </summary>
        constexpr std::string_view DEFAULT_PIN_PREFIX = "Persist ";

        /// <summary>
        /// A pin's accessible name and tooltip: 'pinLabel', or, without one, "Persist <name>" written into 'buffer'
        /// (cut at a character boundary past MAX_DEFAULT_PIN_NAME bytes), so no pin is left without a name.
        /// </summary>
        [[nodiscard]] std::string_view pin_name(
          std::string_view pinLabel,
          std::string_view name,
          std::array<char, MAX_DEFAULT_PIN_NAME> &buffer
        ) noexcept {
            if (!pinLabel.empty()) {
                return pinLabel;
            }
            if (name.empty()) {
                // "Persist" alone, without the space that would lead a name.
                return DEFAULT_PIN_PREFIX.substr(0, DEFAULT_PIN_PREFIX.size() - 1);
            }
            usize length = std::min(DEFAULT_PIN_PREFIX.size() + name.size(), buffer.size());
            // Never part of a character: back off over its continuation bytes, then off its lead byte too.
            if (length < DEFAULT_PIN_PREFIX.size() + name.size()) {
                while (length > DEFAULT_PIN_PREFIX.size() &&
                       (static_cast<u8>(name[length - DEFAULT_PIN_PREFIX.size()]) & 0xC0u) == 0x80u) {
                    --length;
                }
            }
            std::copy(DEFAULT_PIN_PREFIX.begin(), DEFAULT_PIN_PREFIX.end(), buffer.begin());
            const usize copied = length - DEFAULT_PIN_PREFIX.size();
            std::copy_n(name.begin(), copied, buffer.begin() + static_cast<std::ptrdiff_t>(DEFAULT_PIN_PREFIX.size()));
            return std::string_view(buffer.data(), length);
        }

        /// <summary>
        /// Copies 'text' into 'buffer', cut at a character boundary where it does not fit; returns the bytes copied.
        /// </summary>
        template <usize Size>
        [[nodiscard]] usize cut_copy(std::string_view text, std::array<char, Size> &buffer) noexcept {
            usize length = std::min(text.size(), buffer.size());
            if (length < text.size()) {
                // Never part of a character: back off over its continuation bytes, then off its lead byte too.
                while (length > 0 && (static_cast<u8>(text[length]) & 0xC0u) == 0x80u) {
                    --length;
                }
            }
            std::copy_n(text.begin(), length, buffer.begin());
            return length;
        }

        /// <summary>
        /// The marks of a section's header: its trailing change dot in 'change' and its pin in 'pin', each with its
        /// tooltip, keyed "change" and "pin" in the current id scope (rows and group rows show theirs in the status
        /// column, submit_status). A pin without a label is named after what it pins, 'name' (pin_name); 'highlighted'
        /// while a reveal's band lies under it. True when the pin was pressed.
        /// </summary>
        bool submit_marks(
          const row_marks &marks,
          std::string_view pinLabel,
          std::string_view changeLabel,
          std::string_view name,
          const rect &change,
          const rect &pin,
          const token_set &tokens,
          bool highlighted
        ) {
            if (marks.changedByPlay && !change.empty()) {
                const f32 size = tokens.px(metric::DOT);
                dot({colour_token::PLAY, metric::DOT}, centred_square(change, size));
                if (!changeLabel.empty()) {
                    (void) tooltip(changeLabel);
                }
            }
            if (!marks.pinnable || pin.empty()) {
                return false;
            }
            std::array<char, MAX_DEFAULT_PIN_NAME> buffer = {};
            const std::string_view label = pin_name(pinLabel, name, buffer);
            const rect square = centred_square(pin, tokens.px(metric::PIN));
            const bool pressed = pin_toggle("pin", pin_props_of(marks.pin, label, highlighted), square);
            (void) tooltip(label);
            return pressed;
        }

        /// <summary>
        /// What a row's status column showed: its pin was pressed; the change of play is seen there (its dot, or the
        /// pin the row offers in the dot's place).
        /// </summary>
        struct status_shown {
            bool pressed = false;
            bool change = false;
        };

        /// <summary>
        /// True while a row with nothing pinned, 'area' on screen, offers its pin under the pointer (#420): the row can
        /// be pinned and takes input, and the pointer is over it with nothing on top and nothing else held or dragged.
        /// While 'pinId' is held it stays, wherever the pointer went: a pin that goes away under the button never
        /// presses.
        /// </summary>
        [[nodiscard]] bool offers_pin(const row_marks &marks, const rect &area, u32 pinId) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            if (!marks.pinnable || marks.pin != pin_state::OFF ||
                (context.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0) {
                return false;
            }
            return context.ActiveId == pinId ||
              (ImGui::IsWindowHovered() &&
               ImGui::IsMouseHoveringRect(ImVec2(area.min.x, area.min.y), ImVec2(area.max.x, area.max.y)));
        }

        /// <summary>
        /// The status column of a property row or a group row (3.16.5, editor UX round 2 item 14a) in 'status' (the
        /// column by the row's first line), keyed "pin" in the current id scope: while marks.pin is not OFF the pin,
        /// ICON_STATUS in persist (the filled persist.pin PINNED or COVERED, persist.pin.outline PARTIAL) on no fill,
        /// a PIN_TOGGLE named and tipped by 'pinLabel' (or after 'name', pin_name) that a click or the keyboard presses
        /// unless COVERED, where it is passive. While it is OFF and the pointer is over the row, 'area' (offers_pin,
        /// #420), the outline pin, for the pointer alone (never a stop of the keyboard's, as it comes and goes): faint,
        /// muted under the pointer and on a reveal's band ('lit'); it takes the play dot's place, so its tooltip says
        /// what the dot's does as well. Otherwise the play dot (DOT, centred) when marks.changedByPlay, tipped by
        /// 'changeLabel'; otherwise nothing.
        /// </summary>
        status_shown submit_status(
          const row_marks &marks,
          std::string_view pinLabel,
          std::string_view changeLabel,
          std::string_view name,
          const rect &area,
          const rect &status,
          const token_set &tokens,
          bool lit
        ) {
            status_shown shown = {};
            if (status.empty()) {
                return shown;
            }
            const bool offered = offers_pin(marks, area, widget_id("pin"));
            if (marks.pin == pin_state::OFF && !offered) {
                if (marks.changedByPlay) {
                    const f32 size = tokens.px(metric::DOT);
                    dot({colour_token::PLAY, metric::DOT}, centred_square(status, size));
                    if (!changeLabel.empty()) {
                        (void) tooltip(changeLabel);
                    }
                    shown.change = true;
                }
                return shown;
            }
            // The offered pin stands for the dot it hides: the header above must not take the change over meanwhile.
            shown.change = offered && marks.changedByPlay;
            std::array<char, MAX_DEFAULT_PIN_NAME> buffer = {};
            const std::string_view label = pin_name(pinLabel, name, buffer);
            const bool covered = marks.pin == pin_state::COVERED || marks.pinDisabled;
            {
                const disabled_scope disabledPin(marks.pinDisabled);
                // A covered pin changes only through the wider pin that keeps its target: passive, as it never presses.
                widget_options options = detail::options_of(widget_kind::PIN_TOGGLE, covered);
                options.focusable = !covered && !offered;
                widget_scope scope("pin", status, options);
                detail::pointer_cursor(scope, !covered);
                shown.pressed = scope.pressed() && !covered;
                scope.kit().record().append_text(scope.record_index(), label);
                colour_token ink = scope.disabled() ? colour_token::DISABLED_TEXT : colour_token::PERSIST;
                if (offered && !marks.pinDisabled) {
                    // A header's pin with nothing pinned: a faint hint, muted where it is pointed at or on a band.
                    const bool pointed = (scope.look() & (item_state_flags::HOVERED | item_state_flags::HELD)) !=
                      item_state_flags::NONE;
                    ink = pointed || lit ? colour_token::MUTED : colour_token::FAINT;
                }
                scope.describe(colour_token::CLEAR, colour_token::CLEAR, ink, type_role::BODY);
                if (scope.visible()) {
                    const painter paint = scope.paint();
                    const f32 size = tokens.px(metric::ICON_STATUS);
                    const rect square = centred_square(status, size);
                    const bool outline = offered || marks.pin == pin_state::PARTIAL;
                    const std::string_view icon = outline ? std::string_view("persist.pin.outline")
                                                          : std::string_view("persist.pin");
                    paint.icon(icon, square.min, size, ink);
                    detail::focus_ring(paint, scope.look(), square, tokens.px(metric::RADIUS_FIELD));
                }
            }
            if (!shown.change || changeLabel.empty()) {
                (void) tooltip(label);
            } else if (tooltip_due()) {
                // Pointing at the dot points at the row, so the dot's own text shows here, under the pin's.
                std::array<char, MAX_PIN_TOOLTIP> text = {};
                const char *end = std::format_to_n(text.data(), std::ssize(text), "{}\n{}", label, changeLabel).out;
                show_tooltip(std::string_view(text.data(), end));
            }
            return shown;
        }

        /// <summary>
        /// The ink of a row's or group row's label (3.16.12, editor UX round 2 item 14b): persist while its status
        /// column shows a pin, else text where the value is not its default, muted otherwise; on a reveal's band
        /// ('lit') text, and a pinned label keeps persist there only where persist reads on persistSoft at
        /// MIN_TEXT_CONTRAST; disabled text in a disabled scope.
        /// </summary>
        [[nodiscard]] colour_token row_label_ink(
          const row_marks &marks,
          bool lit,
          bool disabled,
          const token_set &tokens
        ) noexcept {
            if (disabled) {
                return colour_token::DISABLED_TEXT;
            }
            if (marks.pin != pin_state::OFF) {
                const f64 onBand = theme_contrast_ratio(
                  tokens.colour(colour_token::PERSIST),
                  tokens.colour(colour_token::PERSIST_SOFT)
                );
                return lit && onBand < MIN_TEXT_CONTRAST ? colour_token::BODY_TEXT : colour_token::PERSIST;
            }
            return lit || marks.differs ? colour_token::BODY_TEXT : colour_token::MUTED;
        }

        /// <summary>
        /// A property's label in its slot: one line, ellipsis after the last complete character that fits.
        /// </summary>
        void paint_property_label(const painter &paint, const rect &slot, colour_token ink, std::string_view text) {
            paint.text_in(type_role::BODY, slot, ink, text);
        }

        /// <summary>
        /// Where the pointer rests to read a label its slot cuts: the slot; or 'column', the row's whole label column
        /// with the indent and a group's chevron, where the slot is too narrow for even the ellipsis (deep groups in a
        /// narrow column), as nothing of the label shows to point at.
        /// </summary>
        [[nodiscard]] rect property_label_target(const rect &slot, const rect &column, const text_metrics &metrics) {
            return slot.width() < metrics.measure(type_role::BODY, detail::LOG_ELLIPSIS).x ? column : slot;
        }

        /// <summary>
        /// The keys a row keeps its last rectangle under in the window's state storage, from its id: the frame it was
        /// drawn in, then its corners; and the owner its Alt + click claims the left button as (never the id of the
        /// row's own item, which a group presses with: a claim must keep the click from it too).
        /// </summary>
        struct row_rect_keys {
            ImGuiID owner = 0;
            ImGuiID frame = 0;
            ImGuiID minX = 0;
            ImGuiID minY = 0;
            ImGuiID maxX = 0;
            ImGuiID maxY = 0;
        };

        [[nodiscard]] row_rect_keys row_rect_keys_of(u32 id) noexcept {
            return {
              ImHashStr("#alt_pin", 0, id),
              ImHashStr("#row_frame", 0, id),
              ImHashStr("#row_min_x", 0, id),
              ImHashStr("#row_min_y", 0, id),
              ImHashStr("#row_max_x", 0, id),
              ImHashStr("#row_max_y", 0, id),
            };
        }

        /// <summary>
        /// True in the frame the right button is released over 'area' after it went down there too: a header, a row or
        /// a group asks for its menu then. An active item stops it (a drag asks for nothing), but not a text being
        /// typed: the menu opens, and the field lets go of its text as after a click elsewhere. Whether something lies
        /// over the area is the caller's to ask.
        /// </summary>
        [[nodiscard]] bool menu_clicked(const rect &area) {
            if (!ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                return false;
            }
            if (ImGui::GetCurrentContext()->ActiveId != 0 && !require_kit().edits().typing_area().has_value()) {
                return false;
            }
            const ImGuiIO &io = ImGui::GetIO();
            const ImVec2 pressedAt = io.MouseClickedPos[ImGuiMouseButton_Right];
            return area.contains(math::vec2(io.MousePos.x, io.MousePos.y)) &&
              area.contains(math::vec2(pressedAt.x, pressedAt.y));
        }

        /// <summary>
        /// menu_clicked() for a property row or a group of rows, whose lines are 'bounds': everywhere right of its
        /// status column (whose marks have clicks of their own), a nested row's indent as well, with nothing over the
        /// window there.
        /// </summary>
        [[nodiscard]] bool row_menu_clicked(const rect &bounds, const rect &status) {
            return menu_clicked(rect{math::vec2(status.max.x, bounds.min.y), bounds.max}) &&
              ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        }

        /// <summary>
        /// The Alt + left click of a row or group row (editor UX round 2 item 14d), in its constructor before anything
        /// of the row is submitted. A 'pinnable' row's click is hit-tested against the row's rectangle of the frame
        /// before (every value line; 'first', the row's first line, in a frame that follows none of the row's), and
        /// this frame's 'bounds' are kept for the next; a row that is not pinnable keeps nothing (the window's storage
        /// is never pruned) and is hit-tested against 'bounds'. Either is clipped to the window, with the window
        /// hovered. A hit never lets the Alt release move the keyboard to the menu layer. A hit on a pinnable row
        /// claims the left button for the row until it is released (and in the frame of the release, when the lock has
        /// lapsed), so no value acts on the press, a drag or the release, and returns the click's point; otherwise
        /// nullopt (an ordinary click).
        /// </summary>
        [[nodiscard]] std::optional<math::vec2> claim_alt_click(
          u32 id,
          const rect &bounds,
          const rect &first,
          bool pinnable
        ) {
            if (id == 0) {
                return std::nullopt;
            }
            ImGuiContext &context = *ImGui::GetCurrentContext();
            ImGuiStorage &storage = *ImGui::GetStateStorage();
            const row_rect_keys keys = row_rect_keys_of(id);
            rect hit = bounds;
            if (pinnable) {
                const int frame = ImGui::GetFrameCount();
                hit = first;
                if (storage.GetInt(keys.frame, -1) == frame - 1) {
                    hit = rect{
                      math::vec2(storage.GetFloat(keys.minX), storage.GetFloat(keys.minY)),
                      math::vec2(storage.GetFloat(keys.maxX), storage.GetFloat(keys.maxY)),
                    };
                }
                storage.SetInt(keys.frame, frame);
                storage.SetFloat(keys.minX, bounds.min.x);
                storage.SetFloat(keys.minY, bounds.min.y);
                storage.SetFloat(keys.maxX, bounds.max.x);
                storage.SetFloat(keys.maxY, bounds.max.y);
            }

            const bool disabled = (context.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
            const bool clicked = !disabled && context.IO.KeyAlt &&
              ImGui::IsMouseClicked(ImGuiMouseButton_Left, ImGuiInputFlags_None, keys.owner) &&
              ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
              ImGui::IsMouseHoveringRect(ImVec2(hit.min.x, hit.min.y), ImVec2(hit.max.x, hit.max.y));
            if (!clicked) {
                // The release of a claimed click: ImGui lifts the lock in the frame the button comes up, so the row
                // holds it for that frame too and no value sees the release.
                if (pinnable && context.IO.MouseReleased[ImGuiMouseButton_Left] &&
                    ImGui::GetKeyOwner(ImGuiKey_MouseLeft) == keys.owner) {
                    ImGui::SetKeyOwner(ImGuiKey_MouseLeft, keys.owner, ImGuiInputFlags_LockThisFrame);
                }
                return std::nullopt;
            }
            // Alt pressed and released around a click on a row is no menu-bar toggle (ImGui's Alt tap).
            context.NavWindowingToggleLayer = false;
            if (!pinnable) {
                return std::nullopt;
            }
            ImGui::SetKeyOwner(ImGuiKey_MouseLeft, keys.owner, ImGuiInputFlags_LockUntilRelease);
            const ImVec2 at = context.IO.MouseClickedPos[ImGuiMouseButton_Left];
            return math::vec2(at.x, at.y);
        }

        /// <summary>
        /// True while the pointer is in the field being typed in, where a Shift + click is the text's own.
        /// </summary>
        [[nodiscard]] bool pointer_in_typing() {
            const std::optional<rect> typing = require_kit().edits().typing_area();
            const ImVec2 at = ImGui::GetIO().MousePos;
            return typing.has_value() && typing->contains(math::vec2(at.x, at.y));
        }

        /// <summary>
        /// Whether a right click on a row or group ('valueClicks') copies its value rather than open its menu: Shift is
        /// held, and the pointer is not in the field being typed in.
        /// </summary>
        [[nodiscard]] bool right_click_copies(bool valueClicks) {
            return valueClicks && ImGui::GetIO().KeyShift && !pointer_in_typing();
        }

        /// <summary>
        /// The Shift + left click of a row or group that takes a paste, in its constructor before anything of it is
        /// submitted. The press over 'area' (the row right of its status column) claims the left button for the row, so
        /// no value acts on it. Only a number field takes it back (edit_number, through edit_session::paste_row), as a
        /// drag with Shift held scrubs it ten times as fast. True in the frame the button is released over the row
        /// without having moved past the drag threshold. A press in the field being typed in, or one another item took
        /// first (the divider), is not the row's.
        /// </summary>
        [[nodiscard]] bool claim_paste_click(u32 id, const rect &area, std::string_view target) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            if (id == 0 || (context.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0) {
                return false;
            }
            const ImGuiIO &io = context.IO;
            edit_session &edits = require_kit().edits();
            // Keep the row's own id stable for reveals. Only a held click belongs to particular objects.
            if (!target.empty()) {
                id = ImHashData(target.data(), target.size(), id);
            }
            const ImGuiID owner = ImHashStr("#paste_click", 0, id);
            const bool over = area.contains(math::vec2(io.MousePos.x, io.MousePos.y)) &&
              ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            const bool shiftAlone = io.KeyShift && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper;
            if (shiftAlone && over && !pointer_in_typing() &&
                ImGui::IsMouseClicked(ImGuiMouseButton_Left, ImGuiInputFlags_None, owner)) {
                ImGui::SetKeyOwner(ImGuiKey_MouseLeft, owner, ImGuiInputFlags_LockUntilRelease);
                edits.press_to_paste(id);
                return false;
            }
            if (edits.paste_row() != id || !io.MouseReleased[ImGuiMouseButton_Left]) {
                return false;
            }
            if (ImGui::GetKeyOwner(ImGuiKey_MouseLeft) == owner) {
                // The lock ends in the frame of the release: held for it too, no value sees the release.
                ImGui::SetKeyOwner(ImGuiKey_MouseLeft, owner, ImGuiInputFlags_LockThisFrame);
            }
            const f32 threshold = io.MouseDragThreshold * detail::DRAG_THRESHOLD_FACTOR;
            return over && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left, threshold);
        }
    }

    std::string_view to_string(pin_state state) noexcept {
        switch (state) {
            case pin_state::OFF:
                return "off";
            case pin_state::PINNED:
                return "pinned";
            case pin_state::COVERED:
                return "covered";
            case pin_state::PARTIAL:
                return "partial";
            default:
                return {};
        }
    }

    f32 reveal_strength(f64 elapsed) noexcept {
        if (std::isnan(elapsed)) {
            return 0.0f;
        }
        const f64 hold = static_cast<f64>(REVEAL_HOLD_SECONDS);
        if (elapsed <= hold) {
            return 1.0f;
        }
        const f64 fade = static_cast<f64>(REVEAL_FADE_SECONDS);
        const f64 left = 1.0 - (elapsed - hold) / fade;
        return static_cast<f32>(std::clamp(left, 0.0, 1.0));
    }

    /*-----------------------------------------------------------------------*/
    // property_reveal

    property_reveal::property_reveal() = default;

    property_reveal::~property_reveal() = default;

    void property_reveal::request(std::string_view section, std::string_view row) {
        mSection.assign(section);
        mRow.assign(row);
        mMisses = 0;
        mPending = true;
    }

    void property_reveal::cancel() noexcept {
        mPending = false;
        mMisses = 0;
        mHighlight = 0;
    }

    f32 property_reveal::strength(u32 id, f64 now) const noexcept {
        if (id == 0 || id != mHighlight) {
            return 0.0f;
        }
        return reveal_strength(now - mStart);
    }

    bool property_reveal::wants_section(std::string_view key) const noexcept {
        return mPending && mSection == key;
    }

    bool property_reveal::wants_row(std::string_view key) const noexcept {
        return mPending && !mRow.empty() && mRow == key;
    }

    bool property_reveal::passes_through(std::string_view groupKey) const noexcept {
        if (!mPending || groupKey.empty() || mRow.size() <= groupKey.size() || !mRow.starts_with(groupKey)) {
            return false;
        }
        // The row's key extends the group's as a path does: a member ("/x", ".x") or an element ("[0]").
        const char next = mRow[groupKey.size()];
        return next == '/' || next == '.' || next == '[';
    }

    void property_reveal::meet(u32 id) noexcept {
        mPending = false;
        mMisses = 0;
        mHighlight = id;
        mStart = ImGui::GetTime();
    }

    /*-----------------------------------------------------------------------*/
    // Rows (pure)

    f32 property_label_width(f32 labelWidth, const token_set &tokens) noexcept {
        const f32 least = tokens.px(metric::LABEL_WIDTH);
        if (!std::isfinite(labelWidth)) {
            return least;
        }
        return std::max(least, std::round(labelWidth * tokens.scale));
    }

    f32 property_label_room(f32 gridWidth, const token_set &tokens) noexcept {
        const f32 scale = tokens.scale > 0.0f ? tokens.scale : 1.0f;
        const f32 least = tokens.px(metric::LABEL_WIDTH) / scale;
        if (!std::isfinite(gridWidth)) {
            return least;
        }
        const f32 room = label_room_px(gridWidth, PROPERTY_VALUES_WIDTH, tokens);
        return std::max(least, std::floor(room / scale));
    }

    property_row_slots arrange_property_row(const rect &row, const token_set &tokens, f32 labelWidth) noexcept {
        return row_slots(row, tokens, property_label_width(labelWidth, tokens));
    }

    /*-----------------------------------------------------------------------*/
    // property_grid

    property_grid::property_grid(std::string_view key, const property_grid_props &props) :
        mKit(&require_kit()),
        mReveal(props.reveal),
        mLabelWidth(property_label_width(props.labelWidth, mKit->tokens())),
        mPinColumn(props.pinColumn && !props.page),
        mRuleNext(props.firstRule),
        mPage(props.page) {
        CONJURE_ASSERT(!key.empty(), "a property_grid needs a key");
        mLeft = layout_cursor().x;
        mTop = layout_cursor().y;
        const bool sized = props.width > 0.0f && std::isfinite(props.width);
        mWidth = sized ? props.width : std::max(0.0f, available_width());
        push_key(key);
        // A section may have its own fold scope. The two clicks and the height hold belong to the whole grid.
        mClickedKey = widget_id(CLICKED_HEADER);
        mHoldKey = widget_id(HOLDS_HEIGHT);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            ImGui::GetIO().MouseClickedCount[ImGuiMouseButton_Left] == 1) {
            // A first click, wherever it lands: no header has it yet (property_section::open_requested).
            ImGui::GetStateStorage()->SetInt(mClickedKey, 0);
        }
        if (mPage) {
            mLabelWidth = scaled_px(PAGE_LABEL, mKit->tokens());
        } else if (props.resizable) {
            // The bounds of a section's dragged width; a narrowed panel clamps what is shown, and keeps the choice
            // for when the panel grows again.
            const token_set &tokens = mKit->tokens();
            mResizable = true;
            mLeastLabel = scaled_px(MIN_DRAG_LABEL, tokens);
            mMostLabel = std::max(tokens.px(metric::LABEL_WIDTH), label_room_px(mWidth, MIN_DRAG_VALUES, tokens));
            mLabelWidth = std::clamp(mLabelWidth, mLeastLabel, mMostLabel);
            mPersistScope = props.persistScope;
        }
        // The sections and blocks stack exactly: the kit's own gaps, none of ImGui's.
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    }

    property_grid::~property_grid() {
        hold_height();
        ImGui::PopStyleVar();
        ImGui::PopID();
        if (mReveal == nullptr || !mReveal->mPending || mMet) {
            return;
        }
        ++mReveal->mMisses;
        if (mReveal->mMisses >= REVEAL_PATIENCE) {
            mReveal->mPending = false;
        }
    }

    bool property_grid::note_header_click(u32 section, bool folded) {
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const int clicks = ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left];
        if (clicks == 1) {
            state.SetInt(mClickedKey, std::bit_cast<int>(section));
            if (folded) {
                state.SetBool(mHoldKey, true);
            }
            return false;
        }
        return clicks == 2 && std::bit_cast<u32>(state.GetInt(mClickedKey)) == section;
    }

    void property_grid::hold_height() {
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const u32 heightKey = widget_id(GRID_HEIGHT);
        const f32 height = layout_cursor().y - mTop;
        f32 room = 0.0f;
        if (state.GetBool(mHoldKey)) {
            const ImGuiIO &io = ImGui::GetIO();
            const f64 sinceClick = ImGui::GetTime() - io.MouseClickedTime[ImGuiMouseButton_Left];
            // Held on while the button is down: the second click counts where it is released.
            if (sinceClick <= static_cast<f64>(io.MouseDoubleClickTime) || io.MouseDown[ImGuiMouseButton_Left]) {
                // How far the window would scroll by itself once it is this much shorter than in the last frame.
                const f32 shorter = std::max(0.0f, state.GetFloat(heightKey) - height);
                room = std::clamp(ImGui::GetScrollY() - (ImGui::GetScrollMaxY() - shorter), 0.0f, shorter);
            } else {
                state.SetBool(mHoldKey, false);
            }
        }
        if (room > 0.0f) {
            ImGui::ItemSize(ImVec2(0.0f, room));
        }
        state.SetFloat(heightKey, height + room);
    }

    f32 property_grid::label_width() const noexcept {
        return mLabelWidth;
    }

    bool property_grid::reveal(std::string_view key, const rect &bounds) {
        if (mReveal == nullptr || key.empty()) {
            return false;
        }
        const u32 id = widget_id(key);
        if (mReveal->wants_section(key) && mReveal->mRow.empty()) {
            scroll_to(bounds);
            mReveal->meet(id);
            mMet = true;
        }
        if (mReveal->strength(id, ImGui::GetTime()) <= 0.0f) {
            return false;
        }
        paint_highlight(bounds, id);
        return true;
    }

    bool property_grid::section_open(std::string_view key, bool defaultOpen) const {
        if (key.empty()) {
            return false;
        }
        // The section's id in the grid's scope, which the grid pushed: the id its header takes.
        if (stored_open(widget_id(key), defaultOpen)) {
            return true;
        }
        return mReveal != nullptr && mReveal->wants_section(key);
    }

    void property_grid::scroll_to(const rect &bounds) const {
        ImGuiWindow *window = ImGui::GetCurrentWindowRead();
        if (window == nullptr || bounds.empty()) {
            return;
        }
        // Into view only when it is not (then centred), so a target already shown does not jump.
        const ImRect area(ImVec2(bounds.min.x, bounds.min.y), ImVec2(bounds.max.x, bounds.max.y));
        ImGui::ScrollToRect(window, area, ImGuiScrollFlags_KeepVisibleEdgeX | ImGuiScrollFlags_KeepVisibleCenterY);
    }

    void property_grid::paint_highlight(const rect &bounds, u32 id) const {
        if (mReveal == nullptr) {
            return;
        }
        const f32 strength = mReveal->strength(id, ImGui::GetTime());
        if (strength <= 0.0f) {
            return;
        }
        // The persist tone, fading: the colour of a token with its alpha taken down, never a literal.
        theme_colour band = mKit->tokens().colour(colour_token::PERSIST_SOFT);
        band.a = static_cast<u8>(std::lround(static_cast<f32>(band.a) * strength));
        painter::window().fill_colour(bounds, band, mKit->tokens().px(metric::RADIUS_FIELD));
    }

    bool property_grid::lit(u32 id) const {
        return mReveal != nullptr && mReveal->strength(id, ImGui::GetTime()) > 0.0f;
    }

    /*-----------------------------------------------------------------------*/
    // property_section

    property_section::property_section(
      property_grid &grid,
      std::string_view key,
      const property_section_props &props
    ) :
        mGrid(&grid),
        mKit(&require_kit()) {
        const token_set &tokens = mKit->tokens();
        const text_metrics &metrics = mKit->metrics();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 padding = tokens.px(metric::PAD_CONTROL);
        const f32 gap = tokens.px(metric::GAP_HEADER);
        mTop = save_layout_state();
        if (grid.mPage) {
            open_page(key, props);
            return;
        }
        const math::vec2 top = layout_cursor();
        const f32 left = grid.mLeft;
        const f32 right = grid.mLeft + grid.mWidth;
        // The line above, unless the grid's first section lies under a rule already (property_grid_props::firstRule).
        const f32 rule = grid.mRuleNext ? line : 0.0f;
        grid.mRuleNext = true;
        mHeader = rect{math::vec2(left, top.y + rule), math::vec2(right, top.y + rule + tokens.px(metric::HEADER))};
        mBottom = mHeader.max.y;
        mId = widget_id(key);
        mLabelWidth = grid.mLabelWidth;
        const std::string_view widthName = props.widthKey.empty() ? key : props.widthKey;
        if (grid.mResizable) {
            if (props.initialLabelWidth > 0.0f) {
                mLabelWidth = std::min(property_label_width(props.initialLabelWidth, tokens), grid.mMostLabel);
            }
            // The width key's id in the grid's scope, which the grid pushed (the section's own id when it has none).
            resolve_width(props.widthKey.empty() ? mId : widget_id(props.widthKey), widthName);
        }
        property_reveal *reveal = grid.mReveal;
        mRevealHere = reveal != nullptr && reveal->wants_section(key);
        mOpen = stored_open(mId, props.defaultOpen);
        if (mRevealHere && !mOpen) {
            // Opened on the way to a revealed row, and kept open.
            mOpen = true;
            store_open(mId, true);
        }

        // The header repeats what its rows show only while they are hidden (3.16.12, the mockup's Transform): the
        // change dot and a PARTIAL pin's persist outline show on a collapsed section; open, the rows inside carry their
        // own dots and lit pins, and the header's pin is drawn plain (pressing it still pins the whole component). An
        // open section's dot waits for its rows: drawn as the section ends when none of them drew one (a section of no
        // rows, or a change no row shows), so a change never goes unmarked.
        row_marks marks = props.marks;
        if (mOpen) {
            marks.changedByPlay = false;
            if (marks.pin == pin_state::PARTIAL) {
                marks.pin = pin_state::OFF;
            }
        }

        // The pin, change dot, and tag sit at the right. The switch stays beside the title even during Play.
        f32 trailing = right - padding;
        const auto take_trailing = [this, &trailing, gap](f32 width) {
            const f32 start = trailing - width;
            trailing = start - gap;
            return rect{math::vec2(start, mHeader.min.y), math::vec2(start + width, mHeader.max.y)};
        };
        rect pin = {};
        rect change = {};
        rect check = {};
        rect tag = {};
        // The pin only while pins exist (play): the rows show theirs in their status columns, the header at its edge.
        if (marks.pinnable && grid.mPinColumn) {
            pin = take_trailing(tokens.px(metric::PIN));
        }
        // The dot's place is kept open or collapsed, so the title and tag do not move as the section toggles.
        if (props.marks.changedByPlay) {
            change = take_trailing(tokens.px(metric::DOT));
        }
        if (mOpen && props.marks.changedByPlay) {
            mLateDot = true;
            mChange = change;
            mChangeLabelLength = cut_copy(props.changeLabel, mChangeLabel);
        }
        const f32 iconSpace = props.icon.empty() ? 0.0f : tokens.px(metric::ICON) + gap;
        f32 titleStart = left + padding + tokens.px(metric::ICON_TINY) + gap + iconSpace;
        if (props.checked.has_value()) {
            const f32 width = tokens.px(metric::CHECKBOX);
            check = rect{math::vec2(titleStart, mHeader.min.y), math::vec2(titleStart + width, mHeader.max.y)};
            titleStart = check.max.x + gap;
        }
        const f32 warning = props.problem ? tokens.px(metric::ICON) + tokens.px(metric::GAP_ROW) : 0.0f;
        if (!props.tag.empty()) {
            f32 width = metrics.measure(type_role::MONO, props.tag).x;
            if (props.keepTitle || props.checked.has_value()) {
                // Share the remaining space with a long namespace, keeping a short title whole.
                const f32 room = std::max(0.0f, trailing - gap - titleStart - warning);
                const f32 title = std::min(metrics.measure(type_role::HEADING, props.title).x, room * 0.5f);
                width = std::min(width, room - title);
            }
            if (width > 0.0f) {
                tag = take_trailing(width);
            }
        }

        // The line above, structural.
        if (rule > 0.0f) {
            const painter window = painter::window();
            window.fill(rect{math::vec2(left, top.y), math::vec2(right, top.y + rule)}, colour_token::LINE2);
        }

        if (mRevealHere && reveal->mRow.empty()) {
            grid.scroll_to(mHeader);
            reveal->meet(mId);
            grid.mMet = true;
        }

        // The header: a ghost on head, which the trailing parts overlap (submitted after it, they take the hover).
        {
            widget_options options = detail::options_of(widget_kind::SECTION);
            options.allowOverlap = true;
            widget_scope scope(key, mHeader, options);
            const auto mouse = ImGui::GetIO().MousePos;
            const bool onSwitch = props.checked.has_value() && check.contains(math::vec2(mouse.x, mouse.y));
            const bool pressed = scope.pressed() && !(onSwitch && ImGui::IsMouseReleased(ImGuiMouseButton_Left));
            if (pressed || (!scope.disabled() && arrow_toggles(scope.id(), mOpen))) {
                mOpen = !mOpen;
                store_open(mId, mOpen);
            }
            if (pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                mOpenRequested = grid.note_header_click(mId, !mOpen);
            }
            mMenuRequested = scope.hovered() && menu_clicked(mHeader);
            if (mMenuRequested) {
                const ImVec2 pointer = ImGui::GetIO().MousePos;
                mMenuAt = math::vec2(pointer.x, pointer.y);
            }
            const bool disabled = scope.disabled();
            const colour_token fill = disabled ? colour_token::HEAD : header_fill(colour_token::HEAD, scope.look());
            const colour_token ink = disabled ? colour_token::DISABLED_TEXT :
              (props.partlyChecked || props.checked.value_or(true)) ? colour_token::STRONG : colour_token::MUTED;
            const colour_token chevron = disabled ? colour_token::DISABLED_TEXT : colour_token::MUTED;
            scope.describe(fill, colour_token::CLEAR, ink, type_role::HEADING);
            if (scope.visible()) {
                const painter paint = scope.paint();
                paint.fill(mHeader, fill);
                if (props.problem) {
                    theme_colour tint = tokens.colour(colour_token::ERR);
                    tint.a = 31;    // 12% over the theme's header, preserving its hover feedback
                    paint.fill_colour(mHeader, tint);
                }
                grid.paint_highlight(mHeader, mId);
                f32 x = mHeader.min.x + padding;
                const f32 tiny = tokens.px(metric::ICON_TINY);
                const icon_turn turn = mOpen ? icon_turn::NONE : icon_turn::QUARTER;
                paint.icon(
                  "chevron.down",
                  math::vec2(x, centre_in(mHeader.min.y, mHeader.height(), tiny)),
                  tiny,
                  chevron,
                  turn
                );
                x += tiny + gap;
                if (!props.icon.empty()) {
                    const f32 icon = tokens.px(metric::ICON);
                    paint.icon(props.icon, math::vec2(x, centre_in(mHeader.min.y, mHeader.height(), icon)), icon, ink);
                }
                const rect title{
                  math::vec2(titleStart, mHeader.min.y),
                  math::vec2(std::max(titleStart, trailing - warning), mHeader.max.y)
                };
                paint.text_in(type_role::HEADING, title, ink, props.title);
                if (props.problem && trailing - titleStart >= tokens.px(metric::ICON)) {
                    const f32 size = tokens.px(metric::ICON);
                    const f32 end = titleStart + metrics.measure(type_role::HEADING, props.title).x;
                    const f32 at = std::min(trailing - size, end + tokens.px(metric::GAP_ROW));
                    const math::vec2 position(at, centre_in(mHeader.min.y, mHeader.height(), size));
                    paint.icon("asset.problem", position, size, colour_token::ERR);
                }
            }
        }
        if (!props.hint.empty()) {
            // Only the title and tag share this hint. The controls on their right have their own.
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const math::vec2 at(mouse.x, mouse.y);
            if (!pin.contains(at) && !change.contains(at) && !check.contains(at)) {
                (void) tooltip(props.hint);
            }
        }

        // The body's ids under the section's key, and the trailing parts' under a scope of their own in it, so a row
        // keyed "enabled" or "pin" (a script's field) never shares an id with the header's checkbox or pin.
        push_key(key);
        {
            const id_scope parts(HEADER_PARTS_KEY);
            if (!tag.empty()) {
                label({props.tag, type_role::MONO, colour_token::ACCENT}, tag);
            }
            if (props.checked.has_value()) {
                std::optional<id_scope> targets = {};
                if (props.checkScope) {
                    targets.emplace(*props.checkScope);
                }
                checkbox_props enabled = {};
                enabled.name = props.checkLabel;
                enabled.checked = *props.checked;
                enabled.partly = props.partlyChecked;
                const disabled_scope lockCheck(props.checkDisabled);
                mCheckPressed = checkbox("enabled", enabled, centred_square(check, check.width()));
                if (mCheckPressed) {
                    ImGui::GetStateStorage()->SetInt(grid.mClickedKey, 0);
                }
                const auto hint = props.checkHint.empty() ? props.checkLabel : props.checkHint;
                if (!hint.empty()) {
                    (void) tooltip(hint);
                }
            }
            const disabled_scope pinGuard(props.marks.pinDisabled);
            mPinPressed = submit_marks(
              marks,
              props.pinLabel,
              props.changeLabel,
              props.title,
              change,
              pin,
              tokens,
              grid.lit(mId)
            );
        }

        if (!mOpen) {
            return;
        }
        mBodyLeft = left + padding;
        mBodyRight = std::max(mBodyLeft, right - padding);
        mCursor = mHeader.max.y + scaled_px(SECTION_BODY_TOP, tokens);
        if (mWidthKey != 0) {
            // Every row and group lays out its slots across the same body, so the gap between label and values has
            // one x for the whole section; an indent moves only a label's start.
            const property_row_slots slots = row_slots(
              rect{math::vec2(mBodyLeft, mHeader.max.y), math::vec2(mBodyRight, mHeader.max.y)},
              tokens,
              mLabelWidth
            );
            mDividerX = divider_x(slots, tokens);
            mPieceTop = mHeader.max.y;
            divider_strip(widthName);
        }
        mPreviousHost = mKit->host();
        mKit->set_host(this);
    }

    void property_section::open_page(std::string_view key, const property_section_props &props) {
        const token_set &tokens = mKit->tokens();
        const math::vec2 top = layout_cursor();
        mBodyLeft = mGrid->mLeft;
        mBodyRight = mGrid->mLeft + mGrid->mWidth;
        mId = widget_id(key);
        mLabelWidth = mGrid->mLabelWidth;
        mOpen = true;
        property_reveal *reveal = mGrid->mReveal;
        mRevealHere = reveal != nullptr && reveal->wants_section(key);

        // The first section's title is the page's; a later one's reads as a subheading of the page.
        const bool pageTitle = !mGrid->mTitled;
        mGrid->mTitled = true;
        const type_role role = pageTitle ? type_role::PAGE_TITLE : type_role::HEADING;
        if (pageTitle) {
            const math::vec2 extent(mGrid->mWidth, scaled_px(PAGE_TITLE_LINE, tokens));
            mHeader = rect::at(top, extent);
        } else {
            mHeader = heading_line({}, top.y + scaled_px(PAGE_BLOCK_GAP, tokens));
        }
        mBottom = mHeader.max.y;
        if (mRevealHere && reveal->mRow.empty()) {
            mGrid->scroll_to(mHeader);
            reveal->meet(mId);
            mGrid->mMet = true;
        }
        {
            widget_options options = detail::options_of(widget_kind::SECTION, true);
            options.allowOverlap = true;
            widget_scope scope(key, mHeader, options);
            mMenuRequested = scope.hovered() && menu_clicked(mHeader);
            if (mMenuRequested) {
                const ImVec2 pointer = ImGui::GetIO().MousePos;
                mMenuAt = math::vec2(pointer.x, pointer.y);
            }
            const colour_token ink = scope.disabled() ? colour_token::DISABLED_TEXT : colour_token::STRONG;
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, ink, role);
            if (scope.visible()) {
                mGrid->paint_highlight(mHeader, mId);
                scope.paint().text_in(role, mHeader, ink, props.title);
            } else {
                mKit->record().append_text(scope.record_index(), props.title);
            }
        }
        if (!props.hint.empty()) {
            (void) tooltip(props.hint);
        }
        push_key(key);
        mCursor = mHeader.max.y + scaled_px(PAGE_BLOCK_GAP, tokens);
        mPreviousHost = mKit->host();
        mKit->set_host(this);
    }

    rect property_section::heading_line(std::string_view text, f32 top) {
        // A 1 px line across the body, then the heading.
        const token_set &tokens = mKit->tokens();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const painter paint = painter::window();
        paint.fill(rect{math::vec2(mBodyLeft, top), math::vec2(mBodyRight, top + line)}, colour_token::LINE);
        const f32 start = top + line + scaled_px(HEADING_TOP, tokens);
        const rect area{
          math::vec2(mBodyLeft, start), math::vec2(mBodyRight, start + scaled_px(HEADING_LINE, tokens))
        };
        if (!text.empty()) {
            label({.text = text, .role = type_role::HEADING, .colour = colour_token::STRONG}, area);
        }
        return area;
    }

    void property_section::subheading(std::string_view text) {
        CONJURE_ASSERT(mOpen, "a subheading is added to a property_section that is closed");
        CONJURE_ASSERT(!mRowOpen, "a subheading is added to a property_section while one of its rows is open");
        const token_set &tokens = mKit->tokens();
        const f32 blockGap = scaled_px(PAGE_BLOCK_GAP, tokens);
        const f32 top = mLines > 0 ? mCursor - row_gap() + blockGap : mCursor;
        const rect area = heading_line(text, top);
        cover(rect{math::vec2(area.min.x, top), area.max});
        // What follows is a block of its own; as the section's last line it leaves no more room than a row does.
        mCursor = area.max.y + blockGap;
        ++mLines;
        mEndsInHeading = true;
    }

    f32 property_section::row_height() const noexcept {
        const token_set &tokens = mKit->tokens();
        return mGrid->mPage ? scaled_px(PAGE_ROW, tokens) : tokens.px(metric::ROW);
    }

    f32 property_section::row_gap() const noexcept {
        const token_set &tokens = mKit->tokens();
        return mGrid->mPage ? scaled_px(PAGE_ROW_GAP, tokens) : tokens.px(metric::GAP_SECTION_ROW);
    }

    property_row_slots property_section::slots_of(const rect &row) const noexcept {
        const token_set &tokens = mKit->tokens();
        if (!mGrid->mPage) {
            return row_slots(row, tokens, mLabelWidth);
        }
        // No status column: the label from the row's left edge, then the gap, then the values.
        property_row_slots slots = {};
        const f32 labelEnd = std::min(row.min.x + mLabelWidth, row.max.x);
        const f32 valuesStart = std::min(labelEnd + scaled_px(PAGE_LABEL_GAP, tokens), row.max.x);
        slots.status = rect{row.min, math::vec2(row.min.x, row.max.y)};
        slots.label = rect{row.min, math::vec2(labelEnd, row.max.y)};
        slots.values = rect{math::vec2(valuesStart, row.min.y), row.max};
        return slots;
    }

    f32 property_section::values_width() const noexcept {
        return slots_of(rect{math::vec2(mBodyLeft, 0.0f), math::vec2(mBodyRight, 0.0f)}).values.width();
    }

    void property_section::resolve_width(u32 widthScope, std::string_view widthName) {
        const token_set &tokens = mKit->tokens();
        const f32 scale = std::max(tokens.scale, MIN_KIT_SCALE);
        mWidthKey = ImHashStr(LABEL_WIDTH_KEY, 0, widthScope);
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        // A kept width (pixels at 100 %, as the state holds it) seeds the window's state the first time it is needed.
        const detail::kept_width kept{mWidthKey, mGrid->mPersistScope, widthName, ':'};
        detail::seed_width(kept);
        const u32 owner = std::bit_cast<u32>(state.GetInt(ImHashStr(DRAG_OWNER, 0, mWidthKey)));
        const u32 movedKey = ImHashStr(DRAG_MOVED, 0, mWidthKey);
        // Apply the drag before laying out even the first row, including movement on the release frame. A click's
        // wobble under the drag threshold moves nothing; past it the line catches up with the pointer. Sections that
        // share the width key all apply the same start and movement.
        if (context.ActiveId != 0 && context.ActiveId == owner && detail::drag_past_threshold()) {
            const f32 start = state.GetFloat(ImHashStr(DRAG_START, 0, mWidthKey));
            const f32 delta = context.IO.MousePos.x - context.IO.MouseClickedPos[ImGuiMouseButton_Left].x;
            state.SetFloat(mWidthKey, std::clamp(start + delta, mGrid->mLeastLabel, mGrid->mMostLabel) / scale);
            state.SetBool(movedKey, true);
        } else if (owner != 0 && context.ActiveId != owner) {
            // The drag ended: the width store hears of a moved width once, never during the drag.
            state.SetInt(ImHashStr(DRAG_OWNER, 0, mWidthKey), 0);
            if (state.GetBool(movedKey)) {
                detail::keep_width(kept, state.GetFloat(mWidthKey));
            }
        }
        // A width of 0 is the grid's; temporarily narrowing the panel keeps the user's choice for when it grows again.
        const f32 chosen = state.GetFloat(mWidthKey);
        if (chosen > 0.0f) {
            mLabelWidth = std::clamp(scaled_px(chosen, tokens), mGrid->mLeastLabel, mGrid->mMostLabel);
        }
    }

    void property_section::divider_strip(std::string_view widthName) {
        const token_set &tokens = mKit->tokens();
        const property_row_slots slots = row_slots(
          rect{math::vec2(mBodyLeft, mHeader.max.y), math::vec2(mBodyRight, mHeader.max.y)},
          tokens,
          mLabelWidth
        );
        const f32 gapLeft = slots.label.max.x;
        const f32 gapRight = slots.values.min.x;
        // The strip lies over the piece of the line under the pointer, submitted before any row so it takes the
        // pointer over the gap (ImGui gives the hover to the first item under it): a row's or a group's part, or the
        // padding and row gaps between. It spans the pieces the last frame drew, so it is a frame late only when
        // this section's own body changes; the first frame of a section has none. The header is under no piece, so
        // a press there toggles the section; a note's box is under none, so the pointer there is the note's.
        ImGuiStorage &state = *ImGui::GetStateStorage();
        if (state.GetInt(ImHashStr(ROWS_FRAME, 0, mId), -1) != ImGui::GetFrameCount() - 1 || !(gapRight > gapLeft)) {
            return;
        }
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const u32 id = widget_id(GRIP_KEY);
        const bool dragged = context.ActiveId == id;
        const usize count = static_cast<usize>(std::clamp(state.GetInt(ImHashStr(PIECE_COUNT, 0, mId), 0), 0,
          static_cast<int>(MAX_DIVIDER_PIECES)));
        // Submitted only under the pointer or while dragged, as a row's widgets need nothing of it at rest: over the
        // piece under the pointer, or while dragged and the pointer is elsewhere, over the first piece.
        f32 stripTop = 0.0f;
        f32 stripBottom = 0.0f;
        bool found = false;
        for (usize index = 0; index < count && !found; ++index) {
            const f32 top = mHeader.max.y + state.GetFloat(piece_key(PIECE_TOP, mId, index));
            const f32 bottom = mHeader.max.y + state.GetFloat(piece_key(PIECE_BOTTOM, mId, index));
            if (!(bottom > top)) {
                continue;
            }
            if (ImGui::IsMouseHoveringRect(ImVec2(gapLeft, top), ImVec2(gapRight, bottom))) {
                stripTop = top;
                stripBottom = bottom;
                found = true;
            } else if (dragged && !(stripBottom > stripTop)) {
                stripTop = top;
                stripBottom = bottom;
            }
        }
        if (!found && !(dragged && stripBottom > stripTop)) {
            return;
        }
        const layout_guard layout;
        widget_options options = {};
        options.kind = widget_kind::SEPARATOR;
        options.focusable = false;
        // Alt + click in the gap pins the row there (claim_alt_click, after the strip): the strip lets that press go
        // and only shows the pointer is over it.
        if (context.IO.KeyAlt && context.IO.MouseClicked[ImGuiMouseButton_Left] && !dragged) {
            options.interactive = false;
        }
        widget_scope grip(GRIP_KEY, rect{math::vec2(gapLeft, stripTop), math::vec2(gapRight, stripBottom)}, options);
        // One dark colour always: the owner's round 5 look, "Keep the line using the dark accent colour, I don't
        // like the changing hovered or clicked." The resize pointer shows it can be dragged.
        grip.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::CLEAR, type_role::BODY);
        if (!grip.hovered() && !grip.held()) {
            return;
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (grip.held() && context.ActiveIdIsJustActivated) {
            const u32 owner = ImHashStr(DRAG_OWNER, 0, mWidthKey);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                state.SetFloat(mWidthKey, 0.0f);
                state.SetInt(owner, 0);
                detail::keep_width({mWidthKey, mGrid->mPersistScope, widthName, ':'}, std::nullopt);
            } else {
                state.SetBool(ImHashStr(DRAG_MOVED, 0, mWidthKey), false);
                state.SetFloat(ImHashStr(DRAG_START, 0, mWidthKey), mLabelWidth);
                state.SetInt(owner, std::bit_cast<int>(grip.id()));
            }
        }
    }

    void property_section::note_row() noexcept {
        mPieceHasRow = true;
    }

    void property_section::end_piece(f32 bottom) noexcept {
        // A piece with no row or group in it has nothing to resize (a note at the section's top, or one at its end).
        if (mPieceHasRow && !mPiecesFull && bottom > mPieceTop) {
            if (mPieceCount < MAX_DIVIDER_PIECES) {
                mPieceTops[mPieceCount] = mPieceTop;
                mPieceBottoms[mPieceCount] = bottom;
                ++mPieceCount;
            } else {
                // More pieces than kept: the rest of the section draws no line, rather than one across a note.
                mPiecesFull = true;
            }
        }
        mPieceHasRow = false;
    }

    void property_section::cover(const rect &area) noexcept {
        if (mWidthKey == 0 || area.min.x > mDividerX || area.max.x <= mDividerX) {
            return;
        }
        end_piece(area.min.y);
        mPieceTop = area.max.y;
    }

    void property_section::paint_divider() {
        // One line per piece down the gap from just below the header to the section's bottom, where it meets the
        // next section's line above in a T: never in a header (the owner's round 5 look: "a single line running from
        // the header bar to the bottom of it's panel ... It must not cross headings"). line2 always ("Keep the line
        // using the dark accent colour, I don't like the changing hovered or clicked."). Painted last, over the rows'
        // fills.
        end_piece(mBottom);
        const f32 line = mKit->tokens().px(metric::LINE_WIDTH);
        const painter paint = painter::window();
        ImGuiStorage &state = *ImGui::GetStateStorage();
        for (usize index = 0; index < mPieceCount; ++index) {
            const f32 top = mPieceTops[index];
            const f32 bottom = mPieceBottoms[index];
            paint.fill(rect{math::vec2(mDividerX, top), math::vec2(mDividerX + line, bottom)}, colour_token::LINE2);
            state.SetFloat(piece_key(PIECE_TOP, mId, index), top - mHeader.max.y);
            state.SetFloat(piece_key(PIECE_BOTTOM, mId, index), bottom - mHeader.max.y);
        }
        state.SetInt(ImHashStr(PIECE_COUNT, 0, mId), static_cast<int>(mPieceCount));
        state.SetInt(ImHashStr(ROWS_FRAME, 0, mId), ImGui::GetFrameCount());
    }

    property_section::~property_section() {
        CONJURE_ASSERT(!mRowOpen, "a property_row outlives its section");
        CONJURE_ASSERT(mDepth == 0, "a property_group outlives its section");
        if (mOpen) {
            mKit->set_host(mPreviousHost);
            if (mLines > 0) {
                const token_set &tokens = mKit->tokens();
                const f32 below = mGrid->mPage ? 0.0f : scaled_px(SECTION_BODY_BOTTOM, tokens);
                const f32 gap = mEndsInHeading ? scaled_px(PAGE_BLOCK_GAP, tokens) : row_gap();
                mBottom = mCursor - gap + below;
            }
            if (mWidthKey != 0) {
                paint_divider();
            }
        }
        if (mLateDot && mChangeDots == 0 && !mChange.empty()) {
            // Open, and no row showed the change: the header shows it after all, in the place it kept for it, under
            // the header parts' own scope as a collapsed section's dot.
            const id_scope parts(HEADER_PARTS_KEY);
            const f32 size = mKit->tokens().px(metric::DOT);
            dot({colour_token::PLAY, metric::DOT}, centred_square(mChange, size));
            if (mChangeLabelLength > 0) {
                (void) tooltip(std::string_view(mChangeLabel.data(), mChangeLabelLength));
            }
        }
        ImGui::PopID();
        // Below the section: its whole height as one item from its top, which validates the window's content there
        // (a cursor set past it by hand would assert at End).
        restore_layout_state(mTop);
        ImGui::ItemSize(ImVec2(mGrid->mWidth, std::max(0.0f, mBottom - mTop.cursor.y)));
    }

    rect property_section::place(const math::vec2 &size) {
        rect area = take_line(std::max(0.0f, size.y));
        if (size.x > 0.0f && size.x < area.width()) {
            area.max.x = area.min.x + size.x;
        }
        // A line across the gap (a full-width note, management's spec 6) covers the divider: its text is never
        // crossed.
        cover(area);
        return area;
    }

    void property_section::note(std::string_view text, colour_token colour) {
        const f32 height = mKit->metrics().measure(type_role::CAPTION, text).y;
        label({text, type_role::CAPTION, colour}, place(math::vec2(0.0f, height)));
    }

    bool property_section::revealing(std::string_view key) const noexcept {
        const property_reveal *reveal = mGrid->mReveal;
        return mRevealHere && (reveal->wants_row(key) || reveal->passes_through(key));
    }

    f32 property_section::indent() const noexcept {
        const token_set &tokens = mKit->tokens();
        return static_cast<f32>(mDepth) * (tokens.px(metric::ICON_TINY) + tokens.px(metric::GAP_ICON_TEXT));
    }

    rect property_section::take_line(f32 height) {
        CONJURE_ASSERT(mOpen, "a line is added to a property_section that is closed");
        CONJURE_ASSERT(!mRowOpen, "a line is added to a property_section while one of its rows is open");
        const f32 left = std::min(mBodyLeft + indent(), mBodyRight);
        const rect area{math::vec2(left, mCursor), math::vec2(mBodyRight, mCursor + height)};
        mCursor += height + row_gap();
        ++mLines;
        mEndsInHeading = false;
        return area;
    }

    /*-----------------------------------------------------------------------*/
    // property_row

    namespace {
        // The grip sits in the indent. Keep the status slot for pins and the asset slot's cross for clearing.
        void list_controls(property_list_item &item, property_row_slots &slots, const rect &first) {
            kit_context &kit = require_kit();
            const auto &tokens = kit.tokens();
            const f32 unit = tokens.px(metric::LINE_WIDTH);
            const f32 side = std::min(tokens.px(metric::CONTROL_TINY), slots.values.width());
            const rect bin = rect::at(math::vec2(first.max.x - side, first.min.y), math::vec2(side, first.height()));
            slots.values.max.x = std::max(slots.values.min.x, bin.min.x - tokens.px(metric::GAP_ROW));
            {
                widget_scope remove("remove_item", bin, detail::options_of(widget_kind::ICON_BUTTON));
                const bool hot = remove.hovered() || remove.held();
                const auto fill = hot ? colour_token::ERROR_SOFT : colour_token::CLEAR;
                const auto ink = hot ? colour_token::ERR : colour_token::MUTED;
                remove.describe(fill, colour_token::CLEAR, ink, type_role::BODY);
                kit.record().append_text(remove.record_index(), "Remove Item");
                if (remove.visible()) {
                    const painter paint = remove.paint();
                    paint.fill(bin, fill, tokens.px(metric::RADIUS_FIELD));
                    const math::vec2 at = bin.centre();
                    const auto point = [&](f32 x, f32 y) { return at + math::vec2(x, y) * unit; };
                    paint.stroke(rect{point(-4, -3), point(4, 5)}, ink, unit);
                    paint.line(point(-5, -5), point(5, -5), ink);
                    paint.line(point(-2, -6), point(2, -6), ink);
                    paint.line(point(-1, -1), point(-1, 3), ink);
                    paint.line(point(1, -1), point(1, 3), ink);
                }
                item.remove = remove.pressed();
            }
            (void) tooltip("Remove Item");
            const f32 width = tokens.px(metric::ICON_TINY) + tokens.px(metric::GAP_ICON_TEXT);
            const f32 left = std::max(slots.status.max.x, slots.label.min.x - width);
            const rect handle{math::vec2(left, first.min.y), math::vec2(slots.label.min.x, first.max.y)};
            widget_options options = detail::options_of(widget_kind::SEPARATOR);
            options.focusable = false;
            widget_scope grip("move_item", handle, options);
            const auto ink = grip.hovered() || item.moving ? colour_token::BODY_TEXT : colour_token::FAINT;
            grip.describe(colour_token::CLEAR, colour_token::CLEAR, ink, type_role::BODY);
            kit.record().append_text(grip.record_index(), "Move Item");
            if (grip.held() && ImGui::GetCurrentContext()->ActiveIdIsJustActivated) {
                item.grip = grip.id();
            }
            if (grip.visible()) {
                for (const f32 y : {-4.0f, 0.0f, 4.0f}) {
                    for (const f32 x : {-2.0f, 2.0f}) {
                        grip.paint().dot(handle.centre() + math::vec2(x, y) * unit, 2.0f * unit, ink);
                    }
                }
            }
        }
    }

    property_row::property_row(property_section &section, std::string_view key, const property_row_props &props) :
        mSection(&section) {
        CONJURE_ASSERT(section.mOpen, "a property_row is added to a property_section that is closed");
        kit_context &kit = *section.mKit;
        const token_set &tokens = kit.tokens();
        property_grid &grid = *section.mGrid;
        const f32 gap = section.row_gap();
        mLineHeight = section.row_height();
        // The row spans the body from its left edge: only its label moves in under the groups around it.
        const f32 indent = section.indent();
        const u32 lines = std::max(1u, props.lines);
        const bool tall = props.height > mLineHeight;
        const f32 height = tall ? std::round(props.height) :
          static_cast<f32>(lines) * mLineHeight + static_cast<f32>(lines - 1) * gap;
        rect area = section.take_line(height);
        area.min.x = section.mBodyLeft;
        mBounds = area;
        const f32 labelTop = area.min.y + (tall ? std::round((height - mLineHeight) * 0.5f) : 0.0f);
        const rect first{math::vec2(area.min.x, labelTop), math::vec2(area.max.x, labelTop + mLineHeight)};
        mSlots = section.slots_of(first);
        mSlots.values.min.y = area.min.y;
        mSlots.values.max.y = area.max.y;
        const rect labelColumn = mSlots.label;
        mSlots.label.min.x = std::min(mSlots.label.min.x + indent, mSlots.label.max.x);
        if (props.marks.persisted) {
            mFieldMarks |= field_mark_flags::PERSISTED;
        }
        if (props.readOnly) {
            mFieldMarks |= field_mark_flags::READ_ONLY;
        }
        if (props.mixed) {
            mFieldMarks |= field_mark_flags::MIXED;
        }

        const u32 id = widget_id(key);
        // Alt + left click pins a pinnable row: claimed before anything of the row (status pin, values) sees it.
        mAltPinAt = claim_alt_click(id, area, first, props.marks.pinnable && !props.marks.pinDisabled);
        mPinPressed = mAltPinAt.has_value();
        mValueClicks = props.valueClicks;
        if (mValueClicks) {
            const rect values{math::vec2(mSlots.status.max.x, area.min.y), area.max};
            mPasteRequested = claim_paste_click(id, values, props.pasteScope);
        }
        property_reveal *reveal = grid.mReveal;
        // A row draws its value whole (a vector's components, a matrix's cells), so a request for a part of it (a pin
        // of "position.x", "/position/0") is met by the row: a row's key never extends another row's.
        if (section.mRevealHere && (reveal->wants_row(key) || reveal->passes_through(key))) {
            grid.scroll_to(area);
            reveal->meet(id);
            grid.mMet = true;
        }
        // The highlight goes behind everything the row draws.
        const f32 across = scaled_px(REVEAL_BAND_ACROSS, tokens);
        const f32 down = scaled_px(REVEAL_BAND_DOWN, tokens);
        grid.paint_highlight(rect{area.min - math::vec2(across, down), area.max + math::vec2(across, down)}, id);

        // Every ink on a reveal's band reads on it (3.16.12): the label takes text there, as muted falls to 4.39:1 on
        // persistSoft (Synthwave), unless a pinned label's persist reads there (row_label_ink).
        const bool lit = grid.lit(id);

        section.note_row();
        // The row's own item, under its values and status pin (they take the hover over it), for its label's reveal,
        // its tooltip and its record; a pinned row's label in persist (editor UX round 2, item 14b).
        colour_token ink = colour_token::MUTED;
        {
            widget_options options = detail::options_of(widget_kind::PROPERTY_ROW, true);
            options.allowOverlap = true;
            widget_scope scope(key, area, options);
            ink = row_label_ink(props.marks, lit, scope.disabled(), tokens);
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, ink, type_role::BODY);
            if (scope.visible()) {
                if (props.item != nullptr && props.item->moving) {
                    scope.paint().fill(area, colour_token::ACCENT_SOFT, tokens.px(metric::RADIUS_FIELD));
                }
                paint_property_label(scope.paint(), mSlots.label, ink, props.label);
            } else {
                kit.record().append_text(scope.record_index(), props.label);
            }
        }
        // The hint shows over the label and over the values, which are submitted after the row and take the hover over
        // it: the row's own item is asked whether the pointer rests in it whoever has the hover there. Over the marks
        // it does not, as they show their own tooltips. A label its slot cuts shows whole in place (3.16.12), and the
        // hint keeps clear of it.
        const ImVec2 pointer = ImGui::GetIO().MousePos;
        const math::vec2 at(pointer.x, pointer.y);
        constexpr ImGuiHoveredFlags OVER_VALUES = ImGuiHoveredFlags_AllowWhenDisabled |
          ImGuiHoveredFlags_AllowWhenOverlappedByItem;
        const rect target = property_label_target(mSlots.label, labelColumn, kit.metrics());
        const bool overValues = mSlots.values.contains(at) && !target.contains(at);
        const std::string_view hint = overValues && !props.valuesHint.empty() ? props.valuesHint : props.hint;
        const bool hinted = !hint.empty() && (target.contains(at) || overValues) && detail::tooltip_due(OVER_VALUES);
        const std::optional<rect> revealed = detail::reveal_label(props.label, mSlots.label, target, ink);
        if (hinted) {
            detail::show_tooltip_clear_of(hint, revealed);
        }

        push_key(key);
        // The status column by the first line (editor UX round 2, item 14a).
        const rect status = rect{mSlots.status.min, math::vec2(mSlots.status.max.x, first.max.y)};
        {
            // The marks under a scope of their own in the row's, so a value keyed "pin" never shares the pin's id.
            const id_scope marks(MARKS_KEY);
            const status_shown shown =
              submit_status(props.marks, props.pinLabel, props.changeLabel, props.label, area, status, tokens, lit);
            mPinPressed = mPinPressed || shown.pressed;
            // Only a change seen counts: a pinned row's pin hides it, and the section then shows the change itself.
            if (shown.change) {
                ++section.mChangeDots;
            }
        }
        if (props.item != nullptr) {
            const id_scope owner(props.item->owner);
            list_controls(*props.item, mSlots, first);
        }
        mCursor = mSlots.values.min.x;
        mPreviousHost = kit.host();
        kit.set_host(this);
        section.mRowOpen = true;
    }

    property_row::~property_row() {
        mSection->mKit->set_host(mPreviousHost);
        mSection->mRowOpen = false;
        ImGui::PopID();
    }

    rect property_row::line(u32 index) const noexcept {
        const f32 gap = mSection->row_gap();
        const f32 step = mLineHeight + gap;
        const f32 lines = std::floor((mBounds.height() + gap) / step);
        const f32 last = std::max(0.0f, lines - 1.0f);
        const f32 top = mSlots.values.min.y + std::min(static_cast<f32>(index), last) * step;
        return rect{math::vec2(mSlots.values.min.x, top), math::vec2(mSlots.values.max.x, top + mLineHeight)};
    }

    rect property_row::place(const math::vec2 &size) {
        const token_set &tokens = mSection->mKit->tokens();
        const f32 end = mSlots.values.max.x;
        const f32 start = std::min(mCursor + (mPlaced > 0 ? tokens.px(metric::GAP_ROW) : 0.0f), end);
        const f32 width = size.x > 0.0f ? std::min(size.x, end - start) : end - start;
        const f32 top = centre_in(mSlots.values.min.y, mLineHeight, size.y);
        mCursor = start + width;
        ++mPlaced;
        return rect{math::vec2(start, top), math::vec2(start + width, top + size.y)};
    }

    bool property_row::menu_requested() const {
        return right_clicked() && !right_click_copies(mValueClicks);
    }

    bool property_row::copy_requested() const {
        return right_clicked() && right_click_copies(mValueClicks);
    }

    bool property_row::right_clicked() const {
        if (!row_menu_clicked(mBounds, mSlots.status)) {
            return false;
        }
        // A popup a value of the row opened in this frame, at this window's level, is the menu this click asked for.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const i32 level = context.BeginPopupStack.Size;
        const bool deeper = context.OpenPopupStack.Size > level;
        return !deeper || context.OpenPopupStack[level].OpenFrameCount != context.FrameCount;
    }

    void property_row::note(std::string_view text, colour_token colour) {
        const f32 height = mSection->mKit->metrics().measure(type_role::CAPTION, text).y;
        label({text, type_role::CAPTION, colour}, place(math::vec2(0.0f, height)));
    }

    /*-----------------------------------------------------------------------*/
    // property_group

    property_group::property_group(
      property_section &section,
      std::string_view key,
      const property_group_props &props
    ) :
        mSection(&section) {
        CONJURE_ASSERT(section.mOpen, "a property_group is added to a property_section that is closed");
        kit_context &kit = *section.mKit;
        const token_set &tokens = kit.tokens();
        property_grid &grid = *section.mGrid;
        const f32 indent = section.indent();
        const bool page = grid.mPage;
        rect area = section.take_line(page ? scaled_px(PAGE_GROUP_LINE, tokens) : section.row_height());
        area.min.x = section.mBodyLeft;
        mHeader = area;
        property_row_slots slots = section.slots_of(area);
        const rect labelColumn = slots.label;
        slots.label.min.x = std::min(slots.label.min.x + indent, slots.label.max.x);

        const u32 id = widget_id(key);
        // Alt + left click pins a pinnable group: claimed before its own row (which would toggle it) sees it.
        mAltPinAt = claim_alt_click(id, area, area, props.marks.pinnable && !props.marks.pinDisabled);
        mPinPressed = mAltPinAt.has_value();
        if (props.valueClicks) {
            const rect values{math::vec2(slots.status.max.x, area.min.y), area.max};
            mPasteRequested = claim_paste_click(id, values, props.pasteScope);
        }
        property_reveal *reveal = grid.mReveal;
        mOpen = stored_open(id, props.defaultOpen);
        if ((props.revealChild || (section.mRevealHere && reveal->passes_through(key))) && !mOpen) {
            mOpen = true;
            store_open(id, true);
        }
        if (section.mRevealHere && reveal->wants_row(key)) {
            grid.scroll_to(area);
            reveal->meet(id);
            grid.mMet = true;
        }
        const f32 across = scaled_px(REVEAL_BAND_ACROSS, tokens);
        const f32 down = scaled_px(REVEAL_BAND_DOWN, tokens);
        grid.paint_highlight(rect{area.min - math::vec2(across, down), area.max + math::vec2(across, down)}, id);
        // On a reveal's band its inks read (as a row's): the label in text, or in persist where that reads.
        const bool lit = grid.lit(id);
        // The label after the chevron and its gap.
        const f32 tiny = tokens.px(metric::ICON_TINY);
        const f32 afterChevron = tiny + tokens.px(page ? metric::GAP_HEADER : metric::GAP_ICON_TEXT);
        const f32 after = std::min(slots.label.min.x + afterChevron, slots.label.max.x);
        const rect labelArea{math::vec2(after, area.min.y), slots.label.max};

        rect toggle = area;
        button_props add = {.label = "Add", .icon = "action.add", .height = control_height::TINY,
          .iconSize = metric::ICON_SMALL, .compact = true};
        if (props.canAdd) {
            if (!props.addLabel.empty()) {
                add.label = props.addLabel;
                add.icon = {};
            }
            const f32 left = std::max(slots.values.min.x, area.max.x - measure(add, kit.metrics(), tokens).x);
            mAddArea = rect{math::vec2(left, area.min.y), area.max};
            toggle.max.x = left;
            slots.values.max.x = std::max(slots.values.min.x, left - tokens.px(metric::GAP_ROW));
        }
        section.note_row();
        colour_token ink = colour_token::MUTED;
        {
            widget_options options = detail::options_of(widget_kind::PROPERTY_GROUP);
            options.allowOverlap = true;
            widget_scope scope(key, toggle, options);
            if (!props.emptyList && (scope.pressed() || (!scope.disabled() && arrow_toggles(scope.id(), mOpen)))) {
                mOpen = !mOpen;
                store_open(id, mOpen);
            }
            const bool disabled = scope.disabled();
            const bool rightClicked = !disabled && row_menu_clicked(area, slots.status);
            mCopyRequested = rightClicked && right_click_copies(props.valueClicks);
            mMenuRequested = rightClicked && !mCopyRequested;
            const colour_token fill = disabled ? colour_token::CLEAR : header_fill(colour_token::CLEAR, scope.look());
            const colour_token rest = lit ? colour_token::BODY_TEXT : colour_token::MUTED;
            const colour_token chevron = disabled ? colour_token::DISABLED_TEXT : rest;
            // A pinned group's label in persist (editor UX round 2, item 14b); chevron and detail keep the row's ink.
            ink = row_label_ink(props.marks, lit, disabled, tokens);
            const type_role role = page || props.category || props.canAdd ? type_role::HEADING : type_role::BODY;
            if ((page || props.category) && !disabled) {
                ink = colour_token::STRONG;
            }
            scope.describe(fill, colour_token::CLEAR, ink, role);
            if (scope.visible()) {
                const painter paint = scope.paint();
                paint.fill(area, fill, tokens.px(metric::RADIUS_FIELD));
                const icon_turn turn = mOpen ? icon_turn::NONE : icon_turn::QUARTER;
                const math::vec2 corner(slots.label.min.x, centre_in(area.min.y, area.height(), tiny));
                if (!props.emptyList) {
                    paint.icon("chevron.down", corner, tiny, chevron, turn);
                }
                paint.text_in(role, labelArea, ink, props.label);
                if (!props.detail.empty()) {
                    paint.text_in(type_role::BODY, slots.values, chevron, props.detail);
                }
            }
        }
        // As a row's: a label its slot cuts shows whole in place, and the group's hint keeps clear of it.
        const bool hinted = !props.hint.empty() && detail::tooltip_due(ImGuiHoveredFlags_AllowWhenDisabled);
        const rect target = property_label_target(labelArea, labelColumn, kit.metrics());
        const std::optional<rect> revealed = detail::reveal_label(props.label, labelArea, target, ink);
        if (hinted) {
            detail::show_tooltip_clear_of(props.hint, revealed);
        }
        push_key(key);
        {
            // The marks under a scope of their own in the group's, so a row inside keyed "pin" never shares its id.
            const id_scope marks(MARKS_KEY);
            row_marks status = props.marks;
            if (props.category && mOpen) {
                status.changedByPlay = false;
            }
            const status_shown shown = submit_status(
              status,
              props.pinLabel,
              props.changeLabel,
              props.label,
              area,
              slots.status,
              tokens,
              lit
            );
            mPinPressed = mPinPressed || shown.pressed;
            // Only a change seen counts (a pinned group's pin hides it).
            if (shown.change) {
                ++section.mChangeDots;
            }
        }
        if (props.canAdd) {
            const id_scope owner(props.actionScope);
            mAdded = button("add_item", add, mAddArea);
        }
        if (mOpen && !page) {
            // A page's rows line up under their group's title.
            ++section.mDepth;
            mIndents = true;
        }
    }

    bool property_group::over_add() const {
        return !mAddArea.empty() && window_takes_drop() &&
          ImGui::IsMouseHoveringRect(ImVec2(mAddArea.min.x, mAddArea.min.y), ImVec2(mAddArea.max.x, mAddArea.max.y));
    }

    bool property_group::take_add_drop() const {
        if (mouse_released(mouse_button::LEFT)) {
            focus_window();
            return true;
        }
        const auto &tokens = mSection->mKit->tokens();
        painter::window().stroke(
          mAddArea, colour_token::DROP_LINE, tokens.px(metric::RADIUS_FIELD), tokens.px(metric::OVERLINE)
        );
        return false;
    }

    property_list_range property_group::list_rows(std::string_view key, usize count, u32 lines, bool focusLast) {
        if (!mOpen || count == 0) {
            return {};
        }
        mCount = count;
        mListTop = mSection->mCursor;
        mStride = static_cast<f32>(lines) * (mSection->row_height() + mSection->row_gap());
        const auto &clip = ImGui::GetCurrentWindowRead()->ClipRect;
        const auto index = [&](f32 row) {
            return std::min(count, static_cast<usize>(std::max(0.0f, row)));
        };
        property_list_range visible = {
          index(std::floor((clip.Min.y - mListTop) / mStride)),
          index(std::ceil((clip.Max.y - mListTop) / mStride)),
        };
        // A pin may ask for a row far below the fold. Bring its slot into view without submitting the
        // intervening rows. The row itself will finish the reveal once it is visible.
        const auto *reveal = mSection->mGrid->mReveal;
        usize target = focusLast ? count - 1 : count;
        if (mSection->mRevealHere && reveal->passes_through(key)) {
            const std::string_view suffix = reveal->row().substr(key.size() + 1);
            usize requested = 0;
            if (std::from_chars(suffix.data(), suffix.data() + suffix.size(), requested).ec == std::errc()) {
                target = requested;
            }
        }
        if (target < count) {
            const f32 top = mListTop + static_cast<f32>(target) * mStride;
            mSection->mGrid->scroll_to(rect{
              math::vec2(mHeader.min.x, top), math::vec2(mHeader.max.x, top + mStride - mSection->row_gap()),
            });
        }
        // The field can lose focus before its row is drawn. Submit it on that frame too, so its final text
        // lands before a click on another row can change the indices. Storage is local to this group's id.
        const auto &session = mSection->mKit->edits();
        const auto &storage = *ImGui::GetStateStorage();
        const u32 field = std::bit_cast<u32>(storage.GetInt(ImGui::GetID("##list_edit_field")));
        if (field != 0 && (session.owns(field) || session.pending_owner() == field)) {
            const auto row = static_cast<usize>(storage.GetInt(ImGui::GetID("##list_edit_row")));
            if (row < count && (row < visible.first || row >= visible.end)) {
                visible.editing = row;
            }
        }
        return visible;
    }

    void property_group::place_list_row(usize index) {
        mSection->mCursor = mListTop + static_cast<f32>(index) * mStride;
    }

    void property_group::keep_list_edit(usize index) {
        auto &storage = *ImGui::GetStateStorage();
        storage.SetInt(ImGui::GetID("##list_edit_field"), std::bit_cast<int>(mSection->mKit->edits().owner()));
        storage.SetInt(ImGui::GetID("##list_edit_row"), static_cast<int>(index));
    }

    std::optional<usize> property_group::carry(u32 &grip, std::string_view title, std::string_view icon) const {
        const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        const auto mouse = mouse_position();
        if (!mOpen || mCount == 0 || !mouse || application_focus_lost() || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
          (!released && (ImGui::GetActiveID() != grip || !ImGui::IsMouseDown(ImGuiMouseButton_Left)))) {
            if (ImGui::GetActiveID() == grip) {
                ImGui::ClearActiveID();
            }
            grip = 0;
            return std::nullopt;
        }
        // The grip can scroll out of the submitted range. Its id owns this press until release or cancellation.
        ImGui::KeepAliveID(grip);
        if (released) {
            if (ImGui::GetActiveID() == grip) {
                ImGui::ClearActiveID();
            }
            grip = 0;
        }
        if (!ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left, ImGui::GetIO().MouseDragThreshold) ||
          !window_takes_drop() ||
          mouse->x < mHeader.min.x || mouse->x > mHeader.max.x) {
            return std::nullopt;
        }
        const auto &clip = ImGui::GetCurrentWindowRead()->ClipRect;
        const f32 end = mListTop + static_cast<f32>(mCount) * mStride;
        if (mouse->y < std::max(clip.Min.y, mHeader.min.y) || mouse->y > std::min(clip.Max.y, end)) {
            return std::nullopt;
        }
        const f32 offset = std::round((mouse->y - mListTop) / mStride);
        const auto boundary = static_cast<usize>(std::clamp(offset, 0.0f, static_cast<f32>(mCount)));
        if (released) {
            return boundary;
        }
        const f32 band = mSection->row_height() + mSection->row_gap();
        const f32 distance = std::max(1.0f, 14.0f * band * frame_seconds());
        if (mouse->y < clip.Min.y + band && mListTop < clip.Min.y) {
            ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() - distance));
        } else if (mouse->y > clip.Max.y - band && end > clip.Max.y) {
            ImGui::SetScrollY(ImGui::GetScrollY() + distance);
        }
        kit_context &kit = *mSection->mKit;
        const auto &tokens = kit.tokens();
        const painter paint = painter::window();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 y = mListTop + static_cast<f32>(boundary) * mStride - mSection->row_gap() * 0.5f;
        const math::vec2 start(mHeader.min.x + tokens.px(metric::PAD_FIELD), y);
        paint.line(start, math::vec2(mHeader.max.x, y), colour_token::DROP_LINE, line * 2.0f);
        paint.dot(start, line * 6.0f, colour_token::DROP_LINE);
        const painter front(*ImGui::GetForegroundDrawList(), kit);
        const f32 pad = tokens.px(metric::PAD_FIELD);
        const f32 size = tokens.px(metric::ICON_SMALL);
        const f32 lead = icon.empty() ? pad : pad * 2.0f + size;
        const f32 width = std::min(mHeader.width(), kit.metrics().measure(type_role::BODY, title).x + lead + pad);
        const rect chip = rect::at(*mouse + math::vec2(pad, -band - pad), math::vec2(width, band));
        front.fill(chip, colour_token::CONTROL, tokens.px(metric::RADIUS_FIELD));
        front.stroke(chip, colour_token::ACCENT, tokens.px(metric::RADIUS_FIELD));
        if (!icon.empty()) {
            front.icon(icon, chip.min + math::vec2(pad, (band - size) * 0.5f), size, colour_token::ACCENT);
        }
        const rect text{chip.min + math::vec2(lead, 0.0f), chip.max - math::vec2(pad, 0.0f)};
        front.text_in(type_role::BODY, text, colour_token::BODY_TEXT, title);
        return std::nullopt;
    }

    property_group::~property_group() {
        if (mCount != 0) {
            mSection->mCursor = mListTop + static_cast<f32>(mCount) * mStride;
        }
        if (mIndents && mSection->mDepth > 0) {
            --mSection->mDepth;
        }
        ImGui::PopID();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Overlays

    namespace {
        // An overlay card's padding, in pixels at 100 % (3.16.3: the cursor chip's 4 8, the stats chip's 8 10).
        constexpr math::vec2 CHIP_PADDING = math::vec2(8.0f, 4.0f);
        constexpr math::vec2 CARD_PADDING = math::vec2(10.0f, 8.0f);

        // A banner's padding, in pixels at 100 % (3.16.3: the prefab banner's 5 8, the play banner's 4 10).
        constexpr math::vec2 PREFAB_BANNER_PADDING = math::vec2(8.0f, 5.0f);
        constexpr math::vec2 PLAY_BANNER_PADDING = math::vec2(10.0f, 4.0f);

        /// <summary>
        /// The width of a span's lead (its icon and the gap after it); 0 without one.
        /// </summary>
        [[nodiscard]] f32 span_lead(const overlay_span &span, const token_set &tokens) noexcept {
            return span.icon.empty() ? 0.0f : tokens.px(metric::ICON_STATUS) + tokens.px(metric::GAP_ICON_TEXT);
        }

        /// <summary>
        /// Paints arranged spans at 'origin': each one's icon in its colour, then its text as a LABEL.
        /// </summary>
        void paint_spans(
          const painter &paint,
          std::span<const overlay_span> spans,
          const overlay_arrangement &placed,
          const math::vec2 &origin,
          bool visible
        ) {
            const token_set &tokens = paint.tokens();
            const f32 icon = tokens.px(metric::ICON_STATUS);
            for (usize index = 0; index < placed.count && index < spans.size(); ++index) {
                const overlay_span &span = spans[index];
                const rect area{origin + placed.spans[index].min, origin + placed.spans[index].max};
                const f32 lead = span_lead(span, tokens);
                // A span cut narrower than its icon (fit_line) shows neither icon nor text.
                if (visible && !span.icon.empty() && area.width() >= icon) {
                    const math::vec2 corner(area.min.x, centre_in(area.min.y, area.height(), icon));
                    paint.icon(span.icon, corner, icon, span.colour);
                }
                label({span.text, span.role, span.colour}, rect{math::vec2(area.min.x + lead, area.min.y), area.max});
            }
        }

        /// <summary>
        /// Fits a one-line banner's arranged spans into 'width' when they run past it (a narrow panel, a long prefab
        /// path), relative to the banner's left edge: the trailing spans go to the right edge before the padding,
        /// whole while they fit and never left of the left padding; the leading spans end a gap before the first of
        /// them, the last ones giving up their width first. paint_spans draws a cut span with an ellipsis (the label's)
        /// and one left without width not at all. The arrangement then has 'width'.
        /// </summary>
        void fit_line(
          overlay_arrangement &placed,
          std::span<const overlay_span> spans,
          f32 width,
          f32 padding,
          f32 gap
        ) noexcept {
            const usize count = std::min(placed.count, spans.size());
            const f32 left = padding;
            f32 right = std::max(left, width - padding);
            for (usize index = count; index > 0; --index) {
                const usize at = index - 1;
                if (!spans[at].trailing) {
                    continue;
                }
                rect &span = placed.spans[at];
                const f32 start = std::max(left, right - span.width());
                span = rect{math::vec2(start, span.min.y), math::vec2(std::max(start, right), span.max.y)};
                right = std::max(left, start - gap);
            }
            for (usize index = 0; index < count; ++index) {
                if (spans[index].trailing) {
                    continue;
                }
                rect &span = placed.spans[index];
                span.min.x = std::min(span.min.x, right);
                span.max.x = std::clamp(span.max.x, span.min.x, right);
            }
            placed.size.x = width;
        }

        [[nodiscard]] widget_options overlay_options() noexcept {
            // Never hovered: a card or banner over a picture leaves the pointer to the picture under it.
            return detail::frame_options(widget_kind::OVERLAY);
        }

        /// <summary>
        /// Copies an overlay's key into its own storage, cut at a character boundary where it is longer; returns the
        /// bytes kept.
        /// </summary>
        usize copy_overlay_key(std::string_view key, std::array<char, MAX_OVERLAY_KEY> &storage) noexcept {
            usize length = std::min(key.size(), storage.size());
            while (length > 0 && length < key.size() && (static_cast<u8>(key[length]) & 0xC0u) == 0x80u) {
                --length;
            }
            std::copy_n(key.data(), length, storage.data());
            return length;
        }
    }

    std::string_view to_string(overlay_corner corner) noexcept {
        switch (corner) {
            case overlay_corner::TOP_LEFT:
                return "top_left";
            case overlay_corner::TOP_RIGHT:
                return "top_right";
            case overlay_corner::BOTTOM_LEFT:
                return "bottom_left";
            case overlay_corner::BOTTOM_RIGHT:
                return "bottom_right";
            default:
                return {};
        }
    }

    rect place_overlay(const overlay_anchor &anchor, const math::vec2 &size, const token_set &tokens) noexcept {
        const auto offset_of = [&tokens](f32 base) noexcept {
            return std::isfinite(base) ? std::round(base * tokens.scale) : 0.0f;
        };
        const math::vec2 offset(offset_of(anchor.offset.x), offset_of(anchor.offset.y));
        const bool right = anchor.corner == overlay_corner::TOP_RIGHT || anchor.corner == overlay_corner::BOTTOM_RIGHT;
        const bool bottom = anchor.corner == overlay_corner::BOTTOM_LEFT ||
          anchor.corner == overlay_corner::BOTTOM_RIGHT;
        const f32 x = right ? anchor.area.max.x - offset.x - size.x : anchor.area.min.x + offset.x;
        const f32 y = bottom ? anchor.area.max.y - offset.y - size.y : anchor.area.min.y + offset.y;
        return rect::at(math::vec2(std::round(x), std::round(y)), size);
    }

    overlay_arrangement arrange_overlay(
      std::span<const overlay_span> spans,
      const math::vec2 &padding,
      f32 lineGap,
      f32 width,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        overlay_arrangement placed = {};
        const usize count = std::min(spans.size(), MAX_OVERLAY_SPANS);
        const f32 gap = tokens.px(metric::GAP_ROW);
        std::array<math::vec2, MAX_OVERLAY_SPANS> sizes = {};
        for (usize index = 0; index < count; ++index) {
            const overlay_span &span = spans[index];
            const math::vec2 text = metrics.measure(span.role, span.text);
            const f32 icon = span.icon.empty() ? 0.0f : tokens.px(metric::ICON_STATUS);
            sizes[index] = math::vec2(span_lead(span, tokens) + text.x, std::max(text.y, icon));
        }

        // The lines: [first, end) of the spans, the widest of them and their heights.
        f32 widest = 0.0f;
        f32 height = 0.0f;
        usize lineCount = 0;
        usize first = 0;
        while (first < count) {
            usize end = first + 1;
            while (end < count && !spans[end].lineBreak) {
                ++end;
            }
            f32 lineWidth = 0.0f;
            f32 lineHeight = 0.0f;
            for (usize index = first; index < end; ++index) {
                lineWidth += sizes[index].x + (index > first ? gap : 0.0f);
                lineHeight = std::max(lineHeight, sizes[index].y);
            }
            widest = std::max(widest, lineWidth);
            height += lineHeight + (lineCount > 0 ? lineGap : 0.0f);
            ++lineCount;
            first = end;
        }
        // Whole pixels, so an overlay placed with one corner on a whole pixel has all four there.
        placed.size = math::vec2(
          std::ceil(std::max(width, widest + padding.x * 2.0f)),
          std::ceil(height + padding.y * 2.0f)
        );

        // Each line's leading spans from the left, its trailing ones right-aligned before the padding.
        f32 top = padding.y;
        first = 0;
        while (first < count) {
            usize end = first + 1;
            while (end < count && !spans[end].lineBreak) {
                ++end;
            }
            f32 lineHeight = 0.0f;
            for (usize index = first; index < end; ++index) {
                lineHeight = std::max(lineHeight, sizes[index].y);
            }
            f32 x = padding.x;
            for (usize index = first; index < end; ++index) {
                if (spans[index].trailing) {
                    continue;
                }
                const f32 y = top + std::floor((lineHeight - sizes[index].y) * 0.5f);
                placed.spans[index] = rect::at(math::vec2(x, y), sizes[index]);
                x += sizes[index].x + gap;
            }
            f32 right = placed.size.x - padding.x;
            for (usize index = end; index > first; --index) {
                const usize at = index - 1;
                if (!spans[at].trailing) {
                    continue;
                }
                const f32 y = top + std::floor((lineHeight - sizes[at].y) * 0.5f);
                placed.spans[at] = rect::at(math::vec2(right - sizes[at].x, y), sizes[at]);
                right -= sizes[at].x + gap;
            }
            top += lineHeight + lineGap;
            first = end;
        }
        placed.count = count;
        return placed;
    }

    math::vec2 banner_padding(tone emphasis, const token_set &tokens) noexcept {
        const math::vec2 base = emphasis == tone::PLAY ? PLAY_BANNER_PADDING : PREFAB_BANNER_PADDING;
        return math::vec2(scaled_px(base.x, tokens), scaled_px(base.y, tokens));
    }

    f32 banner_height(
      tone emphasis,
      std::span<const overlay_span> spans,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        const math::vec2 padding = banner_padding(emphasis, tokens);
        const f32 arranged = arrange_overlay(spans, padding, 0.0f, 0.0f, metrics, tokens).size.y;
        // Every tone but PLAY draws as PREFAB (banner_props), and takes the mockup's prefab banner height: its CSS line
        // box is taller than the roles' own line heights (25 px of spans and padding at 100 %, against its 28).
        if (emphasis == tone::PLAY) {
            return arranged;
        }
        return std::max(arranged, scaled_px(PREFAB_BANNER_HEIGHT, tokens));
    }

    /*-----------------------------------------------------------------------*/
    // overlay_card

    overlay_card::overlay_card(std::string_view key, const overlay_card_props &props) :
        mProps(props) {
        CONJURE_ASSERT(key.size() <= MAX_OVERLAY_KEY, "an overlay_card's key is at most MAX_OVERLAY_KEY bytes");
        mKeyLength = copy_overlay_key(key, mKey);
    }

    overlay_card::~overlay_card() {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const bool chip = mProps.look == overlay_look::CHIP;
        const math::vec2 base = chip ? CHIP_PADDING : CARD_PADDING;
        const math::vec2 padding(scaled_px(base.x, tokens), scaled_px(base.y, tokens));
        const std::span<const overlay_span> spans(mSpans.data(), mCount);
        const overlay_arrangement placed = arrange_overlay(
          spans,
          padding,
          scaled_px(OVERLAY_LINE_GAP, tokens),
          0.0f,
          kit.metrics(),
          tokens
        );
        const rect bounds = place_overlay(mProps.anchor, placed.size, tokens);
        // A card over a picture is no item of the window's flow: the layout cursor stays where it was.
        const layout_guard layout;
        widget_scope scope(std::string_view(mKey.data(), mKeyLength), bounds, overlay_options());
        scope.describe(colour_token::OVERLAY, colour_token::LINE, colour_token::BODY_TEXT, type_role::MONO_SMALL);
        const painter paint = scope.paint();
        if (scope.visible()) {
            // The 1 px line edge keeps the card apart from an empty picture: the overlay fill alone lies 0 to 2.7 in
            // CIEDE2000 from some built-in backdrops (High contrast's black on black), the line at least 7.3 from the
            // card over every stop of all six (3.16.12, the v8 images). A chip's fill is the overlay colour made
            // opaque: at the mockup's 82 to 90 % the scene's lines showed through behind its one line (the camera
            // frame's dashes in the cursor chip, the v11 images). A card keeps the theme's overlay, translucent as the
            // mockup's stats card and as the view-axes disc, so the Theme editor's overlay alpha reaches them.
            const f32 radius = tokens.px(chip ? metric::RADIUS_CONTROL : metric::RADIUS_GROUP);
            theme_colour fill = tokens.colour(colour_token::OVERLAY);
            if (chip) {
                fill.a = 255;
            }
            paint.fill_colour(bounds, fill, radius);
            paint.stroke(bounds, colour_token::LINE, radius);
        }
        paint_spans(paint, spans, placed, bounds.min, scope.visible());
    }

    void overlay_card::span(const overlay_span &span) {
        CONJURE_ASSERT(mCount < MAX_OVERLAY_SPANS, "an overlay_card holds at most MAX_OVERLAY_SPANS spans");
        if (mCount >= MAX_OVERLAY_SPANS) {
            return;
        }
        mSpans[mCount] = span;
        ++mCount;
    }

    /*-----------------------------------------------------------------------*/
    // banner

    banner::banner(std::string_view key, const banner_props &props) :
        mProps(props) {
        CONJURE_ASSERT(key.size() <= MAX_OVERLAY_KEY, "a banner's key is at most MAX_OVERLAY_KEY bytes");
        mKeyLength = copy_overlay_key(key, mKey);
    }

    banner::~banner() {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const bool play = mProps.emphasis == tone::PLAY;
        const colour_token fill = play ? colour_token::PLAY_SOFT : colour_token::PREFAB_SOFT;
        const colour_token line = play ? colour_token::CLEAR : colour_token::PREFAB_LINE;
        const colour_token text = play ? colour_token::PLAY_TEXT : colour_token::STRONG;
        const math::vec2 padding = banner_padding(mProps.emphasis, tokens);
        const std::span<const overlay_span> spans(mSpans.data(), mCount);
        overlay_arrangement placed = arrange_overlay(spans, padding, 0.0f, 0.0f, kit.metrics(), tokens);

        std::optional<rect> bounds = std::nullopt;
        std::optional<layout_guard> layout = std::nullopt;
        // A prefab banner is at least the mockup's height, its spans centred in it (banner_height).
        math::vec2 size(placed.size.x, banner_height(mProps.emphasis, spans, kit.metrics(), tokens));
        if (mProps.anchor.has_value()) {
            // Over a picture, as a card: no item of the window's flow, so the layout cursor stays where it was.
            bounds = place_overlay(*mProps.anchor, size, tokens);
            layout.emplace();
        } else {
            // Across the line in the flow: the width left, or what the layout host gives a widget of width 0; spans
            // wider than that are cut to fit it.
            size.x = kit.host() == nullptr ? std::max(0.0f, available_width()) : 0.0f;
        }
        const std::string_view key(mKey.data(), mKeyLength);
        detail::with_scope(key, bounds, size, overlay_options(), [&](widget_scope &scope) {
            // The spans are laid at explicit rectangles: the layout cursor stays below the banner.
            const layout_guard spansLayout;
            const rect &area = scope.bounds();
            if (area.width() > placed.size.x) {
                // The trailing spans go to the banner's own right edge.
                placed = arrange_overlay(spans, padding, 0.0f, area.width(), kit.metrics(), tokens);
            } else if (area.width() < placed.size.x) {
                // Narrower than its spans: they are cut to lie inside it, the trailing ones kept whole first.
                fit_line(placed, spans, area.width(), padding.x, tokens.px(metric::GAP_ROW));
            }
            scope.describe(fill, line, text, type_role::BODY);
            const painter paint = scope.paint();
            if (scope.visible()) {
                const f32 radius = tokens.px(metric::RADIUS_CONTROL);
                paint.fill(area, fill, radius);
                paint.stroke(area, line, radius);
            }
            const f32 lift = std::floor(std::max(0.0f, area.height() - placed.size.y) * 0.5f);
            paint_spans(paint, spans, placed, area.min + math::vec2(0.0f, lift), scope.visible());
        });
    }

    void banner::span(const overlay_span &span) {
        CONJURE_ASSERT(mCount < MAX_OVERLAY_SPANS, "a banner holds at most MAX_OVERLAY_SPANS spans");
        if (mCount >= MAX_OVERLAY_SPANS) {
            return;
        }
        // A banner is one line.
        mSpans[mCount] = span;
        mSpans[mCount].lineBreak = false;
        ++mCount;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Pictures

    namespace {
        // What a shipped game shows behind its picture where it draws nothing: the game's own black, data rather than
        // a theme colour, as a colour swatch's value is.
        constexpr theme_colour GAME_BLACK = {0, 0, 0, 255};
    }

    picture_reply picture(std::string_view key, const picture_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        widget_options options = detail::frame_options(widget_kind::PICTURE);
        if (props.input == picture_input::SURFACE) {
            // Every button holds and presses it, the keyboard never reaches it (keys the game reads would activate
            // it), and what is drawn over it later (a gizmo's handle) may take the pointer.
            options = detail::options_of(widget_kind::PICTURE);
            options.buttons = mouse_button_flags::ALL;
            options.focusable = false;
            // ImGui lets go of what it overlaps only a frame later, so such an item misses a press in its first one.
            options.allowOverlap = !props.takesPress;
        }
        math::vec2 size(0.0f, 0.0f);
        if (!bounds.has_value()) {
            const math::vec2 available = available_size();
            size = math::vec2(std::max(0.0f, available.x), std::max(0.0f, available.y));
        }
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            const token_set &tokens = kit.tokens();
            const rect &area = scope.bounds();
            const colour_token border = props.playBorder ? colour_token::PLAY : colour_token::CLEAR;
            // The backdrop is a chrome fill or data, neither a colour token: the record names the border alone.
            scope.describe(colour_token::CLEAR, border, colour_token::CLEAR, type_role::BODY);
            if (scope.visible()) {
                const painter paint = scope.paint();
                if (props.backdrop == picture_backdrop::VIEWPORT) {
                    (void) paint.fill(area, fill_token::VIEWPORT);
                } else if (props.backdrop == picture_backdrop::BLACK) {
                    paint.fill_colour(area, GAME_BLACK);
                }
                paint.image(props.texture, area, props.uvMin, props.uvMax);
                if (props.playBorder) {
                    paint.stroke(area, colour_token::PLAY, 0.0f, tokens.px(metric::OVERLINE));
                }
            }
            picture_reply reply = {};
            reply.bounds = area;
            reply.hovered = scope.hovered();
            reply.held = scope.held();
            reply.pressed = scope.pressed();
            return reply;
        });
    }
}
