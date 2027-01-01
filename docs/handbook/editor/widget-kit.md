---
kind: component
---

[Editor](../editor.md)

# Widget Kit
<!-- doc-template:component -->

|---|---|
| Type | Component |
| Implementation | `conjure::editor_kit`, `conjure::editor_kit_hooks` |
| Namespace | `conjure::editor::kit` |
| Include Folder Path | `engine/include/conjure/editor/kit` |
| Source Folder Path | `engine/src/editor/kit` |

<!-- doc-content:purpose:start -->
The widget kit is the library every editor surface and every module panel draws with: the tokens a theme resolves
to, the twelve type roles and their code ligatures, the vector icons, the painter, `widget_scope`, the pure layout core,
the frame record, the stock style that keeps ImGui's own look out, and the controls, fields, containers, popups,
data views and colour editors built on them. Its headers live in `engine/include/conjure/editor/kit/`, its sources
in `engine/src/editor/kit/`, and modules include the umbrella header `conjure/editor/kit/kit.h`.

The kit wraps Dear ImGui for the rest of the editor. ImGui keeps input, ids, keyboard focus, text editing, docking
and the popup stack; the kit alone draws, from tokens, so every surface looks the same in every theme. The public
API is described in [The widget kit](editor/guides/widget-kit.md), themes in [Themes](editor/guides/themes.md)
and the bundled fonts in [Fonts and code ligatures](editor/guides/fonts.md). The panels and the shell drawn with
the kit are on [User Interface](user-interface.md).
<!-- doc-content:purpose:end -->



## Headers

| File | Description | Provides |
|---|---|---|
| [catalogue.h](editor/kit/catalogue.md) | The widget catalogue: one description per kit widget, as data. A description names the widget (its C++ function or class), its version, the kind the frame record holds for it and the kinds of the parts it records, its props with their kind, default, enumeration values and the bindable and two-way flags, the events it reports, the children it holds, a summary and an example. The UI authoring concepts (a palette, property editors, a document validator, a generated schema) and the Widget gallery are drawn from it. | [`kit::event_desc`](editor/kit/catalogue/kit-event-desc.md)<br>[`kit::item_desc`](editor/kit/catalogue/kit-item-desc.md)<br>[`kit::prop_desc`](editor/kit/catalogue/kit-prop-desc.md)<br>[`kit::widget_desc`](editor/kit/catalogue/kit-widget-desc.md) |
| [colour_picker.h](editor/kit/colour-picker.md) | The kit&#x27;s colour editors: the colour picker a colour swatch opens (<code>fields.h</code>), and the gradient stop editor of the Theme editor&#x27;s chrome fills. | [`kit::colour_picker_parts`](editor/kit/colour-picker/kit-colour-picker-parts.md)<br>[`kit::colour_picker_props`](editor/kit/colour-picker/kit-colour-picker-props.md)<br>[`kit::gradient_stops_parts`](editor/kit/colour-picker/kit-gradient-stops-parts.md)<br>[`kit::gradient_stops_props`](editor/kit/colour-picker/kit-gradient-stops-props.md)<br>[`kit::hsv_colour`](editor/kit/colour-picker/kit-hsv-colour.md) |
| [containers.h](editor/kit/containers.md) | The kit&#x27;s containers: the viewport bars and the screen, the toolbar strip with its groups, the status strip, the panel shell with the dock chrome, the property containers (grid, section, row, group), the overlay cards and banners, and the picture. Containers are scopes that cannot be copied or moved. | [`kit::banner`](editor/kit/containers/kit-banner.md)<br>[`kit::banner_props`](editor/kit/containers/kit-banner-props.md)<br>[`kit::dock_chrome`](editor/kit/containers/kit-dock-chrome.md)<br>[`kit::dock_chrome::pending_undock`](editor/kit/containers/kit-dock-chrome-pending-undock.md)<br>[`kit::dockspace_scope`](editor/kit/containers/kit-dockspace-scope.md)<br>[`kit::header_action_state`](editor/kit/containers/kit-header-action-state.md)<br>[`kit::overlay_anchor`](editor/kit/containers/kit-overlay-anchor.md)<br>[`kit::overlay_arrangement`](editor/kit/containers/kit-overlay-arrangement.md)<br>[`kit::overlay_card`](editor/kit/containers/kit-overlay-card.md)<br>[`kit::overlay_card_props`](editor/kit/containers/kit-overlay-card-props.md)<br>[`kit::overlay_span`](editor/kit/containers/kit-overlay-span.md)<br>[`kit::panel_chrome`](editor/kit/containers/kit-panel-chrome.md)<br>[`kit::panel_shell`](editor/kit/containers/kit-panel-shell.md)<br>[`kit::picture_props`](editor/kit/containers/kit-picture-props.md)<br>[`kit::picture_reply`](editor/kit/containers/kit-picture-reply.md)<br>[`kit::property_grid`](editor/kit/containers/kit-property-grid.md)<br>[`kit::property_grid_props`](editor/kit/containers/kit-property-grid-props.md)<br>[`kit::property_group`](editor/kit/containers/kit-property-group.md)<br>[`kit::property_group_props`](editor/kit/containers/kit-property-group-props.md)<br>[`kit::property_list_item`](editor/kit/containers/kit-property-list-item.md)<br>[`kit::property_list_range`](editor/kit/containers/kit-property-list-range.md)<br>[`kit::property_reveal`](editor/kit/containers/kit-property-reveal.md)<br>[`kit::property_row`](editor/kit/containers/kit-property-row.md)<br>[`kit::property_row_props`](editor/kit/containers/kit-property-row-props.md)<br>[`kit::property_row_slots`](editor/kit/containers/kit-property-row-slots.md)<br>[`kit::property_section`](editor/kit/containers/kit-property-section.md)<br>[`kit::property_section_props`](editor/kit/containers/kit-property-section-props.md)<br>[`kit::row_marks`](editor/kit/containers/kit-row-marks.md)<br>[`kit::screen`](editor/kit/containers/kit-screen.md)<br>[`kit::screen_props`](editor/kit/containers/kit-screen-props.md)<br>[`kit::status_arrangement`](editor/kit/containers/kit-status-arrangement.md)<br>[`kit::status_segment`](editor/kit/containers/kit-status-segment.md)<br>[`kit::status_strip`](editor/kit/containers/kit-status-strip.md)<br>[`kit::tab_decoration`](editor/kit/containers/kit-tab-decoration.md)<br>[`kit::toolbar_group`](editor/kit/containers/kit-toolbar-group.md)<br>[`kit::toolbar_strip`](editor/kit/containers/kit-toolbar-strip.md)<br>[`kit::viewport_bar`](editor/kit/containers/kit-viewport-bar.md) |
| [controls.h](editor/kit/controls.md) | The kit&#x27;s controls: buttons, icon buttons, toggles, the segmented control, the checkbox, the pin toggle, badges, dots, labels, separators and the dropdown, at the mockup&#x27;s sizes and in its tokens. | [`kit::badge_props`](editor/kit/controls/kit-badge-props.md)<br>[`kit::button_props`](editor/kit/controls/kit-button-props.md)<br>[`kit::checkbox_props`](editor/kit/controls/kit-checkbox-props.md)<br>[`kit::choice_card_props`](editor/kit/controls/kit-choice-card-props.md)<br>[`kit::dot_props`](editor/kit/controls/kit-dot-props.md)<br>[`kit::dropdown_props`](editor/kit/controls/kit-dropdown-props.md)<br>[`kit::icon_button_props`](editor/kit/controls/kit-icon-button-props.md)<br>[`kit::label_props`](editor/kit/controls/kit-label-props.md)<br>[`kit::nav_row_props`](editor/kit/controls/kit-nav-row-props.md)<br>[`kit::pin_toggle_props`](editor/kit/controls/kit-pin-toggle-props.md)<br>[`kit::progress_parts`](editor/kit/controls/kit-progress-parts.md)<br>[`kit::progress_props`](editor/kit/controls/kit-progress-props.md)<br>[`kit::segment_item`](editor/kit/controls/kit-segment-item.md)<br>[`kit::segmented_props`](editor/kit/controls/kit-segmented-props.md)<br>[`kit::separator_props`](editor/kit/controls/kit-separator-props.md)<br>[`kit::sparkline_props`](editor/kit/controls/kit-sparkline-props.md)<br>[`kit::toggle_props`](editor/kit/controls/kit-toggle-props.md) |
| [fields.h](editor/kit/fields.md) | The kit&#x27;s fields: text, search, number, vector and angle fields, the enum and reference fields, the colour swatch, the asset slot and the path field, with the field marks (<code>widget.h</code>). | [`kit::angle_field_props`](editor/kit/fields/kit-angle-field-props.md)<br>[`kit::asset_slot_actions`](editor/kit/fields/kit-asset-slot-actions.md)<br>[`kit::asset_slot_props`](editor/kit/fields/kit-asset-slot-props.md)<br>[`kit::colour_field_props`](editor/kit/fields/kit-colour-field-props.md)<br>[`kit::colour_swatch_props`](editor/kit/fields/kit-colour-swatch-props.md)<br>[`kit::enum_field_props`](editor/kit/fields/kit-enum-field-props.md)<br>[`kit::number_field_props`](editor/kit/fields/kit-number-field-props.md)<br>[`kit::path_field_props`](editor/kit/fields/kit-path-field-props.md)<br>[`kit::reference_field_props`](editor/kit/fields/kit-reference-field-props.md)<br>[`kit::search_field_props`](editor/kit/fields/kit-search-field-props.md)<br>[`kit::text_field_props`](editor/kit/fields/kit-text-field-props.md)<br>[`kit::vector_field_props`](editor/kit/fields/kit-vector-field-props.md) |
| [icons.h](editor/kit/icons.md) | The kit&#x27;s icons: vector icons in a strict SVG subset, parsed once, flattened once per pixel size into a mesh and copied into a draw list with an offset and a colour. | [`kit::icon_command`](editor/kit/icons/kit-icon-command.md)<br>[`kit::icon_definition`](editor/kit/icons/kit-icon-definition.md)<br>[`kit::icon_element`](editor/kit/icons/kit-icon-element.md)<br>[`kit::icon_paint`](editor/kit/icons/kit-icon-paint.md)<br>[`kit::icon_parse_result`](editor/kit/icons/kit-icon-parse-result.md)<br>[`kit::icon_problem`](editor/kit/icons/kit-icon-problem.md)<br>[`kit::icon_registry`](editor/kit/icons/kit-icon-registry.md)<br>[`kit::icon_registry::entry`](editor/kit/icons/kit-icon-registry-entry.md) |
| [input.h](editor/kit/input.md) | The pointer and the keyboard as the current ImGui frame sees them, for the surfaces that read more than a <code><a href="editor/kit/widget/kit-widget-scope.html">widget_scope</a></code> reports: a picture that orbits, pans and zooms a camera under a drag or the wheel, picks with a modifier held, and takes single-key tools while the pointer is over it (the Scene view). A <code><a href="editor/kit/widget/kit-widget-scope.html">widget_scope</a></code> still decides who has the pointer (hovered, held, pressed); these say what the pointer and the keys did. <code>focus_window()</code>, <code>capture_input()</code> and <code>leave_input_to_engine()</code> decide which panel or game gets input: nothing here claims a key, an item or a route (<code>kit::shortcut</code> does that). |  |
| [kit.h](editor/kit/kit.md) | The editor widget kit: the one header modules include to draw editor UI with the kit. Widgets and panels are drawn through the kit&#x27;s tokens, painter and <code><a href="editor/kit/widget/kit-widget-scope.html">widget_scope</a></code>, never with ImGui&#x27;s stock widgets, so every panel looks like the approved editor in every theme. |  |
| [kit_context.h](editor/kit/kit-context.md) | The kit context: what every kit widget draws with. It owns the tokens of the shown theme, the typography of the type roles, the icon registry with its mesh cache, the one edit session text fields share and the frame record. <code><a href="editor/ui/editor-layer/ui-editor-layer.html">editor_layer</a></code> owns one and makes it current while it draws (<code>set_current</code>, <code><a href="editor/kit/kit-context/kit-current-kit-scope.html">current_kit_scope</a></code>); modules reach the same one through the shared library. | [`kit::canary_report`](editor/kit/kit-context/kit-canary-report.md)<br>[`kit::current_kit_scope`](editor/kit/kit-context/kit-current-kit-scope.md)<br>[`kit::kit_context`](editor/kit/kit-context/kit-kit-context.md)<br>[`kit::path_picker`](editor/kit/kit-context/kit-path-picker.md)<br>[`kit::path_request`](editor/kit/kit-context/kit-path-request.md)<br>[`kit::stock_canary_scope`](editor/kit/kit-context/kit-stock-canary-scope.md)<br>[`kit::stock_colour`](editor/kit/kit-context/kit-stock-colour.md)<br>[`kit::width_store`](editor/kit/kit-context/kit-width-store.md) |
| [layout.h](editor/kit/layout.md) | The kit&#x27;s pure layout core: the rectangle every kit signature uses, and a row of slots arranged along one axis with no ImGui, so rows, strips and table columns are measured and placed the same way in tests and in the editor. A slot is <code>FIXED</code> (its size), <code>FILL</code> (a share of what the fixed slots and gaps leave, by weight) or <code>FIT</code> (its measured content, which a <code>FILL</code> never takes from). Gaps go between slots, padding before the first and after the last. <code>ui::arrange_axis</code> (conjure/ui/layout_axis.h) places the slots, as it places the rows of a game&#x27;s UI. | [`kit::rect`](editor/kit/layout/kit-rect.md)<br>[`kit::row_arrangement`](editor/kit/layout/kit-row-arrangement.md)<br>[`kit::row_layout`](editor/kit/layout/kit-row-layout.md)<br>[`kit::slot`](editor/kit/layout/kit-slot.md)<br>[`kit::slot_box`](editor/kit/layout/kit-slot-box.md) |
| [paint.h](editor/kit/paint.md) | Painting with tokens: the painter every kit widget and every module widget draws through, and the text metrics their <code>measure()</code> functions take. | [`kit::clip_scope`](editor/kit/paint/kit-clip-scope.md)<br>[`kit::fixed_text_metrics`](editor/kit/paint/kit-fixed-text-metrics.md)<br>[`kit::painter`](editor/kit/paint/kit-painter.md)<br>[`kit::text_metrics`](editor/kit/paint/kit-text-metrics.md) |
| [popups.h](editor/kit/popups.md) | The kit&#x27;s popups: the main menu bar, menus with hover-open submenus, menu items, separators, context menus, a widget&#x27;s popup menu, the popup list of rows, modal dialogs and the tooltip. They live on ImGui&#x27;s popup stack and keep ImGui&#x27;s behaviour: keyboard navigation, moving between the menu bar&#x27;s menus with the pointer, hover-open submenus with ImGui&#x27;s aim triangle, a click outside closing them, Escape closing the top one and giving the focus back to the window that had it. The kit alone draws them, from tokens: ImGui draws no fill, edge, text, check mark, arrow or close button of its own. | [`kit::context_menu`](editor/kit/popups/kit-context-menu.md)<br>[`kit::context_menu_props`](editor/kit/popups/kit-context-menu-props.md)<br>[`kit::dialog_body_span`](editor/kit/popups/kit-dialog-body-span.md)<br>[`kit::dialog_buttons`](editor/kit/popups/kit-dialog-buttons.md)<br>[`kit::dialog_props`](editor/kit/popups/kit-dialog-props.md)<br>[`kit::list_row`](editor/kit/popups/kit-list-row.md)<br>[`kit::list_row_parts`](editor/kit/popups/kit-list-row-parts.md)<br>[`kit::menu`](editor/kit/popups/kit-menu.md)<br>[`kit::menu_bar`](editor/kit/popups/kit-menu-bar.md)<br>[`kit::menu_columns`](editor/kit/popups/kit-menu-columns.md)<br>[`kit::menu_item_props`](editor/kit/popups/kit-menu-item-props.md)<br>[`kit::menu_props`](editor/kit/popups/kit-menu-props.md)<br>[`kit::menu_row_parts`](editor/kit/popups/kit-menu-row-parts.md)<br>[`kit::modal_dialog`](editor/kit/popups/kit-modal-dialog.md)<br>[`kit::popup_list_props`](editor/kit/popups/kit-popup-list-props.md)<br>[`kit::popup_list_search`](editor/kit/popups/kit-popup-list-search.md)<br>[`kit::popup_menu`](editor/kit/popups/kit-popup-menu.md)<br>[`kit::popup_menu_props`](editor/kit/popups/kit-popup-menu-props.md) |
| [record.h](editor/kit/record.md) | The frame record: every kit widget submitted in a frame, in submission order, with its kind, ImGui id, key, rectangle, state, the tokens it was drawn with and the text it drew (the source text, never the private glyphs of a ligature). Tests compare it against the mockup&#x27;s geometry; later the AI protocol&#x27;s inspection and an accessibility bridge read it. <code><a href="editor/kit/kit-context/kit-kit-context.html">kit_context</a></code> keeps one and clears it at every <code>begin_frame</code>; clearing keeps the capacity, so steady frames record without allocating. | [`kit::frame_record`](editor/kit/record/kit-frame-record.md)<br>[`kit::record_item`](editor/kit/record/kit-record-item.md) |
| [tokens.h](editor/kit/tokens.md) | The widget kit&#x27;s tokens: the names widgets draw with instead of values. A colour token is a colour role of the theme, one of the derived states (never authored: a hovered fill moves towards the side its content lies on and a held fill away from it, each as far as everything drawn on it stays readable and visibly apart from the others, the disabled content and edge are dimmed towards the panel, and the accent fill is accent darkened or lightened until <code>accentText</code> reads on it, hovered included) or a fixed constant (the axis colours, which no theme changes). A metric is one of the mockup&#x27;s sizes in pixels at 100 % (bar heights, control sizes, paddings, gaps and the radii, which scale with the theme&#x27;s <code>metrics.rounding</code>), a type role one of the twelve text styles and a fill token one of the chrome fills. <code>make_token_set()</code> resolves all of them for one theme at one scale; nothing here includes ImGui. | [`kit::accent_fill_colours`](editor/kit/tokens/kit-accent-fill-colours.md)<br>[`kit::content_contrast`](editor/kit/tokens/kit-content-contrast.md)<br>[`kit::state_steps`](editor/kit/tokens/kit-state-steps.md)<br>[`kit::token_set`](editor/kit/tokens/kit-token-set.md)<br>[`kit::tone_colours`](editor/kit/tokens/kit-tone-colours.md)<br>[`kit::type_spec`](editor/kit/tokens/kit-type-spec.md) |
| [views.h](editor/kit/views.md) | The kit&#x27;s data views: the tree view (the hierarchy), the grid view (thumbnails), the list view (the console&#x27;s log lines and the history&#x27;s entries), the table view (the Persist table) and the empty state. | [`kit::empty_state_parts`](editor/kit/views/kit-empty-state-parts.md)<br>[`kit::empty_state_props`](editor/kit/views/kit-empty-state-props.md)<br>[`kit::grid_tile`](editor/kit/views/kit-grid-tile.md)<br>[`kit::grid_tile_parts`](editor/kit/views/kit-grid-tile-parts.md)<br>[`kit::grid_view`](editor/kit/views/kit-grid-view.md)<br>[`kit::grid_view_events`](editor/kit/views/kit-grid-view-events.md)<br>[`kit::grid_view_props`](editor/kit/views/kit-grid-view-props.md)<br>[`kit::history_entry`](editor/kit/views/kit-history-entry.md)<br>[`kit::list_view`](editor/kit/views/kit-list-view.md)<br>[`kit::list_view_props`](editor/kit/views/kit-list-view-props.md)<br>[`kit::log_level_colours`](editor/kit/views/kit-log-level-colours.md)<br>[`kit::log_line`](editor/kit/views/kit-log-line.md)<br>[`kit::log_line_columns`](editor/kit/views/kit-log-line-columns.md)<br>[`kit::split_view`](editor/kit/views/kit-split-view.md)<br>[`kit::split_view_props`](editor/kit/views/kit-split-view-props.md)<br>[`kit::table_column`](editor/kit/views/kit-table-column.md)<br>[`kit::table_row`](editor/kit/views/kit-table-row.md)<br>[`kit::table_row_props`](editor/kit/views/kit-table-row-props.md)<br>[`kit::table_sort`](editor/kit/views/kit-table-sort.md)<br>[`kit::table_view`](editor/kit/views/kit-table-view.md)<br>[`kit::table_view::rows_grip`](editor/kit/views/kit-table-view-rows-grip.md)<br>[`kit::table_view_props`](editor/kit/views/kit-table-view-props.md)<br>[`kit::text_run`](editor/kit/views/kit-text-run.md)<br>[`kit::tree_drop`](editor/kit/views/kit-tree-drop.md)<br>[`kit::tree_row`](editor/kit/views/kit-tree-row.md)<br>[`kit::tree_row_parts`](editor/kit/views/kit-tree-row-parts.md)<br>[`kit::tree_select`](editor/kit/views/kit-tree-select.md)<br>[`kit::tree_toggle`](editor/kit/views/kit-tree-toggle.md)<br>[`kit::tree_view`](editor/kit/views/kit-tree-view.md)<br>[`kit::tree_view_events`](editor/kit/views/kit-tree-view-events.md)<br>[`kit::tree_view_props`](editor/kit/views/kit-tree-view-props.md) |
| [widget.h](editor/kit/widget.md) | The widget authoring API, used by the kit&#x27;s own widgets and by modules alike. Every widget has four parts: a props struct, a pure measure, a draw through a <code><a href="editor/kit/widget/kit-widget-scope.html">widget_scope</a></code>, and a free function that ties them together. | [`kit::disabled_scope`](editor/kit/widget/kit-disabled-scope.md)<br>[`kit::edit_result`](editor/kit/widget/kit-edit-result.md)<br>[`kit::id_scope`](editor/kit/widget/kit-id-scope.md)<br>[`kit::layout_guard`](editor/kit/widget/kit-layout-guard.md)<br>[`kit::layout_host`](editor/kit/widget/kit-layout-host.md)<br>[`kit::layout_state`](editor/kit/widget/kit-layout-state.md)<br>[`kit::state_preview_scope`](editor/kit/widget/kit-state-preview-scope.md)<br>[`kit::widget_options`](editor/kit/widget/kit-widget-options.md)<br>[`kit::widget_scope`](editor/kit/widget/kit-widget-scope.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Library shape

`engine/src/editor/CMakeLists.txt` declares two targets for the kit, both guarded by `CONJURE_BUILD_EDITOR`:

| Target | Declared as | Depends on |
|---|---|---|
| `conjure_editor_kit` (alias `conjure::editor_kit`) | `conjure_add_module(editor_kit ...)` | public `conjure::editor_core` (for `theme.h`); private `conjure::thirdparty::imgui` and `conjure::editor_kit_hooks` |
| `conjure_editor_kit_hooks` (alias `conjure::editor_kit_hooks`) | a plain static archive, declared before the editor libraries whenever the ImGui target exists | ImGui's include directories and compile definitions only, so it never links ImGui back |

The kit never sees `editor_context`: it takes a theme, a scale, and data. Like every engine library it is
whole-archived into `conjure_shared`, so the editor and every loaded module share one kit and one current kit context.
`conjure_editor_ui` depends on it publicly. Its sources are organised as follows:

| Part | Files under `engine/src/editor/kit/` | Notes |
|---|---|---|
| Core | `tokens.cpp`, `layout.cpp`, `record.cpp`, `paint.cpp`, `widget.cpp`, `input.cpp`, `kit_context.cpp`, `stock_style.cpp`, `edit_session.{h,cpp}`, `widget_look.{h,cpp}`, `shaded_line.{h,cpp}`, `action_list.h` | `widget_look.h` holds the state rules the widgets share; `shaded_line.h` draws a line in two literal colours mixed along it (the Scene view's fading grid); `action_list.h` is a scrolling list whose rows differ in height (the AI Session panel's transcript) |
| Widgets | `controls.cpp`, `fields.cpp`, `containers.cpp`, `popups.cpp`, `views.cpp`, `tree_view.cpp`, `list_view.cpp`, `table_view.cpp`, `grid_view.cpp`, `split_view.cpp`, `view_frame.{h,cpp}`, `colour_picker.cpp`, `colour_forms.{h,cpp}`, `gradient_stops.cpp`, `prompt_box.{h,cpp}` | `view_frame.h` is what the data views share: the scrolling child window, the list clipper, and the row look; `colour_forms.h` is the colour row the panels share, and `prompt_box.h` the box a prompt puts its content in |
| Catalogue | `catalogue.cpp` | one description per widget, as constant data |
| Icons | `icon_svg.cpp`, `icons.cpp`, `icon_fill.{h,cpp}`, `icons/<name>.svg`, `icons/embed_builtin_icons.cmake`, `builtin_icon_data.h` | the 65 built-in icons are embedded at build time into `generated/builtin_icon_data.cpp` in the build tree; `icon_fill.h` plans the fill of shapes with holes |
| Typography | `typography.{h,cpp}` and `text/` | private; `typography.h` is the contract between the kit core and the font code |
| Test-engine hooks | `imgui_test_hooks.cpp`, `item_probe.h` | the archive `conjure_editor_kit_hooks` |

No public kit header includes ImGui. `containers.h`, `icons.h`, `kit_context.h`, and `paint.h` forward-declare the
ImGui types they hold or take, which is why they are listed under `kit_only_exceptions` in
`tools/style_exceptions.json`.

`editor_layer` owns the editor's `kit_context`, declared before its `theme_applier`, which keeps pointers into it.
It attaches the context to the applier (`attach_kit`, and `set_typography` with the context's typography), makes it
current while the workspace draws (`kit::current_kit_scope`) and brackets that draw with `begin_frame` and
`end_frame`. The applier keeps the preview, the library revisions, and the font scheduling and hands the styling to
`kit_context::apply_theme`; [Themes in the UI](user-interface.md#themes-in-the-ui) describes that side.

### Tokens and the optional theme roles

`make_token_set(theme, uiScale)` in `tokens.cpp` resolves every token of one theme at one scale, and nothing in
`tokens.h` includes ImGui. The scale is `kit_scale(fonts.size, uiScale)`: `kit_font_size(fonts.size)` over
`KIT_BASE_FONT_SIZE` (13) times the UI scale, clamped to `MIN_KIT_SCALE` (0.25) to `MAX_KIT_SCALE` (6). The tokens
and the typography share that clamp, so the kit's text never parts from the sizes measured around it, and a theme
whose `fonts.size` is not a positive finite number draws at the metrics' base sizes.

| Kind | Enumeration | Resolved as |
|---|---|---|
| Colour token | `colour_token` | the theme's 30 colour roles, the status text (`chrome.status.text`), the derived states, and the fixed constants (`AXIS_X_COLOUR` `#ef5b4f`, `AXIS_Y_COLOUR` `#4fcf6a`, `AXIS_Z_COLOUR` `#4c8dff`, the two axis text colours, and the online dot) |
| Metric | `metric` | each size's base value at 100 % (`metric_base_value()`), times the scale and rounded to whole pixels (`LINE_WIDTH` and `OVERLINE` at least one pixel); radii times `metrics.rounding / MOCKUP_ROUNDING` times the scale, unrounded |
| Type role | `type_role` | one of the twelve text styles, described in [Typography](#typography) |
| Fill token | `fill_token` | the chrome fills: title, toolbar, status, and the Scene view's backdrop |

Token names are the theme file's spellings, which the icon parser reuses for `var(--name)` paints.

The derived states follow one state rule: under the pointer a fill moves towards the side its content lies on, and
held it moves away from it, each only as far as everything drawn on it keeps its contrast (`MIN_TEXT_CONTRAST` for
text, `MIN_ICON_CONTRAST` for an icon). `derive_state_steps` computes a family's hovered and held steps and keeps them
`MIN_STATE_STEP` (2 in CIEDE2000) from rest and from each other; the control, selected, play, persist, and error
families, the theme applier's stock selection look and the stock rows all go through it. `derive_accent_fill` lightens
or darkens `accent` until `ACCENT_FILL_TEXT` reads on it. The disabled tokens dim towards `panel` through
`colour_math::pull_back_mix` (the private `core/theme_colour_math.h`, the rule behind `readable_mix`): `DISABLED_TEXT`
keeps the contrast class `faint` has on each of `panel`, `head`, `sunken`, `control`, and the popup surface (`POPUP`,
which a disabled menu row lies on), and `DISABLED_LINE` stays `MIN_STATE_STEP` from `controlLine` and the surfaces under
it. The popup surface and its edge, the modal shade, the dimmed text, and the tree's drop line are derived the same way.
`tests/editor/kit/test_tokens.cpp` pins the derived values of every built-in theme.

Five roles of `theme_colours` exist for the kit and are optional in a theme file: `prefabSoft`, `prefabLine`,
`overlay`, `statusDim`, and `frame` (`theme_colour_role::optional`). A file written before they existed lacks them, so
`parse_theme` derives the missing ones from the theme's own colours with `derive_theme_roles`, never from the base
theme's values: `prefabSoft` is `panel` mixed `PREFAB_SOFT_MIX` towards `prefab` and pulled back until `strong`
reads on it, `statusDim` is the status text mixed towards the status fill and pulled back until it keeps
`MIN_FAINT_CONTRAST` on every colour of that fill, `overlay` is `sunken` at `OVERLAY_OPACITY`, and `frame` is `muted`.
`serialise_theme` writes the derived values, and a built-in file must list all five.

### The stock style, the canary, and the stock-item counter

`stock_style.cpp` holds `STOCK_COLOURS`, one row per `ImGuiCol` in ImGui's order. Two `static_assert`s hold the table
to `ImGuiCol_COUNT` and to ImGui's order, and a third holds the stepped header rows to their rest row. Each row is in
one `stock_group`:

- `PRIMITIVE` colours are drawn by ImGui's own primitives everywhere and take a token: text, windows, borders,
  separators and dock splitters, scrollbars, tab and title bars, the docking preview, selection, navigation, and the
  modal dim.
- `HIDDEN` colours are always transparent, such as child and table-row backgrounds, the resize grip, the border shadow, the
  tab overlines (the dock chrome paints its own) and the collapsed title (panels never collapse).
- `STOCK_WIDGET` colours are read only by ImGui's stock widgets, which the kit replaces. In the `CANARY` style they
  are `CANARY_COLOUR`, magenta with alpha 254; in the `COMPAT` style they take the nearest kit look.

Some rows record how ImGui actually reads its colours. `TitleBg` and `TitleBgActive` are `PRIMITIVE` in the tab-bar
colour because ImGui fills dock tab bars with them, floating ones during `NewFrame`, so they must be in the global
style before the frame starts. Dock splitters read `Border` at rest (`line2`) and `ResizeGripHovered` and
`ResizeGripActive` while hovered and held (`accent`), so only `ResizeGrip` is hidden. The docking preview's drop
boxes read `NavWindowingHighlight` (`accent`), and `DockingPreview` is `accent` at `DOCKING_PREVIEW_ALPHA` (0.625)
because ImGui multiplies it by 0.4 for the target area. `TextDisabled` is `faint`, the kit's hint colour. In
`COMPAT`, rows marked `readable` mix through `readable_mix` so that ImGui's one `Text` colour stays legible on them,
and `HeaderHovered` and `HeaderActive` are the hovered and held steps of `Header` (`stock_row_steps`).

`apply_stock_style(theme, uiScale, style, target)` replaces an `ImGuiStyle` with a fresh one: ImGui's defaults
scaled by the kit scale, the paddings, spacings, and indent multiplied by `density_factor` (0.75 for compact, 1 for
comfortable, 1.5 for spacious) and rounded, the window, child, popup, frame, and grab rounding at `metrics.rounding`
times the scale, square tabs without borders, no tab-bar line or overline, the scrollbar at the `SCROLLBAR` metric
and fully rounded, one-pixel dock splitters, and every colour from the table. Nothing of the old style survives.

`kit_context::apply_theme(theme, uiScale)` resolves the tokens at the UI scale, drops the cached icon meshes when the
tokens' scale changed and, when an ImGui context is current, writes the global style at the theme's own scale
(`GLOBAL_STYLE_UI_SCALE` is 1 in `kit_context.cpp`). That style serves stock widgets, which only a legacy module panel
draws, and whose fonts ignore the UI scale too, so their text and paddings agree; kit widgets size themselves from
the tokens. `set_stock_style` rewrites the global style the same way, so it changes colours only.

The global style is `DEFAULT_STOCK_STYLE`: `CANARY` in Debug builds and `COMPAT` in the others, where nobody looks
for the canary. A legacy module panel draws inside a scope that pushes `COMPAT` (`ui/module_compat.cpp`). The editor's
own surfaces draw inside a `stock_canary_scope`, which pushes the canary on every `STOCK_WIDGET` colour while
`canary_enabled()` holds, whatever the global style. The canary is on by default in Debug builds and tests turn it on.

`kit_context::end_frame()` counts canary vertices when the canary is enabled. It reads the draw lists drawn in this
frame only: those of windows begun in it (`window->Active`) and the foreground and background lists used in it
(`BgFgDrawListsLastFrame` equal to the frame count), because a list left alone still holds an earlier frame's
vertices, which were counted then. A vertex counts when its colour is the canary's and its alpha is neither 0 nor
255, so ImGui's fading of a disabled widget still counts. It logs one WARN per window the first time that window
shows the canary; a docked panel's window, whose name starts with the dock chrome's spacer glyphs, is named from its
`###` identity on. It returns a `canary_report`.

The stock-item counter tells which items a frame registered outside the kit. ImGui is built with
`IMGUI_ENABLE_TEST_ENGINE`, a public compile definition of `conjure_thirdparty_imgui` in `third_party/CMakeLists.txt`,
so every link that holds ImGui's objects must define its four test-engine hooks. The engine and renderer tests link
ImGui without the editor, so the hooks live in `conjure_editor_kit_hooks`, which the ImGui target links as an
interface dependency; the archive needs only ImGui's headers, so there is no cycle. The hooks forward each item to the
probe a test installs (`detail::install_item_probe` in `item_probe.h`) and do nothing otherwise. ImGui calls the item
hooks only while its context's `TestEngineHookItems` is set, so a frame without a probe pays one flag test per item.
`widget_scope` brackets its own registration with `detail::enter_kit_submission` and `leave_kit_submission`, so the
probe sees which items are the kit's (`item_event::insideKit`); window registrations come through the same hooks and
are flagged (`item_event::window`). ImGui registers no item for `ItemAdd` with id 0, so stock text such as `Text` is
invisible to the counter: the kit-only rule is what guards it.

### Painting

`painter` (`conjure/editor/kit/paint.h`) draws into one ImGui draw list with a kit context's tokens: fills (flat, or
the theme's linear and radial chrome fills through `paint_theme_fill`), strokes drawn inside a rectangle, dashed
outlines and lines, rings drawn outside a rectangle (the focus ring, the persisted mark), lines, dots and circles,
icons, text in a type role, and soft shadows. A `clip_scope` narrows what a painter draws to a rectangle, without
changing ImGui's hit testing. `painter::window()` paints into the current window's draw list with the current kit
context; it reads the window through `GetCurrentWindowRead`, never `GetWindowDrawList`, so painting right after
`Begin()` does not mark the window written and `IsItemHovered()` still answers for the title bar or tab. A painter
made without a kit context or a window draws nothing.

- **Exact edges.** Shapes are snapped to whole pixels. `ImDrawList::AddRect` strokes the path through the corners it
  is given moved half a pixel inwards (`ADD_RECT_INSET`), so the painter hands it corners that much further out: a
  one-pixel stroke covers exactly the edge pixel, and a one-pixel ring the pixel just outside. A level or upright
  line is filled as a rectangle, so it stays crisp.
- **Dashes.** `for_each_dash` counts the dashes of an edge by integer index instead of stepping a float along it, and
  writes only those inside the clip rectangle the draw list's next command takes (`_CmdHeader.ClipRect`), at most
  `MAX_DASHES_PER_EDGE` (32768) per edge, so a pathological dash or rectangle cannot write millions of vertices.
- **Fitted text.** `text_in` cuts a text with an ellipsis only when it measures more than `TEXT_FIT_TOLERANCE` (1/16 px)
  wider than its rectangle, because a rectangle measured for a text comes out a few ulps narrower at most UI scales. It
  cuts after the last character that fits, or with `text_cut::WORDS` after the last whole word (`whole_words_length`). A
  rectangle without width shows none of the text. `rect::empty()` is also true for a rectangle with an edge that is not
  finite.
- **Text.** Every text goes through the typography, which hands the source text to ImGui's log
  (`LogRenderedText`) when logging is on; the painter appends the same text to the frame record's item of the widget
  being drawn, never the private glyphs of a ligature.

### Icons

Icons are vector drawings in a strict SVG subset, parsed once, flattened once per pixel size into a mesh, and copied
into a draw list with an offset and a colour. `conjure/editor/kit/icons.h` declares the parser, `icon_registry` and
the limits; `icon_svg.cpp` holds the scanner and the parser, `icons.cpp` the flattening, the meshing, and the cache,
and the private `icon_fill.{h,cpp}` the plan for a fill with holes. `kit_context` owns the editor's registry
(`kit_context::icons()`) with the 65 built-ins registered, and `painter::icon` draws through it.

The built-ins are named by where they serve: `tool.*` (the toolbar's Select, Move, Rotate, and Scale, and
`tool.rect`), `space.global` and `space.local` (the toolbar's space toggle), `snap.magnet` (Snap) and `snap.grid`,
`play.*` (the play group), `view.*` (the Scene view's options strip: `view.orthographic`, `view.shading`
and `view.shading.occlusion`, `view.grid`, `view.bounds`, `view.physics`, `view.gizmos`, `view.icons`,
`view.info`, and `view.focus`), `persist.pin` and `persist.pin.outline`, `action.*` (`action.more` is the Inspector's
settings button), `asset.*` (the Assets panel's rows and tree, and `asset.problem`, the mark of a tile whose asset has a
problem), `tile.*` (the filled icons of its tiles, for the file types and for folders), and the `entity.*`,
`component.*`, `history.*`, and `window.*` icons, `check.tick`, `chevron.down`, and `search` of the rows, tabs, and
chrome.

**Parsing.** `parse_icon_svg(text)` is a strict scanner: attributes are quoted, entities and text content are refused,
and comments and an XML declaration are skipped. The root is `<svg viewBox="x y w h">`; the elements are `path`
(every command, arcs converted to cubics), `rect`, `circle`, `ellipse`, `line`, `polyline`, `polygon`, and `g`, whose
`transform` may only translate and scale. `fill`, `fill-rule` (`nonzero` or `evenodd`, `icon_element::fillRule`),
`stroke`, `stroke-width`, `stroke-linecap`, `stroke-linejoin`, `stroke-dasharray`, `fill-opacity`, and
`stroke-opacity` are inherited as SVG inherits them. `opacity` multiplies into
the fill and stroke opacity of the element and its descendants instead of compositing the group, so overlapping
shapes show darker where they overlap. A paint is `none`, `currentColor` (the colour the widget passes), `var(--name)`
(a colour token by its theme spelling) or a literal `#rrggbb`. Anything else is refused and reported by its element
path, such as `svg.g[0].path[1].stroke-miterlimit`; a malformed tag, or a count past its limit, stops the scan.

The limits keep a hostile file from exhausting the parser or the mesher:

| Limit | Value | Applies to |
|---|---|---|
| `ICON_MAX_GROUP_DEPTH` | 32 | nested `g` elements; a deeper group is reported and skipped without recursion |
| `ICON_MAX_ELEMENTS` | 1024 | elements in a file |
| `ICON_MAX_ATTRIBUTES` | 64 | attributes on one tag |
| `ICON_MAX_COMMANDS` | 4096 | path commands in one icon |
| `ICON_VIEW_BOX_MIN_SIZE`, `ICON_VIEW_BOX_MAX_EXTENT` | 0.001, 1e6 | the viewBox's size and extent |
| `ICON_MAX_PIXEL_SIZE` | 1024 | the drawn size; a larger or non-positive size draws nothing |
| `ICON_MAX_MESH_POINTS`, `ICON_MAX_MESH_VERTICES` | 4096, 32768 | one mesh at one size |
| `ICON_FILL_WORK_BUDGET` (private, `icon_fill.h`) | 4,194,304 (4 Mi) | the hole work of one mesh at one size, all its shapes together |
| `ICON_MAX_DASHES` | 1024 | dashes on one subpath; more strokes it solid |

Every point of a shape must lie inside the viewBox grown by its longer side on each side. A shape with a stroke may
have no stroke wider than that side and no dash that is not finite; a fill-only shape is not bounded by the width and
dashes it inherits, so SVG's initial stroke width does not refuse a small viewBox.

**Flattening.** `flatten` turns an element's commands into subpaths in pixels, per icon and pixel size. Cubics are
subdivided by Wang's formula at `ICON_FLATTEN_TOLERANCE` (0.25 px), with at most 64 chords per cubic, and points
within a thousandth of a pixel of the previous one are dropped (`push_distinct`). A subpath that is only a moveto is
neither filled nor stroked, as SVG draws it; one whose segments go nowhere, such as `M5 5z`, stays as a single point.

**Meshing.** The flattened shapes are drawn once, in white with the opacity as alpha, into a scratch `ImDrawList` on
the target list's shared data, with ImGui's own anti-aliased fills (`AddConcavePolyFilled`, each subpath first made
clockwise by its signed area, as ImGui's fringe expects) and strokes (`AddPolyline`).

- Joins are miters within SVG's initial miter limit of 4, a real bevel beyond it or for `bevel`, and a bevel plus a
  disc for `round` where the corner differs from the miter by more than the tolerance. A stroke that turns back on
  itself ends and starts again.
- Butt caps end at the points, square caps extend the ends by half the width, and round caps are discs. A
  single-point subpath shows its caps alone: a disc, a square, or nothing for a butt cap.
- Dashes are walked by distance along each segment. A single-point subpath is one zero-length dash, so it shows the
  same caps dashed or not.
- Discs go through `add_disc`: a regular polygon of `disc_sides(radius)` sides, enough that no side strays more than
  the tolerance from the circle, never fewer than 12, rounded up to a multiple of four so the disc reaches its radius
  on both axes, and at most 512. The radius is at least half a pixel, because ImGui drops a smaller circle.

**Fill rules and holes.** A filled element's subpaths form one region under its fill rule, `NONZERO` (SVG's initial
value) or `EVENODD`, so holes work by either rule and either winding. An element with at most one ring (a subpath of
three or more points), or with several rings and no hole, is filled subpath by subpath through ImGui's concave fill,
as above. Otherwise `plan_fill` (`icon_fill.h`) plans it:

1. If two rings cross, or one crosses itself (a shared vertex or a collinear touching edge is no crossing), the
   element is drawn as the union of its subpaths, each on its own.
2. Each ring's parent is the smallest ring holding a point just inside it. The winding just inside and outside each
   ring follows from its ancestors' directions, and the rule says which side is filled; a ring with the same state
   on both sides is no boundary and is dropped.
3. A boundary filled inside is an outer, and one filled outside is a hole of its nearest boundary ancestor. Outers
   without holes are still filled through ImGui's concave fill. Each outer with holes has its holes, by their largest
   x, bridged to a vertex of the outer they can see to their right, and the bridged polygon is cut into triangles by
   ear clipping, which tests only reflex vertices against each ear.
4. The triangles are written in ImGui's own layout for an anti-aliased fill, with a fringe outside the outer ring and
   into each hole; the bridges repeat indices and get no fringe.

Every unit of that work (a segment pair the crossing check tests, a containment test or an edge its winding test
walks, a vertex a bridge search or an ear test tests) is counted against one budget per mesh, one icon at one pixel
size with all its elements together: `ICON_FILL_WORK_BUDGET`. Past the budget, or with no ear left to cut, the plan
is refused and so is the icon at that size.

**The cache and drawing.** `icon_registry::draw` keeps the vertices, indices, and one run per paint for each icon and
pixel size. A draw copies them with a whole-pixel offset and the run's colour times each vertex's coverage:
`currentColor` takes the caller's colour, tokens and literals their own, and `icon_tint::CALLER` gives every run the
caller's colour (a disabled widget's content). The mesh holds atlas coordinates, so it is rebuilt when the draw
list's atlas changes, and `kit_context::apply_theme` drops every mesh when the scale changes. A mesh over the point or
vertex limit, or whose holes pass the work budget or cannot be cut into triangles, is cached as refused and draws a
crossed box in the error token with one WARN each time it is built. A name with no icon draws the same crossed box
and warns once per name.

### Typography

The typography bakes the twelve type roles into ImGui's font atlas, measures and draws text in them, and replays Fira
Code's contextual alternates for the code roles. Its files are private to the kit; the public face is `type_role`,
`type_spec` and `spec_of()` in `conjure/editor/kit/tokens.h`, and the font scheduling of
`conjure/editor/ui/theme_applier.h`.

| File | Holds |
|---|---|
| `typography.{h,cpp}` | `typography`: `rebuild` and `try_rebuild`, `font`, `measure`, `draw`, `cells`, `edit_cells`, `fitting_length`, the report |
| `text/font_loader.{h,cpp}` | finding a family's files and weights in font folders, and `check_font_data` |
| `text/baked_characters.h` | the 226 characters every role bakes: U+0020 to U+00FF, U+2026, and U+2192 |
| `text/latin_characters.h` | the characters added when a text first uses them (`ADDED_BLOCKS`), the invisible ones left out, and the widths of the spaces |
| `text/added_glyphs.{h,cpp}` | drawing those characters into the built atlas, and the room for them |
| `text/accents.{h,cpp}` | accents stored apart from their letter: composing them, or placing them by hand |
| `text/imgui_stb.h` | stb's rectangle packer and TrueType rasteriser, configured as ImGui configures them |
| `text/byte_reader.h` | big-endian reads that give 0 outside the data |
| `text/opentype_font.{h,cpp}` | an sfnt font owning its bytes: tables, metrics, advances, and the character map as stb_truetype selects it |
| `text/glyph_substitution.{h,cpp}` | one `GSUB` feature, checked and replayed |
| `text/code_ligatures.{h,cpp}` | a font's `calt` closure, the advance check, the private codepoints, and `shape()` |
| `text/ligature_atlas.{h,cpp}` | the alternates as custom glyphs of the atlas, and `predict_packing` |
| `text/shaped_run_cache.{h,cpp}` | the least-recently-used cache of shaped runs |

**The twelve roles.** Each `type_role` has a face, a weight, a size, and a line height at 100 % with `fonts.size` 13
(`spec_of`); a role without a line height of its own takes its font's:

| Role | Face and weight | Size | Line height | Used for |
|---|---|---|---|---|
| `CAPTION` | UI 400 | 11 px | 16 px | the status bar, footers, captions, overlay text |
| `BODY` | UI 400 | 12 px | the font's | rows, tabs, labels, text-valued fields |
| `CONTROL` | UI 500 | 12 px | the font's | buttons, menu items |
| `HEADING` | UI 600 | 12 px | the font's | panel and section headers |
| `TITLE` | UI 400 | 13 px | the font's | the inspector's entity name |
| `BADGE` | UI 400 | 10 px | 15 px | tab badges |
| `AXIS` | UI 600 | 10 px | the font's | axis tags, the view-axes letters |
| `MONO` | code 400 | 12 px | the font's | values, paths |
| `MONO_SMALL` | code 400 | 11 px | 16 px | the guid, stats and cursor chips, Persist paths |
| `LOG` | code 400 | 11.5 px | 19 px | console lines |
| `PAGE_TITLE` | UI 600 | 15 px | 20 px | the title of a settings window's page |
| `GROUP_CAPTION` | UI 600 | 11 px | 16 px | the caption over a group of pages |

**Baking.** `try_rebuild(theme, uiScale, fontFolders, rasterizerDensity, maxTextureSize)` needs a current ImGui
context and no open frame or locked atlas (`INVALID_STATE` otherwise; `rebuild` is the same without the result). It
fills the atlas in this order:

1. Fonts[0], the editor's UI font at `fonts.size`, and the font tagged `MONO_FONT_TAG` (`conjure-mono`), both at the
   theme's size without the UI scale, for the stock widgets of a legacy module panel drawn in `COMPAT`.
2. One font per role in `type_role` order, named with `ROLE_FONT_TAG`: the role's face (`fonts.ui` or `fonts.mono`,
   resolved as `resolve_theme_fonts` says, with one WARN naming every replacement), its weight from the family's
   Regular, Medium, and SemiBold files (a missing weight falls back to Regular with one WARN per typography and file,
   listed in `report().missingWeights`), at its size times `kit_scale(fonts.size, uiScale)`.
3. The code ligatures' alternates for `MONO`, `MONO_SMALL`, and `LOG`, reserved in a pass of their own once every
   role's font is in the atlas.
4. The dock chrome's zero-ink font (`CHROME_FONT_TAG`), whose spacer glyphs spell a docked panel's tab width in its
   window name.

Sizes are CSS pixels per em, as the mockup gives them. ImGui's size is the ascender-to-descender height, so a role is
added at `em x (ascender - descender) / unitsPerEm` from the `hhea` table, and ImGui's truncation of the size to whole
pixels when a font is added is undone by writing the exact size back before the atlas builds. The mono roles are
baked with `OversampleH` 1 and `PixelSnapH`, so every cell is a whole number of pixels wide.

**The texture limit.** The atlas is one texture, and a GPU refuses a texture larger than its `maxTextureDimension2d`;
without a font texture the editor would show no text at all. Every rebuild therefore foresees the texture ImGui will
allocate (`text::predict_packing`) and gives way, in this order, until it fits `maxTextureSize` on both sides, with one
WARN per step and typography:

1. the code ligatures' alternates are refused, and their roles draw plainly;
2. the rasteriser density drops a whole step at a time (4, 3, 2, then 1), so the text keeps its layout and loses
   sharpness on a display whose framebuffer is finer than its window;
3. the raster scale drops below the size (densities 1/2, then 1/4, `MIN_RASTERIZER_DENSITY`), so ImGui rasterises the
   glyphs smaller and draws them at their size;
4. ImGui's built-in font serves every role (`report().fellBack`), as when the atlas does not build at all.

`maxTextureSize` 0 counts as `DEFAULT_MAX_TEXTURE_SIZE` (16384). The built atlas is checked as well, since a builder
other than ImGui's stb_truetype one is not foreseen. `report()` says what the rebuild did: the files, sizes and
weights of the roles, the ligature state, the scale, the requested and used rasteriser densities, the limit, the
built texture's size, and whether it fell back.

**Characters added on demand.** A role's font starts with the baked characters. The other characters of `ADDED_BLOCKS`
(Latin script with its accents, everyday punctuation, currencies, arrows, mathematics, and the shapes logs use) cost
nothing until a text holds one. `measure`, `fitting_length`, `draw` and `draw_edit` add what their text needs before
they read an advance, so no width is measured without the glyph that is drawn, and the character shows in the frame
that first uses it. A widget author has nothing to do as long as the text goes through the typography. Text that
something else measures, as ImGui's text edit does, needs `prepare(role, text)` first; `edit_session` calls it.

- **Where a glyph comes from.** The role's own file, then Inter in the role's weight, then Fira Code Regular. One from
  the own file is the glyph ImGui's build would have baked, texel for texel. In a code role, one from another file is
  centred in the cell, or narrowed to it when it is wider, so columns stay columns.
- **What no file has.** A space becomes an empty advance of its width, and the non-breaking hyphen U+2011 a normal
  hyphen. Any other character draws as `?`, as do the invisible ones (`INVISIBLE_CHARACTERS`: zero-width and direction
  marks, which could disguise a name) and every other script.
- **Room.** Added glyphs go into free rows of the same texture. `make_room()`, between two frames, doubles its height
  when fewer than `MIN_FREE_GLYPHS` (500) average glyphs still fit or half of the free room is used, never past the
  texture limit. At the limit a new character draws as `?`, with one WARN. Inside a frame the texture keeps its size,
  because draw lists already hold its coordinates.
- **The upload.** `texture_revision()` counts the changes to the texture. `editor_layer` calls
  `theme_applier::upload_glyphs` after the last text of a frame, which has the renderer's backend upload the texture
  when the count moved.
- **A rebuild** drops the added glyphs, and the texts add them again.
- **Stock widgets.** ImGui measures and draws their texts alone, so nothing prepares them. While a legacy module panel
  is registered, `theme_applier::ready_glyphs` gives their two fonts every added character at once
  (`add_stock_characters`). Without such a panel those fonts hold the baked characters only.

**Accents stored apart.** A text can hold "e" and U+0301 in place of "é": macOS stores file names that way. Drawn as it
stands, the accent would land on the next letter, so the typography draws the one character the two are together, in
whatever order several accents were typed. An accent without such a character is placed on its letter by hand, and one
placed above an i or a j takes the place of the dot. A letter and its accents are measured and cut as one character. The
text itself never changes: copying, comparing and saving keep its characters. In a text field that holds such a text
the edit session draws it in place of ImGui; the caret still stops between a letter and its accent, and Backspace
removes the accent first.

`font(role)` returns the baked font only while the atlas is the current context's and still carries this
typography's stamp: every rebuild writes a process-wide serial into `ImFontAtlas::UserData`, so a rebuild by another
typography is noticed even when ImGui's allocator hands the new fonts the old addresses. Otherwise it returns
`nullptr`, so no caller draws with a dangling `ImFont *`. `release()` forgets everything; the theme applier calls it
from its context shutdown hook.

**Font files and their checks.** `text/font_loader.h` finds a family as `<Family>-Regular.ttf` or `<Family>.ttf`
(`.otf` alike) in the font folders in order, the family compared without spaces, hyphens, underscores, or ASCII letter
case: "Fira Code" is found as `FiraCode-Regular.ttf`. The Medium and SemiBold files are looked for only in the folder
of the chosen Regular file, so a family's weights always come from one place. `check_font_data` refuses a file, with
one WARN naming it, when it is not a font, is truncated, is a collection, has CFF outlines (stb_truetype walks CFF data
without bounds) or has no Unicode character map of format 4 or 12. It checks the table directory, the tables the
rasteriser reads at load (the em within `MIN_UNITS_PER_EM` 16 to `MAX_UNITS_PER_EM` 16384), and every glyph's
location: inside the glyph table, in order, and at least the 10-byte header for a glyph that is not empty. It computes
the glyph of every baked character as the rasteriser does and requires it below the glyph count. It does not read
outlines, so a file that passes is as safe to rasterise as ImGui's own baking of it, no more. A refused file gives way
to the family's next one, and files larger than `MAX_FONT_FILE_SIZE` (32 MiB) are not read.

**Code ligatures.** ImGui draws one glyph per character and has no shaping, and Fira Code builds its ligatures from
contextual alternates that keep every character one cell wide. The kit therefore maps a text's characters to glyphs
through the character map, replays the font's `calt` feature over them, and draws one codepoint per cell: the
character itself, or a private-use codepoint from 0xE000 under which the alternate is baked.

- `glyph_substitution::load` reads the `calt` feature under the DFLT script (latn when DFLT has none) and compiles the
  lookups it reaches: single substitution (type 1), chained contexts (type 6, formats 1 to 3) and extensions (type
  7) wrapping either. Every structure a replayed lookup reads is checked first; a failure is `INVALID_ARGUMENT` and
  the role draws plainly. Lookups outside the subset are skipped and listed in `skipped()`. Because offsets can alias
  one structure many times, loading spends at most `MAX_LOAD_WORK` (4 Mi units) and a replay at most
  `replay_work_budget(n)` (`REPLAY_WORK_PER_GLYPH` 4096 per glyph, at least `MIN_REPLAY_WORK`); a run that runs out
  draws plainly.
- `code_ligatures::build` takes the closure of the replayed single substitutions over the baked characters' glyphs,
  stopping once more alternates appear than the private use area holds, and refuses ligatures when any substitution in
  the closure changes its input's advance. Any proportional font named as the code font therefore gets none. Fira Code
  and JetBrains Mono 2.304 both keep every cell, pass the check, and shape (`test_code_ligatures.cpp` holds the bundled
  files to it).
- `shape()` replaces a literal private-use character an alternate is baked under with U+FFFD, so the role font never
  shows an alternate the text did not ask for. It leaves text that is not valid UTF-8 alone; `typography::cells`
  then masks it with ImGui's own UTF-8 decoder.
- `ligature_glyphs::reserve` adds each inked alternate as an `AddCustomRectFontGlyph` before `Build()` and refuses
  them all when one glyph box passes `MAX_ALTERNATE_EMS` (4 em) or `MAX_ALTERNATE_PIXELS` (4096) on a side, or when
  `predict_packing` finds that they would crowd out ImGui's own glyphs or pass the texture limit. After the build,
  `stbtt_MakeGlyphBitmap` fills each rectangle. A refusal is one WARN per typography and font file, naming the roles.

`text/imgui_stb.h` compiles `imstb_rectpack.h` and `imstb_truetype.h` as static functions of the file that includes it,
configured exactly as `imgui_draw.cpp` configures them. Only `ligature_atlas.cpp` and `added_glyphs.cpp` include it, so
the packing `predict_packing` foresees, the alternates' pixels and the added glyphs come from the same code as ImGui's.
stb's implementations are C, and their casts around the macros the header defines are C-style casts. GCC reports a
warning inside a macro expansion at the macro's definition, which is in this header rather than in the third-party one,
so it silences `-Wold-style-cast` for that block alone with `#pragma GCC diagnostic push` and `pop` under
`CONJURE_COMPILER_GCC`. Clang counts the expansions as the system header's and stays silent.

**Measuring and drawing.** `measure(role, text)` is the advance width and the role's line height; it never shapes,
because every alternate keeps its cell. `draw(list, role, pos, colour, text, clipWidth)` treats `pos` as the top-left
corner of the line box, centres the glyphs in it as CSS does and snaps the origin to whole pixels. With a clip width
and a wider text, `fitting_length` cuts it on whole characters before shaping and it ends in U+2026 (`...` in a font
without it). The mono roles draw `cells()`, which looks the run up in the `shaped_run_cache` (keyed by a 64-bit
FNV-1a hash of the text seeded by the role, holding the text so a collision is a miss) and shapes it on a miss into
the evicted entry's buffers; a hit allocates nothing. The source text, never the shaped cells, goes to ImGui's log. An
active text field draws `edit_cells()`, which keeps the ligature that holds the caret as plain characters.

**Scale and settings.** The theme applier schedules every rebuild;
[Themes in the UI](user-interface.md#themes-in-the-ui) gives the order. The rebuild runs at `editor_ui_scale()`,
`editor_rasterizer_density()`, and the applier's `font_texture_limit()` (the RHI device's `maxTextureDimension2d`,
lowered by `set_font_texture_cap`). The user setting
`codeLigatures` reaches the typography through `set_code_ligatures` every frame; it changes only whether `cells()`
shapes, and rebakes nothing. With the ligatures off the alternates stay baked, so masking still applies.

### Widget scopes and the edit session

Every widget follows the pattern of `conjure/editor/kit/widget.h`: a props struct, a pure
`measure(props, text_metrics)` that needs no ImGui, a `draw(widget_scope &, props)` that paints through the scope's
painter, and a free function that ties them together through `submit(key, props, widget_options)`.

`widget_scope` takes its rectangle from the current layout position (ImGui's cursor, or the current `layout_host`) or
an explicit one, calls `ItemSize` and `ItemAdd` with the key's id, runs `ButtonBehavior` for an interactive widget
(`ItemHoverable` for a passive one), records the widget in the frame record, and reports hovered, held, pressed,
focused, disabled, and visible; its destructor writes the final state and the tokens the widget named. It reads the
window with `GetCurrentWindowRead`. The scope still marks the window written through `SetCursorScreenPos` and
`ButtonBehavior`, which is harmless because by then its `ItemAdd` has made it the last item.

- **Disabled.** `ButtonBehavior` presses on a navigation activation whatever `ImGuiItemFlags_Disabled` says, so a
  disabled interactive scope never runs it: it runs `ItemHoverable` alone and clears the active id when the item was
  held as it became disabled.
- **Options as item flags.** `widget_options::allowOverlap` and `focusable = false` are pushed as item flags around the
  registration, so the passive hover test honours them too; `repeat` presses at ImGui's key-repeat rate, and
  `pressOnClick` presses when the button goes down.
- **Ids.** Keys hash like ImGui labels in the current id stack, so an interactive widget needs a key unique in its
  window, and an empty key on an interactive widget asserts. `widget_id("")` is 0. `id_scope(key)` asserts on an
  empty key; `id_scope(index)` pushes the hash of the index's bytes, so no index can spell `###`.
- **Looks.** A widget paints from `widget_scope::look()`, its real state plus what an open `state_preview_scope`
  shows, and acts on the real state, so a previewed widget never takes a click.

The edit session (`edit_session.h`, private) is the one text buffer the kit's fields share, owned by the kit context.
A field paints itself until it is activated; then ImGui's `TempInputText` edits `EDIT_BUFFER_SIZE` (1 KiB) bytes over
the field's whole rectangle with ImGui's own frame made invisible, and the session reports started, changed,
committed or cancelled. Only one item is active at a time, but a field drawn earlier in a frame can take the
activation from one drawn later: the displaced field's final text, with the text its edit started from, moves to a
one-slot pending commit that the field collects the next time it is drawn. A field's id is its hidden label's,
`##<key>` (`field_id`), because `InputTextEx` rehashes its label.

- A text longer than the buffer is cut on a UTF-8 boundary and edited read-only, so a cut text is never committed;
  a field with `text_field_props::unbounded` grows the buffer instead.
- A number field's drag is a session too: one slot holds the field being dragged and the value its drag started
  from, as a 64-bit float or a 64-bit integer, which Escape puts back. The session also notes the number the mouse
  holds, from the press on. `editor_layer` asks for it (`number_press`) and locks the pointer meanwhile, so a drag goes
  on past the edge of the screen, and the pointer is back where it was pressed when the button comes up.
- Given the typography and a mono role, the session draws the edit's text itself, shaped, at ImGui's text origin and
  scroll, with ImGui's own text and caret drawn transparent; the run of cells that holds the caret is drawn as plain
  characters, so typing `!`, `=`, `=` shows each step before it joins. It does the same in any role for a text with
  accents stored apart from their letters ([Typography](#typography)).
- Given the typography, the session has the glyphs of the text added before ImGui measures it: the buffer's before the
  edit runs, and those of a typed or pasted text in ImGui's edit callback.
- The session belongs to the ImGui context it began in and follows it through an `ImGuiContextHookType_Shutdown`
  hook: a context destroyed with an edit open forgets the edit, so a later context at the same address never
  receives it. The first call in another live context forgets the edit too and follows that context.

### Controls, fields, containers, and views

The state rules in `widget_look.h` are shared by every widget. `state_fills` picks a surface's fill, held over hovered
over rest: `framed_fills(tone)` for the control, accent, play, and persist families and the alert tones,
`GHOST_FILLS` for borderless controls and rows, `SUNKEN_FILLS` for a clear checkbox's box and a field-style dropdown,
and `ACCENT_FILLS`. A field's edge is `field_line`: accent while edited or held, then error, then persist, `faint`
under the pointer, otherwise `controlLine`. Disabled is one look for every tone: the control fill with a
`DISABLED_LINE` edge (neither for a ghost) and `DISABLED_TEXT` content, and a toggle or pin that is on keeps a plain
control fill (`disabled_fill`, `disabled_line`). The focus ring is one pixel of `FOCUS_RING` just outside a widget the
keyboard focused.

- **Controls** (`conjure/editor/kit/controls.h`, `controls.cpp`): buttons, icon buttons, toggles, the segmented
  control, the checkbox, the pin toggle, badges, dots, labels, separators, the dropdown, progress bars, and the
  sparkline. Interactive controls need a key; passive ones take none. The segmented control is a composite: a
  passive frame scope that never takes the hover (`detail::frame_options`), a `layout_guard`, then one toggle per item
  keyed by index. The checkbox's tick is the icon `check.tick`.
- **Fields** (`conjure/editor/kit/fields.h`, `fields.cpp`): text, search, number, vector, and angle fields, the enum
  and reference fields, the colour swatch, the colour field, the asset slot, and the path field. Fields are passive
  scopes that test the click and the navigation activation themselves, because `ButtonBehavior` would clear the active
  id on release and end the edit it started. The value is written only on a commit, and a drag's writes share the number
  `kit::drag_of_frame()` gives, so they are one undo step. Number fields edit the shortest text that reads back exactly
  and parse with `std::from_chars`, never ImGui's `TempInputScalar`; integer fields keep 64-bit integers throughout, and
  infinities and NaN are spelt `inf`, `-inf` and `nan`. A keyboard tweak (Space, then the arrows) is a drag, and Enter
  during it opens the text edit as the same transaction. A number field with `joinedLeft` paints its frame inside
  `shared_edge_clip`, so the control on its left (the toolbar's Snap button) keeps their shared column. A vector field's
  components lie 4 px apart (`GAP_VECTOR`), each a number field joined to its 15 px axis tag (`AXIS_TAG_WIDTH`), so an
  inspector's 211 px values slot gives three fields of about 52 px; `vector_field_props::persisted` marks the components
  a pin keeps one by one. A number with `number_field_props::rounded` shows at most three decimals at rest, as many as
  its field has room for (`rounded_number`), and an edit starts from its whole text. An asset slot's field shows
  `asset_slot_props::display` at rest (the inspector passes the asset's file name), or the value itself when the display
  is empty, as a reference field does, and an edit edits the value, never the display. Its square holds the icon of the
  asset's kind. A tile or row dragged from a view lands anywhere on it as one edit while the caller says it may
  (`takesDrop`); otherwise the slot tells the kit context why not (`refuse_drag`), and the drag's source shows that
  under the dragged name. With `asset_slot_props::actions` the slot also shows a preview, a button that asks for the
  caller's picker, and a Clear; the editor's picker is the private `ui/asset_picker.h`, which the Inspector,
  the material properties, and Project Settings share. The colour swatch opens the colour picker.
- **Colour rows.** `colour_field` is a vector field with a thin coloured line before each channel instead of a letter
  (`vector_tags::CHANNELS`), then the colour's swatch. The panels draw the same row through the private
  `detail::colour_row` (`colour_forms.h`) with a form: RGBA from 0 to 1, RGBA from 0 to 255, HSVA, hex, or one integer.
  The channels stay the value whatever the form. A cancelled drag puts the exact floats back, and a text typed over a
  value that changed meanwhile is refused. A field that takes colours brighter than white isn't shown as hex or as an
  integer, but its colour can be copied as either, at its own hue. The names of the forms, the row's menu that picks
  one, and the choice kept in the user settings are in `ui/copy_name_menu.h`.
- **Colour editors** (`conjure/editor/kit/colour_picker.h`): the colour picker edits 8-bit sRGB colours and float
  channels, past 1 where a field allows HDR, with a drag on its area or strips as one edit that Escape cancels; the
  gradient stop editor edits the Theme editor's chrome fills, two to four stops of a linear fill and two to three of
  a radial one.
- **Containers** (`conjure/editor/kit/containers.h`, `containers.cpp`): the viewport bars and the screen, the toolbar
  strip with its groups, the status strip, the panel shell with the dock chrome, the property containers, and the
  overlay cards, banners, and picture. A `toolbar_strip` is the kit's `layout_host` while it is open, and its spacers
  share the free space from the last frame's totals, kept in the window's state storage: the kit's one
  previous-frame cache, so a centred cluster lands one frame after a width change and the items after the first spacer
  are hidden in a strip's first frame. A `SEGMENTED` group's track is painted under its widgets through a draw-list
  splitter the kit context lends out per nesting depth. A `status_strip` is declarative: its segments are data,
  arranged by the pure `arrange_status()` when it closes. The `panel_shell` and the dock chrome begin each panel's
  window as `<spacers>###<registry name>` in the chrome font, so ImGui's docking keeps its behaviour while the kit
  paints every tab, header, and overline at the end of the workspace draw.
- **Document state.** `panel_shell::set_subject` gives the body and its scrolling content an ID scope
  for the document on display. In a read-only Inspector, `property_section_props::checkDisabled`
  locks only the checkbox. The header still folds.
- **Property containers.** A `property_grid` holds `property_section`s, which hold `property_row`s and
  `property_group`s. A `property_row` arranges a status column, the label `GAP_ROW` after it, and the values after
  half of `GAP_ROW`, the divider's line and `PAD_CONTROL`. In a 340 px Inspector the defaults are 11, 78, and 211 px. A
  [resizable grid](editor/guides/widget-kit.md#property-rows) gives each section its own label width, resolved before
  its first row is laid out, so each section's rows follow its own drag. The row hosts the widgets in its values and
  takes its marks from `row_marks`. Each row reserves its status column in edit and in play, so labels stay aligned and
  the row needs no pin slot at its end. The column shows a filled `persist.pin` for `PINNED` or `COVERED` and an outline
  `persist.pin.outline` for `PARTIAL`. A `COVERED` pin is passive. With `row_marks::pin` set to `OFF`, the column shows
  the play change dot if `changedByPlay` is set and stays blank otherwise. While the pointer is on a `pinnable` row
  whose pin is `OFF`, the column offers the outline pin in the dot's place instead: faint, muted under the pointer, out
  of the keyboard's way, and tipped by `pinLabel` with `changeLabel` under it on a changed row. It stays while it is
  held, wherever the pointer goes, so the release still counts as its press.
  Alt + left click pins a `pinnable` row as well. The row claims
  the left button in its constructor, before its values are submitted, so they start no edit, drag, or popup, and
  `pin_pressed()` reports the click with `alt_pin_at()` giving its point (a vector's component is found from it). A
  `property_group` does the same for a whole struct or list without toggling. A section's header shows its pin at its
  right edge while the grid has `property_grid_props::pinColumn` (pins exist: play). `property_row_props` holds
  `label`, `hint`, `valuesHint`, `marks`, `pinLabel`, `changeLabel`, `lines`, `readOnly`, `mixed`, `valueClicks`,
  with which Shift + right click and Shift + left click on the row ask to copy the value and to paste over it, and
  `pasteScope`, the owner that a paste click must be pressed and released over.
- **A cut property label.** A row's or a group's label is one line, cut after the last character that fits. While the
  pointer rests on the slot of a cut one, the private `detail::reveal_label` shows it whole in place. It draws in a
  window of its own with ImGui's tooltip flag and no inputs, so the window lies over every panel, no panel's clip cuts
  it, and it never takes the pointer. The frame record holds it as an `OVERLAY` keyed `LABEL_REVEAL_KEY`. The row's hint
  goes through `detail::show_tooltip_clear_of`, which places the tooltip under that window, or above it at the display's
  bottom.
- **Popups** (`conjure/editor/kit/popups.h`, `popups.cpp`): the menu bar, menus and submenus, menu items, context menus,
  popup menus, the popup list with its optional search, modal dialogs, and the tooltip. They live on ImGui's popup stack
  and keep its keyboard navigation, menu-bar hopping, aim triangle, and Escape handling, while the kit alone draws them.
  Keys hash as ImGui labels, so a menu item has the id ImGui's `MenuItem` would give the same label. A tooltip shows by
  the tooltip rule (`kit_context::tooltip_allowed`): after ImGui's delay with the pointer resting, or for the keyboard's
  focus only after a navigation key moved it there, and never while the item is held, a mouse button is down, or the
  pointer has not moved since a popup closed or a press. The editor's questions and messages are one class above the
  kit, `ui::prompt`, which draws on a modal dialog ([Prompts](editor/guides/widget-kit.md#prompts)).
- **Prompt options.** The editor passes `ui::prompt_option::detail` to the popup list. A disabled
  choice can show its reason alongside its name.
- **Data views** (`conjure/editor/kit/views.h`): the tree view, grid view, list view, table view, and empty state. A
  view opens a scrolling child window and submits only the rows ImGui's list clipper shows; the caller owns the
  data, draws the rows the view asks for by index, and applies the events the view reports. A keyed tree keys its rows
  by the caller's identity, so a drag or rename follows its row when rows above it change. A `tree_row`'s trailing
  parts, from the row's end inwards, are an optional open arrow, the 6 px change dot, the 11 px pin
  (`pinned`, `persist.pin` in persist), a count, and a badge. With `markers`, `arrange_tree_row` reserves the
  dot and pin columns even when empty. A non-empty `openHint` supplies the arrow's tooltip. Clicking the
  arrow or pressing Ctrl+Enter raises `events().open`. Every view scrolls under the kit's overlay scrollbar,
  and steady frames allocate nothing.
- **Input** (`conjure/editor/kit/input.h`): the pointer and the keyboard as the current frame sees them, for surfaces
  that read more than a `widget_scope` reports, such as the Scene view's camera drags. `leave_input_to_engine()` gives
  the next frame's events to the engine; `kit::shortcut` claims a key route.
- **Layout and record.** `conjure/editor/kit/layout.h` is the pure layout core: `rect` and `row_layout`, whose slots
  are `FIXED`, `FILL`, or `FIT`, held in place up to `MAX_ROW_SLOTS` so a steady frame lays out without allocating.
  `conjure/editor/kit/record.h` is the frame record: every kit widget of a frame in submission order, with its kind,
  id, key, rectangle, state, tokens, and source text. `kit_context` clears it at every `begin_frame`, keeping its
  capacity.
- **Catalogue.** `conjure/editor/kit/catalogue.h` describes every kit widget as constant data: its C++ name, version,
  record kinds, props with their kinds, defaults and flags, events, children, a summary, and an example
  (`widget_catalogue()`, `find_widget_desc`, `find_prop`).

### The Widget gallery

`widget_gallery_panel` (`ui/panels/widget_gallery_panel.cpp`, registry name `widget_gallery`) is a built-in panel in
`conjure_editor_ui`, closed by default and opened from Window > Widget gallery. It shows every widget of the kit in
every state the kit derives, in the current theme, so each state can be reviewed in each theme. It draws
with the kit alone inside a `stock_canary_scope`, and draws nothing without a current kit context.

- A theme row's dropdown opens a menu of every built-in theme, the shown one checked; a row switches the active theme
  by sending `editor.theme.set` through the dispatcher, as the Theme editor's Set active does.
- Each section is a table with a row per widget or variant and a column per state: rest, hovered, held, focused and
  disabled. The rest column holds live widgets; the hovered, held, and focused columns use a `state_preview_scope` and
  the disabled column a `disabled_scope`.
- Each section opens a file-local `gallery_section`, which holds an `id_scope` for the whole body, so two sections'
  widgets never share an ImGui id.
- The sections are drawn from the widget catalogue: `widget_gallery_panel::sections()` names the catalogue widgets
  each section shows, and every catalogued widget except the frames the gallery is drawn in (`FRAME_WIDGETS`) appears
  in one section. A section title's tooltip lists its widgets' names and summaries.

The gallery's sections are also the subjects of the kit's goldens ([Testing](#testing)).

### Surfaces and the kit-only rule

Every editor surface draws with the kit: the toolbar, the status bar, the menus and dialogs, the start screen, every
built-in panel, and the dock chrome. A module panel registered through `kit_panel_desc` draws with the kit too; only a
legacy `panel_desc` panel receives the raw ImGui context, and it draws in `COMPAT`.

The kit-only rule of `tools/check_style.py` (rule `kit-only`, class `kit_only_rule`) keeps it that way. It covers
every C++ source under `engine/include/conjure/editor/`, `engine/src/editor/`, and `editor/`, and denies by default:

- no include of an ImGui header (any `imgui*.h`, `imconfig.h`, `imstb_*.h`, or `ImGuizmo.h` that is no repository
  header);
- no include through a macro, which the rule cannot follow;
- no include, quoted or in angle brackets, of a repository header that reaches ImGui through its own includes,
  resolved as the compiler resolves it (a quoted include next to the including file first, then under
  `engine/include` and `engine/src`). `reach_of_imgui` searches breadth first, so a finding names the shortest chain;
- no ImGui name in the code: `ImGui::`, an `Im`-prefixed type such as `ImVec2`, or an `IM_` or `IMGUI_` macro.
  Comments, string literals, and the text of raw string literals do not count.

The files that must reach ImGui are listed under `kit_only_exceptions` in `tools/style_exceptions.json`, each with
its reason: the kit's own sources (the folder entry `engine/src/editor/kit/`), its four public headers that
forward-declare ImGui types, the workspace's layout file (`ui/editor_workspace_layout.cpp`, ImGui's DockBuilder and
ini settings), the gizmo bridge to ImGuizmo, `imgui_frame_scope`, the theme applier, and `ui/module_compat.cpp`. An
entry is a normalised repository-relative path of a C++ source, or a folder ending in `/`, inside the rule's folders
and not under another entry; anything else is a usage error. A whole-repository run reports an entry that matches no
checked file and one whose files no longer reach ImGui, so the list stays as small as the code allows. Helpers the
panels share without ImGui live in `ui/ui_common.h` and `ui/ui_forms.h`. The rule's self-test is
`tools/tests/test_check_style.py` (CTest `style.check_tool`).
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
The kit is main-thread only. Every widget, container, popup, and view runs inside an ImGui frame and window with a
current kit context; the free functions read the context `kit::current()` returns. In the editor that is the ImGui
context of the engine's `imgui_layer`, and the kit context is the one `editor_layer` owns: `editor_layer::on_imgui`
makes it current with a `current_kit_scope`, calls `begin_frame`, draws the workspace, and calls `end_frame`, all inside
the frame `imgui_layer` opened. Modules reach the same kit context through `conjure_shared`, and the editor calls a
module's kit panel or drawer only while it draws that module's panel or row.

> [!WARNING]
> The typography rebuilds the font atlas only outside an ImGui frame, because the atlas is locked inside one. The
> theme applier calls `load_fonts` from `editor_layer::on_attach` and `on_frame_end`, so a scale or theme change
> shows the new tokens in the frame it is applied and the new glyphs from the next frame.

State that belongs to one ImGui context follows that context through `ImGuiContextHookType_Shutdown` hooks: the edit
session forgets an edit whose context was destroyed, and the theme applier releases the typography's fonts. A
typography's fonts belong to the atlas they were baked into, and `font()` returns `nullptr` once another context is
current. A `project.open` restart brings a new ImGui context, a new `editor_layer`, and a new kit context.

The test-engine hooks forward to a process-wide probe pointer, so a test installs a probe on the main thread only.
`widget_catalogue()` and the stock colour table are constant data, safe to read from any thread.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
**A kit widget.** A widget in the kit or in a module follows the pattern of `widget.h`:

1. a props struct with what to show, its state included (the caller owns the state and the widget reports the press);
2. a pure `measure(props, text_metrics)` that returns its size, so layout is tested with `fixed_text_metrics`;
3. a `draw(widget_scope &, props)` that paints through `scope.paint()` in tokens only (`colour_token`, `metric`,
   `type_role`, `fill_token`), reading its state from `scope.look()`;
4. a free function that calls `submit(key, props, widget_options{...})` and returns what happened.

A composite opens a passive frame scope and a `layout_guard`, then submits its parts under an `id_scope`. A new widget
in the kit also gets a `widget_desc` in `catalogue.cpp`, a row in a Widget gallery section, cases in
`tests/editor/kit/test_<header>.cpp`, and new golden references for the sections it changes.

**Module panels, icons, and drawers.** `conjure/editor/kit_panel_desc.h` holds the three records a module registers
with `module_registrar::register_extension`:

| Record | Extension point | What the editor does with it |
|---|---|---|
| `kit_panel_desc` | `editor.kit_panel` | registers the panel as `<module>.<name>`, the identity of its window and its key in the saved layout; calls `draw(kit::panel_shell *, userData)` every frame the window shows its contents, inside a `stock_canary_scope` |
| `kit_icon_desc` | `editor.kit_icon` | adds the SVG to the kit's icon registry while the module is loaded. An SVG the kit refuses, or a built-in icon's name, is left out with a WARN. An icon without a name or an SVG, one the module names twice, or one named as another attached module's icon fails the module's attach with `REGISTRATION_CONFLICT` |
| `kit_drawer_desc` | `editor.kit_drawer` | draws the values of one reflected type in the property row the inspector opened, with `draw(kit::property_row *, core::json::document *, userData)` |

The editor's module consumer copies each record at attach, its texts into strings of its own, removes it on detach
and makes it again when a module reloads. Module code never receives the ImGui context and cannot restyle a kit
widget. The legacy `panel_desc` record still loads and draws in `COMPAT`, and the consumer reports it as deprecated
once per attach. Around every module panel's draw the stock items it submits are counted. The records forward-declare
the kit's types, so they stay in `editor_core`, which builds without ImGui.

**Icons at run time.** `icon_registry::add(name, svg)` registers a parsed icon (`ALREADY_EXISTS` for a taken name);
built-in icons are files in `engine/src/editor/kit/icons/` listed in `CONJURE_EDITOR_ICON_FILES`.

**Tokens and roles.** A new colour token is added to `colour_token`, `make_token_set`, and `to_string`; a new theme
role is added to `theme_colours` and `theme_colour_roles()`, optional only when it can be derived as the five
optional roles are.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
The kit's tests are part of `conjure_editor_tests` (label `editor`), in suites named `editor/kit/...`. Where they
live, how they run headless, and how they are labelled is described in
[Editor and widget kit tests](../development/testing-and-benchmarks.md#editor-and-widget-kit-tests); this section
says what each part of the kit is held to.

- **Pure code.** `test_tokens.cpp` checks the derived states of every built-in theme and of user themes at their
  limits, and the sizes at 100, 125, 150, and 200 %; `test_layout.cpp` checks `row_layout` and its track lists;
  `test_containers.cpp` holds `arrange_property_row` to the inspector's row at 340 px (11, 78, and 211 px at x 10,
  27, and 119); `test_icons.cpp` parses the SVG subset and every refusal by its path, and fills holes under both fill
  rules; `test_record.cpp` checks the frame record and its allocation gate;
  `test_catalogue.cpp` reads the public headers to hold the catalogue to the widgets' declarations.
- **Headless frames.** `tests/editor/kit/support/kit_test_support.h` gives a `kit_test_frame` (an ImGui context, a
  current kit context with a theme applied, one window per frame), `kit_probe_scope` (the stock-item counter's probe),
  draw probes over a draw list (`count_vertices`, `vertex_bounds`, `canary_vertices`), `rasterise_last_frame`, which
  rasterises the frame with `soft_raster`, and keyboard input. The widget, container, popup, and view cases measure
  against the metrics' base sizes, drive states through the pointer and the keyboard, check `edit_result` sequences,
  read painted pixels back for exact edges, and require steady frames without allocations, no canary vertex, and no
  stock item.
- **Typography.** `tests/editor/kit/text/` covers the private font code. `ligature_test_font` builds a TrueType font
  with `GDEF` and `GSUB` from the public specification, so a case can compose damaged or hostile tables, and
  `bundled_font_support` reads the bundled fonts next to the test executable. `test_typography.cpp` checks every
  role's face, weight, size, and line height, shaped runs against plain ones, and each step the texture limit takes;
  `test_ligature_atlas.cpp` checks `predict_packing` against ImGui's own build. `test_added_glyphs.cpp` draws every
  everyday Latin character in every role, compares added glyphs with baked ones texel by texel, and fills a texture
  to its limit; `test_accents.cpp` checks how letters and accents compose.
- **Conformance.** The cases tagged `[kit_conformance]` sweep every widget family, panel, menu, dialog, and the dock
  chrome for canary ink and stock items in all 15 built-in themes at 100 and 150 %, and include the stock colour
  table's cases and the reverse pass; see [Conformance](../development/testing-and-benchmarks.md#conformance).
- **Goldens.** The `[kit_visual]` cases render every Widget gallery section and the default layout on the CPU in the
  six original themes at 100 and 150 % and compare them with lossless JPEG XL references in
  `tests/editor/data/kit_golden/`. Each default-layout render is written to the test output twice from one capture:
  `render.png`, masked as it is compared, and `review.png` beside it, unmasked, which shows what the editor really
  draws and is the image reviewed and approved. Running them, reading their failures, and regenerating the
  references are described in [Widget kit goldens](../development/testing-and-benchmarks.md#widget-kit-goldens).

```
ctest -L kit_conformance
bin/conjure_editor_tests -ts="editor/kit/*"
```
<!-- doc-content:testing:end -->
