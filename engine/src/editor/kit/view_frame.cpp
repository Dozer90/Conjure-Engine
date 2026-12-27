#include "editor/kit/view_frame.h"

#include "editor/kit/action_list.h"
#include "editor/kit/item_probe.h"

#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/assert.h"

#include <imgui_internal.h>

#include <algorithm>
#include <bit>
#include <cfloat>
#include <climits>
#include <cmath>
#include <optional>

// What the kit's data views share (views.h, docs/design/04b_editor_widget_kit.md 3.16.5).

namespace conjure::editor::kit::detail {

    namespace {
        // The pool of view frames, one per nesting depth. Main thread only, as every kit function.
        std::array<view_frame, MAX_VIEW_DEPTH> sFrames = {};
        usize sDepth = 0;

        [[nodiscard]] int clamp_to_int(usize value) noexcept {
            return value > static_cast<usize>(INT_MAX) ? INT_MAX : static_cast<int>(value);
        }

        [[nodiscard]] ImGuiID state_key(const view_frame &frame, std::string_view name) {
            return ImHashStr(name.data(), name.size(), frame.id);
        }

        [[nodiscard]] ImGuiID state_key(const view_frame &frame, std::string_view name, usize index) {
            const u64 value = static_cast<u64>(index);
            return ImHashData(&value, sizeof(value), state_key(frame, name));
        }

        /// <summary>
        /// The colours ImGui draws a scrollbar in, made transparent while an overlay scrollbar's input runs: its grab
        /// is painted over the rows when the view closes (paint_scrollbar_grab), and its track is the view's own.
        /// </summary>
        constexpr std::array<ImGuiCol, 4> SCROLLBAR_COLOURS = {
            ImGuiCol_ScrollbarBg,
            ImGuiCol_ScrollbarGrab,
            ImGuiCol_ScrollbarGrabHovered,
            ImGuiCol_ScrollbarGrabActive,
        };

        // An overlay scrollbar's state in its window's storage: when it was last in use (ImGui's time; none: never),
        // the scroll it saw then, to tell a scroll made since (the wheel, the keyboard, a reveal), and the bottom
        // the view was following (negative while paused).
        constexpr const char *OVERLAY_USED_KEY = "#overlay.used";
        constexpr const char *OVERLAY_SCROLL_KEY = "#overlay.scroll";
        constexpr const char *OVERLAY_FOLLOW_KEY = "#overlay.follow";

        /// <summary>
        /// The frame ScrollbarEx is given for an overlay scrollbar's strip: grown SCROLLBAR_GRAB_INSET on every side,
        /// so the grab it hit-tests and moves (that much inside its frame) is the strip itself.
        /// </summary>
        [[nodiscard]] rect grab_input_frame(const rect &strip) noexcept {
            const math::vec2 grow(SCROLLBAR_GRAB_INSET, SCROLLBAR_GRAB_INSET);
            return rect{strip.min - grow, strip.max + grow};
        }

        /// <summary>
        /// Notes the time when an overlay scrollbar is in use this frame: the pointer over its window or a window
        /// inside it, its grab hovered or held, or a scroll made since the last frame, except one the view asked for
        /// to follow its rows that landed at its bottom (a log growing below is no use of the bar).
        /// </summary>
        void note_overlay_use(ImGuiWindow &window, ImGuiID id) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            ImGuiStorage &storage = window.StateStorage;
            const ImGuiID scrollKey = ImHashStr(OVERLAY_SCROLL_KEY);
            const f32 seen = storage.GetFloat(scrollKey, window.Scroll.y);
            storage.SetFloat(scrollKey, window.Scroll.y);
            const ImGuiID followKey = ImHashStr(OVERLAY_FOLLOW_KEY);
            const bool followed =
              storage.GetFloat(followKey, -1.0f) >= 0.0f && window.Scroll.y >= window.ScrollMax.y - 1.0f;
            storage.SetFloat(followKey, -1.0f);
            ImGuiWindow *hovered = context.HoveredWindow;
            const bool over = hovered != nullptr && ImGui::IsWindowChildOf(hovered, &window, false, false);
            const bool grabbed = context.HoveredId == id || context.ActiveId == id;
            const bool scrolled = seen != window.Scroll.y && !followed;
            if (over || grabbed || scrolled) {
                storage.SetFloat(ImHashStr(OVERLAY_USED_KEY), static_cast<f32>(ImGui::GetTime()));
            }
        }

        /// <summary>
        /// Moves what Begin laid out from the window's scroll (the work and content rectangles, the cursor's start,
        /// position and reach) by a change of the vertical scroll made after it, so the rows submitted next lie where
        /// the new scroll puts them in the same frame, as ImGui's own scrollbar, which runs before that layout, gives.
        /// </summary>
        void follow_scroll(ImGuiWindow &window, f32 before) {
            const f32 shift = before - window.Scroll.y;
            if (shift == 0.0f) {
                return;
            }
            const f32 workHeight = window.WorkRect.GetHeight();
            const f32 inset = ImMax(window.WindowPadding.y, window.WindowBorderSize);
            window.WorkRect.Min.y = ImTrunc(window.InnerRect.Min.y - window.Scroll.y + inset);
            window.WorkRect.Max.y = window.WorkRect.Min.y + workHeight;
            window.ParentWorkRect = window.WorkRect;
            window.ContentRegionRect.Min.y += shift;
            window.ContentRegionRect.Max.y += shift;
            window.DC.CursorStartPos.y += shift;
            window.DC.CursorPos.y += shift;
            window.DC.CursorPosPrevLine.y += shift;
            window.DC.CursorMaxPos.y += shift;
            window.DC.IdealMaxPos.y += shift;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The overlay scrollbar

    void run_overlay_scrollbar(ImGuiWindow &window) {
        const rect bar = overlay_scrollbar_frame(window);
        if (bar.empty()) {
            return;
        }
        ImS64 scroll = static_cast<ImS64>(window.Scroll.y);
        const ImS64 visible = static_cast<ImS64>(window.InnerRect.GetHeight());
        const ImS64 contents = static_cast<ImS64>(window.ContentSize.y + window.WindowPadding.y * 2.0f);
        for (const ImGuiCol colour : SCROLLBAR_COLOURS) {
            ImGui::PushStyleColor(colour, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        }
        // ScrollbarEx hit-tests and moves its grab SCROLLBAR_GRAB_INSET inside the frame it is given: given the strip
        // grown by that much, its grab is the whole strip, as painted.
        const rect input = grab_input_frame(bar);
        const ImGuiID id = ImGui::GetWindowScrollbarID(&window, ImGuiAxis_Y);
        // The scrollbar is the view's own item, never a stock one.
        enter_kit_submission();
        (void) ImGui::ScrollbarEx(
          ImRect(ImVec2(input.min.x, input.min.y), ImVec2(input.max.x, input.max.y)),
          id,
          ImGuiAxis_Y,
          &scroll,
          std::max<ImS64>(visible, 1),
          std::max<ImS64>(contents, 1),
          ImDrawFlags_None
        );
        leave_kit_submission();
        ImGui::PopStyleColor(static_cast<int>(SCROLLBAR_COLOURS.size()));
        const f32 before = window.Scroll.y;
        window.Scroll.y = static_cast<f32>(scroll);
        follow_scroll(window, before);
        note_overlay_use(window, id);
    }

    void note_follow_scroll(ImGuiWindow &window) {
        window.StateStorage.SetFloat(ImHashStr(OVERLAY_FOLLOW_KEY), window.Scroll.y);
    }

    f32 overlay_scrollbar_opacity(const ImGuiWindow &window) {
        const f32 used = window.StateStorage.GetFloat(ImHashStr(OVERLAY_USED_KEY), -1.0f);
        if (used < 0.0f) {
            return 0.0f;
        }
        const f64 since = ImGui::GetTime() - static_cast<f64>(used);
        if (since <= OVERLAY_SCROLLBAR_LINGER) {
            return 1.0f;
        }
        const f64 fading = (since - OVERLAY_SCROLLBAR_LINGER) / OVERLAY_SCROLLBAR_FADE;
        return fading >= 1.0 ? 0.0f : static_cast<f32>(1.0 - fading);
    }

    void paint_overlay_scrollbar(ImGuiWindow &window) {
        const rect bar = overlay_scrollbar_frame(window);
        const f32 opacity = overlay_scrollbar_opacity(window);
        if (bar.empty() || !(opacity > 0.0f)) {
            return;
        }
        // As ScrollbarEx places its grab in the grown frame: the whole strip wide, along the strip's length.
        paint_scrollbar_grab(window, 1, grab_input_frame(bar), opacity);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The pool

    view_frame *acquire_view_frame() {
        CONJURE_ASSERT(sDepth < MAX_VIEW_DEPTH, "kit views nest at most MAX_VIEW_DEPTH deep");
        if (sDepth >= MAX_VIEW_DEPTH) {
            return nullptr;
        }
        view_frame &frame = sFrames[sDepth];
        ++sDepth;
        // The clipper ended with its last view (step_rows or close_view), so it is ready for Begin again.
        frame.includes = {};
        frame.kit = nullptr;
        frame.window = nullptr;
        frame.bounds = {};
        frame.id = 0;
        frame.recordItem = NO_RECORD_ITEM;
        frame.includeCount = 0;
        frame.rows = 0;
        frame.rowHeight = 0.0f;
        frame.open = false;
        frame.visible = false;
        frame.clipping = false;
        frame.done = false;
        return &frame;
    }

    void release_view_frame(view_frame *frame) noexcept {
        if (frame == nullptr || sDepth == 0) {
            return;
        }
        CONJURE_ASSERT(frame == &sFrames[sDepth - 1], "kit views close innermost first");
        --sDepth;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The window

    bool open_view(
      view_frame &frame,
      std::string_view key,
      const math::vec2 &size,
      colour_token background,
      f32 rowHeight,
      usize rows,
      bool follow,
      std::optional<isize> rowShift
    ) {
        CONJURE_ASSERT(!key.empty(), "a kit view needs a key");
        kit_context &kit = require_kit();
        ImGuiWindow *parent = ImGui::GetCurrentWindowRead();
        CONJURE_ASSERT(parent != nullptr, "kit views are submitted inside an ImGui window");
        if (key.empty() || parent == nullptr) {
            return false;
        }
        frame.kit = &kit;
        frame.rows = rows;
        frame.rowHeight = std::max(1.0f, rowHeight);
        frame.id = widget_id(key);

        // The child's rectangle as BeginChild computes it, so the background goes under it in the parent's draw list
        // (painted after Begin, in the child's list, it would cover the scrollbar ImGui draws there).
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const ImVec2 extent = ImGui::CalcItemSize(ImVec2(size.x, size.y), available.x, available.y);
        const math::vec2 corner(parent->DC.CursorPos.x, parent->DC.CursorPos.y);
        frame.bounds = rect::at(corner, math::vec2(std::max(1.0f, extent.x), std::max(1.0f, extent.y)));
        if (background != colour_token::CLEAR) {
            painter(*parent->DrawList, kit).fill(frame.bounds, background);
        }

        record_item item = {};
        item.kind = widget_kind::CONTAINER;
        item.id = frame.id;
        item.bounds = frame.bounds;
        item.fill = background;
        item.state = item_state_flags::VISIBLE;
        frame.recordItem = kit.record().add(item, key);

        // No padding, and rows follow each other without ImGui's item spacing, which the clipper's row height would
        // not know about. The spacing stays pushed until the window closes; the padding only around its Begin, so a
        // popup or tooltip a row opens keeps its own. The padding is pushed last, as PopStyleVar pops the last push.
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        frame.open = true;
        const f32 shift = static_cast<f32>(rowShift.value_or(0)) * frame.rowHeight;
        const f32 content = std::max(1.0f, frame.rowHeight * static_cast<f32>(rows));
        if (follow || rowShift.has_value()) {
            // Zero asks ImGui for last frame's measurement, so an empty list takes one pixel. For a
            // negative shift leave room for the rows lost above the reader. Otherwise BeginChild
            // clamps the old bottom to the new one before we can subtract those rows.
            ImGui::SetNextWindowContentSize(ImVec2(0.0f, content - std::min(shift, 0.0f)));
        }
        // The overlay scrollbar is the kit's: ImGui reserves no gutter for one it does not draw, and the wheel scrolls
        // the window still.
        frame.visible = ImGui::BeginChild(
          frame.id,
          ImVec2(frame.bounds.width(), frame.bounds.height()),
          ImGuiChildFlags_NavFlattened,
          ImGuiWindowFlags_NoScrollbar
        );
        ImGui::PopStyleVar();
        frame.window = ImGui::GetCurrentWindowRead();
        if (frame.visible && frame.window != nullptr) {
            ImGuiWindow &window = *frame.window;
            if (rowShift.has_value()) {
                // Translate the scroll after the wheel, before the overlay grab. Keep the part-row offset too.
                const f32 before = window.Scroll.y;
                if (shift < 0.0f) {
                    // Restore the unpadded list's true height for layout, clipping, and the scrollbar.
                    window.ContentSizeExplicit.y = content;
                    window.ContentSize.y = content;
                    window.ContentSizeIdeal.y = content;
                    window.WorkRect.Max.y = window.WorkRect.Min.y + content;
                    window.ParentWorkRect = window.WorkRect;
                    window.ContentRegionRect.Max.y = window.ContentRegionRect.Min.y + content;
                    window.ScrollMax.y = std::max(0.0f, content - window.InnerRect.GetHeight());
                }
                window.Scroll.y = std::clamp(before + shift, 0.0f, window.ScrollMax.y);
                follow_scroll(window, before);
            } else if (follow) {
                // ImGui has applied the wheel. A resize can clamp the old scroll to the new bottom. A scroll up
                // leaves both bottoms. Run the overlay's grab afterwards so it can still move the list this frame.
                const f32 previous = window.StateStorage.GetFloat(ImHashStr(OVERLAY_FOLLOW_KEY), 0.0f);
                const f32 before = window.Scroll.y;
                if (previous >= 0.0f && before >= previous) {
                    window.Scroll.y = window.ScrollMax.y;
                    follow_scroll(window, before);
                }
            }
            run_overlay_scrollbar(window);
        }
        return frame.visible;
    }

    namespace {
        /// <summary>
        /// The top of the lowest resize grip of 'owner' that a strip from 'left' to 'right' runs into; FLT_MAX when it
        /// runs into none. A window that handles its own resizing (not docked, or the host of a floating dock node)
        /// hit-tests a grip at its lower right corner, and at its lower left one when windows resize from their edges,
        /// before any item of its windows can (ImGui's UpdateWindowManualResize, with FlattenChildren): a square
        /// IM_TRUNC(IM_TRUNC(max(1.35 em, rounding + 1 + 0.2 em)) * 0.75) inside the corner, the border's hover padding
        /// outside it.
        /// </summary>
        [[nodiscard]] f32 resize_grip_top(const ImGuiWindow &owner, f32 left, f32 right) noexcept {
            const ImGuiWindowFlags flags = owner.Flags;
            const bool child = (flags & ImGuiWindowFlags_ChildWindow) != 0 && (flags & ImGuiWindowFlags_Popup) == 0;
            const bool resizes = (flags & (ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) == 0;
            const bool handles = owner.DockNodeAsHost != nullptr || !owner.DockIsActive;
            if (child || !resizes || !handles || owner.Collapsed) {
                return FLT_MAX;
            }
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            const f32 em = owner.FontRefSize;
            const f32 drawn = IM_TRUNC(ImMax(em * 1.35f, owner.WindowRounding + 1.0f + em * 0.2f));
            const f32 inner = IM_TRUNC(drawn * 0.75f);
            const f32 outer = context.WindowsBorderHoverPadding;
            const f32 windowRight = owner.Pos.x + owner.Size.x;
            const f32 top = owner.Pos.y + owner.Size.y - inner;
            const bool underRight = right > windowRight - inner && left < windowRight + outer;
            const bool underLeft = context.IO.ConfigWindowsResizeFromEdges && left < owner.Pos.x + inner &&
              right > owner.Pos.x - outer;
            return underRight || underLeft ? top : FLT_MAX;
        }
    }

    rect overlay_scrollbar_frame(const ImGuiWindow &window) {
        if (!(window.ScrollMax.y > 0.0f)) {
            return {};
        }
        const ImGuiStyle &style = ImGui::GetStyle();
        // Clear of the hover padding at its panel's edges: a dock splitter or a floating panel's resize border takes
        // the pointer that far inside them, before any item of the window can.
        const ImGuiWindow &root = window.RootWindow != nullptr ? *window.RootWindow : window;
        const f32 padding = std::max(0.0f, style.WindowBorderHoverPadding);
        const f32 right = std::min(window.Pos.x + window.Size.x, root.Pos.x + root.Size.x - padding);
        const f32 left = std::max(window.Pos.x, right - style.ScrollbarSize);
        f32 bottom = std::min(window.InnerRect.Max.y, root.Pos.y + root.Size.y - padding);
        // And clear of a resize grip at a corner: the root's own, or that of the floating dock node it is docked in,
        // whose grips are hit-tested first (a floating panel's lowest 8 px of the strip went to its grip).
        bottom = std::min(bottom, resize_grip_top(root, left, right));
        if (root.RootWindowDockTree != nullptr && root.RootWindowDockTree != &root) {
            bottom = std::min(bottom, resize_grip_top(*root.RootWindowDockTree, left, right));
        }
        if (!(right > left) || !(bottom > window.InnerRect.Min.y)) {
            return {};
        }
        return rect{math::vec2(left, window.InnerRect.Min.y), math::vec2(right, bottom)};
    }

    void paint_scrollbar_grab(ImGuiWindow &window, int axis, const rect &frame, f32 opacity) {
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiStyle &style = context.Style;
        const ImGuiAxis along = axis == 0 ? ImGuiAxis_X : ImGuiAxis_Y;
        const f32 frameWidth = frame.width();
        const f32 frameHeight = frame.height();
        if (!(frameWidth > 0.0f) || !(frameHeight > 0.0f)) {
            return;
        }
        // ScrollbarEx fades a vertical bar out as it gets shorter than twice its width.
        f32 alpha = ImSaturate(opacity);
        if (along == ImGuiAxis_Y && frameHeight < frameWidth) {
            alpha *= ImSaturate(frameHeight / ImMax(frameWidth * 2.0f, 1.0f));
        }
        if (alpha <= 0.0f) {
            return;
        }
        ImRect bar(ImVec2(frame.min.x, frame.min.y), ImVec2(frame.max.x, frame.max.y));
        bar.Expand(ImVec2(
          -ImClamp(IM_TRUNC((frameWidth - 2.0f) * 0.5f), 0.0f, 3.0f),
          -ImClamp(IM_TRUNC((frameHeight - 2.0f) * 0.5f), 0.0f, 3.0f)
        ));
        // The grab's length and place in whole units of the visible and the content size, as ScrollbarEx. ImVec2 and
        // ImRect are indexed by size_t: an unsigned copy of the axis, which ImGui's own calls keep as the enumeration.
        const usize alongIndex = static_cast<usize>(along);
        const f32 length = bar.GetSize()[alongIndex];
        const i64 visible = static_cast<i64>(window.InnerRect.Max[alongIndex] - window.InnerRect.Min[alongIndex]);
        const i64 contents = static_cast<i64>(
          window.ContentSize[alongIndex] + window.WindowPadding[alongIndex] * 2.0f
        );
        const i64 total = std::max(std::max(contents, visible), static_cast<i64>(1));
        const f32 least = std::min(length, style.GrabMinSize);
        const f32 grab = ImClamp(length * (static_cast<f32>(visible) / static_cast<f32>(total)), least, length);
        const i64 scrollMax = std::max(static_cast<i64>(1), contents - visible);
        const f32 scrolled = static_cast<f32>(static_cast<i64>(window.Scroll[alongIndex]));
        const f32 ratio = ImSaturate(scrolled / static_cast<f32>(scrollMax));
        const f32 start = ImLerp(
          bar.Min[alongIndex],
          bar.Max[alongIndex],
          ratio * (length - grab) / std::max(length, 1.0f)
        );
        ImRect grabRect = bar;
        grabRect.Min[alongIndex] = start;
        grabRect.Max[alongIndex] = start + grab;
        const ImGuiID id = ImGui::GetWindowScrollbarID(&window, along);
        ImGuiCol colour = ImGuiCol_ScrollbarGrab;
        if (context.ActiveId == id) {
            colour = ImGuiCol_ScrollbarGrabActive;
        } else if (context.HoveredId == id) {
            colour = ImGuiCol_ScrollbarGrabHovered;
        }
        window.DrawList->AddRectFilled(
          grabRect.Min,
          grabRect.Max,
          ImGui::GetColorU32(colour, alpha),
          style.ScrollbarRounding
        );
    }

    action_list::action_list(std::string_view key, const math::vec2 &size, f32 height, f32 restore) :
        mFrame(acquire_view_frame()) {
        if (mFrame == nullptr) {
            return;
        }
        if (restore >= 0.0f) {
            ImGui::SetNextWindowScroll(ImVec2(-1.0f, restore));
        }
        const auto pixels = static_cast<usize>(std::ceil(height));
        if (open_view(*mFrame, key, size, colour_token::CLEAR, 1.0f, pixels, true)) {
            bounds = mFrame->bounds;
            scroll = mFrame->window->Scroll.y;
            follow = scroll >= mFrame->window->ScrollMax.y - 1.0f;
        }
    }

    action_list::~action_list() {
        if (mFrame != nullptr) {
            if (mFrame->visible && mFrame->window != nullptr) {
                if (follow) {
                    note_follow_scroll(*mFrame->window);
                } else {
                    mFrame->window->StateStorage.SetFloat(ImHashStr(OVERLAY_FOLLOW_KEY), -1.0f);
                }
            }
            close_view(*mFrame);
            release_view_frame(mFrame);
        }
    }

    void close_view(view_frame &frame) {
        if (frame.clipping) {
            frame.clipper.End();
            frame.clipping = false;
        }
        if (!frame.open) {
            return;
        }
        if (frame.visible && frame.window != nullptr) {
            // Over every row: the window's own clip rectangle covers the bar, which no gutter took from it.
            paint_overlay_scrollbar(*frame.window);
        }
        // EndChild registers the child in the parent: the kit's own item, not a stock one.
        enter_kit_submission();
        ImGui::EndChild();
        leave_kit_submission();
        ImGui::PopStyleVar();
        frame.open = false;
        frame.window = nullptr;
    }

    void include_row(view_frame &frame, usize row) noexcept {
        if (row >= frame.rows || frame.includeCount >= MAX_VIEW_INCLUDES) {
            return;
        }
        for (usize index = 0; index < frame.includeCount; ++index) {
            if (frame.includes[index] == row) {
                return;
            }
        }
        frame.includes[frame.includeCount] = row;
        ++frame.includeCount;
    }

    void scroll_to_row(const view_frame &frame, usize row) {
        if (frame.window == nullptr || row >= frame.rows) {
            return;
        }
        ImGuiWindow &window = *frame.window;
        // Rows start at the top of the window's content (no padding), each rowHeight below the last.
        const f64 rowHeight = static_cast<f64>(frame.rowHeight);
        const f64 top = static_cast<f64>(row) * rowHeight;
        const f64 visible = static_cast<f64>(std::max(0.0f, window.InnerRect.GetHeight()));
        const f64 scroll = static_cast<f64>(window.Scroll.y);
        if (top >= scroll && top + rowHeight <= scroll + visible) {
            return;
        }
        const f64 centred = std::max(0.0, top - (visible - rowHeight) * 0.5);
        ImGui::SetScrollY(&window, static_cast<f32>(std::floor(centred)));
    }

    bool step_rows(view_frame &frame) {
        if (!frame.visible || frame.done) {
            return false;
        }
        if (!frame.clipping) {
            frame.clipping = true;
            // The pooled clipper takes the current context: ImGui's Begin keeps the one it first saw, which may be
            // gone (each editor run, or test, makes its own).
            frame.clipper.Ctx = ImGui::GetCurrentContext();
            frame.clipper.Begin(clamp_to_int(frame.rows), frame.rowHeight);
            for (usize index = 0; index < frame.includeCount; ++index) {
                frame.clipper.IncludeItemByIndex(clamp_to_int(frame.includes[index]));
            }
        }
        if (frame.clipper.Step()) {
            return true;
        }
        // Step() ended the clipper and moved the layout cursor below the last row.
        frame.clipping = false;
        frame.done = true;
        return false;
    }

    usize run_first(const view_frame &frame) noexcept {
        return frame.clipping ? static_cast<usize>(std::max(0, frame.clipper.DisplayStart)) : 0;
    }

    usize run_last(const view_frame &frame) noexcept {
        return frame.clipping ? static_cast<usize>(std::max(0, frame.clipper.DisplayEnd)) : 0;
    }

    rect next_row(const view_frame &frame) {
        const ImGuiWindow &window = *frame.window;
        const f32 top = window.DC.CursorPos.y;
        return rect{
          math::vec2(window.WorkRect.Min.x, top),
          math::vec2(std::max(window.WorkRect.Min.x, window.WorkRect.Max.x), top + frame.rowHeight),
        };
    }

    rect area_below_rows(const view_frame &frame, f32 leastHeight) {
        const ImGuiWindow &window = *frame.window;
        const f32 top = window.DC.CursorPos.y;
        const f32 bottom = std::max(top + std::max(0.0f, leastHeight), window.InnerRect.Max.y);
        return rect{
          math::vec2(window.WorkRect.Min.x, top),
          math::vec2(std::max(window.WorkRect.Min.x, window.WorkRect.Max.x), bottom),
        };
    }

    i64 read_state(const view_frame &frame, std::string_view name, i64 fallback) {
        if (frame.window == nullptr) {
            return fallback;
        }
        // ImGuiStorage keeps ints and floats; an index past INT_MAX is not a row the clipper submits either.
        const int value = frame.window->StateStorage.GetInt(state_key(frame, name), clamp_to_int(INT_MAX));
        return value == INT_MAX ? fallback : static_cast<i64>(value);
    }

    void write_state(view_frame &frame, std::string_view name, i64 value) {
        if (frame.window == nullptr) {
            return;
        }
        const i64 bounded = std::clamp<i64>(value, INT_MIN, static_cast<i64>(INT_MAX) - 1);
        frame.window->StateStorage.SetInt(state_key(frame, name), static_cast<int>(bounded));
    }

    f32 read_state(const view_frame &frame, std::string_view name, usize index, f32 fallback) {
        if (frame.window == nullptr) {
            return fallback;
        }
        return frame.window->StateStorage.GetFloat(state_key(frame, name, index), fallback);
    }

    void write_state(view_frame &frame, std::string_view name, usize index, f32 value) {
        if (frame.window == nullptr) {
            return;
        }
        frame.window->StateStorage.SetFloat(state_key(frame, name, index), value);
    }

    u32 state_id(const view_frame &frame, std::string_view name, usize index) {
        return state_key(frame, name, index);
    }

    u32 read_id_state(const view_frame &frame, std::string_view name) {
        if (frame.window == nullptr) {
            return 0;
        }
        // The id's bits as an int: ImGuiStorage keeps ints, and an id is 32 bits.
        return std::bit_cast<u32>(frame.window->StateStorage.GetInt(state_key(frame, name), 0));
    }

    void write_id_state(view_frame &frame, std::string_view name, u32 id) {
        if (frame.window == nullptr) {
            return;
        }
        frame.window->StateStorage.SetInt(state_key(frame, name), std::bit_cast<int>(id));
    }

    bool has_focus(const view_frame &frame) {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        return context != nullptr && frame.window != nullptr && context->NavWindow == frame.window;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Row looks

    colour_token row_look::ink(colour_token colour) const noexcept {
        if (disabled) {
            return colour_token::DISABLED_TEXT;
        }
        if (selected) {
            return colour_token::ACCENT_TEXT;
        }
        if (stepped && (colour == colour_token::FAINT || colour == colour_token::DIMMED_TEXT)) {
            return colour_token::MUTED;
        }
        return colour;
    }

    row_look look_of_row(bool selected, item_state_flags look, bool disabled) noexcept {
        row_look result = {};
        result.selected = selected;
        result.disabled = disabled;
        if (disabled) {
            result.fill = selected ? colour_token::CONTROL : colour_token::CLEAR;
            result.line = selected ? colour_token::DISABLED_LINE : colour_token::CLEAR;
            return result;
        }
        const bool held = (look & item_state_flags::HELD) == item_state_flags::HELD;
        const bool hovered = (look & item_state_flags::HOVERED) == item_state_flags::HOVERED;
        result.stepped = held || hovered;
        if (selected) {
            result.fill = held ? colour_token::SELECTED_HELD :
              (hovered ? colour_token::SELECTED_HOVERED : colour_token::ACCENT_SOFT);
            return result;
        }
        result.fill = held ? colour_token::GHOST_HELD : (hovered ? colour_token::GHOST_HOVERED : colour_token::CLEAR);
        return result;
    }

    rect fill_of_row(const rect &row, const token_set &tokens) noexcept {
        const f32 inset = view_px(VIEW_ROW_INSET, tokens);
        return rect{
          math::vec2(row.min.x + inset, row.min.y),
          math::vec2(std::max(row.min.x + inset, row.max.x - inset), row.max.y),
        };
    }
}
