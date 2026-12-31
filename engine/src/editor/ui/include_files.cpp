#include "editor/ui/include_files.h"

#include "editor/kit/prompt_box.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <format>
#include <set>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view INCLUDE_KEY = "include_files";

        [[nodiscard]] f32 include_px(f32 value) {
            return kit::popup_px(value, kit::require_kit().tokens());
        }

        // Mirror the cooker's importer fallback for a source that has not been imported yet.
        [[nodiscard]] std::string_view exportable_type(
          const assets::asset_database &database,
          const assets::asset_record &record
        ) {
            if (record.is_sub_asset() || record.status != assets::asset_record_status::OK) {
                return {};
            }
            const auto *importer = database.importers().find(record.importerId);
            if (importer == nullptr) {
                importer = database.importers().find_for_path(record.relativePath);
            }
            if (importer == nullptr || importer->never_packed()) {
                return {};
            }
            const auto *type = database.types().find(record.type);
            if (type == nullptr) {
                return asset_type_of_importer(importer->id());
            }
            return has_flag(type->flags, assets::asset_type_flags::EXCLUDE_FROM_PACK) ? std::string_view() :
              std::string_view(type->name);
        }

        [[nodiscard]] bool still_present(
          const assets::asset_database &database,
          const core::uuid &id,
          std::string_view path
        ) {
            const auto record = database.find(id);
            if (!record || database.asset_path_of(id) != path || database.find_by_path(path) != id ||
              exportable_type(database, *record).empty()) {
                return false;
            }
            // A deletion or a replacement by a directory can precede the next file notification.
            const auto &mount = database.mounts()[record->mountIndex];
            const auto file = database.file_path_of(id);
            if (!file || !mount.fileSystem) {
                return false;
            }
            const auto stat = mount.fileSystem->stat(*file);
            return stat.has_value() && stat.value().isRegular;
        }
    }

    void include_files::request(editor_context &context, std::string_view type, std::string_view prefix) {
        *this = {};
        const auto *project = context.project();
        const auto *database = context.asset_database();
        if (project == nullptr || database == nullptr) {
            return;
        }
        mProject = project->file_path();
        mOriginal = project->description().alwaysInclude;
        mOpening = true;

        // Never turn an existing entry into an implicit deselection. Listed files keep their order and duplicates.
        const std::set<std::string> listed(mOriginal.begin(), mOriginal.end());
        // The cooker packs a model's parts with the file, even if a script asks for just one mesh.
        prefix = prefix.substr(0, prefix.find('#'));
        const auto records = database->records();
        std::set<assets::asset_id> sources = {};
        if (!type.empty()) {
            const auto id = assets::make_asset_type_id(type);
            for (const auto &part : records) {
                if (part.is_sub_asset() && part.type == id && part.status == assets::asset_record_status::OK) {
                    sources.insert(part.parentId);
                }
            }
        }
        std::vector<item> files = {};
        for (const auto &record : records) {
            const auto kind = exportable_type(*database, record);
            if (kind.empty() || (!type.empty() && type != kind && !sources.contains(record.id))) {
                continue;
            }
            const auto path = database->asset_path_of(record.id);
            if (!path || listed.contains(*path) || database->find_by_path(*path) != record.id ||
              (!path->starts_with("assets://") && !prefix.starts_with("engine://"))) {
                continue;
            }
            files.push_back({.path = *path, .id = record.id, .icon = look_of_asset(kind).icon});
        }
        std::ranges::sort(files, {}, &item::path);
        // Only hide a common root. A partial filename in a script is a useful search, not a restriction.
        std::string root = "assets://";
        if (!prefix.empty()) {
            const auto slash = prefix.find_last_of('/');
            if (slash != std::string_view::npos && prefix.substr(0, slash + 1).find("://") != std::string_view::npos) {
                root = prefix.substr(0, slash + 1);
            }
            mSearch = prefix;
        }
        if (!std::ranges::all_of(files, [&](const item &file) { return file.path.starts_with(root); })) {
            root.clear();
        }
        if (mSearch == root) {
            mSearch.clear();
        }
        mHint = "Search assets";
        constexpr std::string_view ASSETS = "assets://";
        if (root.starts_with(ASSETS) && root.size() > ASSETS.size()) {
            mHint += " / " + root.substr(ASSETS.size(), root.size() - ASSETS.size() - 1);
        }

        // Sorted full paths put a folder's descendants in one contiguous range, even across several depths.
        std::vector<usize> parents = {};
        for (auto &file : files) {
            while (!parents.empty() && !file.path.starts_with(mItems[parents.back()].path)) {
                parents.pop_back();
            }
            usize start = parents.empty() ? root.size() : mItems[parents.back()].path.size();
            while (true) {
                const usize slash = file.path.find('/', start);
                if (slash == std::string::npos) {
                    break;
                }
                start = file.path.compare(slash, 2, "//") == 0 ? slash + 2 : slash + 1;
                mItems.push_back({
                  .path = file.path.substr(0, start), .icon = "asset.folder", .depth = parents.size()
                });
                parents.push_back(mItems.size() - 1);
            }
            file.depth = parents.size();
            file.end = mItems.size() + 1;
            file.files = 1;
            for (const usize parent : parents) {
                ++mItems[parent].files;
                mItems[parent].end = file.end;
            }
            mItems.push_back(std::move(file));
        }
        filter();
    }

    void include_files::filter() {
        mVisible.clear();
        for (usize index = mItems.size(); index-- > 0;) {
            auto &row = mItems[index];
            row.matches = mSearch.empty() || core::str::icontains_unicode(row.path, mSearch);
            if (row.id.is_null() && !row.matches) {
                for (usize child = index + 1; child < row.end; child = mItems[child].end) {
                    row.matches = row.matches || mItems[child].matches;
                }
            }
        }
        for (usize index = 0; index < mItems.size();) {
            const auto &row = mItems[index];
            if (row.matches) {
                mVisible.push_back(index);
            }
            index = row.folded || !row.matches ? row.end : index + 1;
        }
    }

    void include_files::select(usize index) {
        const auto &row = mItems[index];
        const bool include = row.chosen != row.files;
        for (usize i = index; i < row.end; ++i) {
            mItems[i].chosen = include ? mItems[i].files : 0;
        }
        mSelected = 0;
        for (usize i = mItems.size(); i-- > 0;) {
            auto &entry = mItems[i];
            if (!entry.id.is_null()) {
                mSelected += entry.chosen;
                continue;
            }
            entry.chosen = 0;
            for (usize child = i + 1; child < entry.end; child = mItems[child].end) {
                entry.chosen += mItems[child].chosen;
            }
        }
        mProblem.clear();
    }

    std::string include_files::count() const {
        const bool scenes = mSelected > 0 && std::ranges::all_of(mItems, [](const item &row) {
            return !row.chosen || row.id.is_null() || row.icon == "tile.scene";
        });
        const auto noun = scenes ? (mSelected == 1 ? "scene" : "scenes") : (mSelected == 1 ? "file" : "files");
        return std::format("{} {}", mSelected, noun);
    }

    bool include_files::save(editor_context &context) {
        const auto *database = context.asset_database();
        if (database == nullptr || context.project()->description().alwaysInclude != mOriginal) {
            mProblem = "Always Export changed. Close this window and choose the files again.";
            return false;
        }
        auto list = core::json::document::array();
        for (const auto &path : mOriginal) {
            list.push_back(path);
        }
        for (const auto &row : mItems) {
            if (!row.chosen || row.id.is_null()) {
                continue;
            }
            if (!still_present(*database, row.id, row.path)) {
                mProblem = std::format("'{}' changed or is missing. Choose the files again.", row.path);
                return false;
            }
            list.push_back(row.path);
        }
        const auto settings = core::json::object({{"assets", core::json::object({{"always_include", list}})}});
        const auto result = support::run_command(
          context, "project.set_settings", core::json::object({{"settings", settings}})
        );
        if (!result.has_value()) {
            mProblem = support::failure_text({}, result.get_error().message());
            return false;
        }
        mFeedback = count() + " added to Always Export.";
        mOriginal = context.project()->description().alwaysInclude;
        return true;
    }

    std::string_view include_files::feedback(const editor_context &context) const {
        const auto *project = context.project();
        if (mFeedback.empty() || !project || project->file_path() != mProject ||
          project->description().alwaysInclude != mOriginal) {
            return {};
        }
        return mFeedback;
    }

    void include_files::draw_tree() {
        const f32 pitch = include_px(26.0f);
        const f32 width = kit::available_width() - include_px(18.0f);
        const f32 height = pitch * static_cast<f32>(std::max<usize>(1, mVisible.size()));
        const kit::detail::prompt_box box(height, pitch * 8.0f, math::vec2(include_px(8.0f)), include_px(4.0f));
        if (!box.open()) {
            return;
        }
        const kit::layout_guard below;
        if (mVisible.empty()) {
            kit::label({
              .text = mItems.empty() ? "No files to add" : "No matching files", .colour = kit::colour_token::MUTED
            }, kit::rect::at(box.origin(), {width, pitch}));
            return;
        }
        bool changed = false;
        const auto ink = kit::colour_token::BODY_TEXT;
        const f32 side = kit::require_kit().tokens().px(kit::metric::ICON);
        const f32 gap = include_px(6.0f);
        const f32 right = box.origin().x + width;
        f32 top = box.origin().y;
        for (const usize index : mVisible) {
            auto &row = mItems[index];
            const f32 indent = include_px(20.0f) * static_cast<f32>(row.depth);
            const f32 left = box.origin().x + std::min(indent, std::max(0.0f, width - include_px(120.0f)));
            const auto area = kit::rect::at({left, top}, {right - left, pitch});
            top += pitch;
            if (!kit::detail::prompt_box::shows(area)) {
                continue;
            }
            const kit::id_scope key(row.path);
            const bool folder = row.id.is_null();
            if (folder && kit::detail::disclosure("fold", {}, kit::rect::at(area.min, {side, pitch}), !row.folded)) {
                row.folded = !row.folded;
                changed = true;
            }
            const auto check = kit::rect::at({left + side + gap, area.min.y}, {side, pitch});
            const bool tick = kit::checkbox("include", {
              .checked = row.chosen == row.files, .name = row.path, .partly = row.chosen > 0 && row.chosen < row.files
            }, check);
            const kit::rect name = {{check.max.x + gap, area.min.y}, area.max};
            kit::widget_scope hit("file", name, {.kind = kit::widget_kind::LIST_ROW});
            hit.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, ink, kit::type_role::BODY);
            const auto paint = hit.paint();
            paint.icon(row.icon, {name.min.x, name.centre().y - side * 0.5f}, side, ink);
            const auto path = std::string_view(row.path);
            const auto stem = folder && !path.ends_with("://") ? path.substr(0, path.size() - 1) : path;
            const auto label = stem.ends_with("://") ? stem : stem.substr(stem.rfind('/') + 1);
            paint.text_in(kit::type_role::BODY, {{name.min.x + side + gap, name.min.y}, name.max}, ink, label);
            (void) kit::tooltip(path);
            if (tick || hit.pressed()) {
                select(index);
            }
        }
        if (changed) {
            filter();
        }
    }

    bool include_files::draw(editor_context &context) {
        if (std::exchange(mOpening, false)) {
            kit::open_popup(INCLUDE_KEY);
        }
        if (!kit::is_popup_open(INCLUDE_KEY)) {
            return false;
        }
        kit::modal_dialog dialog(INCLUDE_KEY, {.prompt = true});
        if (!dialog.open()) {
            return false;
        }
        if (!context.project() || context.project()->file_path() != mProject) {
            dialog.close();
            return false;
        }
        dialog.title("Include Files", {}, kit::colour_token::STRONG);
        kit::detail::set_line_gap(include_px(6.0f));
        kit::label({.text = "Tick a folder to select every file in it."});
        const auto search = kit::search_field("search_files", mSearch, {
          .placeholder = mHint, .width = kit::available_width(), .takeFocus = dialog.appearing(), .live = true
        });
        if (search.changed || search.cancelled) {
            for (auto &row : mItems) {
                row.folded = false;
            }
            filter();
        }
        kit::detail::set_line_gap(include_px(6.0f));
        draw_tree();
        support::problem_line(mProblem);
        const kit::dialog_buttons buttons = {
          .confirm = "Add to Always Export", .cancel = "Cancel", .confirmEnabled = mSelected > 0
        };
        const auto &widgets = kit::require_kit();
        const auto size = kit::measure(buttons, widgets.metrics(), widgets.tokens());
        const f32 room = kit::available_width() - size.x - include_px(6.0f);
        if (room > 0.0f) {
            const kit::layout_guard guard;
            const auto at = kit::layout_cursor() + math::vec2(0.0f, include_px(4.0f));
            kit::label({.text = count() + " selected", .colour = kit::colour_token::MUTED},
              kit::rect::at(at, {room, size.y}));
        }
        const auto action = dialog.buttons(buttons);
        const bool added = action == kit::dialog_choice::CONFIRM && save(context);
        if (added || action == kit::dialog_choice::CANCEL) {
            dialog.close();
            mItems.clear();
            mVisible.clear();
        }
        return added;
    }
}
