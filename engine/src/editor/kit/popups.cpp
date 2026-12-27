#include "conjure/editor/kit/popups.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/item_probe.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"
#include "conjure/core/string_utils.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <optional>

// The kit's popups (docs/design/04b_editor_widget_kit.md 3.16.5): the menu bar, menus, menu items, separators,
// context menus, popup menus, popup lists, modal dialogs and the tooltip, on ImGui's popup stack. The menus follow
// ImGui 1.91.9b's BeginMenuEx and MenuItemEx step by step (opening, closing, the aim triangle, navigation), with the
// kit's rows in place of ImGui's Selectable and text.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view MENU_BAR_KEY = "menu_bar";
        constexpr std::string_view POPUPS_ROW_KEY = "row";
        constexpr std::string_view WINDOW_CONTEXT_KEY = "window_context";
        constexpr std::string_view SUBMENU_ICON = "chevron.down";
        constexpr std::string_view CHECK_ICON = "check.tick";

        // The window state storage keys of a menu's shared columns and of a dialog's popup state, hashed under the
        // popup's id (menu windows are shared by every menu of a depth, so the popup's id tells them apart).
        constexpr const char *COLUMNS_SHOWN_KEY = "kit.menu.columns.shown";
        constexpr const char *COLUMNS_NEXT_KEY = "kit.menu.columns.next";
        constexpr const char *COLUMNS_FRAME_KEY = "kit.menu.columns.frame";
        constexpr const char *TOPMOST_KEY = "kit.dialog.topmost";
        // The widest a row of the current menu window may be (its content width at MENU_MAX_WIDTH), in the window's
        // state storage: menu windows are shared by every menu of a depth, and each Begin writes it again.
        constexpr const char *ROW_CAP_KEY = "kit.menu.row_cap";

        constexpr int ICON_COLUMN_BIT = 1 << 0;
        constexpr int MARK_COLUMN_BIT = 1 << 1;

        // ImGui's menu window name holds the label before "###Menu_<depth>"; the label is cut to fit the buffer.
        constexpr usize MENU_NAME_SIZE = 128;
        constexpr int MAX_LABEL_IN_NAME = 96;
        constexpr usize POPUP_NAME_SIZE = 20;

        // ImGui's own menu timing and aim triangle (BeginMenuEx): the rest, in seconds, after which a hovered submenu
        // row opens even while the pointer aims elsewhere; the slack the triangle gets, as a share of the distance to
        // the submenu and bounded in font sizes; and the triangle's greatest half height, in font sizes.
        constexpr f32 HOVER_OPEN_DELAY = 0.30f;
        constexpr f32 AIM_SLACK_SHARE = 0.30f;
        constexpr f32 AIM_SLACK_MIN = 0.5f;
        constexpr f32 AIM_SLACK_MAX = 2.5f;
        constexpr f32 AIM_MAX_HEIGHT = 8.0f;

        constexpr ImGuiWindowFlags MENU_WINDOW_FLAGS = ImGuiWindowFlags_ChildMenu | ImGuiWindowFlags_AlwaysAutoResize |
          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoNavFocus;
        constexpr ImGuiWindowFlags POPUP_MENU_FLAGS = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
        constexpr ImGuiWindowFlags LIST_FLAGS = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
        // A titled dialog keeps ImGui's title bar for the kit header. Prompts draw their opening line in the body.
        constexpr ImGuiWindowFlags DIALOG_FLAGS = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_Modal;

        // A revealed label (detail::reveal_label): a tooltip's window, so it lies over every panel and never under the
        // pointer, without its delay, sized and painted by the kit.
        constexpr const char *REVEAL_WINDOW = "##kit_label_reveal";
        constexpr ImGuiWindowFlags REVEAL_FLAGS = ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoInputs |
          ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing;

        // Where a tooltip's corner lies from the pointer, in pixels: as ImGui places its own (BeginTooltip).
        constexpr math::vec2 TOOLTIP_OFFSET = math::vec2(16.0f, 10.0f);

        // What the arrow covers down and to the right of the point it shows, in logical pixels.
        constexpr math::vec2 POINTER_SIZE = math::vec2(12.0f, 20.0f);

        // The flags ImGui's menus give their Selectables: a title presses when the button goes down and holds no
        // active id (so the pointer can move to another title, or down the menu, with the button held); an item
        // presses when the button is released over it, wherever it went down. Neither takes the mouse button's
        // ownership, so a press on one and a release on another works.
        constexpr ImGuiButtonFlags TITLE_BUTTON_FLAGS = ImGuiButtonFlags_NoHoldingActiveId |
          ImGuiButtonFlags_NoSetKeyOwner | ImGuiButtonFlags_PressedOnClick;
        constexpr ImGuiButtonFlags ITEM_BUTTON_FLAGS = ImGuiButtonFlags_PressedOnRelease |
          ImGuiButtonFlags_NoSetKeyOwner;

        [[nodiscard]] bool has(item_state_flags look, item_state_flags flag) noexcept {
            return (look & flag) == flag;
        }

        [[nodiscard]] ImGuiWindow *popups_require_window() {
            CONJURE_ASSERT(ImGui::GetCurrentContext() != nullptr, "kit popups are submitted inside an ImGui frame");
            // GetCurrentWindowRead: GetCurrentWindow marks the window written (widget.cpp has the reason).
            ImGuiWindow *window = ImGui::GetCurrentWindowRead();
            CONJURE_ASSERT(window != nullptr, "kit popups are submitted inside an ImGui window");
            return window;
        }

        [[nodiscard]] ImRect to_imrect(const rect &area) noexcept {
            return ImRect(ImVec2(area.min.x, area.min.y), ImVec2(area.max.x, area.max.y));
        }

        [[nodiscard]] rect from_imrect(const ImRect &area) noexcept {
            return rect{math::vec2(area.Min.x, area.Min.y), math::vec2(area.Max.x, area.Max.y)};
        }

        [[nodiscard]] ImVec4 im_colour(const theme_colour &colour) noexcept {
            constexpr f32 SCALE = 1.0f / 255.0f;
            return ImVec4(
              static_cast<f32>(colour.r) * SCALE,
              static_cast<f32>(colour.g) * SCALE,
              static_cast<f32>(colour.b) * SCALE,
              static_cast<f32>(colour.a) * SCALE
            );
        }

        [[nodiscard]] rect last_item_rect() {
            return from_imrect(ImGui::GetCurrentContext()->LastItemData.Rect);
        }

        /// <summary>
        /// A square of 'size' centred in 'area', on whole pixels.
        /// </summary>
        [[nodiscard]] math::vec2 popups_centred_square(const rect &area, f32 size) noexcept {
            return math::vec2(centre_in(area.min.x, area.width(), size), centre_in(area.min.y, area.height(), size));
        }

        /// <summary>
        /// A window's rectangle on screen.
        /// </summary>
        [[nodiscard]] rect window_rect(const ImGuiWindow &window) noexcept {
            return rect::at(math::vec2(window.Pos.x, window.Pos.y), math::vec2(window.Size.x, window.Size.y));
        }

        /// <summary>
        /// A text's advance width in a role; 0 for an empty text.
        /// </summary>
        [[nodiscard]] f32 popups_text_width(const text_metrics &metrics, type_role role, std::string_view text) {
            return text.empty() ? 0.0f : metrics.measure(role, text).x;
        }

        /// <summary>
        /// True in the frame Enter (or the keypad's) went down.
        /// </summary>
        [[nodiscard]] bool enter_pressed() {
            return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
        }

        /*-------------------------------------------------------------------*/
        // Popup windows

        /// <summary>
        /// The name ImGui's BeginPopupEx gives the window of a popup id.
        /// </summary>
        [[nodiscard]] std::array<char, POPUP_NAME_SIZE> popup_window_name(ImGuiID id) {
            std::array<char, POPUP_NAME_SIZE> name = {};
            ImFormatString(name.data(), name.size(), "##Popup_%08x", id);
            return name;
        }

        /// <summary>
        /// The colours ImGui draws a popup window's decoration in during its Begin, made transparent there: the kit
        /// paints the fill, the edge and a title bar's band after Begin, and the scrollbars' grabs over them
        /// (paint_scrollbars), since what ImGui draws in Begin lies under anything painted after it.
        /// </summary>
        constexpr std::array<ImGuiCol, 9> DECORATION_COLOURS = {
            ImGuiCol_PopupBg,
            ImGuiCol_Border,
            ImGuiCol_TitleBg,
            ImGuiCol_TitleBgActive,
            ImGuiCol_TitleBgCollapsed,
            ImGuiCol_ScrollbarBg,
            ImGuiCol_ScrollbarGrab,
            ImGuiCol_ScrollbarGrabHovered,
            ImGuiCol_ScrollbarGrabActive,
        };

        /// <summary>
        /// The style a popup window is begun with, pushed for its Begin only: the kit draws the fill, the edge and the
        /// scrollbars' grabs, so ImGui's decoration is transparent and borderless; the padding insets the rows, the
        /// rounding shapes the scrollbar, ItemInnerSpacing.x is how far a submenu overlaps its parent
        /// (FindBestWindowPosForPopup reads it), and no least window size keeps a list of one row from growing to
        /// ImGui's 32 px. A window with a title bar (a dialog) gets one 'titleBar' pixels tall: ImGui lays it out as
        /// the font's size and the frame padding above and below.
        /// </summary>
        class popup_begin_style final {
            private:
                bool mTitleBar = false;

            public:
                popup_begin_style(const token_set &tokens, const math::vec2 &padding, f32 titleBar) :
                    mTitleBar(titleBar > 0.0f) {
                    const f32 radius = tokens.px(metric::RADIUS_GROUP);
                    const ImGuiStyle &style = ImGui::GetStyle();
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding.x, padding.y));
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, radius);
                    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, radius);
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, radius);
                    const f32 overlap = popup_px(POPUP_PADDING, tokens);
                    ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(overlap, style.ItemInnerSpacing.y));
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0.0f, 0.0f));
                    if (mTitleBar) {
                        const f32 around = std::max(0.0f, (titleBar - ImGui::GetFontSize()) * 0.5f);
                        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, around));
                    }
                    for (const ImGuiCol colour : DECORATION_COLOURS) {
                        ImGui::PushStyleColor(colour, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                    }
                }

                ~popup_begin_style() {
                    ImGui::PopStyleColor(static_cast<int>(DECORATION_COLOURS.size()));
                    ImGui::PopStyleVar(mTitleBar ? 10 : 9);
                }

                popup_begin_style(const popup_begin_style &) = delete;
                popup_begin_style &operator=(const popup_begin_style &) = delete;
                popup_begin_style(popup_begin_style &&) = delete;
                popup_begin_style &operator=(popup_begin_style &&) = delete;
        };

        /// <summary>
        /// Paints the grabs of the current popup window's scrollbars, which ImGui ran in Begin (their input, and the
        /// scroll it applied) but drew transparent there (popup_begin_style): placed as ImGui's ScrollbarEx places
        /// them, in the scrollbar style colour of their state (PRIMITIVE, 3.16.7). Their track is the popup's fill.
        /// </summary>
        void paint_scrollbars(ImGuiWindow &window) {
            for (const ImGuiAxis axis : {ImGuiAxis_X, ImGuiAxis_Y}) {
                const bool shown = axis == ImGuiAxis_X ? window.ScrollbarX : window.ScrollbarY;
                if (!shown) {
                    continue;
                }
                const ImRect frame = ImGui::GetWindowScrollbarRect(&window, axis);
                const rect area{math::vec2(frame.Min.x, frame.Min.y), math::vec2(frame.Max.x, frame.Max.y)};
                detail::paint_scrollbar_grab(window, axis == ImGuiAxis_X ? 0 : 1, area);
            }
        }

        /// <summary>
        /// Paints the current popup window's chrome under everything it will hold: the shadow, the fill and the
        /// POPUP_LINE edge, then the scrollbars' grabs over them. Begin clipped the draw list to the window's inner
        /// rectangle, which leaves out the padding, the scrollbars and the shadow, so the chrome is painted under a
        /// clip rectangle of its own.
        /// </summary>
        void paint_popup_chrome(kit_context &kit, colour_token fill) {
            ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
            const token_set &tokens = kit.tokens();
            const rect area = window_rect(window);
            const f32 radius = tokens.px(metric::RADIUS_GROUP);
            const f32 shadow = popup_px(POPUP_SHADOW, tokens);
            ImDrawList &list = *window.DrawList;
            // The shadow's layers grow by its size and sit half of it lower.
            const f32 reach = shadow * 2.0f;
            list.PushClipRect(
              ImVec2(area.min.x - reach, area.min.y - reach),
              ImVec2(area.max.x + reach, area.max.y + reach),
              false
            );
            const painter paint(list, kit);
            paint.shadow(area, radius, shadow);
            paint.fill(area, fill, radius);
            paint.stroke(area, colour_token::POPUP_LINE, radius);
            paint_scrollbars(window);
            list.PopClipRect();
        }

        /// <summary>
        /// Paints the current tooltip window's fill opaque over the one Begin drew, its POPUP_LINE edge with it: ImGui
        /// draws a drag and drop tooltip (the chip a carried row, tile or colour shows) at 60 % of PopupBg's opacity,
        /// and nothing lets a caller change that (BeginTooltipEx sets the next window's background alpha itself), so
        /// the chip read two-toned over the rows it crossed (the v10 images: Midnight's #28354e over a selected row,
        /// #21242a off it). Begin clipped the draw list to the inner rectangle, so the fill has a clip rectangle of its
        /// own.
        /// </summary>
        void paint_opaque_tooltip(kit_context &kit, f32 radius) {
            ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
            const rect area = window_rect(window);
            ImDrawList &list = *window.DrawList;
            list.PushClipRect(ImVec2(area.min.x, area.min.y), ImVec2(area.max.x, area.max.y), false);
            const painter paint(list, kit);
            paint.fill(area, colour_token::POPUP, radius);
            paint.stroke(area, colour_token::POPUP_LINE, radius);
            list.PopClipRect();
        }

        /// <summary>
        /// Keeps the widest a row of 'window' may be (ROW_CAP_KEY): a menu's content width at its greatest width.
        /// </summary>
        void set_row_cap(ImGuiWindow &window, f32 width) {
            window.StateStorage.SetFloat(ImHashStr(ROW_CAP_KEY), std::max(0.0f, width));
        }

        /// <summary>
        /// The widest a row of the current window may be (set_row_cap); 0 when nothing caps it (a list, a dialog).
        /// </summary>
        [[nodiscard]] f32 row_cap() {
            const ImGuiWindow *window = ImGui::GetCurrentWindowRead();
            return window == nullptr ? 0.0f : window->StateStorage.GetFloat(ImHashStr(ROW_CAP_KEY), 0.0f);
        }

        /// <summary>
        /// Starts a new frame of a menu's shared columns: what its rows declared in the last frame they were drawn is
        /// what they share now (ImGui's menu columns feedback). A menu appended to in the same frame keeps its own.
        /// </summary>
        void begin_menu_columns(ImGuiWindow &window, ImGuiID popup) {
            ImGuiStorage &storage = window.StateStorage;
            const ImGuiID frameKey = ImHashStr(COLUMNS_FRAME_KEY, 0, popup);
            const int frame = ImGui::GetFrameCount();
            if (storage.GetInt(frameKey, -1) == frame) {
                return;
            }
            storage.SetInt(frameKey, frame);
            const ImGuiID nextKey = ImHashStr(COLUMNS_NEXT_KEY, 0, popup);
            storage.SetInt(ImHashStr(COLUMNS_SHOWN_KEY, 0, popup), storage.GetInt(nextKey, 0));
            storage.SetInt(nextKey, 0);
        }

        [[nodiscard]] int column_bits(const menu_columns &columns) noexcept {
            return (columns.icon ? ICON_COLUMN_BIT : 0) | (columns.mark ? MARK_COLUMN_BIT : 0);
        }

        /// <summary>
        /// The columns a row of the current popup lays out with: those the popup's rows shared last frame plus the
        /// row's own, which it declares for the next frame. Outside a popup the row's own.
        /// </summary>
        [[nodiscard]] menu_columns shared_columns(const menu_columns &own) {
            ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
            if ((window.Flags & ImGuiWindowFlags_Popup) == 0 || window.PopupId == 0) {
                return own;
            }
            ImGuiStorage &storage = window.StateStorage;
            const ImGuiID nextKey = ImHashStr(COLUMNS_NEXT_KEY, 0, window.PopupId);
            const int ownBits = column_bits(own);
            const int next = storage.GetInt(nextKey, 0);
            if ((next | ownBits) != next) {
                storage.SetInt(nextKey, next | ownBits);
            }
            const int shown = storage.GetInt(ImHashStr(COLUMNS_SHOWN_KEY, 0, window.PopupId), 0) | ownBits;
            return menu_columns{(shown & ICON_COLUMN_BIT) != 0, (shown & MARK_COLUMN_BIT) != 0};
        }

        /// <summary>
        /// ImGui's IsRootOfOpenMenuSet (static in imgui_widgets.cpp): true when the current window opened the menu
        /// above the current popup level, on the same navigation layer, so the pointer may hover across the set.
        /// </summary>
        [[nodiscard]] bool is_root_of_open_menu_set() {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            ImGuiWindow *window = context.CurrentWindow;
            if (context.OpenPopupStack.Size <= context.BeginPopupStack.Size) {
                return false;
            }
            if ((window->Flags & ImGuiWindowFlags_ChildMenu) != 0) {
                return false;
            }
            const ImGuiPopupData &upper = context.OpenPopupStack[context.BeginPopupStack.Size];
            if (window->DC.NavLayerCurrent != upper.ParentNavLayer) {
                return false;
            }
            return upper.Window != nullptr && (upper.Window->Flags & ImGuiWindowFlags_ChildMenu) != 0 &&
              ImGui::IsWindowChildOf(upper.Window, window, true, false);
        }

        /// <summary>
        /// Begins a menu's popup window as ImGui's BeginPopupMenuEx does (the window recycled by depth,
        /// "<label>###Menu_<depth>"), in the kit's popup style, and paints its chrome. The kit context's layout host is
        /// cleared inside and handed back through 'savedHost'. False when the popup is not open (or ImGui clipped it).
        /// </summary>
        [[nodiscard]] bool begin_menu_window(
          kit_context &kit,
          ImGuiID id,
          std::string_view label,
          ImGuiWindowFlags flags,
          layout_host *&savedHost
        ) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            if (!ImGui::IsPopupOpen(id, ImGuiPopupFlags_None)) {
                context.NextWindowData.ClearFlags();
                return false;
            }
            const token_set &tokens = kit.tokens();
            std::array<char, MENU_NAME_SIZE> name = {};
            const int length = std::min(static_cast<int>(label.size()), MAX_LABEL_IN_NAME);
            const char *text = label.empty() ? "" : label.data();
            ImFormatString(name.data(), name.size(), "%.*s###Menu_%02d", length, text, context.BeginMenuDepth);

            const f32 padding = popup_px(POPUP_PADDING, tokens);
            // A menu grows at most MENU_MAX_WIDTH wide; its rows take no more than its content width there.
            const f32 widest = popup_px(MENU_MAX_WIDTH, tokens);
            ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(widest, FLT_MAX));
            // Rows are packed: the kit spaces them itself. Kept for the popup's body.
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
            bool open = false;
            {
                const popup_begin_style style(tokens, math::vec2(padding, padding), 0.0f);
                open = ImGui::Begin(name.data(), nullptr, flags | ImGuiWindowFlags_Popup);
            }
            if (!open) {
                // Begin returns false for a popup ImGui clipped (a display of no size): its End is still due.
                ImGui::EndPopup();
                ImGui::PopStyleVar();
                return false;
            }
            // A menu submitted again in the frame appends to the window its first submission began: its chrome is
            // under the rows drawn so far, and painted again it would cover them.
            if (context.CurrentWindow->BeginCount == 1) {
                paint_popup_chrome(kit, colour_token::POPUP);
            }
            set_row_cap(*context.CurrentWindow, widest - padding * 2.0f);
            begin_menu_columns(*context.CurrentWindow, id);
            savedHost = kit.host();
            kit.set_host(nullptr);
            return true;
        }

        /// <summary>
        /// Ends a menu's popup window begun by begin_menu_window (ImGui's EndMenu: Left on a submenu whose move found
        /// nothing closes it).
        /// </summary>
        void end_menu_window(kit_context &kit, layout_host *savedHost) {
            kit.set_host(savedHost);
            ImGui::PopStyleVar();
            ImGui::EndMenu();
        }

        /// <summary>
        /// Begins a popup window through ImGui's BeginPopupEx ("##Popup_<id>") in the kit's popup style and paints its
        /// chrome in 'fill' (once a frame: a popup submitted again in the frame appends to the window). 'titleBar'
        /// above 0 gives the window ImGui's title bar that tall (flags without NoTitleBar; the kit paints it). The kit
        /// context's layout host is cleared inside and handed back through 'savedHost'. False when the popup is not
        /// open (or ImGui clipped it).
        /// </summary>
        [[nodiscard]] bool begin_popup_window(
          kit_context &kit,
          ImGuiID id,
          ImGuiWindowFlags flags,
          const math::vec2 &padding,
          const math::vec2 &spacing,
          colour_token fill,
          f32 titleBar,
          layout_host *&savedHost
        ) {
            if (!ImGui::IsPopupOpen(id, ImGuiPopupFlags_None)) {
                ImGui::GetCurrentContext()->NextWindowData.ClearFlags();
                return false;
            }
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing.x, spacing.y));
            bool open = false;
            {
                const popup_begin_style style(kit.tokens(), padding, titleBar);
                // BeginPopupEx ends the window itself when Begin returns false.
                open = ImGui::BeginPopupEx(id, flags);
            }
            if (!open) {
                ImGui::PopStyleVar();
                return false;
            }
            if (ImGui::GetCurrentWindowRead()->BeginCount == 1) {
                paint_popup_chrome(kit, fill);
            }
            savedHost = kit.host();
            kit.set_host(nullptr);
            return true;
        }

        void end_popup_window(kit_context &kit, layout_host *savedHost) {
            kit.set_host(savedHost);
            ImGui::PopStyleVar();
            ImGui::EndPopup();
        }

        /// <summary>
        /// Begins a popup of menu items (a popup menu, a context menu): the menu surface, POPUP_PADDING around its
        /// packed rows, which share the icon and mark columns their menu's rows had the frame before, as a menu's do.
        /// </summary>
        [[nodiscard]] bool begin_menu_popup(
          kit_context &kit,
          ImGuiID id,
          f32 minWidth,
          layout_host *&savedHost,
          f32 maxHeight = FLT_MAX
        ) {
            const token_set &tokens = kit.tokens();
            const f32 padding = popup_px(POPUP_PADDING, tokens);
            const math::vec2 inset(padding, padding);
            const math::vec2 packed(0.0f, 0.0f);
            // At least 'minWidth' (its opener's) and at most MENU_MAX_WIDTH, or the opener's width where that is wider.
            const f32 least = std::max(0.0f, minWidth);
            const f32 most = std::max(least, popup_px(MENU_MAX_WIDTH, tokens));
            ImGui::SetNextWindowSizeConstraints(ImVec2(least, 0.0f), ImVec2(most, maxHeight));
            if (!begin_popup_window(kit, id, POPUP_MENU_FLAGS, inset, packed, colour_token::POPUP, 0.0f, savedHost)) {
                return false;
            }
            ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
            set_row_cap(window, most - padding * 2.0f);
            begin_menu_columns(window, id);
            return true;
        }

        /// <summary>
        /// Sets the next window's position for a popup of 'id' below 'anchor', or above it where there is no room below
        /// (ImGui's combo policy), the popup being 'size' (nullopt: its auto-fit size, known from its second frame;
        /// its first frame is hidden and measured, at the anchor's lower corner).
        /// </summary>
        void place_below(
          ImGuiID id,
          const rect &anchor,
          const std::optional<math::vec2> &size,
          bool alignRight = false
        ) {
            const std::array<char, POPUP_NAME_SIZE> name = popup_window_name(id);
            ImGuiWindow *window = ImGui::FindWindowByName(name.data());
            const ImVec2 corner(anchor.min.x, anchor.max.y);
            ImVec2 expected(0.0f, 0.0f);
            if (size.has_value()) {
                expected = ImVec2(size->x, size->y);
            } else if (window != nullptr && window->WasActive) {
                expected = ImGui::CalcWindowNextAutoFitSize(window);
            } else {
                ImGui::SetNextWindowPos(corner);
                return;
            }
            ImRect outer = {};
            if (window != nullptr) {
                outer = ImGui::GetPopupAllowedExtentRect(window);
            } else {
                const ImGuiViewport *viewport = ImGui::GetMainViewport();
                const ImVec2 end(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
                outer = ImRect(viewport->Pos, end);
            }
            ImGuiDir direction = alignRight ? ImGuiDir_Left : ImGuiDir_Down;
            const ImVec2 position = ImGui::FindBestWindowPosForPopupEx(
              corner,
              expected,
              &direction,
              outer,
              to_imrect(anchor),
              ImGuiPopupPositionPolicy_ComboBox
            );
            if (window != nullptr) {
                window->AutoPosLastDirection = direction;
            }
            ImGui::SetNextWindowPos(position);
        }

        /// <summary>
        /// True when the open popup of 'id' at the current level begins its window this frame for the first time
        /// since it opened, as ImGui's Begin decides a popup is appearing: its window was not drawn last frame, or the
        /// popup was opened again since (OpenPopupEx forgets the window of a popup it opens).
        /// </summary>
        [[nodiscard]] bool popup_appearing(ImGuiID id) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            const std::array<char, POPUP_NAME_SIZE> name = popup_window_name(id);
            const ImGuiWindow *window = ImGui::FindWindowByName(name.data());
            if (window == nullptr || window->LastFrameActive < context.FrameCount - 1) {
                return true;
            }
            const int level = context.BeginPopupStack.Size;
            return level >= context.OpenPopupStack.Size || context.OpenPopupStack[level].Window != window;
        }

        /// <summary>
        /// A menu with expanding groups measures its closed height once, on the hidden opening frame. Prefer below
        /// when that fits. Keep the chosen edge of the button and let excess rows scroll instead of flipping sides.
        /// </summary>
        [[nodiscard]] f32 place_growing_menu(ImGuiID id, const rect &anchor, bool alignRight) {
            ImGuiStorage &state = popups_require_window()->StateStorage;
            const ImGuiID sideKey = ImHashStr("kit.menu.side", 0, id);
            if (popup_appearing(id)) {
                state.SetInt(sideKey, ImGuiDir_None);
                ImGui::SetNextWindowPos(ImVec2(anchor.min.x, anchor.max.y));
                return FLT_MAX;
            }
            ImGuiWindow *window = ImGui::FindWindowByName(popup_window_name(id).data());
            const ImRect outer = ImGui::GetPopupAllowedExtentRect(window);
            const ImVec2 size = ImGui::CalcWindowNextAutoFitSize(window);
            const f32 below = outer.Max.y - anchor.max.y;
            const f32 above = anchor.min.y - outer.Min.y;
            int side = state.GetInt(sideKey, ImGuiDir_None);
            if (side == ImGuiDir_None) {
                side = size.y <= below || below >= above ? ImGuiDir_Down : ImGuiDir_Up;
                state.SetInt(sideKey, side);
            }
            const bool down = side == ImGuiDir_Down;
            const f32 x = alignRight ? anchor.max.x - size.x : anchor.min.x;
            const f32 left = std::clamp(x, outer.Min.x, std::max(outer.Min.x, outer.Max.x - size.x));
            const ImVec2 position(left, down ? anchor.max.y : anchor.min.y);
            ImGui::SetNextWindowPos(position, ImGuiCond_Always, ImVec2(0.0f, down ? 0.0f : 1.0f));
            return std::max(1.0f, down ? below : above);
        }

        /*-------------------------------------------------------------------*/
        // Rows

        /// <summary>
        /// How far the current window's layout reached across before an item (ImGui's CursorMaxPos.x): what an auto-fit
        /// window's width follows.
        /// </summary>
        [[nodiscard]] f32 layout_reach() {
            return popups_require_window()->DC.CursorMaxPos.x;
        }

        /// <summary>
        /// Takes back what an item registered beyond its natural width when it spans the width left on the line (a
        /// row, a dialog's button row), as ImGui's Selectable registers only its label's width and extends its box: an
        /// auto-fit popup then shrinks when its rows do, where registering the width it has kept it at least that wide.
        /// The item's own box, its hover and its paint are unchanged.
        /// </summary>
        void keep_natural_reach(f32 before, f32 left, f32 naturalWidth) {
            ImGuiWindow &window = *popups_require_window();
            window.DC.CursorMaxPos.x = std::max(before, left + std::max(0.0f, naturalWidth));
        }

        /// <summary>
        /// How a row behaves: what the frame record calls it, the ButtonBehavior flags, whether the pointer moves the
        /// keyboard focus to it (ImGui's SetNavIdOnHover, which menus use), whether it is held while the mouse button
        /// is down over it (an item that presses on release holds no active id), and whether it hovers across an open
        /// menu set.
        /// </summary>
        struct row_behaviour {
            widget_kind kind = widget_kind::MENU_ITEM;
            ImGuiButtonFlags flags = ImGuiButtonFlags_None;
            bool navOnHover = false;
            bool holdWhileDown = false;
            bool hoverAcrossMenus = false;
        };

        /// <summary>
        /// A row of a menu, a menu bar or a list: a passive widget_scope registers it (focusable, so keyboard
        /// navigation stops at it, but without the scope's own hover test), then ImGui's ButtonBehavior runs with the
        /// flags of ImGui's menus, which widget_options cannot express. A disabled row only tests the hover (it claims
        /// ImGui's hovered id, reports none and never presses, as widget_scope's disabled widgets). The window's layout
        /// keeps 'naturalWidth' of the row (rounded up to a whole pixel), whatever width its bounds take. The record is
        /// written with what the behaviour found once the widget scope has closed.
        /// </summary>
        class row_scope final {
            private:
                std::optional<widget_scope> mScope = std::nullopt;
                kit_context *mKit = nullptr;
                record_item mItem = {};
                u32 mRecordIndex = NO_RECORD_ITEM;
                item_state_flags mState = item_state_flags::NONE;
                item_state_flags mLook = item_state_flags::NONE;
                bool mMouseHovered = false;

            public:
                row_scope(std::string_view key, const rect &bounds, f32 naturalWidth, const row_behaviour &behaviour) :
                    mKit(&require_kit()) {
                    widget_options options = {};
                    options.kind = behaviour.kind;
                    options.interactive = false;
                    options.hoverable = false;
                    options.focusable = true;
                    // Pushed around the registration, so ItemAdd stores it in the item data ButtonBehavior reads.
                    if (behaviour.hoverAcrossMenus) {
                        ImGui::PushItemFlag(ImGuiItemFlags_NoWindowHoverableCheck, true);
                    }
                    const f32 before = layout_reach();
                    mScope.emplace(key, bounds, options);
                    keep_natural_reach(before, bounds.min.x, std::min(std::ceil(naturalWidth), bounds.width()));
                    if (behaviour.hoverAcrossMenus) {
                        ImGui::PopItemFlag();
                    }
                    const widget_scope &scope = *mScope;
                    if (scope.visible()) {
                        mState |= item_state_flags::VISIBLE;
                    }
                    if (scope.focused()) {
                        mState |= item_state_flags::FOCUSED;
                    }
                    if (scope.disabled()) {
                        mState |= item_state_flags::DISABLED;
                    }
                    if (scope.visible() && scope.id() != 0) {
                        mState |= item_state_flags::INTERACTIVE;
                        run(behaviour);
                    }
                    // A previewed state (the Widget gallery) shows as on any widget: the scope adds it only to a
                    // widget that is drawn and enabled.
                    mLook = mState | (scope.look() & PREVIEWABLE_STATES);
                    mItem.kind = behaviour.kind;
                    mItem.id = scope.id();
                    mItem.bounds = scope.bounds();
                    mRecordIndex = scope.record_index();
                }

                ~row_scope() {
                    // The scope writes its own record when it closes; the row's state then replaces it.
                    mScope.reset();
                    if (mRecordIndex == NO_RECORD_ITEM) {
                        return;
                    }
                    mItem.state = mState;
                    mKit->record().update(mRecordIndex, mItem);
                }

                row_scope(const row_scope &) = delete;
                row_scope &operator=(const row_scope &) = delete;
                row_scope(row_scope &&) = delete;
                row_scope &operator=(row_scope &&) = delete;

            public:
                [[nodiscard]] u32 id() const noexcept {
                    return mScope->id();
                }

                [[nodiscard]] const rect &bounds() const noexcept {
                    return mScope->bounds();
                }

                [[nodiscard]] bool visible() const noexcept {
                    return has(mState, item_state_flags::VISIBLE);
                }

                [[nodiscard]] bool disabled() const noexcept {
                    return has(mState, item_state_flags::DISABLED);
                }

                [[nodiscard]] bool pressed() const noexcept {
                    return has(mState, item_state_flags::PRESSED);
                }

                /// <summary>
                /// The pointer is over the row and ImGui gave it the hover (not the keyboard's highlight).
                /// </summary>
                [[nodiscard]] bool mouse_hovered() const noexcept {
                    return mMouseHovered;
                }

                [[nodiscard]] item_state_flags look() const noexcept {
                    return mLook;
                }

                [[nodiscard]] painter paint() const {
                    return mScope->paint();
                }

                [[nodiscard]] const token_set &tokens() const noexcept {
                    return mKit->tokens();
                }

                [[nodiscard]] kit_context &kit() const noexcept {
                    return *mKit;
                }

                void describe(colour_token fill, colour_token line, colour_token text, type_role role) noexcept {
                    mScope->describe(fill, line, text, role);
                    mItem.fill = fill;
                    mItem.line = line;
                    mItem.text = text;
                    mItem.role = role;
                }

            private:
                void run(const row_behaviour &behaviour) {
                    ImGuiContext &context = *ImGui::GetCurrentContext();
                    const ImRect box = to_imrect(mScope->bounds());
                    const ImGuiID id = mScope->id();
                    if (has(mState, item_state_flags::DISABLED)) {
                        // ButtonBehavior presses on a navigation activation whatever the disabled flag: not run.
                        (void) ImGui::ItemHoverable(box, id, context.LastItemData.ItemFlags);
                        if (context.ActiveId == id) {
                            ImGui::ClearActiveID();
                        }
                        return;
                    }
                    bool hovered = false;
                    bool held = false;
                    const bool pressed = ImGui::ButtonBehavior(box, id, &hovered, &held, behaviour.flags);
                    // ImGui's Selectable: a press, or the pointer on a menu's row, moves the keyboard focus to it, so
                    // the keyboard goes on from where the pointer is.
                    ImGuiWindow *window = context.CurrentWindow;
                    const bool moveFocus = pressed || (hovered && behaviour.navOnHover);
                    const bool sameLayer = context.NavWindow == window &&
                      context.NavLayer == window->DC.NavLayerCurrent;
                    if (moveFocus && !context.NavHighlightItemUnderNav && sameLayer) {
                        const ImRect relative = ImGui::WindowRectAbsToRel(window, box);
                        ImGui::SetNavID(id, window->DC.NavLayerCurrent, context.CurrentFocusScopeId, relative);
                        if (context.IO.ConfigNavCursorVisibleAuto) {
                            context.NavCursorVisible = false;
                        }
                    }
                    mMouseHovered = context.HoveredId == id && !context.NavHighlightItemUnderNav;
                    const bool buttonDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
                    const bool down = behaviour.holdWhileDown && mMouseHovered && buttonDown;
                    if (hovered) {
                        mState |= item_state_flags::HOVERED;
                    }
                    if (held || down) {
                        mState |= item_state_flags::HELD;
                    }
                    if (pressed) {
                        mState |= item_state_flags::PRESSED;
                    }
                }
        };

        /// <summary>
        /// The tokens of a ghost row in a tone: its fill (clear at rest, the ghost's steps or the alert tones'), its
        /// text (text, or the tone's), the shortcut (faint at rest, the detail's colour once stepped: 3.16.12), a
        /// detail in the shortcut's place and a submenu's chevron (muted, or the tone's, at rest too: a detail tells
        /// rows apart, so it is never a faint hint); all DISABLED_TEXT and no fill when disabled. 'open' (a title or
        /// a row whose menu is open) takes the hovered fill.
        /// </summary>
        struct row_colours {
            colour_token fill = colour_token::CLEAR;
            colour_token text = colour_token::BODY_TEXT;
            colour_token shortcut = colour_token::FAINT;
            colour_token detail = colour_token::MUTED;
            colour_token chevron = colour_token::MUTED;
        };

        [[nodiscard]] row_colours colours_of_row(tone emphasis, item_state_flags look, bool disabled, bool open) {
            if (disabled) {
                return row_colours{
                  colour_token::CLEAR,
                  colour_token::DISABLED_TEXT,
                  colour_token::DISABLED_TEXT,
                  colour_token::DISABLED_TEXT,
                  colour_token::DISABLED_TEXT,
                };
            }
            const detail::state_fills fills = detail::ghost_fills(emphasis);
            const bool plain = emphasis == tone::NONE;
            const bool stepped = open || has(look, item_state_flags::HOVERED) || has(look, item_state_flags::HELD) ||
              has(look, item_state_flags::FOCUSED);
            row_colours colours = {};
            colours.text = plain ? colour_token::BODY_TEXT : colours_of(emphasis).text;
            colours.chevron = plain ? colour_token::MUTED : colours.text;
            colours.shortcut = !stepped ? colour_token::FAINT : colours.chevron;
            colours.detail = colours.chevron;
            if (has(look, item_state_flags::HELD)) {
                colours.fill = fills.held;
            } else if (stepped) {
                colours.fill = fills.hovered;
            } else {
                colours.fill = fills.rest;
            }
            return colours;
        }

        /// <summary>
        /// Draws the vertices from 'first' to the end of a draw list a quarter turn about 'centre', down becoming
        /// right: chevron.down rotated -90 degrees, a submenu's arrow (3.16.6).
        /// </summary>
        void turn_to_point_right(ImDrawList &list, int first, const math::vec2 &centre) {
            for (int index = first; index < list.VtxBuffer.Size; ++index) {
                ImDrawVert &vertex = list.VtxBuffer[index];
                const f32 x = vertex.pos.x - centre.x;
                const f32 y = vertex.pos.y - centre.y;
                vertex.pos = ImVec2(centre.x + y, centre.y - x);
            }
        }

        /// <summary>
        /// What a menu row's trailing mark shows.
        /// </summary>
        enum class row_mark : u8 {
            NONE = 0,
            CHECK,
            SUBMENU
        };

        /// <summary>
        /// What a menu row draws.
        /// </summary>
        struct row_content {
            std::string_view label = {};
            std::string_view shortcut = {};
            std::string_view detail = {};       // drawn in the shortcut's place when there is no shortcut
            std::string_view icon = {};
            tone emphasis = tone::NONE;
            row_mark mark = row_mark::NONE;
            std::optional<bool> expanded = {};
            bool nested = false;
            std::optional<rect> highlight = {};
        };

        /// <summary>One level for a heading's disclosure and another for each child label.</summary>
        [[nodiscard]] f32 menu_indent(const token_set &tokens, bool heading, bool nested) {
            const f32 step = tokens.px(metric::ICON_TINY) + tokens.px(metric::GAP_ROW);
            return heading ? step : (nested ? 2.0f * step : 0.0f);
        }

        /// <summary>
        /// Paints a menu row (an item, or a submenu's row) in its look and records its tokens.
        /// </summary>
        void paint_menu_row(row_scope &row, const row_content &content, const menu_columns &columns, bool open) {
            row_colours colours = colours_of_row(content.emphasis, row.look(), row.disabled(), open);
            const bool heading = content.expanded.has_value();
            const type_role role = heading ? type_role::HEADING : type_role::CONTROL;
            if (heading && !row.disabled()) {
                colours.text = colour_token::STRONG;
            }
            row.describe(colours.fill, colour_token::CLEAR, colours.text, role);
            if (!row.visible()) {
                return;
            }
            const token_set &tokens = row.tokens();
            const text_metrics &metrics = row.kit().metrics();
            const painter paint = row.paint();
            const rect &bounds = row.bounds();
            paint.fill(content.highlight.value_or(bounds), colours.fill, tokens.px(metric::RADIUS_FIELD));
            const bool shortcut = !content.shortcut.empty();
            const std::string_view trailing = shortcut ? content.shortcut : content.detail;
            const f32 trailingWidth = popups_text_width(metrics, type_role::CONTROL, trailing);
            menu_row_parts parts = arrange_menu_row(bounds, trailingWidth, columns, tokens);
            if (heading && paint.draw_list() != nullptr) {
                const f32 size = tokens.px(metric::ICON_TINY);
                const math::vec2 corner(parts.label.min.x, centre_in(bounds.min.y, bounds.height(), size));
                ImDrawList &list = *paint.draw_list();
                const int first = list.VtxBuffer.Size;
                paint.icon(SUBMENU_ICON, corner, size, colours.chevron);
                if (!*content.expanded) {
                    turn_to_point_right(list, first, corner + math::vec2(size * 0.5f));
                }
            }
            const f32 indent = menu_indent(tokens, heading, content.nested);
            parts.label.min.x = std::min(parts.label.min.x + indent, parts.label.max.x);
            if (!content.icon.empty() && !parts.icon.empty()) {
                paint.icon(content.icon, parts.icon.min, tokens.px(metric::ICON), colours.text);
            }
            paint.text_in(role, parts.label, colours.text, content.label);
            if (!trailing.empty()) {
                const colour_token ink = shortcut ? colours.shortcut : colours.detail;
                paint.text_in(type_role::CONTROL, parts.shortcut, ink, trailing);
            }
            if (content.mark == row_mark::CHECK && !parts.mark.empty()) {
                const f32 size = tokens.px(metric::ICON_SMALL);
                paint.icon(CHECK_ICON, popups_centred_square(parts.mark, size), size, colours.text);
            }
            if (content.mark == row_mark::SUBMENU && !parts.mark.empty() && paint.draw_list() != nullptr) {
                const f32 size = tokens.px(metric::ICON_TINY);
                const math::vec2 corner = popups_centred_square(parts.mark, size);
                ImDrawList &list = *paint.draw_list();
                const int first = list.VtxBuffer.Size;
                paint.icon(SUBMENU_ICON, corner, size, colours.chevron);
                turn_to_point_right(list, first, corner + math::vec2(size * 0.5f, size * 0.5f));
            }
        }

        /// <summary>
        /// Paints a menu bar title (a ghost button: the label with PAD_CONTROL each side) and records its tokens.
        /// </summary>
        void paint_title(row_scope &row, std::string_view label, tone emphasis, bool open) {
            const row_colours colours = colours_of_row(emphasis, row.look(), row.disabled(), open);
            row.describe(colours.fill, colour_token::CLEAR, colours.text, type_role::CONTROL);
            if (!row.visible()) {
                return;
            }
            const token_set &tokens = row.tokens();
            const painter paint = row.paint();
            const rect &bounds = row.bounds();
            paint.fill(bounds, colours.fill, tokens.px(metric::RADIUS_CONTROL));
            paint.text_in(type_role::CONTROL, bounds.inset(tokens.px(metric::PAD_CONTROL), 0.0f), colours.text, label);
        }

        /// <summary>
        /// The rectangle of a title in the current menu bar: at the layout cursor, centred in MENU_BAR (outside a menu
        /// bar's layer, at the cursor).
        /// </summary>
        [[nodiscard]] rect title_rect(const ImGuiWindow &window, const math::vec2 &size, const token_set &tokens) {
            const math::vec2 cursor = layout_cursor();
            f32 top = cursor.y;
            if (window.DC.MenuBarAppending) {
                top = centre_in(window.MenuBarRect().Min.y, tokens.px(metric::MENU_BAR), size.y);
            }
            return rect::at(math::vec2(cursor.x, top), size);
        }

        /// <summary>
        /// The rectangle of a row in a vertical menu or list: at the layout cursor, across the width left on the line
        /// and at least 'naturalWidth' (a popup sizing itself in its first frame has no width yet), rounded up to a
        /// whole pixel: ImGui truncates a window's content size, so a fractional widest row would stay a fraction
        /// wider than the rows beside it, which take the width left on the line. In a menu it is no wider than the
        /// menu's row cap (MENU_MAX_WIDTH), where a longer row's label ends in an ellipsis.
        /// </summary>
        [[nodiscard]] rect row_rect(f32 naturalWidth, f32 height) {
            f32 width = std::max(std::ceil(naturalWidth), std::max(0.0f, available_width()));
            const f32 cap = row_cap();
            if (cap > 0.0f) {
                width = std::min(width, std::floor(cap));
            }
            return rect::at(layout_cursor(), math::vec2(width, height));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Metrics and menu rows

    f32 popup_px(f32 base, const token_set &tokens) noexcept {
        return std::round(base * tokens.scale);
    }

    dialog_body_span dialog_body_span_of(f32 minWidth, f32 workWidth, const token_set &tokens) noexcept {
        const f32 padding = popup_px(DIALOG_PADDING, tokens) * 2.0f;
        const f32 least = std::max(0.0f, popup_px(std::max(0.0f, minWidth), tokens) - padding);
        const f32 most = std::floor(std::max(0.0f, workWidth) * DIALOG_MAX_SHARE) - padding;
        return dialog_body_span{.least = least, .most = std::max(least, most)};
    }

    dialog_body_span dialog_body_span_of(f32 minWidth) {
        const kit_context *kit = current();
        if (kit == nullptr || ImGui::GetCurrentContext() == nullptr) {
            return {};
        }
        return dialog_body_span_of(minWidth, ImGui::GetMainViewport()->WorkSize.x, kit->tokens());
    }

    f32 menu_bar_height(const token_set &tokens) noexcept {
        return tokens.px(metric::MENU_BAR) + tokens.px(metric::LINE_WIDTH);
    }

    f32 menu_row_width(
      f32 labelWidth,
      f32 shortcutWidth,
      const menu_columns &columns,
      const token_set &tokens
    ) noexcept {
        const f32 padding = tokens.px(metric::PAD_CONTROL);
        const f32 gap = tokens.px(metric::GAP_ROW);
        f32 width = padding * 2.0f + std::max(0.0f, labelWidth);
        if (columns.icon) {
            width += tokens.px(metric::ICON) + gap;
        }
        if (shortcutWidth > 0.0f) {
            width += popup_px(MENU_SHORTCUT_GAP, tokens) + shortcutWidth;
        }
        if (columns.mark) {
            width += gap + tokens.px(metric::ICON_SMALL);
        }
        return width;
    }

    menu_row_parts arrange_menu_row(
      const rect &row,
      f32 shortcutWidth,
      const menu_columns &columns,
      const token_set &tokens
    ) noexcept {
        const f32 padding = tokens.px(metric::PAD_CONTROL);
        const f32 gap = tokens.px(metric::GAP_ROW);
        menu_row_parts parts = {};
        f32 start = row.min.x + padding;
        f32 end = row.max.x - padding;
        if (columns.icon) {
            const f32 icon = tokens.px(metric::ICON);
            const f32 top = centre_in(row.min.y, row.height(), icon);
            parts.icon = rect::at(math::vec2(start, top), math::vec2(icon, icon));
            start += icon + gap;
        }
        if (columns.mark) {
            const f32 mark = tokens.px(metric::ICON_SMALL);
            parts.mark = rect{math::vec2(end - mark, row.min.y), math::vec2(end, row.max.y)};
            end -= mark + gap;
        }
        if (shortcutWidth > 0.0f) {
            parts.shortcut = rect{math::vec2(end - shortcutWidth, row.min.y), math::vec2(end, row.max.y)};
            end -= shortcutWidth + popup_px(MENU_SHORTCUT_GAP, tokens);
        }
        parts.label = rect{math::vec2(start, row.min.y), math::vec2(std::max(start, end), row.max.y)};
        return parts;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The menu bar

    menu_bar::menu_bar() :
        mKit(&require_kit()) {
        CONJURE_ASSERT(ImGui::GetCurrentContext() != nullptr, "a menu_bar opens inside an ImGui frame");
        const token_set &tokens = mKit->tokens();
        const f32 height = menu_bar_height(tokens);
        // BeginMainMenuBar makes the bar GetFrameHeight() tall, the font size and the frame padding above and below,
        // and its menu layer as tall; its window padding is where the first title starts. Its titles are laid out one
        // after another, MENU_BAR_GAP apart: that spacing stays pushed for them.
        const f32 framePadding = std::max(0.0f, (height - ImGui::GetFontSize()) * 0.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(popup_px(MENU_BAR_GAP, tokens), 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, framePadding));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(popup_px(MENU_BAR_PADDING, tokens), 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        mOpen = ImGui::BeginMainMenuBar();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        if (!mOpen) {
            // BeginMainMenuBar ended the window itself.
            ImGui::PopStyleVar();
            return;
        }
        mHost = mKit->host();
        mKit->set_host(nullptr);

        // The bar's chrome and record: a passive frame over the window, MENU_BAR of the title fill and the line2 edge
        // below. The layout guard keeps the titles' cursor where BeginMenuBar put it.
        const ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
        const rect bounds = rect::at(math::vec2(window.Pos.x, window.Pos.y), math::vec2(window.Size.x, height));
        const layout_guard guard;
        widget_scope scope(MENU_BAR_KEY, bounds, detail::frame_options(widget_kind::CONTAINER));
        scope.describe(colour_token::MENU, colour_token::LINE2, colour_token::BODY_TEXT, type_role::CONTROL);
        if (!scope.visible()) {
            return;
        }
        const painter paint = scope.paint();
        const f32 bar = tokens.px(metric::MENU_BAR);
        (void) paint.fill(rect{bounds.min, math::vec2(bounds.max.x, bounds.min.y + bar)}, fill_token::TITLE);
        paint.fill(rect{math::vec2(bounds.min.x, bounds.min.y + bar), bounds.max}, colour_token::LINE2);
    }

    menu_bar::~menu_bar() {
        if (!mOpen) {
            return;
        }
        mKit->set_host(mHost);
        ImGui::PopStyleVar();
        ImGui::EndMainMenuBar();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Menus

    math::vec2 measure(const menu_props &props, const text_metrics &metrics, const token_set &tokens) {
        const f32 label = metrics.measure(type_role::CONTROL, props.label).x;
        return math::vec2(label + tokens.px(metric::PAD_CONTROL) * 2.0f, tokens.px(metric::CONTROL_TINY));
    }

    menu::menu(std::string_view key, const menu_props &props) :
        mKit(&require_kit()) {
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGuiWindow *window = popups_require_window();
        CONJURE_ASSERT(!key.empty(), "a kit menu needs a key");
        if (window->SkipItems || key.empty()) {
            return;
        }
        const token_set &tokens = mKit->tokens();
        const ImGuiID id = popup_id(key);
        bool menuOpen = ImGui::IsPopupOpen(id, ImGuiPopupFlags_None);
        // A submenu of a menu is a child window, so the pointer can hover across the set.
        ImGuiWindowFlags flags = MENU_WINDOW_FLAGS;
        if ((window->Flags & ImGuiWindowFlags_ChildMenu) != 0) {
            flags |= ImGuiWindowFlags_ChildWindow;
        }

        // A menu submitted again in a frame appends to the first, as ImGui's Begin and BeginMenu do: no second title.
        if (context.MenusIdSubmittedThisFrame.contains(id)) {
            if (menuOpen) {
                mOpen = begin_menu_window(*mKit, id, props.label, flags, mHost);
            } else {
                context.NextWindowData.ClearFlags();
            }
            return;
        }
        context.MenusIdSubmittedThisFrame.push_back(id);

        // The title or row, and where the popup goes (Begin moves a submenu beside its parent from there).
        const bool menusetOpen = is_root_of_open_menu_set();
        const bool horizontal = window->DC.LayoutType == ImGuiLayoutType_Horizontal;
        ImVec2 popupPosition(0.0f, 0.0f);
        bool pressed = false;
        bool hovered = false;
        {
            const disabled_scope off(!props.enabled);
            row_behaviour behaviour = {};
            behaviour.kind = widget_kind::MENU;
            behaviour.flags = TITLE_BUTTON_FLAGS;
            behaviour.hoverAcrossMenus = menusetOpen;
            if (horizontal) {
                const rect bounds = title_rect(*window, measure(props, mKit->metrics(), tokens), tokens);
                popupPosition = ImVec2(bounds.min.x, bounds.max.y);
                row_scope row(key, bounds, bounds.width(), behaviour);
                paint_title(row, props.label, tone::NONE, menuOpen);
                pressed = row.pressed();
                hovered = row.mouse_hovered();
            } else {
                const menu_columns columns = shared_columns(menu_columns{!props.icon.empty(), true});
                const f32 label = mKit->metrics().measure(type_role::CONTROL, props.label).x;
                const f32 width = menu_row_width(label, 0.0f, columns, tokens);
                const rect bounds = row_rect(width, tokens.px(metric::CONTROL_TINY));
                popupPosition = ImVec2(bounds.min.x, bounds.min.y - popup_px(POPUP_PADDING, tokens));
                row_scope row(key, bounds, width, behaviour);
                row_content content = {};
                content.label = props.label;
                content.icon = props.icon;
                content.mark = row_mark::SUBMENU;
                hovered = row.mouse_hovered();
                pressed = row.pressed();
                if (props.split) {
                    // One keyboard stop. Enter chooses the name, Right follows the same path as the arrow.
                    const f32 edge = bounds.max.x - std::min(bounds.height(), bounds.width() * 0.5f);
                    const bool arrow = hovered && context.IO.MousePos.x >= edge;
                    rect highlight = bounds;
                    if (arrow || (menuOpen && !hovered)) {
                        highlight.min.x = edge;
                    } else {
                        highlight.max.x = edge;
                    }
                    content.highlight = highlight;
                    mChosen = pressed && (!arrow || context.NavActivateId == id);
                    hovered = arrow;
                    pressed = pressed && !mChosen;
                }
                paint_menu_row(row, content, columns, menuOpen);
            }
        }
        if (mChosen) {
            ImGui::CloseCurrentPopup();
            return;
        }
        hovered = hovered && props.enabled;

        // ImGui's BeginMenuEx from here: when to open and to close.
        bool wantOpen = false;
        bool wantOpenNavInit = false;
        bool wantClose = false;
        if (!horizontal) {
            // The aim triangle (Amazon's mega dropdown): moving towards the open submenu keeps it open without a timer.
            bool movingTowardChild = false;
            ImGuiPopupData *childPopup = nullptr;
            if (context.BeginPopupStack.Size < context.OpenPopupStack.Size) {
                childPopup = &context.OpenPopupStack[context.BeginPopupStack.Size];
            }
            ImGuiWindow *childWindow = nullptr;
            if (childPopup != nullptr && childPopup->Window != nullptr && childPopup->Window->ParentWindow == window) {
                childWindow = childPopup->Window;
            }
            if (context.HoveredWindow == window && childWindow != nullptr) {
                const f32 unit = context.FontSize;
                const f32 direction = window->Pos.x < childWindow->Pos.x ? 1.0f : -1.0f;
                const ImRect next = childWindow->Rect();
                const ImVec2 &mouse = context.IO.MousePos;
                ImVec2 from(mouse.x - context.IO.MouseDelta.x, mouse.y - context.IO.MouseDelta.y);
                ImVec2 top = direction > 0.0f ? next.GetTL() : next.GetTR();
                ImVec2 bottom = direction > 0.0f ? next.GetBL() : next.GetBR();
                const f32 reach = ImFabs(from.x - top.x) * AIM_SLACK_SHARE;
                const f32 slack = ImClamp(reach, unit * AIM_SLACK_MIN, unit * AIM_SLACK_MAX);
                from.x += direction * -0.5f;
                top.x += direction * unit;
                bottom.x += direction * unit;
                top.y = from.y + ImMax((top.y - slack) - from.y, -unit * AIM_MAX_HEIGHT);
                bottom.y = from.y + ImMin((bottom.y + slack) - from.y, unit * AIM_MAX_HEIGHT);
                movingTowardChild = ImTriangleContainsPoint(from, top, bottom, mouse);
            }
            const bool leaving = !hovered && context.HoveredWindow == window && !movingTowardChild;
            if (menuOpen && leaving && !context.NavHighlightItemUnderNav && context.ActiveId == 0) {
                wantClose = true;
            }
            if (!menuOpen && pressed) {
                wantOpen = true;
            } else if (!menuOpen && hovered && !movingTowardChild) {
                wantOpen = true;
            } else if (!menuOpen && hovered && context.HoveredIdTimer >= HOVER_OPEN_DELAY &&
                       context.MouseStationaryTimer >= HOVER_OPEN_DELAY) {
                wantOpen = true;
            }
            // A disabled row leaves Right to ImGui's navigation, as an item that opens nothing does.
            if (props.enabled && context.NavId == id && context.NavMoveDir == ImGuiDir_Right) {
                wantOpen = true;
                wantOpenNavInit = true;
                ImGui::NavMoveRequestCancel();
                ImGui::SetNavCursorVisibleAfterMove();
            }
        } else if (menuOpen && pressed && menusetOpen) {
            // A click on the open menu's title closes it.
            wantClose = true;
            wantOpen = false;
            menuOpen = false;
        } else if (pressed || (hovered && menusetOpen && !menuOpen)) {
            // The first click opens a menu; then the pointer opens the others.
            wantOpen = true;
        } else if (props.enabled && context.NavId == id && context.NavMoveDir == ImGuiDir_Down) {
            // The keyboard can rest on a title that became disabled (ImGui keeps its NavId alive): Down opens nothing.
            wantOpen = true;
            ImGui::NavMoveRequestCancel();
        }

        // A menu that became disabled closes, so 'if (menu m(...); m.open()) { use(object); }' never runs without it.
        if (!props.enabled) {
            wantClose = true;
        }
        if (wantClose && ImGui::IsPopupOpen(id, ImGuiPopupFlags_None)) {
            ImGui::ClosePopupToLevel(context.BeginPopupStack.Size, true);
        }
        if (wantOpen && !menuOpen && context.OpenPopupStack.Size > context.BeginPopupStack.Size) {
            // Another menu of this level is open: it closes now and this one opens in the next frame.
            ImGui::OpenPopupEx(id);
        } else if (wantOpen) {
            menuOpen = true;
            ImGui::OpenPopupEx(id, ImGuiPopupFlags_NoReopen);
        }
        if (!menuOpen) {
            context.NextWindowData.ClearFlags();
            return;
        }

        const ImGuiLastItemData lastItem = context.LastItemData;
        ImGui::SetNextWindowPos(popupPosition, ImGuiCond_Always);
        mOpen = begin_menu_window(*mKit, id, props.label, flags, mHost);
        if (!mOpen) {
            return;
        }
        // Opened by the keyboard: its first item takes the focus.
        if (wantOpen && wantOpenNavInit && !context.NavInitRequest) {
            ImGui::FocusWindow(context.CurrentWindow, ImGuiFocusRequestFlags_UnlessBelowModal);
            ImGui::NavInitWindow(context.CurrentWindow, false);
        }
        // IsItemHovered() and friends after the menu ask about its title, as after ImGui's BeginMenu.
        context.LastItemData = lastItem;
        if (context.HoveredWindow == window) {
            context.LastItemData.StatusFlags |= ImGuiItemStatusFlags_HoveredWindow;
        }
    }

    menu::~menu() {
        if (!mOpen) {
            return;
        }
        end_menu_window(*mKit, mHost);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Menu items and separators

    math::vec2 measure(const menu_item_props &props, const text_metrics &metrics, const token_set &tokens) {
        const bool heading = props.expanded.has_value();
        const type_role role = heading ? type_role::HEADING : type_role::CONTROL;
        const f32 label = metrics.measure(role, props.label).x + menu_indent(tokens, heading, props.nested);
        const std::string_view trailing = props.shortcut.empty() ? props.detail : props.shortcut;
        const f32 shortcut = trailing.empty() ? 0.0f : metrics.measure(type_role::CONTROL, trailing).x;
        const menu_columns columns{!props.icon.empty(), props.checked};
        return math::vec2(menu_row_width(label, shortcut, columns, tokens), tokens.px(metric::CONTROL_TINY));
    }

    usize menu_search_index(usize count) {
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        if (count < 2 || context.HoveredWindow != context.CurrentWindow || context.NavHighlightItemUnderNav) {
            return 0;
        }
        // The suggestion must be known before the first row paints. Popup menus pack their rows without gaps.
        const f32 height = require_kit().tokens().px(metric::CONTROL_TINY);
        const rect rows = row_rect(0.0f, height * static_cast<f32>(count));
        const ImRect bounds = to_imrect(rows);
        if (height <= 0.0f || !ImGui::IsMouseHoveringRect(bounds.Min, bounds.Max)) {
            return 0;
        }
        const f32 offset = std::max(0.0f, context.IO.MousePos.y - rows.min.y);
        return std::min(count - 1, static_cast<usize>(offset / height));
    }

    bool menu_item(std::string_view key, const menu_item_props &props) {
        kit_context &kit = require_kit();
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGuiWindow *window = popups_require_window();
        CONJURE_ASSERT(!key.empty(), "a kit menu item needs a key");
        CONJURE_ASSERT(props.shortcut.empty() || props.detail.empty(), "a kit menu item shows a shortcut or a detail");
        if (window->SkipItems || key.empty()) {
            return false;
        }
        const token_set &tokens = kit.tokens();
        const text_metrics &metrics = kit.metrics();
        bool pressed = false;
        {
            const disabled_scope off(!props.enabled);
            row_behaviour behaviour = {};
            behaviour.kind = widget_kind::MENU_ITEM;
            behaviour.flags = ITEM_BUTTON_FLAGS;
            behaviour.navOnHover = true;
            behaviour.holdWhileDown = true;
            behaviour.hoverAcrossMenus = is_root_of_open_menu_set();
            if (window->DC.LayoutType == ImGuiLayoutType_Horizontal) {
                // In a menu bar: a title without a shortcut, its check shown as the open look (ImGui's MenuItem).
                const menu_props title{props.label, {}, props.enabled};
                const rect bounds = title_rect(*window, measure(title, metrics, tokens), tokens);
                row_scope row(key, bounds, bounds.width(), behaviour);
                paint_title(row, props.label, props.emphasis, props.checked);
                pressed = row.pressed();
            } else {
                const menu_columns columns = shared_columns(menu_columns{!props.icon.empty(), props.checked});
                const bool heading = props.expanded.has_value();
                const type_role role = heading ? type_role::HEADING : type_role::CONTROL;
                const f32 label = metrics.measure(role, props.label).x + menu_indent(tokens, heading, props.nested);
                const std::string_view trailing = props.shortcut.empty() ? props.detail : props.shortcut;
                const f32 shortcut = popups_text_width(metrics, type_role::CONTROL, trailing);
                const f32 width = menu_row_width(label, shortcut, columns, tokens);
                row_scope row(key, row_rect(width, tokens.px(metric::CONTROL_TINY)), width, behaviour);
                row_content content = {};
                content.label = props.label;
                content.shortcut = props.shortcut;
                content.detail = props.detail;
                content.icon = props.icon;
                content.emphasis = props.emphasis;
                content.mark = props.checked ? row_mark::CHECK : row_mark::NONE;
                content.expanded = props.expanded;
                content.nested = props.nested;
                const bool suggested = props.suggested && context.ActiveId != 0;
                paint_menu_row(row, content, columns, suggested);
                pressed = row.pressed();
                if (heading && !row.disabled() && context.NavWindow == window && context.NavId == row.id() &&
                    context.NavMoveDir == (*props.expanded ? ImGuiDir_Left : ImGuiDir_Right)) {
                    ImGui::NavMoveRequestCancel();
                    pressed = true;
                }
            }
        }
        // A heading toggles in place. Only the final choice closes the popup and any parent menus.
        const bool autoClose = (context.LastItemData.ItemFlags & ImGuiItemFlags_AutoClosePopups) != 0;
        if (pressed && !props.expanded.has_value() && (window->Flags & ImGuiWindowFlags_Popup) != 0 && autoClose) {
            ImGui::CloseCurrentPopup();
        }
        return pressed;
    }

    void menu_separator() {
        kit_context &kit = require_kit();
        const ImGuiWindow *window = popups_require_window();
        if (window->SkipItems) {
            return;
        }
        const token_set &tokens = kit.tokens();
        if (window->DC.LayoutType == ImGuiLayoutType_Horizontal) {
            const separator_props vertical = {separator_direction::VERTICAL};
            separator(vertical, title_rect(*window, measure(vertical, kit.metrics(), tokens), tokens));
            return;
        }
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 space = popup_px(MENU_SEPARATOR_SPACE, tokens);
        const rect bounds = row_rect(0.0f, space * 2.0f + line);
        const f32 before = layout_reach();
        widget_scope scope({}, bounds, detail::frame_options(widget_kind::SEPARATOR));
        // A rule spans its menu's rows and gives the menu no width of its own.
        keep_natural_reach(before, bounds.min.x, 0.0f);
        scope.describe(colour_token::POPUP_LINE, colour_token::CLEAR, colour_token::CLEAR, type_role::BODY);
        if (!scope.visible()) {
            return;
        }
        const f32 top = bounds.min.y + space;
        const rect rule{math::vec2(bounds.min.x, top), math::vec2(bounds.max.x, top + line)};
        scope.paint().fill(rule, colour_token::POPUP_LINE);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Opening popups

    u32 popup_id(std::string_view key) {
        return widget_id(key);
    }

    void open_popup(std::string_view key) {
        const u32 id = popup_id(key);
        if (id == 0) {
            return;
        }
        // NoReopen: a popup open already keeps its place, focus and state.
        ImGui::OpenPopupEx(id, ImGuiPopupFlags_NoReopen);
    }

    bool is_popup_open(std::string_view key) {
        const u32 id = popup_id(key);
        return id != 0 && ImGui::IsPopupOpen(id, ImGuiPopupFlags_None);
    }

    bool any_popup_open() noexcept {
        return ImGui::GetCurrentContext() != nullptr &&
          ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }

    bool any_modal_open() noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::GetTopMostPopupModal() != nullptr;
    }

    void close_popup(std::string_view key) {
        if (ImGui::GetCurrentContext() == nullptr || !is_popup_open(key)) {
            return;
        }
        // The popups opened from it close with it; the focus goes back to the window under it.
        ImGui::ClosePopupToLevel(ImGui::GetCurrentContext()->BeginPopupStack.Size, true);
    }

    void close_current_popup() {
        if (ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        ImGui::CloseCurrentPopup();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Popup menus and context menus

    popup_menu::popup_menu(std::string_view key, const popup_menu_props &props) :
        mKit(&require_kit()) {
        const ImGuiWindow *window = popups_require_window();
        const ImGuiID id = popup_id(key);
        if (window->SkipItems || id == 0 || !ImGui::IsPopupOpen(id, ImGuiPopupFlags_None)) {
            ImGui::GetCurrentContext()->NextWindowData.ClearFlags();
            return;
        }
        const rect anchor = props.anchor.value_or(last_item_rect());
        f32 maxHeight = FLT_MAX;
        if (props.keepSide) {
            maxHeight = place_growing_menu(id, anchor, props.alignRight);
        } else {
            place_below(id, anchor, std::nullopt, props.alignRight);
        }
        mOpen = begin_menu_popup(*mKit, id, props.openerWidth ? anchor.width() : 0.0f, mHost, maxHeight);
    }

    popup_menu::~popup_menu() {
        if (!mOpen) {
            return;
        }
        end_popup_window(*mKit, mHost);
    }

    std::string_view to_string(context_target target) noexcept {
        switch (target) {
            case context_target::ITEM:
                return "item";
            case context_target::WINDOW:
                return "window";
            case context_target::NONE:
                return "none";
            default:
                return {};
        }
    }

    context_menu::context_menu(std::string_view key, const context_menu_props &props) :
        mKit(&require_kit()) {
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiWindow *window = popups_require_window();
        if (window->SkipItems) {
            return;
        }
        const bool item = props.target == context_target::ITEM;
        const bool inWindow = props.target == context_target::WINDOW;
        ImGuiID id = 0;
        if (!key.empty()) {
            id = popup_id(key);
        } else if (item) {
            id = context.LastItemData.ID;
        } else {
            id = popup_id(WINDOW_CONTEXT_KEY);
        }
        CONJURE_ASSERT(id != 0, "an item's context menu needs a key, or an item with an id submitted before it");
        if (id == 0) {
            return;
        }
        // ImGui's BeginPopupContextItem and BeginPopupContextWindow: the right button released over the target.
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            const bool overItem = item && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
            const bool overWindow = inWindow && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
              (props.overItems || !ImGui::IsAnyItemHovered());
            if (overItem || overWindow) {
                ImGui::OpenPopupEx(id);
            }
        }
        mOpen = begin_menu_popup(*mKit, id, 0.0f, mHost);
    }

    context_menu::~context_menu() {
        if (!mOpen) {
            return;
        }
        end_popup_window(*mKit, mHost);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Popup lists

    math::vec2 measure(const list_row &row, const text_metrics &metrics, const token_set &tokens) {
        f32 width = tokens.px(metric::PAD_CONTROL) * 2.0f + metrics.measure(type_role::BODY, row.text).x;
        if (!row.icon.empty()) {
            width += tokens.px(metric::ICON) + tokens.px(metric::GAP_ROW);
        }
        if (!row.detail.empty()) {
            width += popup_px(MENU_SHORTCUT_GAP, tokens) + metrics.measure(row.detailRole, row.detail).x;
        }
        return math::vec2(width, tokens.px(metric::ROW));
    }

    list_row_parts arrange_list_row(
      const list_row &row,
      const rect &area,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        list_row_parts parts = {};
        f32 start = area.min.x + tokens.px(metric::PAD_CONTROL);
        const f32 end = area.max.x - tokens.px(metric::PAD_CONTROL);
        if (!row.icon.empty()) {
            const f32 icon = tokens.px(metric::ICON);
            const f32 top = centre_in(area.min.y, area.height(), icon);
            parts.icon = rect::at(math::vec2(start, top), math::vec2(icon, icon));
            start += icon + tokens.px(metric::GAP_ROW);
        }
        if (row.detail.empty()) {
            parts.text = rect{math::vec2(start, area.min.y), math::vec2(std::max(start, end), area.max.y)};
            return parts;
        }
        // The detail keeps its width while both fit, and at least half of what they share when they do not.
        const f32 gap = popup_px(MENU_SHORTCUT_GAP, tokens);
        const f32 shared = std::max(0.0f, end - start - gap);
        const f32 text = metrics.measure(type_role::BODY, row.text).x;
        const f32 detailNatural = metrics.measure(row.detailRole, row.detail).x;
        const f32 detail = std::clamp(std::max(shared - text, shared * 0.5f), 0.0f, std::min(detailNatural, shared));
        const f32 detailStart = std::max(start, end - detail);
        parts.detail = rect{math::vec2(detailStart, area.min.y), math::vec2(std::max(detailStart, end), area.max.y)};
        const f32 textEnd = std::max(start, detailStart - gap);
        parts.text = rect{math::vec2(start, area.min.y), math::vec2(textEnd, area.max.y)};
        return parts;
    }

    math::vec2 popup_list_size(
      std::span<const list_row> rows,
      const popup_list_props &props,
      f32 anchorWidth,
      f32 scrollbarWidth,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        const f32 padding = popup_px(POPUP_PADDING, tokens);
        const f32 rowHeight = tokens.px(metric::ROW);
        f32 content = 0.0f;
        if (rows.empty()) {
            content = tokens.px(metric::PAD_CONTROL) * 2.0f + metrics.measure(type_role::BODY, props.empty).x;
        }
        for (const list_row &row : rows) {
            content = std::max(content, measure(row, metrics, tokens).x);
        }
        const usize visibleRows = std::max<usize>(1, props.visibleRows);
        const bool scrolls = rows.size() > visibleRows;
        // Whole pixels, as ImGui keeps a window's size.
        f32 width = std::ceil(content + padding * 2.0f + (scrolls ? std::max(0.0f, scrollbarWidth) : 0.0f));
        width = std::min(width, popup_px(std::max(0.0f, props.maxWidth), tokens));
        width = std::max(width, std::ceil(std::max(0.0f, anchorWidth)));
        const usize shown = rows.empty() ? 1 : std::min(rows.size(), visibleRows);
        const f32 searchHeight = props.search != nullptr ? tokens.px(metric::CONTROL_HEIGHT) : 0.0f;
        if (props.search != nullptr) {
            width = std::max(width, popup_px(std::min(props.maxWidth, 220.0f), tokens));
        }
        return math::vec2(width, searchHeight + static_cast<f32>(shown) * rowHeight + padding * 2.0f);
    }

    namespace {
        /// <summary>
        /// The row the keyboard starts on as a list appears: the current value's row 'selected', or, while that row is
        /// disabled, the enabled row nearest it (the one before it when two are as near). rows.size() when there is no
        /// current row or no enabled one.
        /// </summary>
        [[nodiscard]] usize first_focus_row(std::span<const list_row> rows, usize selected) {
            if (selected >= rows.size()) {
                return rows.size();
            }
            if (rows[selected].enabled) {
                return selected;
            }
            for (usize distance = 1; distance < rows.size(); ++distance) {
                if (distance <= selected && rows[selected - distance].enabled) {
                    return selected - distance;
                }
                if (selected + distance < rows.size() && rows[selected + distance].enabled) {
                    return selected + distance;
                }
            }
            return rows.size();
        }

        /// <summary>
        /// One row of a popup list: a ghost row keyed "row" under its index; true when it was chosen this frame (a
        /// click, Enter on it through ImGui's activation, or 'enterUnclaimed' while it has the keyboard focus). A row
        /// not enabled is a disabled item, as a disabled menu item is: never chosen, and never given the focus.
        /// 'takesFocus' gives an enabled row the keyboard focus as the list appears and scrolls it into view;
        /// 'scrollsIn' only scrolls the row into view (the disabled current value's row).
        /// </summary>
        [[nodiscard]] bool list_row_item(
          const list_row &row,
          usize index,
          bool enterUnclaimed,
          bool selected,
          bool takesFocus,
          bool scrollsIn
        ) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            kit_context &kit = require_kit();
            const token_set &tokens = kit.tokens();
            const id_scope scope(static_cast<u64>(index));
            row_behaviour behaviour = {};
            behaviour.kind = widget_kind::LIST_ROW;
            behaviour.navOnHover = true;
            // The list is as wide as popup_list_size makes it: a row keeps the width it spans.
            const rect bounds = row_rect(0.0f, tokens.px(metric::ROW));
            const disabled_scope off(!row.enabled);
            row_scope item(POPUPS_ROW_KEY, bounds, bounds.width(), behaviour);
            if (takesFocus && row.enabled) {
                // The keyboard starts here as the list appears, not on its first row. SetItemDefaultFocus also scrolls
                // the row into view, centred as ImGui centres on a window that appears.
                ImGui::SetItemDefaultFocus();
            } else if (scrollsIn) {
                // A disabled current row is only scrolled into view, as SetItemDefaultFocus would; the keyboard starts
                // on the enabled row nearest it (first_focus_row), which scrolls too. Of the two, the row later in the
                // list asks last and is centred, the other beside it: popup_list asks this only while they are less
                // than half the visible rows apart.
                ImGuiWindow *window = ImGui::GetCurrentWindow();
                const ImRect shown = context.LastItemData.Rect;
                if (!window->ClipRect.Contains(shown)) {
                    (void) ImGui::ScrollToRectEx(window, shown, ImGuiScrollFlags_None);
                }
            }
            const bool focused = item.id() != 0 && context.NavId == item.id() && !item.disabled();
            const bool chosen = item.pressed() || (enterUnclaimed && focused);

            row_colours colours = colours_of_row(row.emphasis, item.look(), item.disabled(), false);
            if (selected && !item.disabled()) {
                // The selected family, as a view's selected row: everything on it in its one readable ink.
                const bool held = has(item.look(), item_state_flags::HELD);
                colours.fill = held ? colour_token::SELECTED_HELD :
                  (colours.fill != colour_token::CLEAR ? colour_token::SELECTED_HOVERED : colour_token::ACCENT_SOFT);
                colours.text = colour_token::ACCENT_TEXT;
            }
            item.describe(colours.fill, colour_token::CLEAR, colours.text, type_role::BODY);
            if (!item.visible()) {
                return chosen;
            }
            const painter paint = item.paint();
            const list_row_parts parts = arrange_list_row(row, item.bounds(), kit.metrics(), tokens);
            paint.fill(item.bounds(), colours.fill, tokens.px(metric::RADIUS_FIELD));
            if (!row.icon.empty()) {
                paint.icon(row.icon, parts.icon.min, tokens.px(metric::ICON), colours.text);
            }
            paint.text_in(type_role::BODY, parts.text, colours.text, row.text);
            if (!row.detail.empty()) {
                // A faint note is a hint at rest; on a stepped fill it takes the detail's colour, which reads there.
                // Disabled is one look: the detail dims with the rest of the row.
                const bool stepped = colours.fill != colour_token::CLEAR;
                colour_token detail = row.detailColour;
                if (item.disabled()) {
                    detail = colour_token::DISABLED_TEXT;
                } else if (selected) {
                    detail = colour_token::ACCENT_TEXT;
                } else if (row.detailColour == colour_token::FAINT && stepped) {
                    detail = colour_token::MUTED;
                }
                paint.text_in(row.detailRole, parts.detail, detail, row.detail);
            }
            return chosen;
        }

        void end_search_results() {
            // EndChild submits the results area itself as an item of the parent popup.
            detail::enter_kit_submission();
            ImGui::EndChild();
            detail::leave_kit_submission();
        }
    }

    std::optional<usize> popup_list(
      std::string_view key,
      std::span<const list_row> rows,
      const popup_list_props &props
    ) {
        kit_context &kit = require_kit();
        ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiWindow *window = popups_require_window();
        const ImGuiID id = popup_id(key);
        if (window->SkipItems || id == 0 || !ImGui::IsPopupOpen(id, ImGuiPopupFlags_None)) {
            context.NextWindowData.ClearFlags();
            return std::nullopt;
        }
        const token_set &tokens = kit.tokens();
        const text_metrics &metrics = kit.metrics();
        const rect anchor = props.anchor.value_or(last_item_rect());
        const f32 scrollbar = context.Style.ScrollbarSize;
        const bool appearing = popup_appearing(id);
        popup_list_search *search = props.search;
        math::vec2 size = {};
        if (search == nullptr || appearing) {
            size = popup_list_size(rows, props, anchor.width(), scrollbar, metrics, tokens);
            if (search != nullptr) {
                search->size = size;
                search->text.clear();
                search->matches.clear();
                search->firstEnabled.reset();
            }
        } else {
            size = search->size;
        }
        ImGui::SetNextWindowSize(ImVec2(size.x, size.y));
        place_below(id, anchor, size);
        // ImGui keeps a window's scroll from one opening to the next: a list that appears starts at its first row, or
        // with the current value's row in view. This scroll centres that row where the list's last scroll range
        // allows; on a first opening, before the list has a scroll range, ImGui clamps it to the top, and list_row_item
        // scrolls the row into view instead (SetItemDefaultFocus, or ScrollToRectEx for a disabled row), centred as
        // ImGui centres on a window that appears. The keyboard focus the list takes as it opens goes to that row (and
        // Enter chooses it), or to the enabled row nearest it while it is disabled.
        const f32 rowHeight = tokens.px(metric::ROW);
        const usize selected = props.selected.has_value() && *props.selected < rows.size() ? *props.selected :
          rows.size();
        const bool focusList = appearing && search == nullptr;
        const usize focusRow = focusList ? first_focus_row(rows, selected) : rows.size();
        const usize visibleRows = std::max<usize>(props.visibleRows, 1);
        // A disabled current row is scrolled into view beside the keyboard's row only while the two fit in the list
        // together (less than half the visible rows apart). Farther apart it is not, so it never scrolls the keyboard's
        // row out of view: Enter right after opening chooses a row the list shows.
        const usize focusGap = focusRow >= rows.size() ? 0 : (focusRow > selected ? focusRow - selected :
          selected - focusRow);
        const bool currentScrollsIn = focusGap * 2 < visibleRows;
        if (appearing) {
            f32 scroll = 0.0f;
            if (props.search == nullptr && selected < rows.size()) {
                const f32 visible = rowHeight * static_cast<f32>(visibleRows);
                const f32 top = rowHeight * static_cast<f32>(selected);
                scroll = std::max(0.0f, std::floor(top - (visible - rowHeight) * 0.5f));
            }
            ImGui::SetNextWindowScroll(ImVec2(0.0f, scroll));
        }
        const f32 padding = popup_px(POPUP_PADDING, tokens);
        layout_host *host = nullptr;
        const math::vec2 inset(padding, padding);
        const math::vec2 packed(0.0f, 0.0f);
        const ImGuiWindowFlags flags = search == nullptr ? LIST_FLAGS :
          LIST_FLAGS | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        if (!begin_popup_window(kit, id, flags, inset, packed, colour_token::POPUP, 0.0f, host)) {
            return std::nullopt;
        }

        // Keep each row's original index for both its widget id and its result. A match must never
        // become a different row just because typing hid its predecessors.
        std::span<const usize> matches = {};
        std::optional<usize> chosen = std::nullopt;
        if (search != nullptr) {
            const search_field_props field = {.placeholder = "Search", .takeFocus = appearing, .live = true};
            const edit_result edit = search_field("search", search->text, field);
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                ImGui::CloseCurrentPopup();
                end_popup_window(kit, host);
                return std::nullopt;
            }
            if (edit.changed) {
                search->matches.clear();
                search->firstEnabled.reset();
                if (!search->text.empty()) {
                    for (usize index = 0; index < rows.size(); ++index) {
                        if (props.keepFirst && index == 0) {
                            search->matches.push_back(index);
                            continue;
                        }
                        const auto &row = rows[index];
                        if (core::str::icontains_unicode(row.text, search->text) ||
                            core::str::icontains_unicode(row.detail, search->text)) {
                            search->matches.push_back(index);
                            if (row.enabled && !search->firstEnabled) {
                                search->firstEnabled = index;
                            }
                        }
                    }
                }
            }
            if (edit.submitted && !search->text.empty()) {
                chosen = search->firstEnabled;
            }
            matches = search->matches;
            if (appearing || edit.changed) {
                ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
            }
            // Only the results scroll. Flatten navigation so Down from the search reaches the first row.
            bool visible = false;
            {
                const popup_begin_style style(tokens, packed, 0.0f);
                visible = ImGui::BeginChild(
                  "results", ImVec2(0.0f, 0.0f), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground
                );
            }
            if (!visible) {
                end_search_results();
                end_popup_window(kit, host);
                return std::nullopt;
            }
            ImGuiWindow &child = *ImGui::GetCurrentWindowRead();
            child.DrawList->PushClipRect(child.OuterRectClipped.Min, child.OuterRectClipped.Max, false);
            paint_scrollbars(child);
            child.DrawList->PopClipRect();
        }
        const bool filtering = search != nullptr && !search->text.empty();
        const usize count = filtering ? matches.size() : rows.size();
        // Enter on the row with the keyboard focus chooses it. ImGui's activation does that while its keyboard cursor
        // shows; an Enter it left unclaimed (the focus set on opening or by the pointer) is the list's.
        const bool enterUnclaimed = enter_pressed() && context.NavActivatePressedId == 0 && ImGui::IsWindowFocused();
        if (count == 0) {
            const rect line = row_rect(0.0f, rowHeight);
            const f32 inner = tokens.px(metric::PAD_CONTROL);
            const label_props empty = {.text = props.empty, .role = type_role::BODY, .colour = colour_token::MUTED};
            label(empty, line.inset(inner, 0.0f));
        } else {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(count), rowHeight);
            if (focusList && selected < rows.size()) {
                clipper.IncludeItemByIndex(static_cast<int>(selected));
            }
            if (focusList && focusRow < rows.size() && focusRow != selected) {
                clipper.IncludeItemByIndex(static_cast<int>(focusRow));
            }
            while (clipper.Step()) {
                for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                    const usize row = filtering ? matches[static_cast<usize>(index)] : static_cast<usize>(index);
                    const bool current = row == selected;
                    const bool takesFocus = focusList && row == focusRow;
                    const bool scrollsIn = focusList && current && row != focusRow && currentScrollsIn;
                    if (list_row_item(rows[row], row, enterUnclaimed, current, takesFocus, scrollsIn) &&
                        !chosen.has_value()) {
                        chosen = row;
                    }
                }
            }
            clipper.End();
        }
        if (search != nullptr) {
            end_search_results();
        }
        if (chosen.has_value()) {
            ImGui::CloseCurrentPopup();
        }
        end_popup_window(kit, host);
        return chosen;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Modal dialogs

    std::string_view to_string(dialog_choice choice) noexcept {
        switch (choice) {
            case dialog_choice::NONE:
                return "none";
            case dialog_choice::CONFIRM:
                return "confirm";
            case dialog_choice::ALTERNATIVE:
                return "alternative";
            case dialog_choice::CANCEL:
                return "cancel";
            default:
                return {};
        }
    }

    namespace {
        /// <summary>
        /// One button of a dialog's row: its key, its props, and whether it is shown.
        /// </summary>
        struct dialog_button {
            std::string_view key = {};
            button_props props = {};
            dialog_choice choice = dialog_choice::NONE;
            bool enabled = true;
        };

        [[nodiscard]] std::array<dialog_button, 3> buttons_of(const dialog_buttons &buttons) {
            std::array<dialog_button, 3> row = {};
            row[0].key = "confirm";
            row[0].props.label = buttons.confirm;
            row[0].props.look = buttons.destructive ? button_look::FRAMED : button_look::PRIMARY;
            row[0].props.emphasis = buttons.destructive ? tone::ERR : tone::NONE;
            row[0].choice = dialog_choice::CONFIRM;
            row[0].enabled = buttons.confirmEnabled;
            row[1].key = "alternative";
            row[1].props.label = buttons.alternative;
            row[1].choice = dialog_choice::ALTERNATIVE;
            row[2].key = "cancel";
            row[2].props.label = buttons.cancel;
            row[2].choice = dialog_choice::CANCEL;
            if (buttons.primaryAlternative && !buttons.alternative.empty()) {
                row[1].props.look = button_look::PRIMARY;
                std::swap(row[0], row[1]);
            }
            return row;
        }
    }

    math::vec2 measure(const dialog_buttons &buttons, const text_metrics &metrics, const token_set &tokens) {
        f32 width = 0.0f;
        usize count = 0;
        for (const dialog_button &button : buttons_of(buttons)) {
            if (button.props.label.empty()) {
                continue;
            }
            width += measure(button.props, metrics, tokens).x;
            ++count;
        }
        if (count == 0) {
            return math::vec2(0.0f, 0.0f);
        }
        width += tokens.px(metric::GAP_ROW) * static_cast<f32>(count - 1);
        return math::vec2(width, tokens.px(metric::CONTROL_HEIGHT));
    }

    modal_dialog::modal_dialog(std::string_view key) :
        modal_dialog(key, {.prompt = true}) {
    }

    modal_dialog::modal_dialog(std::string_view key, const dialog_props &props) :
        mKit(&require_kit()) {
        ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiWindow *parent = popups_require_window();
        mId = popup_id(key);
        if (parent->SkipItems || mId == 0 || !ImGui::IsPopupOpen(mId, ImGuiPopupFlags_None)) {
            context.NextWindowData.ClearFlags();
            return;
        }
        const token_set &tokens = mKit->tokens();
        const text_metrics &metrics = mKit->metrics();
        mPrompt = props.prompt;
        const f32 padding = popup_px(mPrompt ? 16.0f : DIALOG_PADDING, tokens);
        const f32 gap = mPrompt ? popup_px(12.0f, tokens) : tokens.px(metric::GAP_ROW);

        // Centred on the main viewport when it appears (ImGui applies the pivot once the size is measured), sized
        // from its content and at least its least width.
        const ImGuiViewport *viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        const f32 minimum = popup_px(std::max(0.0f, props.minWidth), tokens);
        if (mPrompt) {
            const f32 width = std::min(viewport->WorkSize.x, popup_px(std::max(420.0f, props.minWidth), tokens));
            ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, viewport->WorkSize.y));
        } else {
            ImGui::SetNextWindowSizeConstraints(ImVec2(minimum, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
        }
        // The title row is ImGui's title bar, as tall as the kit's header and the line2 rule under it: the body then
        // scrolls under it, clipped below it, with the scrollbar beside the body (a dialog taller than the work area,
        // which ImGui caps a popup at). ImGui draws nothing in it: its fills are transparent, the window's name
        // ("##Popup_<id>") is hidden and there is no button. The padding is across only: the kit spaces the body.
        const f32 titleHeight = tokens.px(metric::HEADER);
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const math::vec2 inset(padding, 0.0f);
        const math::vec2 spacing(gap, gap);
        const colour_token fill = colour_token::PANEL;
        const auto flags = mPrompt ? DIALOG_FLAGS | ImGuiWindowFlags_NoTitleBar : DIALOG_FLAGS;
        const f32 header = mPrompt ? 0.0f : titleHeight + line;
        mOpen = begin_popup_window(*mKit, mId, flags, inset, spacing, fill, header, mHost);
        if (!mOpen) {
            return;
        }
        ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
        mAppearing = window.Appearing;
        mTopmostBefore = window.StateStorage.GetBool(ImHashStr(TOPMOST_KEY, 0, mId), true);
        mNote = props.note;
        if (mPrompt) {
            mPromptKey = key;
            // A withdrawn question can close before its first row. Account for the inset even in that case.
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 0.0f));
            ImGui::ItemSize(ImVec2(0.0f, padding));
            ImGui::PopStyleVar();
            mBodyTop = layout_cursor().y;
            return;
        }

        // The header over the chrome: head with the top corners rounded and the line2 rule at the title bar's foot,
        // painted across the window (outside its inner clip, which leaves out the title bar and half the padding).
        const rect area = window_rect(window);
        const f32 bandHeight = std::max(0.0f, window.TitleBarHeight - line);
        const rect band{area.min, math::vec2(area.max.x, area.min.y + bandHeight)};
        if (window.BeginCount == 1) {
            ImDrawList &list = *window.DrawList;
            list.PushClipRect(ImVec2(area.min.x, area.min.y), ImVec2(area.max.x, area.max.y), false);
            const painter paint(list, *mKit);
            const f32 radius = tokens.px(metric::RADIUS_GROUP);
            paint.fill(band, colour_token::HEAD, radius, corner_flags::TOP);
            const rect rule{math::vec2(area.min.x, band.max.y), math::vec2(area.max.x, band.max.y + line)};
            paint.fill(rule, colour_token::LINE2);
            paint.stroke(area, colour_token::POPUP_LINE, radius);
            list.PopClipRect();
        }

        // The title is a passive label keyed as the dialog, in the title bar: registered under a clip rectangle of
        // its own (the body's leaves the title bar out), with the layout put back after it, so the body starts at the
        // top of the scrolled content. Its width still widens the dialog.
        {
            const layout_guard layout;
            ImGui::PushClipRect(ImVec2(band.min.x, band.min.y), ImVec2(band.max.x, band.max.y), false);
            {
                const f32 width = metrics.measure(type_role::HEADING, props.title).x;
                const math::vec2 corner(area.min.x + padding, area.min.y);
                const rect title = rect::at(corner, math::vec2(width, bandHeight));
                widget_scope scope(key, title, detail::frame_options(widget_kind::DIALOG));
                scope.describe(colour_token::HEAD, colour_token::LINE2, colour_token::STRONG, type_role::HEADING);
                if (scope.visible()) {
                    scope.paint().text_in(type_role::HEADING, title, colour_token::STRONG, props.title);
                }
            }
            ImGui::PopClipRect();
        }
        // DIALOG_PADDING above the body, without the body's spacing.
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 0.0f));
        ImGui::ItemSize(ImVec2(0.0f, padding));
        ImGui::PopStyleVar();
        mBodyTop = layout_cursor().y;
    }

    modal_dialog::~modal_dialog() {
        if (!mOpen) {
            return;
        }
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
        // DIALOG_PADDING below the last item, which left the body's spacing below it (nothing below an empty body).
        const f32 padding = popup_px(mPrompt ? 16.0f : DIALOG_PADDING, mKit->tokens());
        const f32 spacing = context.Style.ItemSpacing.y;
        if (layout_cursor().y > mBodyTop) {
            ImGui::ItemSize(ImVec2(0.0f, std::max(0.0f, padding - spacing)));
        }
        // Whether a popup is open above the dialog as the frame ends: the key that closes it in the next frame is not
        // the dialog's (buttons()).
        const bool topmost = context.OpenPopupStack.Size <= context.BeginPopupStack.Size;
        window.StateStorage.SetBool(ImHashStr(TOPMOST_KEY, 0, mId), topmost);
        end_popup_window(*mKit, mHost);
    }

    dialog_choice modal_dialog::buttons(const dialog_buttons &row) {
        if (!mOpen) {
            return dialog_choice::NONE;
        }
        if (!mNote.empty()) {
            label({.text = mNote, .role = type_role::BODY, .colour = colour_token::MUTED});
        }
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const token_set &tokens = mKit->tokens();
        const text_metrics &metrics = mKit->metrics();
        const f32 padding = popup_px(mPrompt ? 16.0f : DIALOG_PADDING, tokens);
        const math::vec2 natural = measure(row, metrics, tokens);
        dialog_choice choice = dialog_choice::NONE;
        if (natural.x > 0.0f) {
            // DIALOG_PADDING below the body's last item, which left the body's spacing below it.
            const math::vec2 cursor = layout_cursor();
            const f32 below = cursor.y > mBodyTop ? std::max(0.0f, padding - context.Style.ItemSpacing.y) : 0.0f;
            const f32 width = std::max(natural.x, std::max(0.0f, available_width()));
            const rect area = rect::at(math::vec2(cursor.x, cursor.y + below), math::vec2(width, natural.y));
            // The row spans the dialog with its buttons at its right end, but sizes the dialog by the buttons alone,
            // so a dialog whose body narrows narrows too.
            const f32 before = layout_reach();
            {
                widget_scope frame("buttons", area, detail::frame_options(widget_kind::CONTAINER));
                frame.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::CLEAR, type_role::CONTROL);
            }
            // The buttons right-aligned at explicit rectangles: the cursor stays below the row.
            const layout_guard guard;
            f32 x = area.max.x - natural.x;
            const f32 gap = tokens.px(metric::GAP_ROW);
            for (const dialog_button &button : buttons_of(row)) {
                if (button.props.label.empty()) {
                    continue;
                }
                const f32 buttonWidth = measure(button.props, metrics, tokens).x;
                const bool left = row.alternativeLeft && button.choice == dialog_choice::ALTERNATIVE;
                const f32 shift = row.alternativeLeft && button.choice == dialog_choice::CONFIRM
                  ? measure(buttons_of(row)[1].props, metrics, tokens).x + gap : 0.0f;
                const math::vec2 origin(left ? area.min.x : x + shift, area.min.y);
                const rect bounds = rect::at(origin, math::vec2(buttonWidth, natural.y));
                x += buttonWidth + gap;
                const disabled_scope off(!button.enabled);
                // A focused button can be activated by ImGui before the dialog's default key path runs.
                const bool guarded = (row.destructive || mWarning) && button.choice == dialog_choice::CONFIRM;
                const bool enter = ImGui::IsKeyDown(ImGuiKey_Enter) || ImGui::IsKeyDown(ImGuiKey_KeypadEnter);
                if (kit::button(button.key, button.props, bounds) && choice == dialog_choice::NONE &&
                    !(guarded && enter)) {
                    choice = button.choice;
                }
                // A file list is information. Start on the action, leaving the disclosure reachable by Tab.
                const bool protect = row.destructive || mWarning;
                if ((protect && button.choice == dialog_choice::CANCEL) ||
                    (!protect && (mFileList || row.focusConfirm) && button.enabled &&
                      button.choice == dialog_choice::CONFIRM)) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            keep_natural_reach(before, area.min.x, natural.x);
        }
        if (choice != dialog_choice::NONE) {
            return choice;
        }

        // The keys are the dialog's only while it has the keyboard itself, not a popup opened from it (ImGui counts
        // those as its children unless told otherwise: a list a body button just opened took the keyboard, and the
        // button's active id with it), and nothing was open above it as the last frame ended (the key that closed
        // such a popup is spent). The key that opened the dialog is still pressed in the frame it appears in, and is
        // spent too.
        const ImGuiFocusedFlags focus = ImGuiFocusedFlags_RootAndChildWindows | ImGuiFocusedFlags_NoPopupHierarchy;
        const bool keyboard = !mAppearing && mTopmostBefore && ImGui::IsWindowFocused(focus);
        if (!keyboard) {
            return dialog_choice::NONE;
        }
        // Escape that put an edit's changed text back (ImGui clears the active item on it) cancels only the edit; one
        // that ended an edit with nothing to put back (a field the dialog focused as it opened) is the dialog's.
        const bool escaped = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (escaped && (context.ActiveIdPreviousFrame == 0 || mKit->edits().escaped_unchanged_this_frame())) {
            return dialog_choice::CANCEL;
        }
        // Enter goes to the default button unless an item took it: a button of the row the keyboard focused pressed
        // above, and any other item ImGui's activation pressed, or a field that started or goes on editing, is the
        // active item now. A field whose edit Enter ended has let go of it, so typing and Enter confirms. A destructive
        // default is never Enter's: an Enter meant to dismiss the dialog must not destroy what it asks about.
        const bool hasDefault = !row.confirm.empty() && row.confirmEnabled && !row.destructive && !mWarning;
        if (enter_pressed() && context.ActiveId == 0 && hasDefault) {
            return dialog_choice::CONFIRM;
        }
        return dialog_choice::NONE;
    }

    namespace {
        // Draw through the kit's typography, including its fallback fonts. Only the heading is
        // larger than the normal semibold face and its line wraps at that same magnification.
        void prompt_text(
          painter paint,
          type_role role,
          math::vec2 origin,
          colour_token ink,
          std::string_view text,
          f32 scale
        ) {
            ImDrawList *list = paint.draw_list();
            const int first = list->VtxBuffer.Size;
            paint.text(role, origin, ink, text);
            if (scale != 1.0f) {
                for (int i = first; i < list->VtxBuffer.Size; ++i) {
                    ImVec2 &at = list->VtxBuffer[i].pos;
                    at.x = origin.x + (at.x - origin.x) * scale;
                    at.y = origin.y + (at.y - origin.y) * scale;
                }
            }
        }

        void prompt_line(
          kit_context &kit,
          std::string_view key,
          std::string_view text,
          type_role role,
          prompt_span span,
          prompt_sign sign,
          bool supporting = false
        ) {
            const token_set &tokens = kit.tokens();
            const text_metrics &metrics = kit.metrics();
            const bool heading = role == type_role::HEADING;
            const f32 scale = heading ? 1.25f : 1.0f;
            const f32 height = popup_px(heading ? 20.0f : supporting ? 17.0f : 19.0f, tokens);
            const f32 icon = popup_px(heading ? 17.0f : 14.0f, tokens);
            const f32 pad = popup_px(4.0f, tokens);
            const f32 indent = sign == prompt_sign::NONE ? 0.0f : popup_px(28.0f, tokens);
            const f32 width = std::max(1.0f, available_width() - indent);
            const bool subject = role == type_role::TITLE && span.length != 0;
            const usize pos = std::min(span.start, text.size());
            const usize limit = pos + std::min(span.length, text.size() - pos);
            const f32 reserve = subject || pos == limit ? 0.0f : icon + 3.0f * pad;
            const f32 wrap = std::max(1.0f, (width - reserve) / scale);
            usize count = 0;
            detail::for_each_wrapped_line(text, wrap, metrics, role, [&](std::string_view) { ++count; });
            const math::vec2 size(width + indent, height * static_cast<f32>(count));
            const auto kind = heading ? widget_kind::DIALOG : widget_kind::LABEL;
            widget_scope scope(key, size, detail::frame_options(kind));
            const colour_token ink = supporting || subject ? colour_token::BODY_TEXT : colour_token::STRONG;
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, ink, role);
            kit.record().append_text(scope.record_index(), text);
            if (!scope.visible() || scope.paint().draw_list() == nullptr) {
                return;
            }
            const painter paint(*scope.paint().draw_list(), kit);
            math::vec2 at = scope.bounds().min;
            if (!supporting && sign != prompt_sign::NONE) {
                const auto colour = sign == prompt_sign::WARNING ? colour_token::WARNING : colour_token::ERR;
                paint.icon("asset.problem", at, popup_px(18.0f, tokens), colour);
            }
            at.x += indent;
            bool marked = false;
            detail::for_each_wrapped_line(text, wrap, metrics, role, [&](std::string_view line) {
                const usize offset = static_cast<usize>(line.data() - text.data());
                const usize first = std::max(pos, offset);
                const usize last = std::min(limit, offset + line.size());
                if (first < last) {
                    const auto prefix = line.substr(0, first - offset);
                    const auto name = line.substr(prefix.size(), last - first);
                    prompt_text(paint, role, at, ink, prefix, scale);
                    math::vec2 part(at.x + metrics.measure(role, prefix).x * scale, at.y);
                    if (!subject && !marked) {
                        part.x += pad;
                        paint.icon("asset.folder", part, icon, colour_token::STRONG);
                        part.x += icon + pad;
                        marked = true;
                    }
                    const type_role nameRole = subject ? type_role::HEADING : role;
                    prompt_text(paint, nameRole, part, colour_token::STRONG, name, scale);
                    const f32 end = part.x + metrics.measure(nameRole, name).x * scale;
                    if (!subject) {
                        const f32 base = part.y + height;
                        paint.line({part.x, base}, {end, base}, colour_token::STRONG);
                    }
                    const auto suffix = line.substr(prefix.size() + name.size());
                    prompt_text(paint, role, {subject ? end : end + pad, at.y}, ink, suffix, scale);
                } else {
                    prompt_text(paint, role, at, ink, line, scale);
                }
                at.y += height;
            });
        }

        void prompt_gap(f32 gap, const token_set &tokens) {
            const f32 diff = popup_px(gap, tokens) - ImGui::GetStyle().ItemSpacing.y;
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + diff);
        }
    }

    std::string prompt_size(u64 bytes) {
        return core::str::format_short_bytes(bytes);
    }

    void modal_dialog::title(std::string_view text, std::string_view icon, colour_token colour, bool guarded) {
        mWarning = guarded;
        constexpr f32 SCALE = 1.25f;
        constexpr type_role ROLE = type_role::HEADING;
        const token_set &tokens = mKit->tokens();
        const text_metrics &metrics = mKit->metrics();
        const f32 height = popup_px(20.0f, tokens);
        const f32 side = popup_px(18.0f, tokens);
        const f32 lead = icon.empty() ? 0.0f : side + popup_px(8.0f, tokens);
        const f32 width = std::max(1.0f, available_width() - lead);
        usize count = 0;
        detail::for_each_wrapped_line(text, width / SCALE, metrics, ROLE, [&](std::string_view) { ++count; });
        const math::vec2 size(lead + width, height * static_cast<f32>(std::max(usize{1}, count)));
        widget_scope scope(mPromptKey, size, detail::frame_options(widget_kind::DIALOG));
        scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STRONG, ROLE);
        mKit->record().append_text(scope.record_index(), text);
        if (!scope.visible() || scope.paint().draw_list() == nullptr) {
            return;
        }
        const painter paint(*scope.paint().draw_list(), *mKit);
        math::vec2 at = scope.bounds().min;
        if (!icon.empty()) {
            paint.icon(icon, {at.x, at.y + (height - side) * 0.5f}, side, colour);
        }
        at.x += lead;
        detail::for_each_wrapped_line(text, width / SCALE, metrics, ROLE, [&](std::string_view line) {
            prompt_text(paint, ROLE, at, colour_token::STRONG, line, SCALE);
            at.y += height;
        });
    }

    void modal_dialog::headline(
      std::string_view text,
      std::string_view line,
      prompt_sign sign,
      prompt_span folder,
      prompt_span lineFolder
    ) {
        mWarning = sign == prompt_sign::WARNING;
        prompt_line(*mKit, mPromptKey, text, type_role::HEADING, folder, sign);
        if (!line.empty()) {
            prompt_gap(3.0f, mKit->tokens());
            prompt_line(*mKit, {}, line, type_role::BODY, lineFolder, sign, true);
        }
    }

    void modal_dialog::message(std::string_view text, prompt_span subject) {
        prompt_line(*mKit, mPromptKey, text, type_role::TITLE, subject, prompt_sign::NONE);
    }

    void prompt_heading(std::string_view key, std::string_view text) {
        prompt_line(require_kit(), key, text, type_role::HEADING, {}, prompt_sign::NONE);
    }

    void modal_dialog::facts(std::initializer_list<prompt_fact> values) {
        prompt_facts(values);
    }

    void prompt_facts(std::initializer_list<prompt_fact> values) {
        const auto &metrics = require_kit().metrics();
        const auto &tokens = require_kit().tokens();
        const f32 gap = popup_px(28.0f, tokens);
        const f32 pad = popup_px(8.0f, tokens);
        const f32 row = popup_px(16.0f, tokens);
        const f32 width = std::max(1.0f, available_width());
        const f32 room = std::max(1.0f, width - 2 * pad);
        const f32 folder = popup_px(18.0f, tokens);
        const auto role = [](const prompt_fact &fact) {
            return fact.label.empty() ? type_role::MONO : type_role::BODY;
        };
        const auto offset = [&](const prompt_fact &fact) {
            return fact.label.empty() ? 0.0f : metrics.measure(type_role::BODY, fact.label).x + pad;
        };
        const auto span = [&](const prompt_fact &fact) {
            return offset(fact) + (fact.folder ? folder : 0.0f) + metrics.measure(role(fact), fact.value).x;
        };
        f32 total = 0.0f;
        for (const auto &fact : values) {
            total += (total == 0.0f ? 0.0f : gap) + span(fact);
        }
        const bool stack = total > room;
        const auto lines = [&](auto each) {
            for (const auto &fact : values) {
                const f32 lead = offset(fact) + (fact.folder ? folder : 0.0f);
                bool first = true;
                const f32 space = std::max(1.0f, room - lead);
                detail::for_each_wrapped_line(fact.value, space, metrics, role(fact), [&](std::string_view line) {
                    each(fact, line, first);
                    first = false;
                });
            }
        };
        usize count = 0;
        lines([&](const prompt_fact &, std::string_view, bool) { ++count; });
        const f32 height = 2 * pad + row * (stack ? static_cast<f32>(count) : 1.0f);
        widget_scope frame("facts", math::vec2(width, height), detail::frame_options(widget_kind::CONTAINER));
        const bool singlePath = values.size() == 1 && values.begin()->label.empty();
        if (singlePath) {
            // Record the path once, without spaces at visual line breaks.
            require_kit().record().append_text(frame.record_index(), values.begin()->value);
        }
        frame.describe(colour_token::SUNKEN, colour_token::CLEAR, colour_token::STRONG, type_role::BODY);
        if (!frame.visible()) {
            return;
        }
        const painter paint = singlePath ? painter(*frame.paint().draw_list(), require_kit()) : frame.paint();
        const rect area = frame.bounds();
        paint.fill(area, colour_token::SUNKEN, popup_px(5.0f, tokens));
        f32 x = area.min.x + (width - total) * 0.5f;
        f32 y = area.min.y + pad;
        lines([&](const prompt_fact &fact, std::string_view line, bool first) {
            const f32 text = metrics.measure(role(fact), line).x;
            if (stack) {
                const f32 lead = first ? offset(fact) + (fact.folder ? folder : 0.0f) : 0.0f;
                x = area.min.x + (width - lead - text) * 0.5f;
            }
            if (first && !fact.label.empty()) {
                paint.text(type_role::BODY, {x, y}, colour_token::MUTED, fact.label);
                x += offset(fact);
            }
            if (first && fact.folder) {
                paint.icon("asset.folder", {x, y}, popup_px(14.0f, tokens), colour_token::STRONG);
                x += folder;
            }
            paint.text(role(fact), {x, y}, colour_token::STRONG, line);
            x += text + gap;
            if (stack) {
                y += row;
            }
        });
    }

    void modal_dialog::fact_table(std::initializer_list<prompt_fact> values) {
        const auto &metrics = mKit->metrics();
        const auto &tokens = mKit->tokens();
        const f32 width = std::max(1.0f, available_width());
        const f32 pad = popup_px(8.0f, tokens);
        const f32 row = popup_px(18.0f, tokens);
        f32 column = 0.0f;
        for (const auto &fact : values) {
            column = std::max(column, metrics.measure(type_role::BODY, fact.label).x + 2 * pad);
        }
        const f32 room = std::max(1.0f, width - 2 * pad - column);
        const auto rows = [&](const prompt_fact &fact) {
            usize count = 0;
            detail::for_each_wrapped_line(fact.value, room, metrics, type_role::BODY, [&](auto) { ++count; });
            return static_cast<f32>(std::max(usize{1}, count)) * row;
        };
        f32 height = 2 * pad;
        for (const auto &fact : values) {
            height += rows(fact);
        }
        widget_scope frame("facts", math::vec2(width, height), detail::frame_options(widget_kind::CONTAINER));
        frame.describe(colour_token::SUNKEN, colour_token::CLEAR, colour_token::STRONG, type_role::BODY);
        frame.paint().fill(frame.bounds(), colour_token::SUNKEN, popup_px(5.0f, tokens));
        const layout_guard guard;
        math::vec2 at = frame.bounds().min + math::vec2(pad, pad);
        for (const auto &fact : values) {
            const rect area = rect::at(at, {column + room, rows(fact)});
            widget_scope item("fact", area, detail::frame_options(widget_kind::CONTAINER));
            item.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STRONG, type_role::BODY);
            const auto paint = item.paint();
            paint.text(type_role::BODY, at, colour_token::MUTED, fact.label);
            math::vec2 value(at.x + column, at.y);
            detail::for_each_wrapped_line(fact.value, room, metrics, type_role::BODY, [&](std::string_view line) {
                paint.text(type_role::BODY, value, colour_token::STRONG, line);
                value.y += row;
            });
            at.y = area.max.y;
        }
    }

    void modal_dialog::skipped(std::string_view heading, std::span<const prompt_fact> reasons) {
        const auto &tokens = mKit->tokens();
        const auto &metrics = mKit->metrics();
        const f32 pad = popup_px(10.0f, tokens);
        const f32 icon = popup_px(14.0f, tokens);
        const f32 gap = popup_px(6.0f, tokens);
        const f32 height = popup_px(17.0f, tokens);
        const f32 width = available_width();
        const f32 room = std::max(1.0f, width - pad * 2 - icon - gap);
        const auto lines = [&](auto each) {
            const auto wrap = [&](std::string_view text, type_role role, f32 x) {
                detail::for_each_wrapped_line(text, room - x, metrics, role, [&](std::string_view line) {
                    each(line, role, x);
                });
            };
            wrap(heading, type_role::TITLE, 0.0f);
            for (const auto &reason : reasons) {
                wrap(reason.label, type_role::MONO, 0.0f);
                if (!reason.value.empty()) {
                    const f32 offset = metrics.measure(type_role::MONO, reason.label).x + pad;
                    const bool fits = offset + metrics.measure(type_role::BODY, reason.value).x <= room;
                    wrap(reason.value, type_role::BODY, fits ? offset : 0.0f);
                }
            }
        };
        f32 total = 2 * pad;
        lines([&](std::string_view, type_role, f32 x) {
            if (x == 0.0f) {
                total += height;
            }
        });
        widget_scope box("skipped", math::vec2(width, total), detail::frame_options(widget_kind::CONTAINER));
        box.describe(colour_token::SUNKEN, colour_token::WARNING, colour_token::STRONG, type_role::BODY);
        const auto area = box.bounds();
        const auto paint = box.paint();
        const f32 radius = popup_px(5.0f, tokens);
        paint.fill(area, colour_token::SUNKEN, radius);
        auto tint = tokens.colour(colour_token::WARNING);
        tint.a = 23;
        paint.fill_colour(area, tint, radius);
        paint.stroke(area, colour_token::WARNING, radius);
        paint.icon("asset.problem", area.min + math::vec2(pad, pad), icon, colour_token::WARNING);
        const layout_guard guard;
        f32 y = area.min.y + pad - height;
        lines([&](std::string_view line, type_role role, f32 x) {
            if (x == 0.0f) {
                y += height;
            }
            const math::vec2 at(area.min.x + pad + icon + gap + x, y);
            const auto bounds = rect::at(at, math::vec2(room - x, height));
            label({.text = line, .role = role, .colour = colour_token::STRONG}, bounds);
        });
    }

    void modal_dialog::form_row(std::string_view name) {
        prompt_form_row(name, !mForm);
        mForm = true;
    }

    void prompt_form_row(std::string_view name, bool first) {
        const token_set &tokens = require_kit().tokens();
        if (!first) {
            prompt_gap(5.0f, tokens);
        }
        const math::vec2 size(popup_px(90.0f, tokens), tokens.px(metric::CONTROL_HEIGHT));
        label({.text = name, .colour = colour_token::MUTED}, rect::at(layout_cursor(), size));
        ImGui::SameLine(0.0f, popup_px(14.0f, tokens));
    }

    void modal_dialog::choice(std::string_view key, std::string_view text, bool &checked, std::string_view help) {
        if (mChoice) {
            return;
        }
        mChoice = true;
        const checkbox_props props = {.label = text, .checked = checked};
        const auto size = measure(props, mKit->metrics(), mKit->tokens());
        math::vec2 origin = layout_cursor();
        origin.x += std::max(0.0f, available_width() - size.x);
        if (checkbox(key, props, rect::at(origin, size))) {
            checked = !checked;
        }
        (void) tooltip(help);
    }

    void modal_dialog::files(std::string_view key, std::span<const std::string> names, std::string_view counted) {
        if (names.empty()) {
            return;
        }
        const auto &tokens = mKit->tokens();
        mFileList = true;
        if (!counted.empty()) {
            ImGuiStorage &state = *ImGui::GetStateStorage();
            const ImGuiID id = ImHashStr("expanded", 0, popup_id(key));
            bool expanded = !mAppearing && state.GetBool(id);
            const auto text = std::format("{} the {}", expanded ? "Hide" : "Show", counted);
            const f32 arrow = tokens.px(metric::ICON_TINY);
            const f32 gap = tokens.px(metric::GAP_ROW);
            const f32 width = arrow + gap + mKit->metrics().measure(type_role::CONTROL, text).x;
            const math::vec2 size(width, tokens.px(metric::CONTROL_HEIGHT));
            {
                widget_scope toggle(key, size, detail::options_of(widget_kind::BUTTON));
                detail::pointer_cursor(toggle);
                const auto ink = toggle.hovered() ? colour_token::STRONG : colour_token::MUTED;
                const auto fill = detail::ghost_fills(tone::NONE).pick(toggle.look());
                toggle.describe(fill, colour_token::CLEAR, ink, type_role::CONTROL);
                const painter paint = toggle.paint();
                const rect bounds = toggle.bounds();
                const f32 radius = tokens.px(metric::RADIUS_CONTROL);
                paint.fill(bounds, fill, radius);
                detail::focus_ring(paint, toggle.look(), bounds, radius);
                const math::vec2 at(bounds.min.x, bounds.centre().y - arrow * 0.5f);
                paint.icon("chevron.down", at, arrow, ink, expanded ? icon_turn::NONE : icon_turn::QUARTER);
                const math::vec2 start(bounds.min.x + arrow + gap, bounds.min.y);
                paint.text_in(type_role::CONTROL, {start, bounds.max}, ink, text);
                if (toggle.pressed()) {
                    expanded = !expanded;
                }
            }
            state.SetBool(id, expanded);
            if (!expanded) {
                return;
            }
            prompt_gap(5.0f, tokens);
        }
        // Half a row at the end shows that there are more below.
        const f32 row = popup_px(20.0f, tokens);
        const f32 height = std::min(static_cast<f32>(names.size()), 5.5f) * row;
        const f32 pad = popup_px(6.0f, tokens);
        const f32 side = popup_px(10.0f, tokens);
        const id_scope scope(key);
        const math::vec2 size(available_width(), height + 2 * pad);
        widget_scope box("list", size, detail::frame_options(widget_kind::CONTAINER));
        box.describe(colour_token::SUNKEN, colour_token::CLEAR, colour_token::STRONG, type_role::MONO);
        const rect area = box.bounds();
        box.paint().fill(area, colour_token::SUNKEN, popup_px(5.0f, tokens));
        detail::view_frame *view = detail::acquire_view_frame();
        if (view == nullptr) {
            return;
        }
        const layout_guard guard;
        ImGui::SetCursorScreenPos(ImVec2(area.min.x, area.min.y + pad));
        if (detail::open_view(*view, "files", {area.width(), height}, colour_token::CLEAR, row, names.size())) {
            while (detail::step_rows(*view)) {
                for (usize i = detail::run_first(*view); i < detail::run_last(*view); ++i) {
                    const id_scope index(i);
                    const rect bounds = detail::next_row(*view);
                    widget_scope item("row", bounds, detail::field_options(widget_kind::TREE_ROW));
                    item.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STRONG, type_role::MONO);
                    const rect text{bounds.min + math::vec2(side, 0.0f), bounds.max - math::vec2(side, 0.0f)};
                    const painter paint = item.paint();
                    paint.text_in(type_role::MONO, text, colour_token::STRONG, names[i]);
                    detail::focus_ring(paint, item.look(), bounds, tokens.px(metric::RADIUS_FIELD));
                    if (mKit->metrics().measure(type_role::MONO, names[i]).x > text.width()) {
                        (void) tooltip(names[i]);
                    }
                }
            }
        }
        detail::close_view(*view);
        detail::release_view_frame(view);
    }

    void modal_dialog::progress(usize done, usize total) {
        progress_props props = {};
        if (total != 0) {
            props.fraction = static_cast<f32>(done) / static_cast<f32>(total);
        }
        const math::vec2 size(available_width(), popup_px(6.0f, mKit->tokens()));
        kit::progress(props, rect::at(layout_cursor(), size));
        if (total != 0) {
            prompt_gap(5.0f, mKit->tokens());
            label({.text = std::format("{} of {}", done, total), .colour = colour_token::MUTED});
        }
    }

    void modal_dialog::close() {
        if (!mOpen) {
            return;
        }
        ImGui::CloseCurrentPopup();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Tooltips

    math::vec2 tooltip_size(const math::vec2 &textSize, const token_set &tokens) noexcept {
        const f32 across = tokens.px(metric::PAD_SEARCH);
        const f32 down = std::round(TOOLTIP_PADDING_Y * tokens.scale);
        return math::vec2(textSize.x + across * 2.0f, textSize.y + down * 2.0f);
    }

    bool detail::tooltip_due(i32 hoveredFlags) {
        const kit_context *kit = current();
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (kit == nullptr || context == nullptr) {
            return false;
        }
        // IsItemHovered answers for the keyboard's focus instead of the pointer while ImGui's keyboard cursor shows.
        // It is asked first, every frame, so its own delay runs alongside the kit's rather than after it.
        const bool keyboard = context->NavHighlightItemUnderNav && context->NavCursorVisible &&
          (hoveredFlags & ImGuiHoveredFlags_NoNavOverride) == 0;
        const u32 item = context->LastItemData.ID;
        const bool hovered = ImGui::IsItemHovered(hoveredFlags | ImGuiHoveredFlags_ForTooltip);
        // An item held down (by the pointer or by the keyboard's Space or Enter) is being used, not asked about.
        const bool held = item != 0 && context->ActiveId == item;
        return hovered && !held && kit->tooltip_allowed(item, keyboard);
    }

    bool tooltip_due() {
        return detail::tooltip_due(ImGuiHoveredFlags_None);
    }

    bool tooltip(std::string_view text) {
        if (text.empty() || current() == nullptr || ImGui::GetCurrentContext() == nullptr) {
            return false;
        }
        // The tooltip rule (the delay and the stationary pointer, the keyboard's deliberate dwell, nothing right after
        // a popup closed), also for a disabled widget, which says why it cannot be used.
        if (!detail::tooltip_due(ImGuiHoveredFlags_AllowWhenDisabled)) {
            return false;
        }
        show_tooltip(text);
        return true;
    }

    detail::wrapped_line detail::wrap_line(
      std::string_view text,
      usize start,
      f32 width,
      const text_metrics &metrics,
      type_role role
    ) {
        const usize lineBreak = text.find('\n', start);
        const usize segmentEnd = lineBreak == std::string_view::npos ? text.size() : lineBreak;
        const auto fits = [&](usize end) {
            return metrics.measure(role, text.substr(start, end - start)).x <= width;
        };
        usize fitting = start;
        usize cursor = start;
        bool anyWord = false;
        while (cursor < segmentEnd) {
            usize wordStart = cursor;
            while (wordStart < segmentEnd && text[wordStart] == ' ') {
                ++wordStart;
            }
            if (wordStart >= segmentEnd) {
                break;
            }
            const usize space = text.find(' ', wordStart);
            const usize wordEnd = std::min(space == std::string_view::npos ? segmentEnd : space, segmentEnd);
            if (!fits(wordEnd)) {
                if (anyWord) {
                    break;
                }
                // A word wider than the line alone: it breaks after the last whole character that fits.
                usize end = wordStart;
                usize probe = wordStart;
                while (probe < wordEnd) {
                    ++probe;
                    while (probe < wordEnd && (static_cast<u8>(text[probe]) & 0xC0u) == 0x80u) {
                        ++probe;
                    }
                    if (end > wordStart && !fits(probe)) {
                        break;
                    }
                    end = probe;
                }
                return wrapped_line{end, end};
            }
            fitting = wordEnd;
            cursor = wordEnd;
            anyWord = true;
        }
        usize next = fitting;
        while (next < segmentEnd && text[next] == ' ') {
            ++next;
        }
        if (next >= segmentEnd) {
            next = lineBreak == std::string_view::npos ? text.size() : lineBreak + 1;
        }
        return wrapped_line{fitting, next};
    }

    namespace {
        /// <summary>
        /// The size of a tooltip's text in lines of at most 'width' pixels: as wide as its widest line, a line height
        /// per line.
        /// </summary>
        [[nodiscard]] math::vec2 wrapped_text_size(const text_metrics &metrics, std::string_view text, f32 width) {
            usize lines = 0;
            f32 widest = 0.0f;
            detail::for_each_wrapped_line(text, width, metrics, type_role::CAPTION, [&](std::string_view line) {
                ++lines;
                widest = std::max(widest, std::min(metrics.measure(type_role::CAPTION, line).x, width));
            });
            const f32 lineHeight = metrics.measure(type_role::CAPTION, std::string_view()).y;
            return math::vec2(std::ceil(widest), lineHeight * static_cast<f32>(std::max<usize>(lines, 1)));
        }

        /// <summary>
        /// A tooltip's text in lines of at most 'width' pixels: one passive LABEL of wrapped_text_size, recording the
        /// whole text, its lines drawn one under the other.
        /// </summary>
        void wrapped_tooltip_text(kit_context &kit, std::string_view text, f32 width) {
            const text_metrics &metrics = kit.metrics();
            const f32 lineHeight = metrics.measure(type_role::CAPTION, std::string_view()).y;
            const math::vec2 size = wrapped_text_size(metrics, text, width);
            const widget_options options = detail::options_of(widget_kind::LABEL, true);
            detail::with_scope("", std::nullopt, size, options, [&](widget_scope &scope) {
                scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::BODY_TEXT, type_role::CAPTION);
                kit.record().append_text(scope.record_index(), text);
                const painter recorded = scope.paint();
                if (!scope.visible() || recorded.draw_list() == nullptr) {
                    return;
                }
                // Each line drawn without recording it: the record holds the text whole, as written.
                const painter quiet(*recorded.draw_list(), kit);
                f32 top = scope.bounds().min.y;
                detail::for_each_wrapped_line(text, width, metrics, type_role::CAPTION, [&](std::string_view line) {
                    const rect area = rect::at(math::vec2(scope.bounds().min.x, top), math::vec2(width, lineHeight));
                    quiet.text_in(type_role::CAPTION, area, colour_token::BODY_TEXT, line);
                    top += lineHeight;
                });
            });
        }

        /// <summary>
        /// Places the next window, a tooltip of 'size', at the pointer but clear of 'area': under it, or above it where
        /// the display ends before the tooltip does.
        /// </summary>
        void place_tooltip_clear(const rect &area, const math::vec2 &size, const token_set &tokens) {
            const ImGuiViewport &viewport = *ImGui::GetMainViewport();
            const math::vec2 low(viewport.WorkPos.x, viewport.WorkPos.y);
            const math::vec2 high = low + math::vec2(viewport.WorkSize.x, viewport.WorkSize.y);
            const math::vec2 offset = TOOLTIP_OFFSET * ImGui::GetStyle().MouseCursorScale;
            const ImVec2 pointer = ImGui::GetIO().MousePos;
            const f32 gap = tokens.px(metric::GAP_ICON_TEXT);
            const f32 left = std::max(low.x, std::min(pointer.x + offset.x, high.x - size.x));
            const f32 under = std::max(pointer.y + offset.y, area.max.y + gap);
            const f32 over = area.min.y - gap;
            const bool above = under + size.y > high.y && over - size.y >= low.y;
            // By its lower edge where it lies above: whatever height ImGui gives it, it ends there.
            const ImVec2 pivot(0.0f, above ? 1.0f : 0.0f);
            ImGui::SetNextWindowPos(ImVec2(left, above ? over : under), ImGuiCond_Always, pivot);
        }
    }

    std::optional<rect> detail::reveal_label(
      std::string_view label,
      const rect &slot,
      const rect &target,
      colour_token ink
    ) {
        kit_context *kit = current();
        const ImGuiContext *context = ImGui::GetCurrentContext();
        const ImGuiWindow *window = context != nullptr ? ImGui::GetCurrentWindowRead() : nullptr;
        if (kit == nullptr || window == nullptr || label.empty()) {
            return std::nullopt;
        }
        const math::vec2 pointer(context->IO.MousePos.x, context->IO.MousePos.y);
        const f32 textWidth = kit->metrics().measure(type_role::BODY, label).x;
        if (!target.contains(pointer) || !cuts_text(textWidth, slot.width())) {
            return std::nullopt;
        }
        // The pointer itself has to rest on the item, never the keyboard's focus instead of it; a field being typed in
        // elsewhere (below) or a disabled row keeps no label from being read.
        constexpr ImGuiHoveredFlags RESTS = ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_NoNavOverride |
          ImGuiHoveredFlags_AllowWhenOverlappedByItem | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem;
        if (ImGui::IsAnyMouseDown() || context->DragDropActive ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) || !ImGui::IsItemHovered(RESTS)) {
            return std::nullopt;
        }

        const token_set &tokens = kit->tokens();
        const ImGuiViewport &viewport = window->Viewport != nullptr ? *window->Viewport : *ImGui::GetMainViewport();
        const f32 displayLeft = viewport.Pos.x;
        const f32 displayRight = viewport.Pos.x + viewport.Size.x;
        const f32 displayBottom = viewport.Pos.y + viewport.Size.y;
        // The text starts where the slot's does; the padding reaches no further than the gap before it.
        const f32 padding = tokens.px(metric::GAP_ICON_TEXT);
        const f32 width = std::ceil(textWidth) + padding * 2.0f;
        const f32 left = std::max(displayLeft, std::min(std::round(slot.min.x) - padding, displayRight - width));
        const f32 height = std::round(slot.height());
        const f32 slotTop = std::round(slot.min.y);
        const f32 top = std::max(viewport.Pos.y, std::min(slotTop, displayBottom - height));
        const rect area{
          math::vec2(left, top),
          math::vec2(std::min(left + width, displayRight), top + height),
        };
        // What a person types stays in sight, wherever the pointer was left.
        const std::optional<rect> typing = kit->edits().typing_area();
        if (typing.has_value() && typing->min.x < area.max.x && typing->max.x > area.min.x &&
            typing->min.y < area.max.y && typing->max.y > area.min.y) {
            return std::nullopt;
        }
        const bool reads =
          theme_contrast_ratio(tokens.colour(ink), tokens.colour(colour_token::POPUP)) >= MIN_TEXT_CONTRAST;
        const colour_token shown = reads ? ink : colour_token::BODY_TEXT;

        ImGui::SetNextWindowPos(ImVec2(area.min.x, area.min.y));
        ImGui::SetNextWindowSize(ImVec2(area.width(), area.height()));
        {
            const popup_begin_style style(tokens, math::vec2(0.0f, 0.0f), 0.0f);
            (void) ImGui::Begin(REVEAL_WINDOW, nullptr, REVEAL_FLAGS);
        }
        paint_popup_chrome(*kit, colour_token::POPUP);
        // By the slot's own height, so the baseline is the cut label's; moved only with the area at the display's edge.
        const f32 moved = top - slotTop;
        const rect line{
          math::vec2(area.min.x + padding, slot.min.y + moved),
          math::vec2(area.max.x - padding, slot.max.y + moved),
        };
        const painter paint(*ImGui::GetCurrentWindowRead()->DrawList, *kit);
        paint.text_in(type_role::BODY, line, shown, label, text_align::LEFT, text_cut::WORDS);
        ImGui::End();

        record_item item = {};
        item.kind = widget_kind::OVERLAY;
        item.bounds = area;
        item.state = item_state_flags::VISIBLE;
        item.fill = colour_token::POPUP;
        item.line = colour_token::POPUP_LINE;
        item.text = shown;
        item.role = type_role::BODY;
        kit->record().append_text(kit->record().add(item, LABEL_REVEAL_KEY), label);
        return area;
    }

    void show_tooltip(std::string_view text) {
        detail::show_tooltip_clear_of(text, std::nullopt);
    }

    void detail::show_drag_label(std::string_view label) {
        const kit_context *kit = current();
        if (kit == nullptr || ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        // ImGui leaves a drag's tooltip where it runs out of the window: placed as beside a rectangle, the pointer's
        // own, it is held inside, and off the arrow.
        const ImVec2 pointer = ImGui::GetIO().MousePos;
        const math::vec2 covered = POINTER_SIZE * kit->tokens().scale * ImGui::GetStyle().MouseCursorScale;
        const rect arrow = rect::at(math::vec2(pointer.x, pointer.y), covered);
        const std::string_view refusal = kit->drag_refusal();
        if (refusal.empty()) {
            show_tooltip_clear_of(label, arrow);
            return;
        }
        std::string text(label);
        text += '\n';
        text += refusal;
        show_tooltip_clear_of(text, arrow);
    }

    void detail::show_tooltip_clear_of(std::string_view text, const std::optional<rect> &clearOf) {
        kit_context *kit = current();
        if (text.empty() || kit == nullptr || ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        const token_set &tokens = kit->tokens();
        const f32 across = tokens.px(metric::PAD_SEARCH);
        const f32 down = std::round(TOOLTIP_PADDING_Y * tokens.scale);
        // A tooltip window takes the window rounding (it is not a popup for that) and the popup border size: both
        // sets are pushed, so it never depends on which one ImGui reads.
        const f32 radius = tokens.px(metric::RADIUS_CONTROL);
        const f32 line = tokens.px(metric::LINE_WIDTH);
        // A text wider than a tooltip runs, or of several lines, wraps, so it always shows whole on the display.
        const text_metrics &metrics = kit->metrics();
        const f32 display = ImGui::GetMainViewport()->WorkSize.x - across * 2.0f;
        const f32 width = std::max(1.0f, std::min(popup_px(TOOLTIP_MAX_WIDTH, tokens), display));
        const math::vec2 oneLine = metrics.measure(type_role::CAPTION, text);
        const bool wraps = text.find('\n') != std::string_view::npos || oneLine.x > width;
        if (clearOf.has_value()) {
            const math::vec2 textSize = wraps ? wrapped_text_size(metrics, text, width) : oneLine;
            place_tooltip_clear(*clearOf, tooltip_size(textSize, tokens), tokens);
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(across, down));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, radius);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, radius);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, line);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, line);
        // The popup edge, as every popup of the kit has (ImGui edges the window in Begin): the stock Border is line2,
        // and POPUP_LINE moves away from it in a theme whose line2 would not show around the popup. The fill, PopupBg,
        // is POPUP in the stock style already.
        ImGui::PushStyleColor(ImGuiCol_Border, im_colour(tokens.colour(colour_token::POPUP_LINE)));
        const bool open = ImGui::BeginTooltip();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(5);
        if (!open) {
            return;
        }
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        if (context.DragDropWithinSource || context.DragDropWithinTarget) {
            // A drag's chip reads over any row it is carried across.
            paint_opaque_tooltip(*kit, radius);
        }
        if (clearOf.has_value()) {
            // Over the revealed label's window, whose shadow reaches under the tooltip.
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindowRead());
        }
        // Outside any container: the text goes at the tooltip window's cursor, which sizes the window around it.
        layout_host *host = kit->host();
        kit->set_host(nullptr);
        if (!wraps) {
            label({.text = text, .role = type_role::CAPTION, .colour = colour_token::BODY_TEXT});
        } else {
            wrapped_tooltip_text(*kit, text, width);
        }
        kit->set_host(host);
        ImGui::EndTooltip();
    }
}
