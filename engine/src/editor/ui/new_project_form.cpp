#include "editor/ui/new_project_form.h"

#include "editor/core/commands/starting_objects.h"
#include "editor/kit/action_list.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"

#include "conjure/engine/engine_context.h"
#include "conjure/platform/window.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        using project_flow::project_template;

        // The form's sizes at 100 %, as its approved mockup has them.
        constexpr f32 LABEL_WIDTH = 90.0f;
        constexpr f32 LABEL_GAP = 14.0f;
        constexpr f32 NEW_PROJECT_FORM_COLUMN_GAP = 14.0f;
        constexpr f32 NEW_PROJECT_FORM_ROW_GAP = 5.0f;
        constexpr f32 TEMPLATE_GAP = 19.0f;         // from the last field to the words above the lists
        constexpr f32 CAPTION_LINE = 15.0f;
        constexpr f32 CAPTION_GAP = 5.0f;
        constexpr f32 LIST_HEIGHT = 214.0f;
        constexpr f32 LIST_PADDING = 4.0f;          // its edge included
        constexpr f32 LIST_ROW_GAP = 1.0f;
        constexpr f32 ICON_SIDE = 32.0f;
        constexpr f32 NEW_PROJECT_FORM_ICON_GAP = 8.0f;
        constexpr f32 TEMPLATE_PAD_X = 6.0f;
        constexpr f32 TEMPLATE_PAD_Y = 5.0f;
        constexpr f32 NAME_LINE = 15.0f;
        constexpr f32 NOTE_LINE = 14.0f;

        /// <summary>
        /// A template as its row shows it. 'needs' says why this build cannot make it, "" when it can.
        /// </summary>
        struct template_row {
            project_template option = project_template::EMPTY;
            std::string_view key = {};
            std::string_view name = {};
            std::string_view note = {};
            std::string_view needs = {};
        };

        constexpr std::array TEMPLATES = {
            template_row{
              project_template::SIMPLE,
              new_project_form::SIMPLE_KEY,
              "Simple",
              "Ground, sky, and a camera",
              editor::support::NEEDS_SHAPES
            },
            template_row{
              project_template::EMPTY,
              new_project_form::EMPTY_KEY,
              "Empty",
              "A scene with nothing in it",
              {}
            },
            template_row{project_template::GAME_2D, "template_2d", "2D Game", "A flat camera and a sprite", {}},
            template_row{
              project_template::FIRST_PERSON,
              "template_first_person",
              "First Person",
              "A player who walks and looks",
              {}
            },
        };

        [[nodiscard]] const template_row &row_of(project_template option) noexcept {
            const auto found = std::find_if(TEMPLATES.begin(), TEMPLATES.end(), [option](const template_row &row) {
                return row.option == option;
            });
            return found != TEMPLATES.end() ? *found : TEMPLATES.back();
        }

        [[nodiscard]] bool separates(char c) noexcept {
            return c == '/' || c == '\\';
        }

        /// <summary>
        /// A rectangle 'height' tall across 'area', 'top' below its own top.
        /// </summary>
        [[nodiscard]] kit::rect band(const kit::rect &area, f32 top, f32 height) noexcept {
            return {
              math::vec2(area.min.x, area.min.y + top), math::vec2(area.max.x, area.min.y + top + height)
            };
        }

        void caption_label(std::string_view title, const kit::rect &area) {
            kit::label({.text = title, .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED}, area);
        }

        /// <summary>
        /// The label of a field at the left of its row; what is left of the row is the field's.
        /// </summary>
        [[nodiscard]] kit::rect labelled(std::string_view text, const kit::rect &row, const kit::token_set &tokens) {
            const f32 labelRight = std::min(row.max.x, row.min.x + std::round(LABEL_WIDTH * tokens.scale));
            caption_label(text, kit::rect{row.min, math::vec2(labelRight, row.max.y)});
            const f32 fieldLeft = std::min(row.max.x, labelRight + std::round(LABEL_GAP * tokens.scale));
            return {math::vec2(fieldLeft, row.min.y), row.max};
        }

        void draw_well(std::string_view key, const kit::rect &area) {
            const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
            kit::widget_scope well(key, area, options);
            const auto edge = well.disabled() ? kit::colour_token::DISABLED_LINE : kit::colour_token::CONTROL_LINE;
            well.describe(kit::colour_token::SUNKEN, edge, kit::colour_token::CLEAR, kit::type_role::BODY);
            const kit::painter paint = well.paint();
            const f32 radius = well.tokens().px(kit::metric::RADIUS_CONTROL);
            paint.fill(area, kit::colour_token::SUNKEN, radius);
            paint.stroke(area, edge, radius);
        }

        [[nodiscard]] bool expand_pack(const kit::rect &box, bool open) {
            kit::widget_scope arrow("expand", box, {.kind = kit::widget_kind::ICON_BUTTON});
            kit::detail::pointer_cursor(arrow);
            const auto paint = arrow.paint();
            const auto ink = arrow.disabled() ? kit::colour_token::DISABLED_TEXT : kit::colour_token::MUTED;
            const auto fill = kit::detail::GHOST_FILLS.pick(arrow.look());
            arrow.describe(fill, kit::colour_token::CLEAR, ink, kit::type_role::BODY);
            if (arrow.visible()) {
                const f32 side = arrow.tokens().px(kit::metric::ICON_TINY);
                const f32 radius = arrow.tokens().px(kit::metric::RADIUS_FIELD);
                const auto turn = open ? kit::icon_turn::NONE : kit::icon_turn::QUARTER;
                paint.fill(box, fill, radius);
                paint.icon("chevron.down", box.centre() - math::vec2(side * 0.5f), side, ink, turn);
                kit::detail::focus_ring(paint, arrow.look(), box, radius);
            }
            return arrow.pressed();
        }
    }

    starter_pack::starter_pack(
      std::span<const starter::item> group,
      const starter::choices &picked,
      const starter::sources &needs
    ) : items(group) {
        for (const auto &item : items) {
            if (!item.problem.empty()) {
                continue;
            }
            if (needs.contains(item.id)) {
                ++checked;
            } else if (picked.contains(item.id)) {
                ++checked;
                canRemove = true;
            } else {
                canAdd = true;
            }
        }
    }

    void starter_pack::toggle(starter::choices &picked, const starter::sources &needs) const {
        for (const auto &item : items) {
            if (item.problem.empty() && !needs.contains(item.id)) {
                if (canAdd) {
                    picked.insert(item.id);
                } else {
                    picked.erase(item.id);
                }
            }
        }
    }

    void new_project_form::reset(const editor_context &context) {
        mPicked.clear();
        mOpen = {"Scripts"};
        mResetScroll = true;
        mRevealTemplate = true;
        mRevealGroup.clear();
        mNotice.clear();
        mExample.clear();
        mName = FIRST_NAME;
        mLocation = support::native_path_text(project_flow::default_location(context));
        mSuffix = own_folder();
        mTemplate = row_of(project_template::SIMPLE).needs.empty() ? project_template::SIMPLE : project_template::EMPTY;
        reload(context);
    }

    void new_project_form::refresh(editor_context &context) {
        const auto *window = context.engine_context().window;
        const bool focused = window == nullptr || window->is_focused();
        if (focused && !mFocused) {
            context.examples().refresh();
        }
        mFocused = focused;
        if (context.examples().revision() != mRevision) {
            reload(context);
        }
    }

    void new_project_form::reload(const editor_context &context) {
        auto loaded = starter::read(context);
        const auto &service = context.examples();
        mRevision = service.revision();
        if (loaded.has_value()) {
            set_catalogue(std::move(loaded).value(), service.entries());
        } else {
            set_catalogue({}, {});
            mProblem = loaded.get_error().message();
        }
    }

    void new_project_form::set_catalogue(starter::catalogue catalogue, std::span<const example_pack> examples) {
        mProblem.clear();
        mCatalogue = std::move(catalogue);
        const auto removed = std::erase_if(mPicked, [this](const std::string &id) {
            return mCatalogue.find(id) == nullptr;
        });
        mExamples.clear();
        for (const auto &pack : examples) {
            const auto *game = mCatalogue.find(pack.id);
            if (pack.state == example_state::INSTALLED && game != nullptr && game->pack.empty()) {
                mExamples.push_back({pack.id, "template_" + pack.id, pack.name, pack.summary, game->problem});
            }
        }
        if (!mExample.empty() && std::ranges::none_of(mExamples, [this](const example_row &row) {
            return row.id == mExample;
        })) {
            mExample.clear();
            mTemplate = editor::support::NEEDS_SHAPES.empty() ? project_template::SIMPLE : project_template::EMPTY;
            mNotice = mTemplate == project_template::SIMPLE ? "Example removed. Switched to Simple." :
              "Example removed. Switched to Empty.";
            mRevealTemplate = true;
            mResetScroll = true;
            mRevealGroup.clear();
        } else if (removed != 0) {
            mNotice = "Example removed. Its starter items are no longer selected.";
        }
        rebuild_rows();
    }

    void new_project_form::select_example(std::string_view id) {
        for (const auto &example : mExamples) {
            if (example.id == id && example.problem.empty()) {
                mNotice.clear();
                mExample = id;
                mRevealTemplate = true;
                mRevealGroup = example.name;
                mOpen.insert(example.name);
                for (const auto &item : mCatalogue.entries) {
                    if (item.pack == example.name) {
                        std::string path = example.name;
                        for (const auto &group : item.subgroups) {
                            path += "/" + group;
                            mOpen.insert(path);
                        }
                    }
                }
                rebuild_rows();
                return;
            }
        }
    }

    // Compute dependencies, ranges, counts, and tooltip strings only on a change, never on an idle frame.
    starter::sources new_project_form::required() const {
        auto needs = mCatalogue.required_by(template_id(), mPicked);
        if (!mExample.empty() && !mPicked.empty()) {
            for (const auto &[id, owner] : mCatalogue.required_by(mExample, {})) {
                needs[id] = owner;
            }
        }
        return needs;
    }

    void new_project_form::rebuild_rows() {
        mNeeds = required();
        mRows.clear();
        const auto &items = mCatalogue.entries;
        usize first = 0;
        while (first < items.size()) {
            if (items[first].pack.empty()) {
                ++first;
                continue;
            }
            usize end = first + 1;
            while (end < items.size() && !items[end].pack.empty()) {
                ++end;
            }
            add_rows(first, end, 0, {});
            first = end;
        }
    }

    void new_project_form::add_rows(usize first, usize end, usize depth, std::string_view parent) {
        const auto items = std::span<const starter::item>(mCatalogue.entries);
        const auto group_at = [depth](const starter::item &item) -> std::string_view {
            if (depth == 0) {
                return item.pack;
            }
            return depth <= item.subgroups.size() ? std::string_view(item.subgroups[depth - 1]) : std::string_view();
        };
        while (first < end) {
            const auto &item = items[first];
            const std::string_view group = group_at(item);
            content_row row = {.first = first, .depth = depth};
            if (group.empty()) {
                const auto owner = mNeeds.find(item.id);
                const bool locked = owner != mNeeds.end();
                row.title = item.name;
                row.enabled = !locked && item.problem.empty();
                row.checked = locked || mPicked.contains(item.id);
                row.reason = locked ? "Needed by " + owner->second : item.problem;
                mRows.push_back(std::move(row));
                ++first;
                continue;
            }
            usize last = first + 1;
            while (last < end && group_at(items[last]) == group) {
                ++last;
            }
            row.length = last - first;
            row.title = group;
            if (!parent.empty()) {
                row.group = parent;
                row.group += '/';
            }
            row.group += group;
            const starter_pack pack(items.subspan(first, row.length), mPicked, mNeeds);
            row.enabled = pack.canAdd || pack.canRemove;
            row.checked = pack.checked == row.length;
            row.partly = pack.checked > 0 && !row.checked;
            if (depth == 0 || row.length > 1) {
                row.count = row.partly ? std::format("{} of {}", pack.checked, row.length) :
                  std::format("{}{}", row.checked ? "all " : "", row.length);
            }
            if (row.checked && !row.enabled) {
                // Every child is required. Name the template for its own tree, even if a child
                // was already picked and also depends on another child.
                const auto *game = mExample.empty() ? nullptr : mCatalogue.find(mExample);
                const auto &owner = game && game->name == item.pack ? game->name : mNeeds.find(item.id)->second;
                row.reason = "Needed by " + owner;
            }
            mRows.push_back(row);
            if (mOpen.contains(row.group)) {
                add_rows(first, last, depth + 1, row.group);
            }
            first = last;
        }
    }

    bool new_project_form::draw(const math::vec2 &position, f32 width, bool takeFocus) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const auto px = [&tokens](f32 size) {
            return std::round(size * tokens.scale);
        };
        const f32 field = kit::height_of(kit::field_height::REGULAR, tokens);
        const f32 caption = px(CAPTION_LINE);
        const f32 locationTop = field + px(NEW_PROJECT_FORM_ROW_GAP);
        const f32 captionTop = locationTop + field + px(TEMPLATE_GAP);
        const f32 listTop = captionTop + caption + px(CAPTION_GAP);
        const math::vec2 size(std::max(1.0f, width), listTop + px(LIST_HEIGHT) +
          (mNotice.empty() ? 0.0f : px(20.0f)));
        const kit::rect area = kit::rect::at(position, size);
        {
            // One item to whoever shows the form; its parts are placed inside it.
            const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
            const kit::widget_scope place("new_project_form", area, options);
        }
        const kit::layout_guard guard;

        const kit::text_field_props nameProps = {
          .placeholder = FIRST_NAME,
          .height = kit::field_height::REGULAR,
          .takeFocus = takeFocus,
          .live = true,
        };
        const kit::rect nameArea = labelled("Project name", band(area, 0.0f, field), tokens);
        const auto nameEdit = kit::text_field(NAME_KEY, mName, nameProps, nameArea);
        if (nameEdit.changed || nameEdit.cancelled) {
            mSuffix = own_folder();
        }
        const kit::path_field_props locationProps = {
          .kind = kit::path_kind::PICK_FOLDER,
          .placeholder = "Folder to create it in",
          .height = kit::field_height::REGULAR,
          .suffix = mSuffix,
        };
        const kit::rect locationArea = labelled("Location", band(area, locationTop, field), tokens);
        const kit::edit_result edit = kit::path_field(LOCATION_KEY, mLocation, locationProps, locationArea);
        if (edit.committed) {
            mLocation = support::native_path_text(support::path_from_utf8(support::trim_path_text(mLocation)));
            mSuffix = own_folder();
        }

        const auto gap = std::min(width, px(NEW_PROJECT_FORM_COLUMN_GAP));
        const auto half = std::max(0.0f, std::floor((width - gap) * 0.5f));
        auto left = area;
        auto right = area;
        left.max.x = left.min.x + half;
        right.min.x = left.max.x + gap;
        caption_label("Template", band(left, captionTop, caption));
        caption_label("Starter Content", band(right, captionTop, caption));
        const auto list = band(left, listTop, px(LIST_HEIGHT));
        draw_well("templates", list);
        const f32 padding = px(LIST_PADDING);
        draw_templates(list.inset(padding));
        const auto packs = band(right, listTop, px(LIST_HEIGHT));
        draw_well("starter", packs);
        draw_packs(packs.inset(padding));
        if (!mNotice.empty()) {
            const auto notice = band(area, listTop + px(LIST_HEIGHT), px(20.0f));
            kit::label({.text = mNotice, .colour = kit::colour_token::MUTED}, notice);
        }
        return edit.submitted;
    }

    void new_project_form::draw_templates(const kit::rect &area) {
        const auto &tokens = kit::require_kit().tokens();
        const auto px = [&tokens](f32 size) {
            return std::round(size * tokens.scale);
        };
        const f32 height = px(ICON_SIDE) + 2.0f * px(TEMPLATE_PAD_Y);
        const f32 step = height + px(LIST_ROW_GAP);
        const f32 total = static_cast<f32>(TEMPLATES.size() + mExamples.size()) * step - px(LIST_ROW_GAP);
        std::optional<kit::detail::action_list> list = {};
        kit::rect rows = area;
        f32 top = 0.0f;
        if (total > area.height()) {
            auto cursor = kit::save_layout_state();
            cursor.cursor = area.min;
            kit::restore_layout_state(cursor);
            f32 scroll = -1.0f;
            if (mRevealTemplate) {
                scroll = 0.0f;
                for (usize i = 0; i < mExamples.size(); ++i) {
                    if (mExample == mExamples[i].id) {
                        const f32 bottom = step * static_cast<f32>(TEMPLATES.size() + i) + height;
                        scroll = std::max(0.0f, bottom - area.height());
                    }
                }
            }
            list.emplace("choices", area.size(), total, scroll);
            list->follow = false;
            rows = list->bounds;
            rows.max.x -= px(10.0f);
            top -= list->scroll;
        }
        if (rows.empty()) {
            return;
        }
        mRevealTemplate = false;
        for (const auto &row : TEMPLATES) {
            std::string_view reason = row.needs;
            if (row.option == project_template::GAME_2D || row.option == project_template::FIRST_PERSON) {
                const auto *game = mCatalogue.find(project_flow::template_id(row.option));
                reason = game == nullptr ? "Template not installed." : std::string_view(game->problem);
            }
            const bool chosen = mExample.empty() && mTemplate == row.option;
            if (draw_template(row.key, row.name, row.note, reason, chosen, band(rows, top, height))) {
                mNotice.clear();
                mExample.clear();
                mTemplate = row.option;
                rebuild_rows();
            }
            top += step;
        }
        for (const auto &row : mExamples) {
            const bool chosen = mExample == row.id;
            if (draw_template(row.key, row.name, row.summary, row.problem, chosen, band(rows, top, height))) {
                select_example(row.id);
            }
            top += step;
        }
    }

    void new_project_form::draw_packs(const kit::rect &area) {
        if (area.empty()) {
            return;
        }
        if (!mProblem.empty()) {
            kit::label({.text = "Starter content unavailable", .colour = kit::colour_token::MUTED}, area);
            (void) kit::tooltip(mProblem);
            return;
        }
        const auto &tokens = kit::require_kit().tokens();
        const f32 header = kit::view_px(25.0f, tokens);
        const f32 line = kit::view_px(22.0f, tokens);
        f32 height = 0.0f;
        f32 restore = mResetScroll ? 0.0f : -1.0f;
        for (const auto &row : mRows) {
            if (!mRevealGroup.empty() && row.group == mRevealGroup) {
                restore = height;
            }
            height += row.group.empty() ? line : header;
        }
        auto cursor = kit::save_layout_state();
        cursor.cursor = area.min;
        kit::restore_layout_state(cursor);
        kit::detail::action_list view("items", area.size(), height, restore);
        view.follow = false;
        if (view.bounds.empty()) {
            return;
        }
        mResetScroll = false;
        mRevealGroup.clear();
        const auto items = std::span<const starter::item>(mCatalogue.entries);
        bool changed = false;
        f32 y = -view.scroll;
        for (const auto &row : mRows) {
            const bool leaf = row.group.empty();
            auto box = band(view.bounds, y, leaf ? line : header);
            y += box.height();
            if (box.max.y <= view.bounds.min.y || box.min.y >= view.bounds.max.y) {
                continue;
            }
            const auto &item = items[row.first];
            const kit::id_scope id(leaf ? item.pack : row.group);
            const f32 level = static_cast<f32>(leaf ? row.depth - 1 : row.depth);
            box.min.x = std::min(box.max.x, box.min.x + kit::view_px(16.0f * level, tokens));
            if (leaf) {
                box.min.x = std::min(box.max.x, box.min.x + kit::view_px(28.0f, tokens));
                if (row.depth > 1) {
                    box.max.x = std::max(box.min.x, box.max.x - kit::view_px(12.0f, tokens));
                }
            } else {
                const f32 left = std::min(box.max.x, box.min.x + kit::view_px(22.0f, tokens));
                const bool open = mOpen.contains(row.group);
                if (expand_pack({box.min, {left, box.max.y}}, open)) {
                    if (open) {
                        mOpen.erase(row.group);
                    } else {
                        mOpen.insert(row.group);
                    }
                    changed = true;
                }
                box.min.x = left;
                const f32 right = std::max(left, box.max.x - kit::view_px(12.0f, tokens));
                if (!row.count.empty()) {
                    box.max.x = std::max(left, box.max.x - kit::view_px(58.0f, tokens));
                    kit::label(
                      {.text = row.count, .role = kit::type_role::CAPTION, .colour = kit::colour_token::MUTED,
                       .align = kit::text_align::RIGHT},
                      kit::rect{{box.max.x, box.min.y}, {right, box.max.y}}
                    );
                } else {
                    box.max.x = right;
                }
            }
            const kit::disabled_scope off(!row.enabled);
            kit::checkbox_props props = {.label = row.title, .checked = row.checked};
            if (!leaf) {
                props.labelColour = kit::colour_token::STRONG;
                props.partly = row.partly;
            }
            if (kit::checkbox(leaf ? std::string_view(item.id) : "pack", props, box)) {
                const starter_pack pack(items.subspan(row.first, row.length), mPicked, mNeeds);
                pack.toggle(mPicked, mNeeds);
                // An item that only another one of the group needed can go too, now that one is gone.
                for (usize before = mPicked.size() + 1; !pack.canAdd && mPicked.size() < before;) {
                    before = mPicked.size();
                    const auto needs = required();
                    for (const auto &member : pack.items) {
                        if (!needs.contains(member.id)) {
                            mPicked.erase(member.id);
                        }
                    }
                }
                changed = true;
            }
            if (!row.reason.empty()) {
                (void) kit::tooltip(row.reason);
            }
        }
        if (changed) {
            rebuild_rows();
        }
    }

    std::string new_project_form::own_folder() const {
        const std::string_view leaf = core::str::trim(mName);
        const std::string_view parent = core::str::trim(mLocation);
        if (leaf.empty() || parent.empty()) {
            return {};
        }
        std::string folder = {};
        if (!separates(parent.back())) {
            folder += static_cast<char>(std::filesystem::path::preferred_separator);
        }
        folder += leaf;
        return folder;
    }

    bool new_project_form::draw_template(
      std::string_view key,
      std::string_view title,
      std::string_view note,
      std::string_view reason,
      bool chosen,
      const kit::rect &area
    ) {
        const kit::disabled_scope unavailable(!reason.empty());
        kit::widget_scope item(key, area, {.kind = kit::widget_kind::LIST_ROW});
        kit::detail::pointer_cursor(item);
        chosen = chosen || item.pressed();
        const bool off = item.disabled();
        constexpr kit::detail::state_fills CHOSEN_FILLS = {
            kit::colour_token::ACCENT_SOFT, kit::colour_token::SELECTED_HOVERED, kit::colour_token::SELECTED_HELD,
        };
        const kit::colour_token fill = off ? kit::detail::disabled_fill(chosen) :
          (chosen ? CHOSEN_FILLS : kit::detail::GHOST_FILLS).pick(item.look());
        kit::colour_token nameInk = chosen ? kit::colour_token::ACCENT_TEXT : kit::colour_token::STRONG;
        kit::colour_token noteInk = chosen ? kit::colour_token::ACCENT_TEXT : kit::colour_token::MUTED;
        if (off) {
            nameInk = kit::colour_token::DISABLED_TEXT;
            noteInk = kit::colour_token::DISABLED_TEXT;
        }
        item.describe(fill, kit::colour_token::CLEAR, nameInk, kit::type_role::CONTROL);
        if (item.visible()) {
            const kit::painter paint = item.paint();
            const kit::token_set &tokens = item.tokens();
            const auto px = [&tokens](f32 size) {
                return std::round(size * tokens.scale);
            };
            const f32 radius = tokens.px(kit::metric::RADIUS_FIELD);
            paint.fill(area, fill, radius);
            const f32 side = px(ICON_SIDE);
            const math::vec2 corner = area.min + math::vec2(px(TEMPLATE_PAD_X), px(TEMPLATE_PAD_Y));
            const kit::rect icon = kit::rect::at(corner, math::vec2(side, side));
            draw_project_icon(paint, icon, 0, off);
            const f32 lines = px(NAME_LINE) + px(NOTE_LINE);
            const f32 left = icon.max.x + px(NEW_PROJECT_FORM_ICON_GAP);
            const f32 top = kit::centre_in(icon.min.y, side, lines);
            const f32 right = std::max(left, area.max.x - px(TEMPLATE_PAD_X));
            const f32 middle = top + px(NAME_LINE);
            paint.text_in(
              kit::type_role::CONTROL,
              {math::vec2(left, top), math::vec2(right, middle)},
              nameInk,
              title
            );
            paint.text_in(
              kit::type_role::CAPTION,
              {math::vec2(left, middle), math::vec2(right, top + lines)},
              noteInk,
              reason.empty() ? note : reason
            );
            kit::detail::focus_ring(paint, item.look(), area, radius);
            (void) kit::tooltip(reason);
        }
        return item.pressed();
    }
}
