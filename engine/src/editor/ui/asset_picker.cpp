#include "editor/ui/asset_picker.h"

#include "editor/core/commands/command_support.h"
#include "editor/ui/panels/asset_tile.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view ASSET_CHOICES = "asset_choices";

        [[nodiscard]] std::string_view picker_type(
          const assets::asset_database &database,
          const assets::asset_record &record
        ) {
            const auto *type = database.types().find(record.type);
            return type != nullptr ? std::string_view(type->name) : asset_type_of_importer(record.importerId);
        }
    }

    void asset_picker::begin(editor_context &context) {
        if (mContext != nullptr) {
            return;
        }
        mContext = &context;
        if (mDatabase != context.asset_database()) {
            mDatabase = context.asset_database();
            mPopup = 0;
            mPictures.clear(context);
            mRows.clear();
            mChoices.clear();
        }
        mUsed = false;
        mListed = false;
    }

    assets::asset_id asset_picker::end() {
        if (mContext == nullptr) {
            return {};
        }
        if (mUsed) {
            mPictures.end(*mContext);
        } else if (mPictures.uploaded() != 0) {
            mPictures.clear(*mContext);
        }
        if (!mListed && mPopup != 0) {
            mPopup = 0;
            mSearch = {};
            mRows.clear();
            mChoices.clear();
        }
        mContext = nullptr;
        return std::exchange(mReveal, assets::asset_id{});
    }

    bool asset_picker::fits(const assets::asset_record &record, const target &field) const {
        return record.status == assets::asset_record_status::OK &&
          (field.type.empty() || picker_type(*mDatabase, record) == field.type);
    }

    // The kit calls this only for visible squares. One read queue serves all fields and the grid.
    u64 asset_picker::picture(const assets::asset_id &id) {
        if (mDatabase == nullptr || id.is_null()) {
            return 0;
        }
        const auto record = mDatabase->find(id);
        if (!record || record->payloadHash == 0 ||
          (!fits(*record, {.type = TEXTURE}) && !fits(*record, {.type = ENVIRONMENT}))) {
            return 0;
        }
        if (!mUsed) {
            const f32 side = kit::require_kit().tokens().px(kit::metric::THUMBNAIL) * kit::framebuffer_scale().x;
            mPictures.begin(*mContext, static_cast<u32>(std::clamp(std::ceil(side), 1.0f, 4096.0f)));
            mUsed = true;
        }
        return mPictures.show(*mContext, id, record->payloadHash);
    }

    void asset_picker::collect(
      const target &field, const assets::asset_id &held, bool pictures, std::string_view excluded
    ) {
        mRows.clear();
        mChoices.clear();
        mSelected.reset();
        mSearch = {};
        mFocus = true;
        if (mDatabase == nullptr) {
            return;
        }
        for (const auto &record : mDatabase->records()) {
            if (!fits(record, field)) {
                continue;
            }
            auto path = mDatabase->asset_path_of(record.id);
            if (!path || (field.path && mDatabase->find_by_path(*path) != record.id)) {
                continue;
            }
            if (field.file && (record.is_sub_asset() || !path->starts_with("assets://"))) {
                continue;
            }
            if (!excluded.empty() && (*path == excluded || (path->starts_with(excluded) &&
                path->size() > excluded.size() && ((*path)[excluded.size()] == '/' ||
                  (*path)[excluded.size()] == '#')))) {
                continue;
            }
            const auto icon = look_of_asset(picker_type(*mDatabase, record)).icon;
            const auto caption = record.is_sub_asset() && !record.displayName.empty() ?
              std::string_view(record.displayName) : asset_tile_caption(*path, icon);
            mChoices.push_back({record.id, std::string(caption), std::move(*path), icon});
        }
        std::ranges::sort(mChoices, {}, &choice::path);
        for (usize index = 0; index < mChoices.size(); ++index) {
            const auto &item = mChoices[index];
            if (item.id == held) {
                mSelected = index;
            }
            if (!pictures) {
                mRows.push_back({.text = item.name, .detail = item.path, .icon = item.icon});
            }
        }
    }

    std::optional<usize> asset_picker::grid(const std::optional<kit::rect> &area, bool sky) {
        const kit::popup_menu menu(ASSET_CHOICES, {.anchor = area, .openerWidth = false});
        if (!menu.open()) {
            return {};
        }
        const auto &tokens = kit::require_kit().tokens();
        const f32 width = kit::popup_px(400.0f, tokens);
        const bool opening = std::exchange(mFocus, false);
        const auto edit = kit::search_field("filter", mSearch.text, {
          .placeholder = sky ? "Search Skies" : "Search Textures", .width = width,
          .takeFocus = opening, .live = true,
        });
        if (kit::key_pressed(platform::key::ESCAPE)) {
            kit::close_current_popup();
            return {};
        }
        if (opening || edit.changed) {
            mSearch.matches.clear();
            for (usize i = 0; i < mChoices.size(); ++i) {
                if (mSearch.text.empty() || core::str::icontains_unicode(mChoices[i].path, mSearch.text) ||
                    core::str::icontains_unicode(mChoices[i].name, mSearch.text)) {
                    mSearch.matches.push_back(i);
                }
            }
        }
        if (mSearch.matches.empty()) {
            const auto empty = sky ? "No Matching Skies" : "No Matching Textures";
            kit::label({empty, kit::type_role::BODY, kit::colour_token::MUTED});
            return {};
        }
        std::optional<usize> chosen = {};
        {
            kit::grid_view tiles("textures", {
              .tiles = mSearch.matches.size(),
              .size = math::vec2(width, kit::popup_px(260.0f, tokens)),
              .keyed = true,
              .toTop = (opening && !mSelected) || edit.changed,
            });
            if (opening && mSelected && !edit.changed) {
                tiles.reveal(*mSelected);
            }
            while (tiles.step()) {
                for (usize tile = tiles.first(); tile < tiles.last(); ++tile) {
                    const usize index = mSearch.matches[tile];
                    const auto &item = mChoices[index];
                    tiles.tile(tile, {
                      .caption = item.name,
                      .icon = item.icon,
                      .hint = item.path,
                      .thumbnail = picture(item.id),
                      .key = static_cast<u64>(index) + 1,
                      .selected = mSelected == index,
                    });
                }
            }
            const auto &events = tiles.events();
            if (events.activate) {
                chosen = events.activate;
            } else if (events.select && !kit::key_pressed(platform::key::LEFT, true) &&
              !kit::key_pressed(platform::key::RIGHT, true) && !kit::key_pressed(platform::key::UP, true) &&
              !kit::key_pressed(platform::key::DOWN, true) && !kit::key_pressed(platform::key::HOME, true) &&
              !kit::key_pressed(platform::key::END, true) && !kit::key_pressed(platform::key::PAGE_UP, true) &&
              !kit::key_pressed(platform::key::PAGE_DOWN, true)) {
                chosen = events.select->row;
            } else if (!tiles.has_keyboard() && edit.submitted && !mSearch.text.empty()) {
                chosen = 0;
            }
        }
        if (!chosen || *chosen >= mSearch.matches.size()) {
            return {};
        }
        kit::close_current_popup();
        return mSearch.matches[*chosen];
    }

    std::optional<std::string> asset_picker::replacement(
      std::string_view type, std::string_view excluded, const std::optional<kit::rect> &area, bool opening,
      bool files
    ) {
        const bool texture = type == TEXTURE;
        if (opening) {
            mPopup = kit::popup_id(ASSET_CHOICES);
            collect({.type = type, .file = files}, {}, texture, excluded);
            kit::open_popup(ASSET_CHOICES);
        }
        if (!kit::is_popup_open(ASSET_CHOICES) || mPopup != kit::popup_id(ASSET_CHOICES)) {
            return {};
        }
        mListed = true;
        const auto picked = texture ? grid(area, false) : kit::popup_list(ASSET_CHOICES, mRows, {
          .anchor = area, .empty = "No Matching Assets", .search = &mSearch
        });
        if (picked && *picked < mChoices.size()) {
            return mChoices[*picked].id.to_string();
        }
        return {};
    }

    asset_picker::change asset_picker::draw(
      std::string_view key,
      std::string &value,
      kit::asset_slot_props props,
      const std::optional<kit::rect> &area,
      const target &field
    ) {
        auto id = core::uuid::parse(value);
        if (!id && !value.empty() && mDatabase != nullptr) {
            id = mDatabase->find_by_path(editor::support::normalise_asset_path(value));
        }
        const auto dragged = field.path && !field.type.empty() ? kit::dragged_tile() : std::nullopt;
        std::optional<std::string> dropped = {};
        if (dragged && mDatabase) {
            const auto file = core::uuid::parse(*dragged);
            const auto record = file ? mDatabase->find(*file) : std::nullopt;
            if (record && fits(*record, field)) {
                dropped = mDatabase->asset_path_of(*file);
            }
            props.takesDrop = dropped.has_value();
        }
        const auto held = id.value_or(assets::asset_id{});
        const bool pictures = field.type == TEXTURE || field.sky;
        if (field.path && !field.type.empty() && !value.empty()) {
            const auto record = id && mDatabase ? mDatabase->find(*id) : std::nullopt;
            props.missing = !record || !fits(*record, field);
        }
        kit::asset_slot_actions actions = {
          .preview = pictures,
          .revealName = pictures && !props.missing && !props.display.empty() && !held.is_null(),
          .assigned = !field.separateClear && (props.missing || (id ? !id->is_null() : !value.empty()) ||
            (props.marks & kit::field_mark_flags::MIXED) != kit::field_mark_flags::NONE),
        };
        if (pictures && !held.is_null()) {
            actions.picture = [this, &held] { return picture(held); };
        }
        props.actions = &actions;
        if (kit::asset_slot(key, value, props, area).committed) {
            if (dropped && value == *dragged) {
                if (id && id == core::uuid::parse(*dragged)) {
                    return change::NONE;
                }
                value = *dropped;
            }
            return actions.cleared ? change::CLEARED : change::INPUT;
        }
        if (actions.reveal) {
            mReveal = held;
            return change::NONE;
        }
        if ((!actions.pick && !kit::any_popup_open()) || kit::is_disabled() ||
          (props.marks & kit::field_mark_flags::READ_ONLY) != kit::field_mark_flags::NONE) {
            return change::NONE;
        }
        // Keep the field id stable for typing. Only the popup belongs to this exact edit target.
        const auto moment = mContext->moment();
        const kit::id_scope type(core::hash::fnv1a64(field.type));
        const auto selected = mContext->selection().primary();
        const kit::id_scope slot(key);
        const kit::id_scope scene(moment.generation);
        const kit::id_scope play(moment.playStateChanges);
        const kit::id_scope revision(mContext->revision());
        const kit::id_scope owner(selected.high());
        const kit::id_scope entity(selected.low());
        const kit::id_scope version(field.revision);
        const kit::id_scope current(core::hash::fnv1a64(value));
        if (actions.pick) {
            mPopup = kit::popup_id(ASSET_CHOICES);
            collect(field, held, pictures);
            kit::open_popup(ASSET_CHOICES);
        }
        if (!kit::is_popup_open(ASSET_CHOICES)) {
            return change::NONE;
        }
        if (mPopup != kit::popup_id(ASSET_CHOICES)) {
            kit::close_popup(ASSET_CHOICES);
            return change::NONE;
        }
        mListed = true;
        const auto chosen = pictures ? grid(area, field.sky) : kit::popup_list(ASSET_CHOICES, mRows, {
          .anchor = area, .empty = "No Matching Assets", .selected = mSelected, .search = &mSearch,
        });
        if (!chosen || *chosen >= mChoices.size() || mDatabase == nullptr) {
            return change::NONE;
        }
        // Resolve by id again. A renamed file is still the same asset, a replacement at the same path is not.
        const auto &item = mChoices[*chosen];
        const auto record = mDatabase->find(item.id);
        if (!record || !fits(*record, field) || held == item.id) {
            return change::NONE;
        }
        if (field.path) {
            const auto path = mDatabase->asset_path_of(item.id);
            if (!path || mDatabase->find_by_path(*path) != item.id) {
                return change::NONE;
            }
            value = *path;
        } else {
            value = item.id.to_string();
        }
        return change::PICKED;
    }

}
