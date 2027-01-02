#include "conjure/editor/kit/views.h"

#include "editor/kit/tile_drop.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>

// The grid view (views.h, docs/design/04b_editor_widget_kit.md 3.16.5): virtualised rows of thumbnail tiles, their
// keyboard, selection and drag.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view TILE_KEY = "tile";
        constexpr std::string_view END_KEY = "end";
        constexpr std::string_view CURSOR_STATE = "cursor";
        constexpr std::string_view CURSOR_ID_STATE = "cursor.id";
        constexpr std::string_view CURSOR_LOST_STATE = "cursor.lost";
        constexpr std::string_view NAV_STATE = "nav";
        constexpr std::string_view NAV_SEEN_STATE = "nav.seen";
        constexpr std::string_view DRAG_STATE = "drag";
        constexpr std::string_view DRAG_TILE_STATE = "drag.tile";
        constexpr std::string_view DRAG_LOW_STATE = "drag.low";
        constexpr std::string_view DRAG_HIGH_STATE = "drag.high";

        [[nodiscard]] f32 grid_view_px(f32 base, const token_set &tokens) noexcept {
            return std::round(base * tokens.scale);
        }

        [[nodiscard]] select_mode mode_of(const ImGuiIO &io, bool multiSelect) noexcept {
            if (!multiSelect) {
                return select_mode::REPLACE;
            }
            if (io.KeyCtrl && io.KeyShift) {
                return select_mode::RANGE_ADD;
            }
            if (io.KeyShift) {
                return select_mode::RANGE;
            }
            if (io.KeyCtrl) {
                return select_mode::TOGGLE;
            }
            return select_mode::REPLACE;
        }

        /// <summary>
        /// A key of the grid, claimed from ImGui's navigation while the view's window has the keyboard (a Shortcut
        /// route, honoured from the frame after it is first claimed); a key that moves repeats while held.
        /// </summary>
        [[nodiscard]] bool grid_key(ImGuiKeyChord chord, bool repeats = true) {
            const ImGuiInputFlags repeat = repeats ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None;
            return ImGui::Shortcut(chord, repeat | ImGuiInputFlags_RouteFocused);
        }

        /// <summary>
        /// A tile's note as it is drawn 'width' pixels wide: whole where it fits, else without its first folders and
        /// with an ellipsis for them ("\xE2\x80\xA6/ui"), since a path's end tells more than its start; the last folder
        /// alone where even that is too wide, which the painter then cuts. 'buffer' holds a shortened one.
        /// </summary>
        [[nodiscard]] std::string_view fitted_note(
          std::string_view note,
          f32 width,
          const text_metrics &metrics,
          std::string &buffer
        ) {
            if (metrics.measure(type_role::CAPTION, note).x <= width) {
                return note;
            }
            for (usize slash = note.find('/'); slash != std::string_view::npos; slash = note.find('/', slash + 1)) {
                buffer.assign(detail::LOG_ELLIPSIS);
                buffer.append(note.substr(slash));
                if (metrics.measure(type_role::CAPTION, buffer).x <= width) {
                    return buffer;
                }
            }
            return note.substr(note.rfind('/') + 1);
        }

        /// <summary>
        /// The rows 'tiles' fill at 'columns' a row.
        /// </summary>
        [[nodiscard]] usize rows_of(usize tiles, usize columns) noexcept {
            const usize across = std::max<usize>(1, columns);
            return tiles / across + (tiles % across != 0 ? 1 : 0);
        }

        /// <summary>
        /// True while a tile is carried out of a grid view: the payload ImGui carries is the tile's text, which drop
        /// targets read, and which view it came from is that view's own state (DRAG_STATE).
        /// </summary>
        [[nodiscard]] bool tile_dragged() {
            const ImGuiPayload *payload = ImGui::GetDragDropPayload();
            return payload != nullptr && payload->IsDataType(GRID_DRAG_PAYLOAD.data());
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Pure layout

    math::vec2 grid_tile_size(const text_metrics &metrics, const token_set &tokens, bool bands, bool notes) {
        const f32 padding = grid_view_px(GRID_TILE_PADDING, tokens);
        const f32 caption = metrics.measure(type_role::CAPTION, "Ag").y;
        return math::vec2(
          tokens.px(metric::CAPTION_WIDTH) + padding * 2.0f,
          padding + tokens.px(metric::THUMBNAIL) + (bands ? grid_view_px(GRID_BAND, tokens) : 0.0f) +
            tokens.px(metric::GAP_ICON_TEXT) + caption * (notes ? 2.0f : 1.0f) + padding
        );
    }

    grid_tile_parts arrange_grid_tile(
      const rect &tile,
      const text_metrics &metrics,
      const token_set &tokens,
      bool bands,
      bool notes
    ) {
        grid_tile_parts parts = {};
        parts.fill = tile;
        const f32 padding = grid_view_px(GRID_TILE_PADDING, tokens);
        const f32 thumbnail = tokens.px(metric::THUMBNAIL);
        const f32 left = tile.min.x + std::floor((tile.width() - thumbnail) * 0.5f);
        parts.thumbnail = rect::at(math::vec2(left, tile.min.y + padding), math::vec2(thumbnail, thumbnail));
        f32 bottom = parts.thumbnail.max.y;
        if (bands) {
            bottom += grid_view_px(GRID_BAND, tokens);
            parts.band = rect{math::vec2(left, parts.thumbnail.max.y), math::vec2(parts.thumbnail.max.x, bottom)};
        }
        const f32 caption = metrics.measure(type_role::CAPTION, "Ag").y;
        const f32 top = bottom + tokens.px(metric::GAP_ICON_TEXT);
        parts.caption = rect{
          math::vec2(tile.min.x + padding, top),
          math::vec2(std::max(tile.min.x + padding, tile.max.x - padding), top + caption),
        };
        if (notes) {
            parts.note = rect::at(math::vec2(parts.caption.min.x, parts.caption.max.y), parts.caption.size());
        }
        return parts;
    }

    usize grid_columns(f32 width, const text_metrics &metrics, const token_set &tokens) {
        const f32 gap = tokens.px(metric::GAP_ROW);
        const f32 tile = grid_tile_size(metrics, tokens).x;
        if (!std::isfinite(width) || !(tile + gap > 0.0f)) {
            return 1;
        }
        // GAP_ROW in from each side and between the tiles: n tiles take n * tile + (n + 1) * gap.
        const f32 fits = std::floor((width - gap) / (tile + gap));
        return fits >= 1.0f ? static_cast<usize>(std::min(fits, 65536.0f)) : 1;
    }

    rect grid_tile_rect(
      usize index,
      usize columns,
      const math::vec2 &origin,
      const text_metrics &metrics,
      const token_set &tokens,
      bool bands,
      bool notes
    ) {
        const usize across = std::max<usize>(1, columns);
        const math::vec2 size = grid_tile_size(metrics, tokens, bands, notes);
        const f32 gap = tokens.px(metric::GAP_ROW);
        const f32 column = static_cast<f32>(index % across);
        const f32 row = static_cast<f32>(index / across);
        const math::vec2 corner(origin.x + gap + column * (size.x + gap), origin.y + gap + row * (size.y + gap));
        return rect::at(corner, size);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    grid_view::grid_view(std::string_view key, const grid_view_props &props) :
        mProps(props) {
        CONJURE_ASSERT(!key.empty(), "a grid_view needs a key");
        mFrame = detail::acquire_view_frame();
        if (mFrame == nullptr) {
            return;
        }
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        mDisabled = is_disabled();
        const math::vec2 tileSize = grid_tile_size(kit.metrics(), tokens, props.bands, props.notes);
        // The columns from the width the view gets less its scrollbar's: the overlay scrollbar (the tree's, the v12
        // images: ImGui's own took the pointer only in its middle 2 px at a panel's edge) lies over that room, never
        // over a tile, and the columns stay put whether the tiles scroll or not. Known before the clipper needs the
        // rows' count.
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const f32 width = ImGui::CalcItemSize(ImVec2(props.size.x, props.size.y), available.x, available.y).x;
        mColumns = grid_columns(width - ImGui::GetStyle().ScrollbarSize, kit.metrics(), tokens);
        mRows = rows_of(props.tiles, mColumns);
        const f32 pitch = tileSize.y + tokens.px(metric::GAP_ROW);
        const bool shows = detail::open_view(*mFrame, key, props.size, colour_token::CLEAR, pitch, mRows);
        if (shows && props.toTop) {
            ImGui::SetScrollY(0.0f);
            // The keyboard starts over too: its tile was one of the others.
            detail::write_state(*mFrame, CURSOR_STATE, -1);
        }
        const bool ours = detail::read_state(*mFrame, DRAG_STATE, 0) != 0;
        if (mFrame->visible && props.dragSource && !mDisabled && ours && tile_dragged()) {
            // A tile of this view is being carried: drawn at rest wherever it is drawn now (by its key or index), and
            // drawn every frame (ImGui ends a drag whose source stops refreshing its payload).
            mDragging = true;
            mDragKey = static_cast<u64>(detail::read_id_state(*mFrame, DRAG_LOW_STATE)) |
              (static_cast<u64>(detail::read_id_state(*mFrame, DRAG_HIGH_STATE)) << 32u);
            const i64 tile = detail::read_state(*mFrame, DRAG_TILE_STATE, -1);
            mDragTile = tile >= 0 ? static_cast<usize>(tile) : NO_VIEW_ROW;
        }
    }

    grid_view::~grid_view() {
        if (mFrame == nullptr) {
            return;
        }
        finish();
        detail::close_view(*mFrame);
        detail::release_view_frame(mFrame);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    void grid_view::reveal(usize tile) {
        CONJURE_ASSERT(!mStepped, "grid_view::reveal comes before the first step()");
        if (mStepped || tile >= mProps.tiles) {
            return;
        }
        mReveal = tile;
    }

    bool grid_view::step() {
        if (mFrame == nullptr || mFinished) {
            return false;
        }
        if (!mStepped) {
            begin_rows();
        }
        if (detail::step_rows(*mFrame)) {
            // The clipper put the layout cursor at the run's first row: its band's top, GAP_ROW above its tiles.
            mRunRow = detail::run_first(*mFrame);
            mRunTop = mFrame->window->DC.CursorPos.y;
            mLeft = mFrame->window->WorkRect.Min.x;
            return true;
        }
        finish();
        return false;
    }

    usize grid_view::first() const noexcept {
        if (mFrame == nullptr) {
            return 0;
        }
        return std::min(detail::run_first(*mFrame) * mColumns, mProps.tiles);
    }

    usize grid_view::last() const noexcept {
        if (mFrame == nullptr) {
            return 0;
        }
        return std::min(detail::run_last(*mFrame) * mColumns, mProps.tiles);
    }

    void grid_view::tile(usize index, const grid_tile &tile) {
        CONJURE_ASSERT(mFrame == nullptr || mFrame->clipping, "grid_view::tile draws the tiles of a step()");
        if (mFrame == nullptr || !mFrame->clipping || index >= mProps.tiles || index / mColumns < mRunRow) {
            return;
        }
        kit_context &kit = *mFrame->kit;
        const token_set &tokens = kit.tokens();
        const usize row = index / mColumns;
        const f32 pitch = mFrame->rowHeight;
        const math::vec2 origin(mLeft, mRunTop + static_cast<f32>(row - mRunRow) * pitch);
        const rect bounds = grid_tile_rect(
          index % mColumns,
          mColumns,
          origin,
          kit.metrics(),
          tokens,
          mProps.bands,
          mProps.notes
        );
        grid_tile_parts parts = arrange_grid_tile(bounds, kit.metrics(), tokens, mProps.bands, mProps.notes);
        const bool banded = mProps.bands && tile.band != colour_token::CLEAR;
        if (mProps.bands && !banded) {
            // A tile without a band (a folder): its square reaches down over the strip.
            parts.thumbnail.max.y = parts.band.max.y;
        }
        mLastTile = parts;
        const u64 identity = mProps.keyed ? tile.key : static_cast<u64>(index);
        const id_scope scope(identity);
        const u32 tileId = widget_id(TILE_KEY);
        mCursorFound = mCursorFound || (mCursorStartId != 0 && tileId == mCursorStartId);
        if (mCursorStartId != 0 && tileId == mCursorStartId && index != mCursorStart) {
            // The keyboard's tile moved with tiles before it coming or going: it follows.
            if (mCursor == mCursorStart) {
                mCursor = index;
            }
            mCursorStart = index;
        }

        // The tile sits at an explicit place in its row: the layout cursor stays where the clipper wants it.
        const layout_guard layout;
        widget_options options = {};
        options.kind = widget_kind::GRID_TILE;
        options.interactive = !tile.editing;
        options.hoverable = !tile.editing;
        widget_scope item(TILE_KEY, bounds, options);
        if (item.id() != 0) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            const bool focusMoved = context.NavId == item.id() && context.NavId != mNavSeen;
            if (focusMoved && detail::has_focus(*mFrame)) {
                mCursor = index;
                mCursorMoved = true;
            }
            if (mNavPending && index == mCursor && detail::has_focus(*mFrame)) {
                ImGui::SetFocusID(item.id(), mFrame->window);
                context.NavCursorVisible = true;
                context.NavHighlightItemUnderNav = true;
                mNavPending = false;
            }
            if (!item.disabled() && !tile.editing) {
                take_pointer(index, item);
                take_drag(index, tile, identity);
            }
        }
        if (index == mCursor) {
            mCursorDrawn = index;
            mCursorDrawnId = tileId;
        }
        if (!tile.hint.empty() && item.hovered() && detail::tooltip_due(ImGuiHoveredFlags_None)) {
            show_tooltip(tile.hint);
        }

        // Paint: a ghost, or the selected family, as a tree row; a tile being carried keeps its look at rest.
        item_state_flags shown = item.look();
        if (mDragging && identity == mDragKey) {
            mDragTile = index;
            shown = shown & ~(item_state_flags::HOVERED | item_state_flags::HELD);
        }
        const detail::row_look look = detail::look_of_row(tile.selected, shown, item.disabled());
        const colour_token caption = look.ink(tile.dimmed ? colour_token::DIMMED_TEXT : colour_token::BODY_TEXT);
        item.describe(look.fill, look.line, caption, type_role::CAPTION);
        if (!item.visible()) {
            // Recorded all the same, as its painted caption records it.
            kit.record().append_text(item.record_index(), tile.caption);
            return;
        }
        const painter paint = item.paint();
        const f32 radius = tokens.px(metric::RADIUS_GROUP);
        paint.fill(parts.fill, look.fill, radius);
        if (look.line != colour_token::CLEAR) {
            paint.stroke(parts.fill, look.line, radius);
        }
        // The thumbnail's square keeps its well and edge on any fill; the type icon lies in it where no thumbnail does.
        const bool disabled = item.disabled();
        if (banded) {
            // From where the square's bottom corners begin to turn: the square, painted over it, leaves the strip and
            // the two corners, so the band follows them.
            const rect strip{math::vec2(parts.band.min.x, parts.band.min.y - std::ceil(radius)), parts.band.max};
            paint.fill(strip, disabled ? colour_token::DISABLED_LINE : tile.band, radius, corner_flags::BOTTOM);
        }
        paint.fill(parts.thumbnail, colour_token::SUNKEN, radius);
        if (tile.thumbnail != 0) {
            const rect picture = parts.thumbnail.inset(1.0f);
            paint.image(tile.thumbnail, picture, tile.uvMin, tile.uvMax, std::max(0.0f, radius - 1.0f));
        } else if (!tile.icon.empty()) {
            const f32 size = grid_view_px(mProps.bands ? GRID_ASSET_ICON : GRID_ICON, tokens);
            const math::vec2 corner(
              centre_in(parts.thumbnail.min.x, parts.thumbnail.width(), size),
              centre_in(parts.thumbnail.min.y, parts.thumbnail.height(), size)
            );
            const colour_token rest = mProps.bands ? colour_token::STRONG : colour_token::MUTED;
            colour_token iconInk = tile.dimmed ? colour_token::DIMMED_TEXT : rest;
            if (disabled) {
                iconInk = colour_token::DISABLED_TEXT;
            }
            if ((tile.dimmed || disabled) && paint.draw_list() != nullptr) {
                // Every paint of the icon in the one ink, its own token paints included (the dim rule, 3.16.12).
                (void) kit.icons().draw(
                  *paint.draw_list(),
                  tile.icon,
                  corner,
                  size,
                  tokens.colour(iconInk),
                  tokens,
                  icon_tint::CALLER
                );
            } else {
                paint.icon(tile.icon, corner, size, iconInk);
            }
        }
        paint.stroke(parts.thumbnail, disabled ? colour_token::DISABLED_LINE : colour_token::LINE, radius);
        if (!tile.mark.empty()) {
            const f32 size = grid_view_px(GRID_MARK, tokens);
            const f32 inset = tokens.px(metric::GAP_ICON_TEXT);
            const math::vec2 corner(parts.thumbnail.max.x - inset - size, parts.thumbnail.min.y + inset);
            paint.icon(tile.mark, corner, size, disabled ? colour_token::DISABLED_TEXT : tile.markColour);
        }
        if (!tile.editing) {
            paint.text_in(type_role::CAPTION, parts.caption, caption, tile.caption, text_align::CENTRE);
        }
        if (mProps.notes && !tile.note.empty()) {
            std::string shortened = {};
            const std::string_view note = fitted_note(tile.note, parts.note.width(), kit.metrics(), shortened);
            const colour_token ink = look.ink(tile.dimmed ? colour_token::DIMMED_TEXT : colour_token::MUTED);
            paint.text_in(type_role::CAPTION, parts.note, ink, note, text_align::CENTRE);
        }
        detail::focus_ring(paint, shown, parts.fill, radius);
    }

    bool grid_view::has_keyboard() const {
        if (mFrame == nullptr || mDisabled || !detail::has_focus(*mFrame)) {
            return false;
        }
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        return context.ActiveId == 0 || context.InputTextState.ID != context.ActiveId;
    }

    bool tile_over_window(std::string_view name) noexcept {
        const auto *context = ImGui::GetCurrentContext();
        if (!context || name.empty() || any_popup_open()) {
            return false;
        }
        const ImGuiID id = ImHashStr(name.data(), name.size());
        for (const auto *window = context->HoveredWindow; window; window = window->ParentWindow) {
            if (window->ID == id) {
                return true;
            }
        }
        return false;
    }

    void draw_drop_frame() {
        // Stay inside the visible panel, even when the content has scrolled.
        const ImRect &bounds = ImGui::GetCurrentWindowRead()->InnerClipRect;
        const rect area{{bounds.Min.x, bounds.Min.y}, {bounds.Max.x, bounds.Max.y}};
        const painter paint = painter::window();
        const f32 width = paint.tokens().px(metric::OVERLINE);
        paint.stroke(area.inset(width, width), colour_token::DROP_LINE, 0.0f, width);
    }

    std::optional<std::string_view> dragged_tile() {
        if (ImGui::GetCurrentContext() == nullptr || tile_drop_scope::taken()) {
            return std::nullopt;
        }
        const ImGuiPayload *payload = ImGui::GetDragDropPayload();
        if (payload == nullptr || !payload->IsDataType(GRID_DRAG_PAYLOAD.data()) || payload->Data == nullptr) {
            return std::nullopt;
        }
        return std::string_view(static_cast<const char *>(payload->Data), static_cast<usize>(payload->DataSize));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void grid_view::begin_rows() {
        mStepped = true;
        if (mFrame == nullptr || !mFrame->visible) {
            return;
        }
        const usize tiles = mProps.tiles;
        const i64 stored = detail::read_state(*mFrame, CURSOR_STATE, -1);
        if (stored >= 0 && tiles > 0) {
            const usize tile = static_cast<usize>(stored);
            mCursor = std::min(tile, tiles - 1);
            mCursorStartId = detail::read_id_state(*mFrame, CURSOR_ID_STATE);
            mCursorLost = detail::read_state(*mFrame, CURSOR_LOST_STATE, 0) != 0;
        }
        mCursorStart = mCursor;
        mNavPending = detail::read_state(*mFrame, NAV_STATE, 0) != 0;
        mNavSeen = detail::read_id_state(*mFrame, NAV_SEEN_STATE);
        if (mReveal != NO_VIEW_ROW) {
            mCursor = mReveal;
            mCursorStart = mReveal;
            mCursorStartId = 0;
            mCursorMoved = true;
            mCursorLost = false;
            detail::scroll_to_row(*mFrame, mReveal / mColumns);
        }
        read_keys();
        // The keyboard's tile keeps ImGui's focus alive wherever the view is scrolled, and the carried tile its drag.
        if (mCursor != NO_VIEW_ROW) {
            detail::include_row(*mFrame, mCursor / mColumns);
        }
        if (mDragTile != NO_VIEW_ROW && mDragTile < tiles) {
            detail::include_row(*mFrame, mDragTile / mColumns);
        }
    }

    void grid_view::read_keys() {
        if (!has_keyboard()) {
            return;
        }
        // Every key is claimed each frame the view has the keyboard, pressed or not, so the routes stay its own.
        const bool left = grid_key(ImGuiKey_LeftArrow);
        const bool leftShift = grid_key(ImGuiMod_Shift | ImGuiKey_LeftArrow);
        const bool right = grid_key(ImGuiKey_RightArrow);
        const bool rightShift = grid_key(ImGuiMod_Shift | ImGuiKey_RightArrow);
        const bool up = grid_key(ImGuiKey_UpArrow);
        const bool upShift = grid_key(ImGuiMod_Shift | ImGuiKey_UpArrow);
        const bool down = grid_key(ImGuiKey_DownArrow);
        const bool downShift = grid_key(ImGuiMod_Shift | ImGuiKey_DownArrow);
        const bool home = grid_key(ImGuiKey_Home);
        const bool homeShift = grid_key(ImGuiMod_Shift | ImGuiKey_Home);
        const bool end = grid_key(ImGuiKey_End);
        const bool endShift = grid_key(ImGuiMod_Shift | ImGuiKey_End);
        const bool pageUp = grid_key(ImGuiKey_PageUp);
        const bool pageUpShift = grid_key(ImGuiMod_Shift | ImGuiKey_PageUp);
        const bool pageDown = grid_key(ImGuiKey_PageDown);
        const bool pageDownShift = grid_key(ImGuiMod_Shift | ImGuiKey_PageDown);
        // Enter opens a tile once however long it is held, as a table's row: opening may add to the scene.
        const bool enterMain = grid_key(ImGuiKey_Enter, false);
        const bool enterKeypad = grid_key(ImGuiKey_KeypadEnter, false);
        const bool enter = enterMain || enterKeypad;
        const usize tiles = mProps.tiles;
        if (tiles == 0) {
            return;
        }
        const usize lastTile = tiles - 1;
        const bool none = mCursor == NO_VIEW_ROW;
        const usize from = none ? 0 : std::min(mCursor, lastTile);
        // A page is the rows the window shows less one, and at least one row.
        const f32 shown = std::floor(std::max(0.0f, mFrame->window->InnerRect.GetHeight()) / mFrame->rowHeight);
        const usize rowsPerPage = shown > 2.0f ? static_cast<usize>(shown) - 1 : 1;
        const usize page = rowsPerPage * mColumns;
        usize target = NO_VIEW_ROW;
        bool extend = false;
        if (left || leftShift) {
            target = none ? 0 : (from > 0 ? from - 1 : 0);
            extend = leftShift;
        } else if (right || rightShift) {
            target = none ? 0 : std::min(from + 1, lastTile);
            extend = rightShift;
        } else if (up || upShift) {
            target = none ? 0 : (from >= mColumns ? from - mColumns : from);
            extend = upShift;
        } else if (down || downShift) {
            // Down from the last full row onto a shorter one goes to its last tile; from the last row it stays.
            const bool lastRow = from / mColumns + 1 >= mRows;
            target = none ? 0 : (lastRow ? from : std::min(from + mColumns, lastTile));
            extend = downShift;
        } else if (home || homeShift) {
            target = 0;
            extend = homeShift;
        } else if (end || endShift) {
            target = lastTile;
            extend = endShift;
        } else if (pageUp || pageUpShift) {
            target = none ? 0 : (from >= page ? from - page : from % mColumns);
            extend = pageUpShift;
        } else if (pageDown || pageDownShift) {
            // Measured from the end, so a page never wraps past the last tile.
            target = none ? 0 : (lastTile - from < page ? lastTile : from + page);
            extend = pageDownShift;
        }
        if (mCursorLost && (left || leftShift || right || rightShift || up || upShift || down || downShift)) {
            // The keyboard's tile went: the one that took its place is next, and not passed over.
            target = from;
        }
        if (target != NO_VIEW_ROW) {
            move_cursor(target, extend && mProps.multiSelect);
            return;
        }
        if (enter && !none && !mCursorLost) {
            mEvents.activate = from;
        }
    }

    void grid_view::move_cursor(usize target, bool extend) {
        mCursor = target;
        mCursorMoved = true;
        mEvents.select = tree_select{target, extend ? select_mode::RANGE : select_mode::REPLACE};
        detail::include_row(*mFrame, target / mColumns);
        detail::scroll_to_row(*mFrame, target / mColumns);
        mNavPending = true;
    }

    void grid_view::take_pointer(usize index, const widget_scope &item) {
        const ImGuiIO &io = ImGui::GetIO();
        if (item.pressed()) {
            mEvents.select = tree_select{index, mode_of(io, mProps.multiSelect)};
            mCursor = index;
            mCursorMoved = true;
        }
        if (item.hovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            mEvents.activate = index;
        }
        const ImVec2 rightDown = io.MouseClickedPos[ImGuiMouseButton_Right];
        if (item.hovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
            item.bounds().contains(math::vec2(rightDown.x, rightDown.y))) {
            mEvents.context = index;
            mEvents.contextAt = math::vec2(io.MousePos.x, io.MousePos.y);
            // The keyboard goes to the tile too, as a left click takes it there: what the caller selects for the
            // menu and what Enter opens after it are one tile.
            mCursor = index;
            mCursorMoved = true;
            ImGui::FocusWindow(mFrame->window);
            ImGui::SetFocusID(item.id(), mFrame->window);
        }
    }

    void grid_view::take_drag(usize index, const grid_tile &tile, u64 identity) {
        if (!mProps.dragSource || tile.payload.empty()) {
            return;
        }
        // No preview tooltip of ImGui's own: the kit's tooltip shows the tile's caption at the pointer.
        if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            return;
        }
        // The payload is copied once, as the drag begins (a longer one goes to ImGui's own heap buffer then), and kept
        // alive every frame after.
        (void) ImGui::SetDragDropPayload(
          GRID_DRAG_PAYLOAD.data(),
          tile.payload.data(),
          tile.payload.size(),
          ImGuiCond_Once
        );
        detail::show_drag_label(tile.caption);
        ImGui::EndDragDropSource();
        if (!mDragging) {
            mEvents.dragStarted = index;
        }
        mDragging = true;
        mDragKey = identity;
        mDragTile = index;
    }

    void grid_view::finish() {
        if (mFinished) {
            return;
        }
        mFinished = true;
        if (mFrame == nullptr || !mFrame->visible) {
            return;
        }
        if (mFrame->clipping) {
            mFrame->clipper.End();
            mFrame->clipping = false;
        }
        // The area below the tiles to the view's bottom: a click there clears the selection and the right button asks
        // for the view's menu. At least GAP_ROW tall, so the rows are spaced evenly, a gap above each and one below
        // the last, as the columns have one at each side (the v11 images: 6 px above them, 0 below); never a blank
        // tile row, which would let tiles that fit scroll by it (the v10 images).
        const rect area = detail::area_below_rows(*mFrame, mFrame->kit->tokens().px(metric::GAP_ROW));
        widget_options options = {};
        options.kind = widget_kind::CUSTOM;
        options.focusable = false;
        {
            const widget_scope below(END_KEY, area, options);
            if (!below.disabled() && below.id() != 0) {
                const ImGuiContext &context = *ImGui::GetCurrentContext();
                const ImVec2 rightDown = context.IO.MouseClickedPos[ImGuiMouseButton_Right];
                if (below.pressed() && context.NavActivateId != below.id()) {
                    mEvents.select = tree_select{NO_VIEW_ROW, select_mode::CLEAR};
                }
                if (below.hovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
                    area.contains(math::vec2(rightDown.x, rightDown.y))) {
                    mEvents.context = NO_VIEW_ROW;
                    mEvents.contextAt = math::vec2(context.IO.MousePos.x, context.IO.MousePos.y);
                }
            }
        }
        if (mStepped) {
            // The keyboard's tile went, or others moved it out of the rows drawn: none drawn was it, its place's
            // included. Its id is kept, so it has the keyboard again when it comes back (undo, or scrolled to).
            const bool lost = mCursorStartId != 0 && !mCursorFound && !mCursorMoved && mFrame->done;
            const u32 cursorId = mCursorDrawn == mCursor ? mCursorDrawnId : 0;
            detail::write_state(*mFrame, CURSOR_STATE, mCursor == NO_VIEW_ROW ? -1 : static_cast<i64>(mCursor));
            detail::write_id_state(*mFrame, CURSOR_ID_STATE, lost ? mCursorStartId : cursorId);
            detail::write_state(*mFrame, CURSOR_LOST_STATE, lost ? 1 : 0);
            detail::write_state(*mFrame, NAV_STATE, mNavPending ? 1 : 0);
            detail::write_id_state(*mFrame, NAV_SEEN_STATE, ImGui::GetCurrentContext()->NavId);
            // The carried tile: that this view carries it, where it was drawn and its identity in two halves (the
            // state keeps 32-bit values).
            const u64 key = mDragging ? mDragKey : 0;
            const bool carried = mDragging && mDragTile != NO_VIEW_ROW;
            detail::write_state(*mFrame, DRAG_STATE, carried ? 1 : 0);
            detail::write_state(*mFrame, DRAG_TILE_STATE, carried ? static_cast<i64>(mDragTile) : -1);
            detail::write_id_state(*mFrame, DRAG_LOW_STATE, static_cast<u32>(key & 0xFFFFFFFFu));
            detail::write_id_state(*mFrame, DRAG_HIGH_STATE, static_cast<u32>(key >> 32u));
        }
    }
}
