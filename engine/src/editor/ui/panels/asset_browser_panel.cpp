#include "conjure/editor/ui/panels/asset_browser_panel.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view STRIP_KEY = "tools";
        constexpr std::string_view SCENE_SUFFIX = ".scene.json";
        constexpr std::string_view PREFAB_SUFFIX = ".prefab.json";

        // The filter's width in the strip, in pixels at 100 % (the old panel's 200).
        constexpr f32 FILTER_WIDTH = 200.0f;

        // Path takes what Type and Status leave (3.16.5's column template, "1fr 180 110"); Type and Status widen by the
        // grips before them (their leading edges) for a long type name or importer id, as the stock table's columns
        // did, never past what leaves Path TABLE_MIN_COLUMN.
        constexpr std::array<kit::table_column, 3> COLUMNS = {{
            {.header = "Path", .track = {kit::slot_kind::FILL, 0.0f, 1.0f}},
            {.header = "Type", .track = {kit::slot_kind::FIXED, 180.0f}, .resizable = true},
            {.header = "Status", .track = {kit::slot_kind::FIXED, 110.0f}, .resizable = true},
        }};

        /// <summary>
        /// True when the row's asset is the file behind the open scene, by the one test asset.delete itself applies
        /// (editor_context::is_open_scene), so the dialog comes up exactly when the command would refuse.
        /// </summary>
        [[nodiscard]] bool is_open_scene(editor_context &context, std::string_view uuid) {
            const std::optional<assets::asset_id> id = core::uuid::parse(uuid);
            return id.has_value() && context.is_open_scene(*id);
        }

        /// <summary>
        /// A field of 'height' across 'area', centred in it.
        /// </summary>
        [[nodiscard]] kit::rect centred_field(const kit::rect &area, f32 height) noexcept {
            return kit::rect::at(
              math::vec2(area.min.x, kit::centre_in(area.min.y, area.height(), height)),
              math::vec2(std::max(0.0f, area.width()), height)
            );
        }
    }

    asset_browser_panel::asset_browser_panel() :
        editor_panel("Assets") {}

    asset_browser_panel::~asset_browser_panel() = default;

    void asset_browser_panel::request_delete(editor_context &context, std::string_view uuid, std::string_view path) {
        if (!is_open_scene(context, uuid)) {
            support::fire_command(context, "asset.delete", core::json::object({{"asset", uuid}}));
            return;
        }
        mPendingDeleteUuid = std::string(uuid);
        mPendingDeletePath = std::string(path);
        mConfirmOpenRequested = true;
    }

    void asset_browser_panel::confirm_pending_delete(editor_context &context) {
        if (!has_pending_delete()) {
            return;
        }
        // closeOpenScene is refused while playing or paused (WRONG_PLAY_STATE, D20): the question stays up until
        // play is stopped instead of turning into a request that cannot succeed.
        if (!context.play().is_editing()) {
            return;
        }
        // Taken out first: the command closes the scene, and nothing here may outlive what it changes.
        const std::string uuid = std::move(mPendingDeleteUuid);
        cancel_pending_delete();
        support::fire_command(
          context,
          "asset.delete",
          core::json::object({{"asset", uuid}, {"closeOpenScene", true}})
        );
    }

    void asset_browser_panel::cancel_pending_delete() noexcept {
        mPendingDeleteUuid.clear();
        mPendingDeletePath.clear();
        mConfirmOpenRequested = false;
    }

    bool asset_browser_panel::open_asset(editor_context &context, std::string_view path, std::string_view uuid) {
        if (core::str::ends_with(path, SCENE_SUFFIX)) {
            // Not scene.open from here: the workspace opens it behind its unsaved-changes question.
            mOpenSceneRequest = std::string(path);
            return true;
        }
        if (core::str::ends_with(path, PREFAB_SUFFIX) && context.has_scene()) {
            support::fire_command(context, "prefab.instantiate", core::json::object({{"prefab", uuid}}));
            return true;
        }
        return false;
    }

    std::optional<std::string> asset_browser_panel::take_open_scene_request() noexcept {
        return std::exchange(mOpenSceneRequest, std::nullopt);
    }

    void asset_browser_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void asset_browser_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mRowsDrawn = 0;
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        const assets::asset_database *database = context.asset_database();
        if (database == nullptr) {
            // The project went away with a confirmation up: there is nothing left to ask about.
            cancel_pending_delete();
            if (shell.begin_content()) {
                const kit::empty_state_props props = {
                  .text = "No asset database (no project open, or a cooked project)",
                };
                (void) kit::empty_state(NO_DATABASE_KEY, props);
            }
            return;
        }
        draw_strip(context);
        // The Delete item runs inside a row's context menu: its dialog opens here, at the panel's own level, on the
        // next draw.
        draw_delete_confirmation(context);
        collect_rows(*database);
        if (!shell.begin_content()) {
            return;
        }
        if (mRows.empty()) {
            if (mFilter.empty()) {
                const kit::empty_state_props props = {.text = "No assets yet: import a file to add one"};
                (void) kit::empty_state(NO_ASSETS_KEY, props);
                return;
            }
            // The filter hides every asset: one action brings them back.
            const kit::empty_state_props props = {
              .icon = "search",
              .text = "No assets match the filter",
              .action = "Clear filter",
            };
            if (kit::empty_state(NO_MATCH_KEY, props)) {
                mFilter.clear();
            }
            return;
        }
        draw_table(context);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void asset_browser_panel::draw_strip(editor_context &context) {
        const kit::token_set &tokens = kit::require_kit().tokens();
        kit::toolbar_strip strip(STRIP_KEY, kit::strip_size::TOOL);
        const f32 fieldHeight = tokens.px(kit::metric::ROW);

        // The filter narrows the rows as it is typed.
        const kit::rect filterSlot = strip.slot(kit::view_px(FILTER_WIDTH, tokens));
        const kit::search_field_props filter = {
          .placeholder = "Filter",
          .height = kit::field_height::SMALL,
          .live = true,
        };
        (void) kit::search_field(FILTER_KEY, mFilter, filter, centred_field(filterSlot, fieldHeight));

        // The file to import takes the room the filter and Import leave; Enter in it imports, as Import does. Live, so
        // Import is enabled as soon as a path is typed. Its "..." picks any file (the importers are engine-internal;
        // import refuses a file none reads, with its reason) and only fills the field: Import or Enter imports it.
        const kit::rect importSlot = strip.spacer();
        const kit::path_field_props path = {
          .placeholder = "File to import (absolute, or relative to assets://)",
          .live = true,
        };
        const kit::edit_result typed = kit::path_field(
          IMPORT_FIELD_KEY,
          mImportPath,
          path,
          centred_field(importSlot, fieldHeight)
        );
        bool import = typed.submitted;
        {
            const kit::disabled_scope empty(mImportPath.empty());
            import = kit::button(IMPORT_KEY, {.label = "Import", .height = kit::control_height::TINY}) || import;
        }
        (void) kit::tooltip("Imports the file into the project's assets");
        if (import && !mImportPath.empty()) {
            support::fire_command(context, "asset.import", core::json::object({{"source", mImportPath}}));
            mImportPath.clear();
        }
    }

    void asset_browser_panel::collect_rows(const assets::asset_database &database) {
        // The rows of this frame, in the vector of the last one (its strings' memory reused where it suffices).
        usize count = 0;
        const std::span<const assets::asset_mount> mounts = database.mounts();
        for (const assets::asset_record &record : database.records()) {
            if (record.is_sub_asset()) {
                continue;
            }
            // Only the project's own assets are listed: the engine's content (its read-only mount) is not the game
            // maker's to reimport or delete.
            if (record.mountIndex >= mounts.size() || mounts[record.mountIndex].name != "assets") {
                continue;
            }
            const std::optional<std::string> assetPath = database.asset_path_of(record.id);
            const std::string_view path = assetPath.has_value() ? std::string_view(*assetPath) :
              std::string_view(record.relativePath);
            // Case is ignored for every letter that has one: "player" finds Player.prefab.json (code sweep F531),
            // "écran" finds Écran.png.
            if (!mFilter.empty() && !core::str::icontains_unicode(path, mFilter)) {
                continue;
            }
            if (count == mRows.size()) {
                mRows.emplace_back();
            }
            asset_row &row = mRows[count];
            row.path.assign(path);
            // The type and the status as people read them ("Material", not "conjure.renderer.material"; "Missing
            // source", not MISSING_SOURCE); the importer's id where the type is not registered.
            const assets::asset_type_desc *type = database.types().find(record.type);
            const std::string_view typeName = type != nullptr ? std::string_view(type->name) :
              std::string_view(record.importerId);
            row.type.assign(title_of_type(typeName));
            row.status.assign(title_of_status(assets::to_string(record.status)));
            row.uuid = record.id.to_string();
            ++count;
        }
        mRows.resize(count);
        std::sort(mRows.begin(), mRows.end(), [](const asset_row &left, const asset_row &right) {
            return left.path < right.path;
        });
    }

    std::string_view asset_browser_panel::title_of_type(std::string_view name) {
        for (const worded_title &known : mTypeTitles) {
            if (known.name == name) {
                return known.title;
            }
        }
        mTypeTitles.push_back({std::string(name), display::asset_type_title(name)});
        return mTypeTitles.back().title;
    }

    std::string_view asset_browser_panel::title_of_status(std::string_view name) {
        for (const worded_title &known : mStatusTitles) {
            if (known.name == name) {
                return known.title;
            }
        }
        mStatusTitles.push_back({std::string(name), display::asset_status_title(name)});
        return mStatusTitles.back().title;
    }

    void asset_browser_panel::draw_table(editor_context &context) {
        // A double click on a row, or Enter on the row the keyboard is on, opens it. Rows are not dragged out: no
        // drop target takes an asset yet.
        const kit::table_view_props props = {
          .columns = COLUMNS,
          .rows = mRows.size(),
          .selectable = true,
          .persistScope = "table:assets",
        };
        kit::table_view table(TABLE_KEY, props);
        std::optional<usize> opened = std::nullopt;
        while (table.step()) {
            for (usize index = table.first(); index < table.last(); ++index) {
                const asset_row &entry = mRows[index];
                const kit::table_row_props rowProps = {.selected = entry.path == mSelectedPath};
                const kit::table_row row(table, index, rowProps);
                if (row.activated()) {
                    opened = index;
                }
                // The row is the item submitted last for each of these (a popup's or tooltip's window gives the item
                // back as it ends).
                draw_row_menu(context, entry);
                (void) kit::tooltip(entry.uuid);
                if (row.pressed()) {
                    mSelectedPath = entry.path;
                }
                // Paths in the code font (3.16.2: MONO for values and paths); the other columns in the UI font.
                row.text(0, entry.path, kit::type_role::MONO);
                row.text(1, entry.type);
                row.text(2, entry.status, kit::type_role::BODY, kit::colour_token::MUTED);
                ++mRowsDrawn;
            }
        }
        if (opened.has_value() && *opened < mRows.size()) {
            const asset_row &entry = mRows[*opened];
            mSelectedPath = entry.path;
            (void) open_asset(context, entry.path, entry.uuid);
        }
    }

    void asset_browser_panel::draw_row_menu(editor_context &context, const asset_row &row) {
        const kit::context_menu menu(MENU_KEY);
        if (!menu.open()) {
            return;
        }
        // The menu acts on its row, which it selects.
        mSelectedPath = row.path;
        if (kit::menu_item(REIMPORT_ITEM, {.label = "Reimport"})) {
            support::fire_command(context, "asset.reimport", core::json::object({{"asset", row.uuid}}));
        }
        if (core::str::ends_with(row.path, SCENE_SUFFIX) && kit::menu_item(OPEN_SCENE_ITEM, {.label = "Open scene"})) {
            (void) open_asset(context, row.path, row.uuid);
        }
        if (core::str::ends_with(row.path, PREFAB_SUFFIX)) {
            // A disabled item never presses, not even through an activation by id.
            const kit::menu_item_props instantiate = {.label = "Instantiate", .enabled = context.has_scene()};
            if (kit::menu_item(INSTANTIATE_ITEM, instantiate)) {
                support::fire_command(context, "prefab.instantiate", core::json::object({{"prefab", row.uuid}}));
            }
        }
        if (kit::menu_item(COPY_UUID_ITEM, {.label = "Copy UUID"})) {
            kit::set_clipboard_text(row.uuid);
        }
        kit::menu_separator();
        if (kit::menu_item(DELETE_ITEM, {.label = "Delete", .emphasis = kit::tone::ERR})) {
            request_delete(context, row.uuid, row.path);
        }
    }

    void asset_browser_panel::draw_delete_confirmation(editor_context &context) {
        if (mConfirmOpenRequested) {
            kit::open_popup(DELETE_DIALOG_KEY);
            mConfirmOpenRequested = false;
        }
        kit::modal_dialog dialog(DELETE_DIALOG_KEY, {.title = "Delete open scene"});
        if (!dialog.open()) {
            if (has_pending_delete() && !kit::is_popup_open(DELETE_DIALOG_KEY)) {
                // Closed from elsewhere: nothing waits for an answer.
                cancel_pending_delete();
            }
            return;
        }
        // Answered from elsewhere, or the scene was closed or replaced while the dialog was up: the question no
        // longer applies, and a plain delete must not slip through under an old confirmation.
        if (!has_pending_delete() || !is_open_scene(context, mPendingDeleteUuid)) {
            cancel_pending_delete();
            dialog.close();
            return;
        }
        kit::label({.text = mPendingDeletePath, .role = kit::type_role::MONO});
        support::paragraph(
          "This is the open scene. Deleting it closes the scene.",
          kit::type_role::BODY,
          kit::colour_token::BODY_TEXT
        );
        if (context.scene_dirty()) {
            support::paragraph(
              "The scene has unsaved changes, which will be lost.",
              kit::type_role::BODY,
              kit::colour_token::BODY_TEXT
            );
        }
        support::hint_line("Undo restores the file; it does not reopen the scene.");
        // The command closes the scene, which it refuses while playing or paused: the button says so up front.
        const bool editing = context.play().is_editing();
        if (!editing) {
            support::problem_line("Stop playing before deleting the open scene.");
        }
        // Destructive: only a press of the button deletes, never an Enter meant to dismiss the dialog.
        const kit::dialog_buttons buttons = {
          .confirm = "Close and delete",
          .cancel = "Cancel",
          .confirmEnabled = editing,
          .destructive = true,
        };
        switch (dialog.buttons(buttons)) {
            case kit::dialog_choice::CONFIRM:
                confirm_pending_delete(context);
                dialog.close();
                break;
            case kit::dialog_choice::CANCEL:
                cancel_pending_delete();
                dialog.close();
                break;
            case kit::dialog_choice::ALTERNATIVE:
            case kit::dialog_choice::NONE:
            default:
                break;
        }
    }
}
