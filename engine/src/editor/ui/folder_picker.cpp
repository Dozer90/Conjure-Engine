#include "editor/ui/folder_picker.h"

#include "editor/core/asset_move_files.h"
#include "editor/core/commands/script_files.h"
#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"
#include "conjure/platform/key.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <vector>

namespace conjure::editor::ui::support {

    namespace {

        constexpr std::string_view PICKER_KEY = "location_folders";
        constexpr std::string_view UNAVAILABLE = "This folder is no longer available. Choose another location.";

        [[nodiscard]] std::string under(std::string_view parent, std::string_view leaf) {
            return parent.empty() ? std::string(leaf) : std::format("{}/{}", parent, leaf);
        }

        [[nodiscard]] std::string breadcrumb(std::string_view path) {
            return path.empty() ? "assets" : "assets / " + core::str::replace_all(path, "/", " / ");
        }

        [[nodiscard]] std::string friendly_class(std::string_view leaf) {
            std::string words = display::sentence_words(leaf);
            for (usize i = 1; i < words.size(); ++i) {
                if (words[i - 1] == ' ') {
                    words[i] = core::str::to_upper(words[i]);
                }
            }
            return words;
        }

        // Keep every descendant immediately after its parent, even for siblings such as Game and Game2.
        struct path_order {
            char separator = '/';

            [[nodiscard]] bool operator()(std::string_view left, std::string_view right) const {
                return std::lexicographical_compare(
                  left.begin(), left.end(), right.begin(), right.end(), [this](char a, char b) {
                      return b != separator && (a == separator || a < b);
                  }
                );
            }
        };

        struct branch {
            std::string_view path = {};
            std::string label = {};
            usize original = kit::NO_VIEW_ROW;
            usize parent = kit::NO_VIEW_ROW;
            usize row = kit::NO_VIEW_ROW;
            u16 depth = 0;
            bool children = false;
            bool expanded = false;
            bool match = false;
        };

        // Add ancestors even if only a child matched. The paths point into this frame's input list.
        class prompt_rows final {
            private:
                char mSeparator = '/';
                std::map<std::string_view, branch, path_order> mPaths;
                std::vector<const branch *> mRows = {};

            public:
                explicit prompt_rows(char separator) : mSeparator(separator), mPaths(path_order{separator}) {}

                void add(std::string_view path, usize original, std::string_view query) {
                    const bool folders = mSeparator == '/';
                    const usize split = path.rfind(mSeparator);
                    const auto leaf = split == std::string_view::npos ? path : path.substr(split + 1);
                    const std::string label = folders ? (path.empty() ? "assets" : std::string(leaf)) :
                      friendly_class(leaf);
                    if (!query.empty() && !core::str::icontains_unicode(path, query) &&
                        !core::str::icontains_unicode(label, query)) {
                        return;
                    }
                    branch &item = mPaths[path];
                    item.path = path;
                    item.label = label;
                    item.original = original;
                    item.match = true;
                    while (!path.empty()) {
                        const usize at = path.rfind(mSeparator);
                        if (at == std::string_view::npos && !folders) {
                            break;
                        }
                        path = path.substr(0, at == std::string_view::npos ? 0 : at);
                        branch &parent = mPaths[path];
                        parent.children = true;
                        if (!parent.label.empty()) {
                            break;
                        }
                        parent.path = path;
                        const auto before = path.rfind(mSeparator);
                        const auto start = before == std::string_view::npos ? 0 : before + 1;
                        parent.label = path.empty() ? "assets" : path.substr(start);
                    }
                }

                [[nodiscard]] const branch *draw(
                  prompt_tree &tree,
                  std::string_view selected,
                  f32 width,
                  bool reveal,
                  const kit::edit_result &search,
                  bool *picked = nullptr
                ) {
                    const bool folders = mSeparator == '/';
                    const branch *current = nullptr;
                    const branch *first = nullptr;
                    for (auto &[path, item] : mPaths) {
                        const usize pos = path.rfind(mSeparator);
                        if (!path.empty() && (folders || pos != std::string_view::npos)) {
                            const auto parentPath = path.substr(0, pos == std::string_view::npos ? 0 : pos);
                            const auto &parent = mPaths.find(parentPath)->second;
                            if (parent.row == kit::NO_VIEW_ROW || !parent.expanded) {
                                continue;
                            }
                            item.parent = parent.row;
                            item.depth = static_cast<u16>(parent.depth + 1);
                        }
                        item.expanded = item.children && (!tree.query.empty() || !tree.collapsed.contains(path));
                        item.row = mRows.size();
                        mRows.push_back(&item);
                        if (item.match && first == nullptr) {
                            first = &item;
                        }
                        if (item.match && path == selected) {
                            current = &item;
                        }
                    }
                    if (!tree.query.empty() && (current == nullptr || search.changed)) {
                        current = first;
                    }
                    if (mRows.empty()) {
                        hint_line(folders ? "No matching folders" : "No matching scripts");
                        return nullptr;
                    }
                    const auto &tokens = kit::require_kit().tokens();
                    const f32 height = tokens.px(kit::metric::ROW) * static_cast<f32>(std::min<usize>(8, mRows.size()));
                    // Keyed, so a click that began on one folder never picks another that took its place meanwhile.
                    kit::tree_view view("choices", {
                      .rows = mRows.size(), .size = math::vec2(width, height), .keyed = true
                    });
                    if ((reveal || search.changed) && current != nullptr) {
                        view.reveal(current->row);
                    }
                    while (view.step()) {
                        for (usize i = view.first(); i < view.last(); ++i) {
                            const branch &item = *mRows[i];
                            view.row(i, {
                              .name = item.label,
                              .icon = folders ? "asset.folder" : (item.match ? "entity.script" : ""),
                              .key = core::hash::fnv1a64(item.path),
                              .parent = item.parent,
                              .drops = kit::tree_drop_flags::NONE,
                              .depth = item.depth,
                              .hasChildren = item.children,
                              .expanded = item.expanded,
                              .selected = &item == current,
                              .draggable = false,
                            });
                            if (!item.path.empty()) {
                                kit::tooltip(item.path);
                            }
                        }
                    }
                    const auto &events = view.events();
                    if (events.toggle && events.toggle->row < mRows.size() && tree.query.empty()) {
                        const std::string path(mRows[events.toggle->row]->path);
                        if (events.toggle->expand) {
                            tree.collapsed.erase(path);
                        } else {
                            tree.collapsed.insert(path);
                        }
                    }
                    if (events.activate && *events.activate < mRows.size()) {
                        if (picked != nullptr) {
                            *picked = true;
                        }
                        return mRows[*events.activate];
                    }
                    if (events.select && events.select->row < mRows.size()) {
                        if (picked != nullptr && kit::mouse_released(kit::mouse_button::LEFT)) {
                            *picked = true;
                        }
                        return mRows[events.select->row];
                    }
                    return current;
                }
        };

    }   // namespace

    bool prompt_tree::scripts(std::span<const std::string> classes, usize &selected, bool appearing) {
        if (appearing) {
            query.clear();
            collapsed.clear();
        }
        const auto search = kit::search_field("script_search", query, {
          .placeholder = "Search scripts", .takeFocus = appearing, .live = true
        });
        prompt_rows rows('.');
        for (usize i = 0; i < classes.size(); ++i) {
            rows.add(classes[i], i, query);
        }
        const std::string_view current = selected < classes.size() ? std::string_view(classes[selected]) :
          std::string_view();
        const auto *choice = rows.draw(*this, current, kit::available_width(), appearing, search);
        if (choice == nullptr || choice->original >= classes.size()) {
            return false;
        }
        selected = choice->original;
        return true;
    }

    namespace {

        // How long an answer of the disk stands for a prompt that asks the same in every frame.
        constexpr f64 ANSWER_SECONDS = 0.25;

        [[nodiscard]] bool still_stands(std::optional<f64> asked) {
            // A press acts on what the disk says now.
            const bool pressed = kit::mouse_released(kit::mouse_button::LEFT) ||
              kit::key_pressed(platform::key::ENTER) || kit::key_pressed(platform::key::KP_ENTER) ||
              kit::key_pressed(platform::key::SPACE);
            return asked.has_value() && !pressed && core::default_clock().now_seconds() - *asked < ANSWER_SECONDS;
        }

        [[nodiscard]] bool missing(const std::filesystem::path &path) {
            const auto kind = core::vfs::native_kind_of(path);
            return !kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND;
        }

        [[nodiscard]] bool usable(editor_context &context, std::string_view location, bool allowMissing) {
            if (context.project() == nullptr || (!location.empty() && !moving::valid_name(location))) {
                return false;
            }
            // Check each part before descending. Never follow a folder replaced by a link after it was listed.
            auto path = context.project()->assets_directory();
            for (;;) {
                const auto kind = core::vfs::native_kind_of(path);
                if (!kind.has_value()) {
                    return allowMissing && kind.get_error().generic_code() == core::error_code::NOT_FOUND;
                }
                if (kind.value() != core::vfs::native_entry_kind::DIRECTORY) {
                    return false;
                }
                if (location.empty()) {
                    return true;
                }
                const usize at = location.find('/');
                path /= path_from_utf8(location.substr(0, at));
                location = at == std::string_view::npos ? std::string_view() : location.substr(at + 1);
            }
        }

        [[nodiscard]] bool is_script(new_item item) {
            return item == new_item::SCRIPT || item == new_item::EMPTY_SCRIPT;
        }

        [[nodiscard]] std::string_view ending(new_item item) {
            switch (item) {
                case new_item::FOLDER: return {};
                case new_item::MATERIAL: return ".cmat";
                case new_item::UI: return ".ui.json";
                case new_item::SCRIPT:
                case new_item::EMPTY_SCRIPT: return ".cs";
                case new_item::PREFAB: return ".prefab.json";
                case new_item::SCENE: return ".scene.json";
            }
            return {};
        }

        [[nodiscard]] std::string name_problem(
          editor_context &context, std::string_view folder, std::string_view name, new_item item
        ) {
            // Trim the candidate, leaving the space after a word in the live edit buffer.
            name = is_script(item) ? core::str::trim(name) : core::str::trim(name, " ");
            if (name.empty()) {
                return is_script(item) ? "Enter a name for the script." : "Enter a name.";
            }
            if (name.find_first_of(R"(/\:*?"<>|)") != std::string_view::npos) {
                return R"(A name can't contain / \ : * ? " < > |)";
            }
            // A plain identifier can fail the portable filename check only as a Windows device.
            const auto stem = core::str::trim(name.substr(0, name.find('.')), " ");
            if (core::str::is_valid_identifier(stem) && !core::vfs::path_utils::is_portable_name(stem)) {
                return "Windows reserves this name. Choose another name.";
            }
            if (is_script(item) && !core::str::is_valid_identifier(name)) {
                return "Use a C# class name: letters, digits and underscores, not starting with a digit.";
            }
            if (is_script(item) && !editor::support::valid_script_class(name)) {
                return "C# reserves this word. Choose another name.";
            }
            if (is_script(item)) {
                const auto which = item == new_item::EMPTY_SCRIPT ? "Empty" : "Behaviour";
                if (const auto reason = editor::support::script_template_problem(name, which); !reason.empty()) {
                    return std::string(reason);
                }
            }
            if (!moving::valid_name(name)) {
                return "Use a single valid name without a path.";
            }
            const std::string_view suffix = ending(item);
            if (!suffix.empty() && core::str::iends_with(name, suffix)) {
                return std::format("Leave off {}.", suffix);
            }
            // The commands for scenes and prefabs drop this ending too, so the file would get a name nobody checked.
            constexpr std::string_view JSON = ".json";
            if (suffix.ends_with(JSON) && core::str::iends_with(name, JSON)) {
                return std::format("Leave off {}.", JSON);
            }
            const std::string file = under(folder, name) + std::string(suffix);
            const auto path = context.project()->assets_directory() / path_from_utf8(file);
            if (!missing(path)) {
                switch (item) {
                    case new_item::FOLDER: return "There is already a folder with this name";
                    case new_item::MATERIAL: return "There is already a material with this name";
                    case new_item::UI: return "There is already a UI with this name";
                    case new_item::SCRIPT:
                    case new_item::EMPTY_SCRIPT: return "There is already a script with this name";
                    case new_item::PREFAB: return "There is already a prefab with this name";
                    case new_item::SCENE: return "There is already a scene with this name";
                }
            }
            const auto *database = context.asset_database();
            if (is_script(item)) {
                for (const auto &part : path_from_utf8(folder)) {
                    const std::string text = utf8_from_path(part);
                    if (core::str::iequals(text, "bin") || core::str::iequals(text, "obj")) {
                        return "Choose a folder outside bin and obj.";
                    }
                }
            } else if (item == new_item::MATERIAL || item == new_item::PREFAB || item == new_item::UI) {
                if ((database != nullptr && database->find_by_path("assets://" + file).has_value()) ||
                    !missing(context.project()->assets_directory() / path_from_utf8(file + ".meta"))) {
                    return "There is already an asset with this name";
                }
            }
            return {};
        }

    }   // namespace

    void folder_picker::reset(editor_context &context, std::string_view folder, bool allowMissing) {
        mPath = folder;
        mExclude.clear();
        mChosen = false;
        mTouched = false;
        mInvalid = false;
        mNameAnswer = {};
        mNewAnswer = {};
        mWalkedAt.reset();
        mDefaultMissing = allowMissing && context.project() != nullptr && !folder.empty() &&
          missing(context.project()->assets_directory() / path_from_utf8(folder));
    }

    bool folder_picker::available(editor_context &context) {
        if (context.project() != nullptr && mWalked == mPath && still_stands(mWalkedAt)) {
            // Between two walks the folder itself is enough: it goes with any folder above it.
            const auto folder = core::vfs::native_kind_of(
              context.project()->assets_directory() / path_from_utf8(mPath)
            );
            if (folder.has_value() && folder.value() == core::vfs::native_entry_kind::DIRECTORY) {
                return true;
            }
        }
        if (usable(context, mPath, false)) {
            mDefaultMissing = false;
            mWalked = mPath;
            mWalkedAt = core::default_clock().now_seconds();
            return true;
        }
        mWalkedAt.reset();
        return mDefaultMissing && usable(context, mPath, true);
    }

    const std::string &folder_picker::checked_name(
      editor_context &context,
      name_answer &answer,
      std::string_view folder,
      std::string_view name,
      new_item item,
      bool submitted
    ) {
        const auto *database = context.asset_database();
        const u64 assets = database != nullptr ? database->revision() : 0;
        const u64 folders = context.asset_folder_revision();
        if (submitted || answer.folder != folder || answer.name != name || answer.item != item ||
            answer.assets != assets || answer.folders != folders || !still_stands(answer.asked)) {
            answer = {
              .folder = std::string(folder),
              .name = std::string(name),
              .reason = name_problem(context, folder, name, item),
              .item = item,
              .assets = assets,
              .folders = folders,
              .asked = core::default_clock().now_seconds()
            };
        }
        return answer.reason;
    }

    std::string folder_picker::child(std::string_view leaf) const {
        return under(mPath, leaf);
    }

    bool folder_picker::create_folder(editor_context &context) {
        const bool parent = usable(context, mCursor, mDefaultMissing && mCursor == mPath);
        hint_line(breadcrumb(mCursor));
        const auto edit = kit::text_field("new_folder_name", mNewName, {
          .placeholder = "Name", .height = kit::field_height::REGULAR, .takeFocus = mFocusNew, .live = true
        });
        mFocusNew = false;
        if (edit.changed) {
            mNewError.clear();
        }
        const std::string reason = parent ?
          checked_name(context, mNewAnswer, mCursor, mNewName, new_item::FOLDER, edit.submitted) :
          std::string(UNAVAILABLE);
        if (!parent || !mNewName.empty() || edit.submitted) {
            problem_line(reason.empty() ? mNewError : reason);
        }
        {
            const kit::disabled_scope disabled(!reason.empty());
            if ((kit::button("make", {.label = "Create", .look = kit::button_look::PRIMARY}) || edit.submitted) &&
                reason.empty()) {
                const auto path = under(mCursor, core::str::trim(mNewName, " "));
                const auto created = run_status(context, "asset.create_folder", core::json::object({{"path", path}}));
                if (succeeded(created, mNewError)) {
                    mPath = path;
                    return true;
                }
            }
        }
        if (kit::button("back", {.label = "Cancel", .look = kit::button_look::GHOST})) {
            mCreating = false;
        }
        return false;
    }

    bool folder_picker::popup(editor_context &context, std::string_view browser, bool opening) {
        const auto *database = context.asset_database();
        if (opening) {
            // With the last opening's folders, the rows would move under the pointer when the new ones turn up.
            mFolders.forget_before(context.asset_folder_revision());
        }
        const bool refreshed = mFolders.update(context, database != nullptr ? database->revision() : 0);
        if (opening) {
            mCreating = false;
            mTree = {};
            mCursor = mPath;
        }
        if (mCreating) {
            return create_folder(context);
        }
        const f32 width = kit::popup_px(258.0f, kit::require_kit().tokens());
        const auto search = kit::search_field("folder_search", mTree.query, {
          .placeholder = "Search folders", .height = kit::field_height::SMALL, .width = width,
          .takeFocus = opening, .live = true
        });
        prompt_rows rows('/');
        rows.add({}, 0, mTree.query);
        for (const auto &path : mFolders.folders()) {
            if (!mExclude.empty() && (path == mExclude || path.starts_with(mExclude + "/"))) {
                continue;
            }
            if (!mFolders.is_link(path) && moving::valid_name(path)) {
                rows.add(path, 0, mTree.query);
            }
        }
        bool picked = search.submitted;
        const auto *choice = rows.draw(mTree, mCursor, width, opening || refreshed, search, &picked);
        if (choice != nullptr) {
            mCursor = choice->path;
            if (picked) {
                mPath = mCursor;
                return true;
            }
        }
        kit::menu_separator();
        if (kit::button("new_folder", {.label = "New Folder", .look = kit::button_look::GHOST, .fill = true})) {
            mNewName.clear();
            mNewError.clear();
            mCreating = true;
            mFocusNew = true;
        }
        const bool excluded = !mExclude.empty() && (browser == mExclude || browser.starts_with(mExclude + "/"));
        const kit::disabled_scope disabled(excluded);
        if (kit::button("browser", {
              .label = "Use Content Browser Location", .look = kit::button_look::GHOST, .fill = true
            })) {
            if (excluded || !usable(context, browser, false)) {
                return false;
            }
            mPath = browser;
            return true;
        }
        return false;
    }

    bool folder_picker::destination(
      editor_context &context, const kit::rect &anchor, std::string_view browser,
      std::string_view exclude, bool opening
    ) {
        if (opening) {
            reset(context, "");
            mExclude = exclude;
            kit::open_popup(PICKER_KEY);
        }
        const kit::popup_menu menu(PICKER_KEY, {.anchor = anchor, .keepSide = true});
        if (menu.open() && popup(context, browser, opening)) {
            kit::close_current_popup();
            return available(context);
        }
        return false;
    }

    bool folder_picker::draw(
      editor_context &context, kit::modal_dialog &dialog, std::string_view browser, std::string &problem
    ) {
        return place(context, dialog, browser, problem, std::nullopt);
    }

    bool folder_picker::place(
      editor_context &context,
      kit::modal_dialog &dialog,
      std::string_view browser,
      std::string &problem,
      std::optional<bool> there
    ) {
        dialog.form_row("Location");
        const auto label = breadcrumb(mPath);
        const bool opening = kit::dropdown("location", {
          .value = label, .look = kit::dropdown_look::FIELD, .open = kit::is_popup_open(PICKER_KEY),
          .fill = true, .icon = "asset.folder"
        });
        if (opening) {
            kit::open_popup(PICKER_KEY);
        }
        {
            const kit::popup_menu menu(PICKER_KEY, {.keepSide = true});
            if (menu.open() && popup(context, browser, opening)) {
                mDefaultMissing = false;
                mChosen = true;
                problem.clear();
                kit::close_current_popup();
                there.reset();
            }
        }
        if (!(there.has_value() ? *there : available(context))) {
            problem = UNAVAILABLE;
            problem_line(problem);
            return false;
        }
        if (problem == UNAVAILABLE) {
            problem.clear();
        }
        return true;
    }

    bool folder_picker::named(
      editor_context &context,
      kit::modal_dialog &dialog,
      std::string_view browser,
      new_item item,
      std::string &name,
      std::string &problem,
      bool waiting
    ) {
        dialog.form_row("Name");
        const auto edit = kit::text_field(is_script(item) ? "name" : "path", name, {
          .placeholder = is_script(item) ? "Mover" : "",
          .role = kit::type_role::BODY,
          .height = kit::field_height::REGULAR,
          .marks = mInvalid ? kit::field_mark_flags::INVALID : kit::field_mark_flags::NONE,
          .takeFocus = dialog.appearing(),
          .live = true
        });
        if (edit.changed || edit.submitted) {
            mTouched = true;
            problem.clear();
        }
        if (mInvalid && problem == mLastReason) {
            problem.clear();
        }
        const bool there = available(context);
        const auto reason = !waiting && there ?
          checked_name(context, mNameAnswer, mPath, name, item, edit.submitted) : std::string();
        mInvalid = !reason.empty() && (mTouched || !name.empty());
        if (mInvalid) {
            mLastReason = reason;
            problem = mLastReason;
        }
        if (!problem.empty() && problem != UNAVAILABLE) {
            dialog.form_row("");
            problem_line(problem);
        }
        const auto previous = mPath;
        if (!place(context, dialog, browser, problem, there)) {
            return false;
        }
        return !waiting && (previous == mPath ? reason.empty() :
          checked_name(context, mNameAnswer, mPath, name, item, edit.submitted).empty());
    }

}   // namespace conjure::editor::ui::support
