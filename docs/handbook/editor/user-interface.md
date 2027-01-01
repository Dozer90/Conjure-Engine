---
kind: component
---

[Editor](../editor.md)

# User Interface
<!-- doc-template:component -->

|---|---|
| Type | Component |
| Implementation | `conjure::editor_core`, `conjure::editor_ui` |
| Namespace | `conjure::editor` |
| Include Folder Path | `engine/include/conjure/editor` |
| Source Folder Path | `engine/src/editor` |

<!-- doc-content:purpose:start -->
The editor's graphical interface: the workspace that `conjure_editor_ui` draws in the editor window (the menus, the
toolbar, the docked panels, the status bar and the start screen), the Scene and Game pictures, play-mode persist and
themes as the panels show them, and the `editor_core` services the panels work with: selection, the editor camera,
picking, screenshots, the console buffer and property editing. Everything here draws with the
[Widget Kit](widget-kit.md), which has a page of its own; [Editor Architecture](editor.md) places the component in
the application.
<!-- doc-content:purpose:end -->



## Headers

| File | Description | Provides |
|---|---|---|
| [ai_session_panel.h](editor/ui/panels/ai-session-panel.md) | The AI session panel, drawn with the widget kit alone: an in-process agent session through the protocol server&#x27;s loopback transport, for trying the protocol from inside the editor. | [`ui::ai_session_panel`](editor/ui/panels/ai-session-panel/ui-ai-session-panel.md)<br>[`ui::transcript_line`](editor/ui/panels/ai-session-panel/ui-transcript-line.md) |
| [asset_browser_panel.h](editor/ui/panels/asset-browser-panel.md) | The asset browser, drawn with the widget kit: a tree of the project&#x27;s folders (<code><a href="editor/kit/views/kit-tree-view.html">kit::tree_view</a></code>) beside what the open one holds, its folders first, then its primary assets, as a list (<code><a href="editor/kit/views/kit-table-view.html">kit::table_view</a></code>: Name in the code font, Type, Status; Type and Status resizable by the grips before them (their leading edges; Name takes what they leave), a double click on one giving it its width back) or as tiles (<code><a href="editor/kit/views/kit-grid-view.html">kit::grid_view</a></code>), a divider between the two that drags (<code><a href="editor/kit/views/kit-split-view.html">kit::split_view</a></code>), under a tool strip with the filter, List and Tiles, the file to import and Import; all through asset.*, <code>prefab.instantiate</code> and <code>script.open</code>, with scenes opened through the workspace (<code>scene.open</code> behind its unsaved-changes question). | [`ui::asset_browser_panel`](editor/ui/panels/asset-browser-panel/ui-asset-browser-panel.md)<br>[`ui::asset_browser_panel::asset_row`](editor/ui/panels/asset-browser-panel/ui-asset-browser-panel-asset-row.md)<br>[`ui::asset_browser_panel::folder_row`](editor/ui/panels/asset-browser-panel/ui-asset-browser-panel-folder-row.md)<br>[`ui::asset_browser_panel::listed_asset`](editor/ui/panels/asset-browser-panel/ui-asset-browser-panel-listed-asset.md)<br>[`ui::asset_browser_panel::worded_title`](editor/ui/panels/asset-browser-panel/ui-asset-browser-panel-worded-title.md)<br>[`ui::properties_request`](editor/ui/panels/asset-browser-panel/ui-properties-request.md) |
| [asset_properties_panel.h](editor/ui/panels/asset-properties-panel.md) | Declarations for <code><a href="editor/ui/panels/asset-properties-panel/ui-asset-properties-panel.html">asset_properties_panel</a>.h</code>. | [`ui::asset_properties_panel`](editor/ui/panels/asset-properties-panel/ui-asset-properties-panel.md) |
| [console_buffer.h](editor/console-buffer.md) | The console ring: 65,536 entries and 16 MiB of text fed by a log sink that may be called from any thread, read on the main thread by the console panel, the <code>log</code> event and the <code>console.read</code> command. The mutex is never held across an allocation: the text ring is preallocated. | [`console_buffer`](editor/console-buffer/console-buffer.md)<br>[`console_buffer::entry`](editor/console-buffer/console-buffer-entry.md)<br>[`console_query`](editor/console-buffer/console-query.md)<br>[`console_record`](editor/console-buffer/console-record.md) |
| [console_panel.h](editor/ui/panels/console-panel.md) | The Console: per-user Levels and Group duplicates, a search, Auto-scroll and Clear. Keep matching sequence numbers in arrival order. A repeat moves its group to the latest occurrence. Only arrivals, evictions and filter or grouping changes update the row index. Steady frames read the visible rows by number and allocate nothing. The tab&#x27;s badge still counts the warnings and errors since the last clear. | [`ui::console_panel`](editor/ui/panels/console-panel/ui-console-panel.md) |
| [editor_camera.h](editor/editor-camera.md) | The editor viewport camera: lives in core so <code>view.pick</code>, <code>view.set_camera</code> and <code>view.focus</code> work headless. An orbit camera (position, target, up) with perspective or orthographic projection; the reverse-Z convention of the renderer is used for the projection matrix so gizmos and picking agree with what the renderer draws. As in the renderer, Far is a distance from the camera in perspective, and an object that reaches across it is drawn whole; an orthographic view measures it straight ahead and cuts there. | [`editor_camera`](editor/editor-camera/editor-camera.md)<br>[`editor_camera::axis_turn`](editor/editor-camera/editor-camera-axis-turn.md)<br>[`editor_camera::flight`](editor/editor-camera/editor-camera-flight.md) |
| [editor_icon.h](editor/ui/editor-icon.md) | The editor&#x27;s window icon (docs/handbook/brand.md): the official Conjure logo in the Midnight accent, compiled into <code>editor_ui</code> as one <code>PNG</code> per size by tools/generate_brand_icons.py. On Windows the executable also carries the icon as its <code>GLFW_ICON</code> resource, so Explorer, the taskbar and the first frame show it before the layer attaches. |  |
| [editor_layer.h](editor/ui/editor-layer.md) | The engine layer that draws the editor: <code>on_update</code> refreshes the panels&#x27; caches, <code>on_imgui</code> draws the workspace inside the frame the engine&#x27;s <code><a href="../engine/engine/imgui-layer/imgui-layer.html">imgui_layer</a></code> opened. It is pushed after <code><a href="../engine/engine/imgui-layer/imgui-layer.html">imgui_layer</a></code> by the executable through <code><a href="editor/editor-application/editor-application.html">editor_application</a></code>&#x27;s layer factory, and a <code>project.open</code> restart brings a new one over a new ImGui context. | [`ui::editor_layer`](editor/ui/editor-layer/ui-editor-layer.md) |
| [editor_panel.h](editor/ui/editor-panel.md) | Panels: one ImGui window each, drawn by the workspace every frame while open. Panels own only UI state and submit <code>command_requests</code> through the context&#x27;s dispatcher. The registry lists the built-in panels and the ones loaded modules provide: a <code><a href="editor/kit-panel-desc/kit-panel-desc.html">kit_panel_desc</a></code>&#x27;s draws with the kit through the panel&#x27;s shell, inside a <code><a href="editor/kit/kit-context/kit-stock-canary-scope.html">stock_canary_scope</a></code> as every migrated panel; a legacy <code><a href="editor/panel-desc/panel-desc.html">panel_desc</a></code>&#x27;s receives the raw ImGui context and draws in <code>COMPAT</code>, its stock widgets in the kit&#x27;s nearest look. Around either draw the stock items the module submits are counted and noted in the module consumer (<code>module.list</code>). | [`ui::editor_panel`](editor/ui/editor-panel/ui-editor-panel.md)<br>[`ui::panel_descriptor`](editor/ui/editor-panel/ui-panel-descriptor.md)<br>[`ui::panel_registry`](editor/ui/editor-panel/ui-panel-registry.md) |
| [editor_ui_host.h](editor/editor-ui-host.md) | The UI side of the editor, registered on the <code><a href="editor/editor-context/editor-context.html">editor_context</a></code> by the attached UI layer. | [`editor_ui_host`](editor/editor-ui-host/editor-ui-host.md) |
| [editor_workspace.h](editor/ui/editor-workspace.md) | The workspace: what the editor window shows. | [`ui::editor_workspace`](editor/ui/editor-workspace/ui-editor-workspace.md)<br>[`ui::editor_workspace::attach_target`](editor/ui/editor-workspace/ui-editor-workspace-attach-target.md)<br>[`ui::editor_workspace::panel_instance`](editor/ui/editor-workspace/ui-editor-workspace-panel-instance.md)<br>[`ui::editor_workspace::pending_action`](editor/ui/editor-workspace/ui-editor-workspace-pending-action.md)<br>[`ui::editor_workspace::play_front`](editor/ui/editor-workspace/ui-editor-workspace-play-front.md)<br>[`ui::editor_workspace::play_return`](editor/ui/editor-workspace/ui-editor-workspace-play-return.md)<br>[`ui::editor_workspace::script_diagnostic`](editor/ui/editor-workspace/ui-editor-workspace-script-diagnostic.md)<br>[`ui::editor_workspace::script_location`](editor/ui/editor-workspace/ui-editor-workspace-script-location.md)<br>[`ui::menu_request`](editor/ui/editor-workspace/ui-menu-request.md) |
| [export_dialog.h](editor/ui/panels/export-dialog.md) | The export dialog: the output directory, the <code>project.export</code> command and the progress events it emits. An export is always a Distribution export, so there is no configuration to choose. Each dialog owns its export&#x27;s state; the event client and the sinks it registers are released when the export completes or the dialog is destroyed, whichever comes first. It is drawn with the widget kit alone. The form becomes the running export&#x27;s steps in place, each with what it logged. The window keeps one height from the export&#x27;s first frame to its last. An export that a client of the AI protocol started is shown the same way. A folder that holds an exported game is replaced only after a question: the command refuses it first and names it, and Replace sends the command again with &quot;overwrite&quot;. | [`ui::export_dialog`](editor/ui/panels/export-dialog/ui-export-dialog.md)<br>[`ui::export_dialog::step_row`](editor/ui/panels/export-dialog/ui-export-dialog-step-row.md) |
| [game_panel.h](editor/ui/panels/game-panel.md) | The Game panel (registry name &quot;game&quot;), drawn with the widget kit: what the player would see. Every frame the panel is visible it draws the camera the engine shows first (the camera <code>engine::find_main_camera</code> names: an enabled camera, a main one before any other, then the highest priority, then world order; <code>view.screenshot</code>&#x27;s camera &quot;game&quot;) into a render target of its own at the picture&#x27;s pixel size, with that camera&#x27;s post-processing and the debug lines the game draws. Free Aspect uses the whole panel as the player&#x27;s screen. A ratio fits a screen of that shape in the panel. A pixel preview shows the chosen screen scaled to fit. The project&#x27;s <code>window.<a href="../engine/engine/aspect-ratio/aspect-ratio.html">aspect_ratio</a></code> frames the picture within that screen, centred between black bars as in the exported game (<code>engine::framed_picture</code>). The panel shows it as a <code>kit::picture</code> over black, with no scrolling, gizmo, picking, or editor overlays. Playing or paused, the panel has the play border at its edge. While neither a camera nor a running game&#x27;s UI draws, the panel shows an empty state that says why, on its own background. | [`ui::game_panel`](editor/ui/panels/game-panel/ui-game-panel.md) |
| [gizmo_controller.h](editor/ui/gizmo-controller.md) | Transform gizmos over ImGuizmo: the first manipulated frame opens a transaction and caches the selected entities&#x27; world matrices; every frame with a delta dispatches <code>component.set_many</code> on the local transforms (through the parents&#x27; inverse world matrices, pivoting at the centroid) with the drag session as coalesce key; the release ends the transaction. Descendants of selected entities follow their ancestor instead of receiving the delta themselves. A drag keeps the operation it began with; a tool chosen meanwhile applies from the next drag. The Select tool (<code>SELECT</code>) draws no handles and starts no drag: the Scene view still picks entities by click. | [`ui::gizmo_controller`](editor/ui/gizmo-controller/ui-gizmo-controller.md)<br>[`ui::gizmo_controller::dragged_entity`](editor/ui/gizmo-controller/ui-gizmo-controller-dragged-entity.md) |
| [hierarchy_cache.h](editor/ui/hierarchy-cache.md) | The hierarchy panel&#x27;s flat row list: one pre-order walk per structural change, expansion state (by scene guid) and name filter, drawn with a list clipper so 10,000 entities cost <code>O(visible rows)</code>. Each row knows its parent&#x27;s row (where the tree&#x27;s Left key goes) and its entity&#x27;s child count. Names, enabled state, prefab-instance state and the selection, which change without a structural change, are refreshed for the visible rows only (<code>refresh_labels</code>), so no frame&#x27;s work grows with the rows outside the view (the hierarchy under 0.15 ms at any entity count). During play the rows also carry the play-mode markers: <code>PINNED</code> for an entity a pin names (with how many <code>FIELD</code> and <code>COMPONENT</code> pins, and whether an <code>ENTITY</code> pin keeps it whole), <code>TOUCHED</code> for one an editor command changed, and <code>UNPINNED_CHANGE</code> for a touched one with a logged change no pin keeps (<code>persist_covers</code>; an ancestor&#x27;s children pin keeps its whole subtree). The rows are rebuilt when <code>play_controller::marker_version()</code> or the edit log&#x27;s <code>places_version()</code> moves, never for a repeat of a place already logged, and the hierarchy never diffs the scene for them: a change the game made without a command marks nothing. | [`ui::hierarchy_cache`](editor/ui/hierarchy-cache/ui-hierarchy-cache.md)<br>[`ui::hierarchy_row`](editor/ui/hierarchy-cache/ui-hierarchy-row.md) |
| [hierarchy_panel.h](editor/ui/panels/hierarchy-panel.md) | The scene tree, drawn with the widget kit alone: the header&#x27;s Add action (select its new child of the live primary, or its new root without one), a filter field in a band of its own as the mockup draws it (28 px tall, 8 below the header and 6 above the tree, no rule under it), a keyed <code><a href="editor/kit/views/kit-tree-view.html">kit::tree_view</a></code> of <code><a href="editor/ui/hierarchy-cache/ui-hierarchy-cache.html">hierarchy_cache</a></code>&#x27;s rows under the scene&#x27;s own heading row, and a footer counting the scene&#x27;s entities and the selection. | [`ui::hierarchy_panel`](editor/ui/panels/hierarchy-panel/ui-hierarchy-panel.md)<br>[`ui::hierarchy_panel::icon_components`](editor/ui/panels/hierarchy-panel/ui-hierarchy-panel-icon-components.md) |
| [history_panel.h](editor/ui/panels/history-panel.md) | The undo history, drawn with the widget kit alone: a tool strip with Clear over a <code><a href="editor/kit/views/kit-list-view.html">kit::list_view</a></code> in the <code>HISTORY</code> look of a leading Start row (the state before every entry) and the undo stack&#x27;s entries, oldest first, and a footer with the entry count and the bytes the stack holds. | [`ui::history_panel`](editor/ui/panels/history-panel/ui-history-panel.md) |
| [imgui_frame_scope.h](editor/ui/imgui-frame-scope.md) | A self-contained ImGui frame for code that runs without the engine&#x27;s <code><a href="../engine/engine/imgui-layer/imgui-layer.html">imgui_layer</a></code>: the UI tests construct every panel against the <code>null</code> RHI and draw one frame inside this scope. When an ImGui context already exists (the engine&#x27;s), the scope only brackets frames on it; otherwise it creates and later destroys one with the default font atlas built and docking enabled. Nothing is rendered. | [`ui::imgui_frame_scope`](editor/ui/imgui-frame-scope/ui-imgui-frame-scope.md) |
| [inspector_panel.h](editor/ui/panels/inspector-panel.md) | The inspector, drawn with the widget kit alone. A single object uses <code>component.set</code> with a coalesce key per drag. A selection shares the fields of the components and the scripts on every object. Its property drawers commit one <code>component.set_many</code> per gesture. | [`ui::inspector_panel`](editor/ui/panels/inspector-panel/ui-inspector-panel.md)<br>[`ui::inspector_panel::action_target`](editor/ui/panels/inspector-panel/ui-inspector-panel-action-target.md)<br>[`ui::inspector_panel::component_marker`](editor/ui/panels/inspector-panel/ui-inspector-panel-component-marker.md)<br>[`ui::inspector_panel::scene_edit`](editor/ui/panels/inspector-panel/ui-inspector-panel-scene-edit.md) |
| [kit_panel_desc.h](editor/kit-panel-desc.md) | A panel drawn with the widget kit. The editor registers it as &quot;&lt;module&gt;.&lt;name&gt;&quot;, the identity of its window and its key in the saved layout, so a new title keeps its place; the Window menu lists it by its title. | [`kit_drawer_desc`](editor/kit-panel-desc/kit-drawer-desc.md)<br>[`kit_icon_desc`](editor/kit-panel-desc/kit-icon-desc.md)<br>[`kit_panel_desc`](editor/kit-panel-desc/kit-panel-desc.md) |
| [panel_desc.h](editor/panel-desc.md) | Module-provided panels: a trivially copyable extension record. The editor&#x27;s panel registry wraps the draw function into an <code><a href="editor/ui/editor-panel/ui-editor-panel.html">editor_panel</a></code> drawn inside the workspace with the one ImGui context the engine exports; the runtime ignores the record. | [`panel_desc`](editor/panel-desc/panel-desc.md) |
| [persist_panel.h](editor/ui/panels/persist-panel.md) | The Persist panel (registry name &quot;persist&quot;, open by default, docked beside Assets), drawn with the widget kit alone. While playing or paused a tool row says what Stop does with the pins and offers Unpin all, and a <code><a href="editor/kit/views/kit-table-view.html">kit::table_view</a></code> lists every pin of the play session in pin order (the mockup&#x27;s columns 150 170 1fr 150 26): the entity by its name (its guid shortened where it has none or is gone), what the pin keeps in the inspector&#x27;s names (<code>target_text</code>: &quot;Transform &gt; Position&quot;, &quot;Sprite&quot;, &quot;Whole entity&quot;), the edit (a value&#x27;s short form when play started, <code>before_summary</code>, an arrow, and as it is now, <code>value_summary</code>: the value Stop keeps, read when play stops) with what Stop does otherwise than apply it (destroyed in play: skipped; created in play or a component added in play: kept whole), who changed it last in play (<code>changed_by_text</code> of <code>play_controller::changed_by</code>: the Inspector, a gizmo drag, the editor, an AI client or the game), and a persist-toned unpin on each row. While editing it says how pins are made and shows what the last stop did with them (applied, and a table of the skipped pins with the reason) until the next <code>play.start</code>. | [`ui::persist_panel`](editor/ui/panels/persist-panel/ui-persist-panel.md) |
| [picker.h](editor/picker.md) | CPU picking: a slab test over every candidate&#x27;s world bounds sorted by entry distance, then, for mode <code>MESH</code>, the triangles of the mesh asset&#x27;s CPU geometry (sprites test their quad) until a hit is closer than the next candidate&#x27;s entry distance. Ties between bounds-only hits go to the smaller volume so a child inside its parent stays selectable. Mode <code>PHYSICS</code> delegates to Jolt. | [`pick_box`](editor/picker/pick-box.md)<br>[`pick_candidate`](editor/picker/pick-candidate.md)<br>[`pick_components`](editor/picker/pick-components.md)<br>[`pick_context`](editor/picker/pick-context.md)<br>[`pick_result`](editor/picker/pick-result.md) |
| [preferences_panel.h](editor/ui/panels/preferences-panel.md) | The Preferences window (registry name &quot;preferences&quot;), opened with Edit &gt; Preferences..., on the start screen too: what one person chose for the editor, whatever project is open. A window of its own (<code>kit::panel_shell::set_window</code>) with a search and a list of pages at its left: Graphics, Scene View, Inspector, Undo History, Themes, and Code Font. The styles of box selection are cards that show what each selects, and that stand still where the system asks for less motion. Drawn with the widget kit alone. | [`ui::preferences_panel`](editor/ui/panels/preferences-panel/ui-preferences-panel.md) |
| [profiler_panel.h](editor/ui/panels/profiler-panel.md) | The profiler, drawn with the widget kit alone: a tool row with Pause, then a property grid of the engine&#x27;s <code><a href="../engine/engine/frame-stats/frame-stats.html">frame_stats</a></code>: the Frame section&#x27;s plot of the frame times (the kit&#x27;s sparkline, 80 px across) over the latest frame&#x27;s time, the average over the last 60 frames, its fixed steps, jobs and whether it dropped fixed time; the Phases section&#x27;s time of each system phase, the submit and the pacer&#x27;s sleep in the latest frame; the World section&#x27;s entities and the frame memory&#x27;s high water; and, only in an editor that can run scripts (not --no-scripting, not without .NET, not a build without scripting), the Scripts section&#x27;s managed figures of the latest frame: the bytes the main thread allocated on the managed heap, the heap&#x27;s size and the collections. Pause holds the plot on the frames it showed (the numbers stay live). | [`ui::profiler_panel`](editor/ui/panels/profiler-panel/ui-profiler-panel.md) |
| [project_settings_panel.h](editor/ui/panels/project-settings-panel.md) | The Project Settings window (registry name &quot;<code>project_settings</code>&quot;), drawn with the widget kit alone: the open project&#x27;s <code>project.json</code> in a window of its own (<code>kit::panel_shell::set_window</code>) with a search and a list of pages at its left. Project is the project itself (its name, version, and startup scene; its icon in the sizes and shapes the systems show; then its folder, the engine it was made with, and its two roots); Window, Time, Layers, and Extensions follow; and the Modules group has a page per settings object of a module, Sound Groups being on Audio&#x27;s. A row&#x27;s tooltip says what the setting does (editor/core/property_help.h); a right click on the row offers &quot;Copy name in <code>project.json</code>&quot;, its member&#x27;s name in the file (&quot;<code>time.max_fixed_steps_per_frame</code>&quot;). A page without a member says &quot;None&quot;, as an empty list does. | [`ui::project_settings_panel`](editor/ui/panels/project-settings-panel/ui-project-settings-panel.md)<br>[`ui::project_settings_panel::defaults_problem`](editor/ui/panels/project-settings-panel/ui-project-settings-panel-defaults-problem.md) |
| [prompt.h](editor/ui/prompt.md) | Declarations for <code>prompt.h</code>. | [`ui::content_box`](editor/ui/prompt/ui-content-box.md)<br>[`ui::prompt`](editor/ui/prompt/ui-prompt.md)<br>[`ui::prompt::button`](editor/ui/prompt/ui-prompt-button.md)<br>[`ui::prompt::line`](editor/ui/prompt/ui-prompt-line.md)<br>[`ui::prompt::placement`](editor/ui/prompt/ui-prompt-placement.md)<br>[`ui::prompt_icon`](editor/ui/prompt/ui-prompt-icon.md)<br>[`ui::prompt_log_action`](editor/ui/prompt/ui-prompt-log-action.md)<br>[`ui::prompt_option`](editor/ui/prompt/ui-prompt-option.md)<br>[`ui::prompt_step`](editor/ui/prompt/ui-prompt-step.md)<br>[`ui::prompts::broken_reference`](editor/ui/prompt/ui-prompts-broken-reference.md)<br>[`ui::prompts::deletion`](editor/ui/prompt/ui-prompts-deletion.md)<br>[`ui::prompts::moving`](editor/ui/prompt/ui-prompts-moving.md)<br>[`ui::prompts::recovered_file`](editor/ui/prompt/ui-prompts-recovered-file.md)<br>[`ui::prompts::recovery`](editor/ui/prompt/ui-prompts-recovery.md)<br>[`ui::string_builder`](editor/ui/prompt/ui-string-builder.md)<br>[`ui::string_builder::piece`](editor/ui/prompt/ui-string-builder-piece.md) |
| [property_drawer.h](editor/ui/property-drawer.md) | Property drawers (drawn with the widget kit): one kit field per reflection field kind. The inspector reads a component as JSON, hands each field&#x27;s value to the drawer for its kind inside the property row the registry opens for it (<code><a href="editor/kit/containers/kit-property-row.html">kit::property_row</a></code>: the status column, the label, the values) and, when the value changed, writes it back through <code>component.set</code>. Modules may replace the drawer of a kind for their own tooling; a drawer draws the value&#x27;s fields with the kit alone, in the row&#x27;s values slot (the kit&#x27;s layout host while the row lives) or on the row&#x27;s value lines (<code>property_row::line</code>). | [`ui::asset_kind`](editor/ui/property-drawer/ui-asset-kind.md)<br>[`ui::asset_part`](editor/ui/property-drawer/ui-asset-part.md)<br>[`ui::asset_part_source`](editor/ui/property-drawer/ui-asset-part-source.md)<br>[`ui::json_member_info`](editor/ui/property-drawer/ui-json-member-info.md)<br>[`ui::object_choice`](editor/ui/property-drawer/ui-object-choice.md)<br>[`ui::object_source`](editor/ui/property-drawer/ui-object-source.md)<br>[`ui::property_draw_context`](editor/ui/property-drawer/ui-property-draw-context.md)<br>[`ui::property_drawer_registry`](editor/ui/property-drawer/ui-property-drawer-registry.md)<br>[`ui::property_drawer_registry::field_walk`](editor/ui/property-drawer/ui-property-drawer-registry-field-walk.md)<br>[`ui::property_drawer_registry::field_walk::menu_answer`](editor/ui/property-drawer/ui-property-drawer-registry-field-walk-menu-answer.md)<br>[`ui::property_field`](editor/ui/property-drawer/ui-property-field.md)<br>[`ui::property_field_marks`](editor/ui/property-drawer/ui-property-field-marks.md)<br>[`ui::property_list_edit`](editor/ui/property-drawer/ui-property-list-edit.md)<br>[`ui::property_marks`](editor/ui/property-drawer/ui-property-marks.md)<br>[`ui::property_number_range`](editor/ui/property-drawer/ui-property-number-range.md)<br>[`ui::property_row_reply`](editor/ui/property-drawer/ui-property-row-reply.md)<br>[`ui::property_values`](editor/ui/property-drawer/ui-property-values.md)<br>[`ui::property_walk`](editor/ui/property-drawer/ui-property-walk.md)<br>[`ui::value_form`](editor/ui/property-drawer/ui-value-form.md) |
| [screenshot_service.h](editor/screenshot-service.md) | Screenshots: <code>view.screenshot</code> parks its request, the service waits the asked number of frames, captures an RGBA8 image through its backend on the main thread, then hands the image to a <code>core::jobs</code> job that encodes the file (<code>PNG</code>, or lossless JPEG XL through the renderer&#x27;s encoder) and writes it (a 16384 x 16384 capture must not stall the frame); the job posts the completion back to the main thread, which answers {path, width, height, frame, format}, the size of the picture taken. Without a job system the encode runs inline. The renderer backend draws the scene through the requested camera (&quot;editor&quot;, &quot;game&quot; or a camera entity), in the requested shading (<code>debugView</code>), into a render target of the requested size and captures it through <code>renderer::read_back</code> once a frame has been rendered into it. A &quot;game&quot; picture while a game runs in a scene with no camera and <code>gameUi</code> enabled holds only the game UI over black. It uses the Game panel&#x27;s picture size, or the window&#x27;s size without a Game panel, regardless of the requested dimensions. On the <code>null</code> RHI (every headless run) there is no backend and the request fails with <code>NOT_AVAILABLE</code>. Tests install a memory backend that paints a solid colour. | [`memory_screenshot_backend`](editor/screenshot-service/memory-screenshot-backend.md)<br>[`screenshot_backend`](editor/screenshot-service/screenshot-backend.md)<br>[`screenshot_request`](editor/screenshot-service/screenshot-request.md)<br>[`screenshot_service`](editor/screenshot-service/screenshot-service.md)<br>[`screenshot_service::pending`](editor/screenshot-service/screenshot-service-pending.md) |
| [selection_set.h](editor/selection-set.md) | The selection: UI state, never undoable. A sorted guid list plus a dense bit set by entity index so the hierarchy panel asks &quot;is this row selected&quot; in <code>O(1)</code>, and the primary (active) entity: the one named last, as the inspector and the hierarchy&#x27;s &quot;Add&quot; parent use it. | [`selection_set`](editor/selection-set/selection-set.md) |
| [start_screen.h](editor/ui/start-screen.md) | The start screen: what the workspace shows instead of the dockspace, the panels and the status bar while no project is open (an editor started without --project, or a windowed one whose --project could not be opened: the first draw shows why, <code>editor_host::startup_problem</code>, as the Open problem). Under Conjure&#x27;s wordmark and the version are three tabs. Recent Projects lists the recent projects of the user configuration (<code>editor_user_settings::recentProjects</code>, most recent first), each with its icon (the picture its file names, or Conjure&#x27;s), its file and when it was last opened; one whose folder no longer holds a project file is dimmed and marked missing. A click or Enter opens a project; its context menu also shows it in the file manager or takes it off the list. Example Projects offers games to start from. New Project holds the form that File &gt; New Project shows too (<code>project.create</code>, then <code>project.open</code>). Open Project... beside the tabs asks the system&#x27;s file dialog for a .cnjr file. Opening restarts the engine at the end of the frame (<code><a href="editor/editor-application/editor-application.html">editor_application</a></code>), which brings a new UI layer, a new workspace and a new start screen. It is drawn with the widget kit, in a column centred in the work area. Main thread only. | [`ui::start_screen`](editor/ui/start-screen/ui-start-screen.md)<br>[`ui::start_screen_entry`](editor/ui/start-screen/ui-start-screen-entry.md) |
| [status_bar.h](editor/ui/status-bar.md) | The status bar (drawn with the widget kit): a fixed bar along the bottom of the editor window, not a dock node. It is the mockup&#x27;s status strip (24 px on the theme&#x27;s status fill, no separators): the leading segment from the left, the trailing ones from the right, 16 px apart. | [`ui::status_bar`](editor/ui/status-bar/ui-status-bar.md) |
| [theme.h](editor/theme.md) | A complete <code><a href="editor/theme/theme.html">theme</a></code>: after <code>parse_theme</code> every role holds a value, from the file or from the base. | [`builtin_theme_file`](editor/theme/builtin-theme-file.md)<br>[`theme`](editor/theme/theme.md)<br>[`theme_chrome`](editor/theme/theme-chrome.md)<br>[`theme_colour`](editor/theme/theme-colour.md)<br>[`theme_colour_role`](editor/theme/theme-colour-role.md)<br>[`theme_colours`](editor/theme/theme-colours.md)<br>[`theme_derived_roles`](editor/theme/theme-derived-roles.md)<br>[`theme_fill`](editor/theme/theme-fill.md)<br>[`theme_fonts`](editor/theme/theme-fonts.md)<br>[`theme_gradient_stop`](editor/theme/theme-gradient-stop.md)<br>[`theme_metrics`](editor/theme/theme-metrics.md)<br>[`theme_parse_result`](editor/theme/theme-parse-result.md)<br>[`theme_problem`](editor/theme/theme-problem.md) |
| [theme_applier.h](editor/ui/theme-applier.md) | The theme applier: what a theme looks like in the editor. A theme names roles, not widgets; the widget kit turns them into tokens and the ImGui style, and this applier keeps the editor showing the right theme: | [`ui::theme_applier`](editor/ui/theme-applier/ui-theme-applier.md) |
| [theme_editor_panel.h](editor/ui/panels/theme-editor-panel.md) | The Theme editor, opened with Edit Themes... in Preferences: a closed-by-default panel drawn with the widget kit alone (the last surface) that lists every theme (built-ins marked, user themes that cannot be applied in the error tone with their problems), chooses the active one, and edits a working copy. | [`ui::theme_editor_panel`](editor/ui/panels/theme-editor-panel/ui-theme-editor-panel.md) |
| [theme_library.h](editor/theme-library.md) | The themes the editor offers and the one it shows. The library lists the built-in themes (read-only, always valid) and the user themes of &lt;user config&gt;/themes/*.conjure-theme.json. A user theme that cannot be read, parsed or validated, or that takes the name of a built-in or of another user theme, is listed with its problems and never applied. Names compare without ASCII case. | [`theme_entry`](editor/theme-library/theme-entry.md)<br>[`theme_library`](editor/theme-library/theme-library.md)<br>[`theme_library::file_stamp`](editor/theme-library/theme-library-file-stamp.md) |
| [toolbar_panel.h](editor/ui/panels/toolbar-panel.md) | The toolbar (drawn with the widget kit): a fixed bar under the main menu bar, not a dock node and not a panel, so it cannot be closed, undocked or lost. It is the mockup&#x27;s toolbar strip (40 px, the theme&#x27;s toolbar fill, a line2 edge below), left to right: | [`ui::toolbar_panel`](editor/ui/panels/toolbar-panel/ui-toolbar-panel.md) |
| [viewport_panel.h](editor/ui/panels/viewport-panel.md) | The Scene panel (registry name &quot;viewport&quot;, so a saved layout keeps it), drawn with the widget kit alone (the &quot;View-options strip&quot; and &quot;Scene overlays&quot; rows): the 32 px options strip, then the scene through the editor camera, drawn into an off-screen target the size of the picture and shown with <code>kit::picture</code>, with the input surface over it: the gizmo for the selection, click picking through <code>view.pick</code>, right-drag look, middle-drag pan and wheel zoom of the editor camera. The picture, the pick ray and the gizmo all use the editor camera and the picture&#x27;s rectangle, so what is clicked is what is seen. The gizmo&#x27;s tools (operation, space, snapping) are driven from the workspace&#x27;s toolbar through <code>gizmo()</code>; Q, W, E and R pick the operation (Select, Move, Rotate, Scale) while the panel is focused or hovered, no text field has the keyboard and no gizmo drag is open. A click picks in every tool, Select included (it draws no handles). With Select a press picks nothing yet: let go where it was, it is a click; moved past ImGui&#x27;s drag threshold it draws a box from where it began, also over an object, and letting go selects what the box takes in the user&#x27;s style (<code>editor_user_settings::boxSelection</code>, editor/core/box_select.h; #381). Shift adds to the selection, Ctrl switches each entity taken, both as held on letting go. While the box is drawn, the outlines are those of the selection it would make. It stops at the picture&#x27;s edge and goes on when the pointer leaves the panel; Escape, another application taking the keyboard, another scene or the panel being hidden give it up with the selection as it was. Over a gizmo handle the left button is the gizmo&#x27;s, while the wheel, F and a right or middle drag still move the camera. In 3D, Alt with left or right drag orbits the last visible focus or the current target. Without Alt, right turns in place, WASD and E/Q fly, Shift boosts and the wheel sets speed. A drag continues outside the picture. A right click without navigation opens the shared object menu on release, or offers creation at the asset drop point on a miss. | [`ui::viewport_panel`](editor/ui/panels/viewport-panel/ui-viewport-panel.md)<br>[`ui::viewport_panel::right_press`](editor/ui/panels/viewport-panel/ui-viewport-panel-right-press.md) |
| [widget_gallery_panel.h](editor/ui/panels/widget-gallery-panel.md) | The Widget gallery: a closed-by-default panel, opened from the Window menu, that shows every widget of the kit in every state the kit derives, in the current theme, so the states the mockup does not draw can be reviewed. | [`ui::widget_gallery_panel`](editor/ui/panels/widget-gallery-panel/ui-widget-gallery-panel.md)<br>[`ui::widget_gallery_panel::section_desc`](editor/ui/panels/widget-gallery-panel/ui-widget-gallery-panel-section-desc.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Workspace

`conjure_editor_ui` (alias `conjure::editor_ui`) holds the workspace, the panels, the property drawers and the
ImGuizmo gizmos. It depends publicly on `conjure::editor_core` and `conjure::editor_kit`, and privately on ImGui, the
bundled fonts (`conjure::thirdparty::editor_fonts`, whose copy installs them into `<bin>/fonts` before anything that
links the UI is built), the renderer when it is built, and the scripting module when it is built (for the class
defaults the inspector's change markers compare with). The services the panels use without ImGui
(`editor_camera`, `selection_set`, `picker`, `screenshot_service`, `console_buffer`) live in `editor_core`, so
`view.pick`, `view.set_camera` and `view.focus` work headless.

`editor_layer` (`conjure/editor/ui/editor_layer.h`) is the engine layer `editor-ui`, pushed after the engine's
`imgui_layer` through `editor_application`'s layer factory. It owns, in this order, the kit context, the
`theme_applier` (which holds pointers into the kit context) and the `editor_workspace`, so the panels go first.

| Hook | What `editor_layer` does |
|---|---|
| `on_attach` | sets the window icon, makes the workspace and its default panels, loads the project's layout (the layer attaches between two engine frames, so no ImGui frame is open), applies the theme's colours, metrics and fonts, and registers itself as the context's `editor_ui_host` |
| `on_update` | updates the workspace: the panels' caches, the module panels and the module icons after a module came, went or was reloaded |
| `on_imgui` | applies the theme again when something changed (`theme_applier::apply_style`), makes the kit context current, and draws the workspace between `kit_context::begin_frame` and `end_frame` |
| `on_frame_end` | reloads the fonts when they are due (`theme_applier::load_fonts`), outside the ImGui frame |
| `on_close_request` | asks the workspace (`editor_workspace::request_close`), which may hold the close behind the unsaved-changes question |
| `on_detach` | unregisters the host, removes the module icons, ends a theme preview and saves the layout unless the context moved on to another project |

While attached, the layer is the `editor_ui_host` (`conjure/editor/editor_ui_host.h`) through which core commands
reach the UI: `request_layout_reset` (from `editor.layout.reset`) and `request_theme_refresh` (from the theme
library). Each call only records a request, which the UI acts on at its next safe point. A `project.open` restart
brings a new ImGui context, a new layer, a new workspace and a new kit context.

`editor_workspace` (`conjure/editor/ui/editor_workspace.h`) is what the window shows: the menu bar, the toolbar,
the dockspace with a pass-through central node, and the status bar, described in [The shell](#the-shell).
`property_drawer_registry` draws a component's fields with the kit, `gizmo_controller` drives ImGuizmo for the
selection, and `hierarchy_cache` keeps the hierarchy's flat rows.

### Panels

Panels are `editor_panel` subclasses in `ui/panels/`. Each owns only UI state, draws with the kit inside the
`kit::panel_shell` its base class opens, and submits every edit through the dispatcher as the UI client (client 0)
with `support::run_command` (`ui/ui_common.h`), so it is validated, recorded for undo and announced like a protocol
request. A menu or panel that needs a command's answer, including one that parks (`ASYNC`), uses
`support::tracked_command` from the same header instead: `command_dispatcher::execute()` answers a parked request
with an empty object, so the tracker gives each request the id `ui-<command>-<n>` and keeps the
`on_local_response()` answer that echoes it. It holds one request at a time and logs nothing itself.
Selection, camera and view toggles are UI state written directly. A panel's window is
`<spacers>###<registry name>`: the registry name is its identity and its key in the saved layout, so a title change
keeps its place. The built-in panels, in the Window menu's order:

| Panel | Registry name | Open by default | Shows |
|---|---|---|---|
| Scene | `viewport` | yes | the scene through the editor camera, the gizmo, picking and the editor's overlays |
| Game | `game` | yes | what the player would see |
| Hierarchy | `hierarchy` | yes | the scene tree, in a keyed `kit::tree_view` over `hierarchy_cache`'s rows |
| Inspector | `inspector` | yes | the primary selection's components through the property drawers, in a `kit::property_grid` |
| Properties | `asset_properties` | no | the selected asset's import settings, or a material's values, what was cooked from it, and its last import's messages |
| Project Settings | `project_settings` | no | the open project's settings, in a window of its own that is never docked |
| Preferences | `preferences` | no | what one person chose for the editor, in a window of its own that Edit > Preferences... opens; the Window menu does not list it |
| Assets | `assets` | yes | the project's folders in a `kit::tree_view`, beside what the open one holds, as a `kit::table_view` or a `kit::grid_view` |
| Persist | `persist` | yes | the pins of the play session |
| Console | `console` | yes | the console ring's lines in a `kit::list_view` |
| History | `history` | no | the undo stack |
| Priority List | `priority_list` | no | camera, scene, post process, and 2D drawing priorities when the renderer is available |
| Profiler | `profiler` | no | the engine's frame statistics |
| AI Session | `ai_session` | no | what the connected agents did, and an in-process protocol session over the loopback transport |
| Export | `export` | no | the export dialog |
| Themes | `theme_editor` | no | the Theme editor |
| Widget gallery | `widget_gallery` | no | every kit widget in every state, described in [The Widget gallery](widget-kit.md#the-widget-gallery) |

**The Inspector** (`inspector_panel`) draws, top to bottom, the entity block, the Entity section, a section per
component and Add component. The entity block's header row holds the enabled checkbox, the name field, the entity
pin while playing or paused, and the settings button (`action.more`, named "Inspector settings"), whose menu holds
one check item, Advanced (`advanced()`, `set_advanced`): panel state, off at every launch, never saved and not on the
protocol. A prefab instance's root shows the prefab banner under the row; the guid is not shown there. The Entity
section, open by default and styled as a component's, edits the entity's layer as its Layer row, an enum field of the
project's layer names (`layer_name`: "Layer 3" where the table names none), through `component.set` or
`component.add`; in Advanced it adds the read-only Guid row and the entity's parent link, prefab instance and prefab
link, each a group of its fields without pins. The entity's own components are never drawn as sections of their
own. Outside Advanced an asset reference's slot shows the asset's file name at rest and its guid while it is edited
(the drawers' `asset_name_fn`, passed as `kit::asset_slot_props::display`); in Advanced it shows the guid. The slot's
icon and what it takes from a drag come from the drawers' `asset_kind_fn`, given in both: an asset of the field's type
(`core::reflect::field_info::assetType`) dropped on the slot is one `component.set` with its own undo step, and
another is refused with the reason under the dragged name.

Module panels join the same registry. A `kit_panel_desc` panel is registered as `<module>.<name>` and draws with the
kit through its panel's shell; a legacy `panel_desc` panel receives the raw ImGui context and draws in the kit's
`COMPAT` look. When a module comes, goes or reloads, the workspace removes every module panel's descriptor and
instance and makes them again from the module consumer's records (`sync_module_panels`), because a reload attaches a
new binary under the same owner and title; the open state a panel had is kept for the next load.

> [!IMPORTANT]
> Route undoable edits through the editor command model so validation, history, and notifications stay consistent.

### The shell

The shell spans four files. `ui/editor_workspace.cpp` holds the built-in panel table (`BUILTIN_PANELS`, one entry
and factory per panel), the instances and `draw()`; `ui/editor_workspace_layout.cpp` the layout file, the default
layout and the open-panel section of the layout file; `ui/editor_workspace_menus.cpp` the menu bar, the global
shortcuts, Save scene as, the unsaved-changes question and the dialogs the menus open;
`ui/editor_workspace_script_menus.cpp` the Assets menu's Compile scripts and the dialog of its Create > Script..., the
Entity menu's Attach Script... and Create Prefab..., their dialogs, and the answers they wait for. The toolbar
(`ui/panels/toolbar_panel`), the status bar (`ui/status_bar`), the start screen (`ui/start_screen`) and the private
`ui/project_flow` complete it. The menus, dialogs, bars and the start screen draw with the kit alone; the form
helpers they share are in the private `ui/ui_forms.h`. Every question and message is a `ui::prompt`
([Prompts](editor/guides/workspace-ui.md#prompts)).

A frame of `editor_workspace::draw` with a project open runs in this order:

1. load the layout if the layer has not (a workspace drawn without a layer), consume a layout reset, and build the
   default layout when it is due;
2. submit the dockspace, inside a `kit::dockspace_scope`, under a fixed id;
3. draw the menu bar, the toolbar, the Safe Mode bar while the project is open without its code, and the status bar;
4. draw the panels by index, never by iterator, because a panel may open another one while it draws;
5. take a scene the Assets panel asked to open through the unsaved-changes question, then handle the global shortcuts;
6. bring Properties forward when the Assets panel asked for it, take the Persist panel's go-to request (the Inspector is
   brought forward and sent to the pin), bring the Persist panel forward when a pin was added, hide the panels the
   Window menu closed, and settle the default layout's front tabs and the panel being brought forward;
7. draw the tab's context menu, Save scene as, the dialogs, the project trust question, the questions about moving
   scripts, about a change too large to undo, and about a person's own layout, the waits for an import and for a
   compile, the scene recovery question and, when no other popup is open, the next prompt somebody handed to `show()`;
8. paint the dock chrome over every tab bar ImGui laid out this frame, and retire the tabs of panels hidden in it;
9. write the layout when a default was just built, or when ImGui reports a change (`io.WantSaveIniSettings`).

**Menus and shortcuts.** The menu bar holds File, Edit, Assets, Entity, Play, Window and Help, drawn with
`kit::menu_bar`, `kit::menu`, and `kit::menu_item`. A menu's or item's key does not change with its label, and tests
activate items by id. A disabled kit item never presses, not even through `ActivateItemByID`, and a menu whose items are
all disabled shows its title disabled. Edit > Preferences... opens the Preferences window, whose settings send
`editor.preferences.set` from the UI client and whose Themes page opens the Theme editor. The global shortcuts (Ctrl+Z,
Ctrl+Y, Ctrl+S, Ctrl+D, F, F5, Shift+F5, Shift+F1) are `kit::shortcut`s on ImGui's global route, submitted every frame
so the route stays claimed. A modal popup does not block a global route, so all but Shift+F1, which only gives the mouse
back, wait while a workspace dialog, Save scene as, or the trust question is up. `play_action(context)` in
`editor_workspace_menus.cpp` is the one rule for Play: `play.start` while editing with a scene and outside Safe Mode,
`play.resume` while paused, and nothing while playing. The Play menu's Play follows it. F5 and the toolbar's Play/Pause
toggle do the same while editing or paused, and pause the game while it plays (`play.pause`); F5 stays the game's while
the game holds the mouse.

**Script and prefab items.** Assets > Create > Script needs a project. In a build with scripting, the Assets
menu also offers Compile scripts. It requires a script asset and no pending compile or outstanding menu request.
The command can create `Game.csproj`. Entity > Attach script requires a primary selection and
`editor_context::can_run_scripts()`, including during Play. Create prefab requires a primary selection, the
editing state, an asset database, and no pending prefab request.

- *New script* checks the name with `is_valid_identifier` before sending `script.create {name, template, location}`.
  The template defaults to `Behaviour`. The other choice is `Empty`. The new class belongs to `Game` and its
  file is `<name>.cs` in the chosen assets folder, `scripts` to begin with.
- *Script Errors* says how many errors there are above a `kit::list_view` of files, lines, and messages, the warnings
  among them. After `MAX_ERROR_ROWS` (10) the list scrolls. Clicking a diagnostic for a C# file within the assets, or
  Open Script, calls `script.open`.
- *Attach script* lists the sorted, de-duplicated union of the scripts among `script.list`'s
  `scripts[].classes[]` and its `loadedClasses`, read once as the dialog opens, and sends
  `script.attach {entity, className}`. With no class, Attach is disabled and a hint says that no script was found,
  what a script is, how to make one, and to compile first when its base class comes from a library. When `script.list`
  was refused, its message shows in the problem line instead and the hint is left out.
- *Create Prefab* takes a name, filled in from the entity's, and a folder of the assets, `prefabs` to begin with. In
  the filled-in name every character but an ASCII letter, a digit, `-`, `_`, and a space becomes `_`, and a name that is
  empty or all spaces gives `prefab`. It sends `prefab.create {entity, path}`, never wrapped in `editor.batch`, so the
  main thread stays free while the new prefab loads.

Attach script and Create prefab act on the entity that was primary as they opened; when it was destroyed meanwhile
they say "The entity is gone: select another one." Compile scripts and Create prefab wait for their answers through
two `support::tracked_command`s, which `poll_script_requests` takes once per frame, before the dialogs draw:

- On success, Compile scripts logs warnings and the duration. When `can_run_scripts()` is true, the workspace
  requests `script.reload` unless a waiting Play has already loaded that build. If the build went stale during
  Play, a message explains why the running game kept its scripts. While editing, automatic compilation can retry.
  A `COMPILE_FAILED` reply with an error opens Script errors. A failed Play request can supply the same dialog
  through `script_build::take_play_failure`. Other failures show the command's message, except `CANCELLED`.
- Create prefab: Create is disabled while the request waits. While the dialog is up, a refusal (at dispatch, or
  `STALE_STATE` at completion) stays in it and a success closes it. Cancel only closes the dialog, and the request
  still completes: a refusal after that becomes a message, and `CANCELLED` is silent.
- What an answer opens (a message or Script errors) waits while another workspace dialog, Save scene as, or the
  trust question is up, and they open one at a time.

**Unsaved changes.** While the open scene has unsaved changes (`editor_context::scene_dirty`, set by the rule in [Scene
dirty state](editor.md#scene-dirty-state)), the Hierarchy's scene row shows a dot beside the scene's name
(`hierarchy_panel::UNSAVED_KEY`), and its tooltip says "Unsaved changes". It is the editor's one unsaved-changes
indicator: the status bar does not show the scene. A windowed editor also keeps a recovery copy of such a scene
([Autosave and recovery](editor/guides/workspace-ui.md#autosave-and-recovery)). Opening a project or a scene, New scene,
Quit and closing the window ask first while the scene has unsaved changes: Save, Don't Save, or Cancel. The workspace
holds a `pending_action` meanwhile and performs it after the answer. Saving while playing sends `play.stop` first,
because saving is an editing-state command and the scene to keep is the edited one with the pins applied; a scene
without a file goes through Save scene as, which carries the pending action.

**The toolbar and the status bar** are fixed bars, not dock nodes: each opens a `kit::viewport_bar` (a borderless
window across the main viewport that reserves its strip of the work area from the next frame on) inside a
`kit::stock_canary_scope` and fills it with a kit strip. `toolbar_panel::height()` is the main strip plus its line
(41 px at 100 %) and `status_bar::height()` is 24 px at 100 %; both are 0 without a current kit context.

- The toolbar holds, left to right, the gizmo tools (Select, Move, Rotate, Scale), the space toggle, Snap joined to
  its step field, a spacer, the play group (Play/Pause, Stop, Step), a second spacer, and Layout. The equal spacers
  centre the play group between Snap and Layout. The tools, the space toggle and Snap drive the Scene panel's gizmo,
  which the workspace passes in, and show the gizmo's defaults, disabled, without that panel. Select
  (`gizmo_operation::SELECT`) draws no handles and starts no drag, so the Scene view only picks; the universal gizmo
  (`UNIVERSAL`) has no button and is reachable from code alone. The space toggle is one icon button at
  `ICON_XLARGE` (18 px), never lit: the globe (`space.global`) in global space and the cube (`space.local`) in local
  space, a click switching to the other. Snap is an icon-only button, the magnet (`snap.magnet`), lit in the accent
  while snapping is on; its step field sets `joinedLeft`, so Snap draws the column they share, is disabled while
  snapping is off, and edits the step of the gizmo's current tool (Select snaps with the translate step).
- Play/Pause is one toggle: Play while editing (`play.start`, disabled without a scene), Pause while playing
  (`play.pause`), and lit while paused, when it resumes the game (`play.resume`). Stop sends `play.stop`. Step pauses a
  running game first (`play.pause`, which is synchronous) and then sends `play.step` without a count. Layout opens a
  menu with Default and Reset Layout (`editor.layout.reset`), the person's own layouts, and an item that saves one. Undo
  and Redo live in the Edit menu and on Ctrl+Z and Ctrl+Y only, no text repeats the play state (the lit play controls
  show it), and the pins of a play session are the Persist panel's, not a toolbar control's.
- The status bar shows no state text, no scene and no pins. Its leading segment, the AI port after the online dot,
  exists only while an AI transport is open: "AI port 47820" while the TCP port listens, "AI stdio" while a stdio
  agent is connected without it, then ", 1 client" or ", N clients" from `protocol_server::agent_count()` (TCP and
  stdio clients, counted once their `session.hello` passed where a token is required, never the in-process AI
  Session panel). Otherwise nothing leads. The build, backend, and GPU (`Debug · D3D12 · <adapter>`, with `no GPU`
  in place of an unknown adapter) and the frame rate over the last `FPS_FRAMES` (60) frames, in `MONO_SMALL`, trail
  from the right. The texts are rebuilt into the same strings every frame, so steady frames allocate nothing.

**The layout file.** The layout is kept in `project://.conjure/editor_layout.ini` (`LAYOUT_FILE`), read with
`LoadIniSettingsFromMemory` and written with `SaveIniSettingsToMemory` and the virtual file system's
`write_file_atomic`; `io.IniFilename` stays null, so ImGui never touches a file itself. ImGui's ini keeps where a window
is, not whether it is open, so the workspace registers an `ImGuiSettingsHandler` of type `ConjurePanels` whose
`[ConjurePanels][Open]` section holds one `<name>=0|1` line per panel, and whose `[ConjurePanels][Preset]` section holds
the id of the person's own layout in use. The handler is registered with an `ImGuiContextHookType_Shutdown` hook, so a
workspace that outlives its ImGui context never touches it again. A project without the file, or whose file holds no
dock state for the dockspace, gets the default layout, built with ImGui's `DockBuilder` on the first draw whose display
is not degenerate; nothing is saved until then, because an empty dockspace node in the file would stop every later
session from building it. The default layout docks Scene and Game in the centre, Hierarchy on the left, Inspector and
Properties on the right, and along the bottom Assets, Persist, Profiler, and History beside Console and AI Session. Its
regions are 262 px (left), 340 px (right), and 236 px (bottom) wide or tall at 100 %, grown with the kit's scale, and
computed for the work area the bars will leave, because this frame's bars are not submitted yet. Window > Reset layout
and `editor.layout.reset` rebuild it.

**A person's own layouts** are in `layouts.json` in the user configuration folder, not in the project. The private
`ui/own_layouts.h` reads and writes them: each has an id, a name, and which panels stand where, by their registry names
and as shares of the window, floating ones included. A damaged file is kept as it is, and saving stays off until it is
repaired and a project is opened again.

**The tab's context menu.** Panel tabs have no close button. A right click on a panel's tab (its header when it is
alone in its node, its title bar while it floats) opens a kit menu with Close, Close others, Undock, and Reset layout,
each disabled where it cannot act. The Game panel's also has Show on Play.
Undock centres the panel in the work area and requests focus on the next frame. A wide or tall panel shrinks
to fit the usual floating size and margins.

**The start screen.** Without a project, `draw()` shows the menu bar and the `start_screen` in place of the two bars,
the dockspace, and the panels; Preferences and the Theme editor can still be opened, since both belong to the user. The
start screen (`conjure/editor/ui/start_screen.h`) has two tabs. Recent Projects lists the recent projects of the user
settings, most recent first, and marks one whose folder no longer holds a project file as missing. New Project creates
one (`project.create`, then `project.open`). Open Project... beside the tabs asks the system's file window for a `.cnjr`
file (`project.open`). `ui/project_flow` checks a path first, so a typo gets a sentence instead of a command error, and
accepts a path pasted with quotes around it. A windowed editor whose `--project`
could not be opened also starts here, and the first draw shows `editor_host::startup_problem()` as the Open
problem. An open or a create that the trust question now asks about (`PROJECT_NOT_TRUSTED` while
`editor_context::trust_prompt()` names that folder) is no failure: no problem line is shown, and Open in Safe Mode or
Trust and Open completes the open.

**The project trust question** is a kit modal dialog drawn by `editor_workspace::draw_trust_prompt` while
`editor_context::trust_prompt()` names a project, over the start screen or the panels, once a held action's question and
Save scene as are answered. Titled "Trust This Project", it names the folder, says that the project can run any code on
the computer, and offers Open in Safe Mode, which sends `project.open` with `safeMode`; Trust and Open, which sends
`project.trust` and then `project.open`; and Cancel, which dismisses the question. Escape answers Cancel, and Enter
presses no other button. The dialog closes by itself when somebody else answers, for example a protocol client sending
`project.trust`. While a project is open in Safe Mode, `ui/safe_mode_bar` draws a bar under the toolbar, whose Trust and
Reload trusts the project and opens it again. For a project that still has a `project.json`, the same dialog first asks
to rename that file to `<name>.cnjr`.

**The question before a change too large to undo** is a kit modal dialog too, drawn by
`editor_workspace::draw_unrecorded_prompt` once the trust question is answered ([The
workspace UI](editor/guides/workspace-ui.md#the-default-layout-and-the-menus)).

### Picture Tabs

A picture opens a session panel keyed by asset UUID. The workspace focuses an existing tab
for the same asset. The Properties panel owns pending import changes and shares them with
the tab, even when Properties is closed. The picture has its own pan and zoom. A new import
attempt, changed payload hash, or replacement renderer backend invalidates the preview.

The canvas uses a resident texture when available. Otherwise a worker reads the cooked
header and requested [picture tiles](../engine/renderer.md#picture-tiles). A job that falls
back to running on the main thread defers the read. With no workers the panel explains
why it cannot open the picture.

The canvas reserves one of 256 slots for a whole-picture preview. As the zoom changes,
it keeps the previous rectangle until the new tiles are ready, trimming old rows if
necessary. The preview fills only uncovered strips so translucent pixels draw once.
The tabs share an upload allowance of one tile per frame, admitted within the first
millisecond of the upload window. An upload already under way can finish later.

### The Scene and Game pictures

The Scene and Game panels share the private `ui/scene_picture`: a `scene_view` (`core/scene_view.h`, private)
whose render target is kept at the panel's rectangle in framebuffer pixels, the view queued for the frame with
`renderer::submit_view`, and the target's colour texture registered with the renderer's `imgui_renderer`. The three
steps run at different points of a frame: `set_rectangle()` while the panel draws, `render()` to size the target and
queue the view, and `shown_texture()` for the texture to draw. The rules every owner gets from it:

- the target follows the picture's rectangle during a splitter drag. Resizing waits for the GPU only on frames
  when the target's dimensions change.
- no texture is handed out for a target that does not exist or a texture that was never registered, because the
  ImGui renderer draws an unknown texture with its font atlas;
- a target made again has a new colour texture, so the old handle is let go and the new one registered;
- the destructor unregisters the texture only while the renderer that owns the target still has the ImGui renderer
  it was registered with, since an engine restart replaces both.

Without the renderer compiled in, `render()` queues nothing. Without a window there is no ImGui renderer: the view is
still drawn when a renderer exists (tests on the null device), and nothing is shown.

**View order.** The renderer keeps per-view state by view index (the shadow atlas's importance and, until a scene has a
Post Process Volume, the [exposure history](../engine/renderer/guides/rendering-a-frame.md#exposure-history)). The Scene panel queues the editor camera in `update()` every frame it is open, its hidden tab included,
and the Game panel queues `resolve_camera_view(context, "game", ...)` while it draws, so the editor camera is always
the first view and the game camera the second, whichever tab is in front.

**The Scene picture.** The Scene panel (`viewport_panel`) queues `make_editor_camera_view` with
`renderer::view_flags::KEEP_COVERAGE_ALPHA`, so the picture keeps the scene's coverage as alpha and is transparent
where the scene drew nothing; the view's opaque background grey (`SCENE_VIEW_BACKGROUND`) is not composited. While it
draws, the panel paints the theme's viewport backdrop (`kit::fill_token::VIEWPORT`) and the Grid first, then the
picture with `kit::picture`, so the backdrop and the Grid show only where nothing drew and the Grid lies behind the
scene. A `view.screenshot` of the "editor" camera keeps the opaque grey instead, so it and the window differ where
nothing drew, by design. Grid, Bounds and Physics are the editor's own overlays, painted with the kit into this panel
alone and never into the renderer's debug draw, so the Game view, screenshots and exported games never show them;
`ui/scene_overlays` computes their geometry as pure functions of matrices, cameras and rectangles.

**The options strip.** The 32 px strip above the picture (`draw_options_strip`) holds controls 24 px tall: a button with
text, then icons, whose accessible names are their tooltips (in 2D, Orthographic's adds that it is always on). From the
left: the button that says 2D or 3D, the view it is in (`view.set_mode`; its accessible name is that text, its tooltip
"2D view" or "3D view"), Orthographic (`view.set_camera`, locked on in 2D), Shaded, then on the right the
3D fly speed (icon first to go, then the field), and the Grid, Bounds, Physics, Icons, Gizmos and Info toggles of
`editor_context::debug_draw_flags` (`view.debug_draw`). F focuses (`view.focus`). Shaded is an icon button with a
dropdown arrow whose menu chooses Lit or Ambient occlusion through `view.set_debug_view`; it shows `view.shading` while
the view is lit and `view.shading.occlusion`, in the accent tone, while Ambient occlusion is on. The menu's Match game
exposure (`matchGameExposure` in the user settings, on by default) gives the lit 3D view the game camera's exposure, or
no post-processing when that camera has it switched off. The flags live in memory only, never on disk. Info is off by
default; on, it shows the stats card (the play session's frame
and time, the frame's CPU time, the GPU time of this view's passes where a GPU timed them and the draw calls the
renderer recorded for it, the scene's sprites and entities) and the cursor chip (the world point under the pointer and,
in 2D, the view's zoom). The card's line saying that Bounds or Physics left shapes out shows with Info off too, alone on
the card, so a missing shape is never silent.

The overlays stack in the options strip's order. The Grid lies under the scene. Over the picture, the bounds (muted, a
selected entity's in the accent) come first and the colliders over them, so a collider as large as its entity's bounds
stays visible where the two lines meet. The frame of an orthographic game camera (while Gizmos is on) and the
selection outline follow, all clipped to the picture, inside the play outline while playing. The camera's frame is
labelled with the camera's name alone (its entity's name, else its short guid; `format_camera_label`), placed once
the other overlays have claimed their room so that none covers another. The gizmo is drawn next; over a gizmo handle
the panel submits no input surface, because ImGuizmo starts a drag only when no item is hovered, and the wheel, F and
the camera drags stay the panel's. A camera drag keeps the input surface from its press to its release, and a gizmo
drag keeps the operation it began with. `update()` ends a gizmo drag whose window was not drawn in the last frame, so
a switched tab cannot leave the undo transaction open. The view-axes disc, the stats card and the cursor chip claim
the picture's room in that order (`scene_overlay`). While playing or paused, the play outline, 2 px of the play
colour around the picture, is stroked last in the picture's own clip, so it stays closed on all four sides over the
marks, the gizmo's handles and every overlay. The outline alone marks play.

**Post Process Volumes.** While Icons is on, `volume_overlay` draws every volume as lines in the accent: the edges of a box,
or the rings and the outline of a sphere, fainter while unselected. A selected one adds a dashed line around its fade, and
the panel puts its shape in the view's `selection_outline::volumes`, from which the renderer draws the tint. The lines and
the dots are computed again only when the view, a shape, the selection, or the held dot changes. With the Select tool and
Gizmos on, the primary volume has dots for Size, Radius, and Fade, in 2D as well. They are hidden while the camera is
inside the shape, and while the volume covers less than 48 px in both directions. `light_handles` drags them as it does a
light's. A Size dot writes Size and Offset in one coalesced `component.set_many`, so the opposite side stays in place.
Radius and Fade write one `component.set`.

**The axis disc.** In 3D a ball turns the camera about the view target and the centre dot reverses the view.
The triangle opens View Options. The switches under **Scene View** set whether the turn takes 0.3 s or happens at once
and whether it ends in orthographic projection. Field of View edits the editor's own view directly. The icon rows
also work in 2D. The panel and `selection.box` use the same projected marks. The selection and box preview
ring the selected icon's disc. Hiding the icons leaves the ring alone, without outlining the pick bounds.
See [the Scene panel](editor/guides/workspace-ui.md) for input and selection.

**The Game picture** is drawn over black with the play border while playing or paused. When the project has an aspect
ratio, the picture is the largest of that shape in the panel, between black bars, and the play border stays at the
panel's edge. Without a camera,
the panel still prepares the target for a running game's UI. When neither the camera nor the game UI supplies
a picture, the panel shows an empty state that says why.

While playing, the game gets the input the panel receives: the mouse while the cursor is over the picture or the
bars beside it (or a press that began there is held) and the keyboard while the panel has focus. While the game holds
the cursor (`DISABLED` or `CAPTURED`) and the panel has focus, the mouse is the game's wherever the cursor is.
`kit::leave_input_to_engine` tells ImGui to leave those events to the engine from the next frame on. Scripts read
mouse positions from the picture's top left corner, because the panel hands the application the picture's place and
size (`engine::application::set_game_picture`). Over a bar the game gets moves and releases, but no press or scroll
unless it holds the cursor. A cursor mode the game sets
applies to the editor's window too, so the panel puts the cursor back to `NORMAL` when play stops or pauses and when
the game stops getting the panel's input.

The editor presents no scene camera to the back buffer: the window shows the back-buffer clear, which the theme
applier sets to the theme's panel colour, behind the panels.

### Priority List

The panel reads reflected cells for the selected group and setting. It orders drawing entries
front first and evaluates post processing at the game camera. A value edit sends `component.set`
with a coalescing key for the object and field. The list holds the row still during a drag,
then reads back the actual values and reveals the edited object in the new order.

Activating a row outside its edit cells sends the object and field path to the workspace.
The workspace checks the selection before using the Inspector's pin reveal to show the field.

### Play-mode persist in the UI

Play-mode persist is owned by `play_controller` and its `persist_list` (see [Applications](applications.md)). The UI
works on `play_controller` directly as the UI client (0): `pin`, `unpin`, `persisted()`, `snapshot_component_json`,
`marker_version()`, `pins_added()`, `simulation_frame()`, `changed_by` and `last_persist_report()`. Pins are UI
state, not commands, so the inspector and the Persist panel never send them through the dispatcher and never move the
scene revision. The Persist panel's tab badge counts the pins; no toolbar control or status bar segment shows them.

- **The Inspector** shows the pins through the kit's row marks while playing or paused: the entity pin in the entity
  block's header row (an icon-only button named by its state; its menu pins with children, unpins the entity or
  everything on it), a pin at the right edge of each component's header beside a "changed in play" dot, and on each
  field's row a leading status column, which shows the row's pin while anything in the row is pinned and otherwise a
  change dot when play changed the value. The persisted mark shows on the values a pin keeps. A row nothing pins
  shows its pin only while the pointer is on it, and a click there pins the whole value. An Alt + left click anywhere on
  the row does the same or, again, unpins it, and on one component of a
  plain vector (Position's Y) pins that component alone (`transform.position.y`, through
  `property_field::component`), whose field then shows the persisted mark by itself
  (`property_field_marks::persistedComponents`). The Entity section's header pin keeps the entity's own settings: a
  component pin each for its name, layer, prefab instance and prefab link. The dots compare the live component with
  `snapshot_component_json` through `same_as_edited` and `changed_from_edited`, for the selected entity only,
  collapsed components included. A running script's `started` and `created` flags are runtime state and never count,
  and a script field its edited form leaves out compares with the class default from the script runtime. The results
  are cached until the scene revision, `marker_version()` or `simulation_frame()` moves: a running game changes
  values without a command, so the key moves every simulated frame, and a paused session reads nothing until a
  command or a pin.
- **A Post Process Volume's** settings are two fields each, a tick and a value, on one row (`volume_rows`). The row shows the
  change dot when either field changed. Its pin pins both, and a click on a half pinned row adds the missing half. The
  Persist panel's go-to request for the tick's field leads to the same row (`volume_rows::reveal_key`).
- **The Hierarchy** keeps two marker columns at the right edge of every row in play, filled or not, so they line up
  down the tree (`kit::tree_row::markers`): the change dot at the edge and the pin just left of it, the child count
  left of both. No text names a pin. The pin shows while a pin names the entity (`PINNED`), and the dot while an
  editor command changed the entity (`TOUCHED`) and some change the play edit log holds for it is kept by no pin
  (`UNPINNED_CHANGE`, decided with `persist_covers`; an ancestor's entity pin with children keeps its whole subtree),
  so the dot goes out once every change is pinned. A change the running game made without a command marks nothing.
  A command marks the entities its reply and its undo name: each entry of a `component.set_many`, so a gizmo drag of one
  entity or of a multi-selection, and each step of an undo batch, such as the members whose prefab markers a
  `prefab.unpack` removed (a nested instance that stays whole is not marked). A destroyed entity has no row to mark.
  Resting on the columns explains them: "Pinned: kept when play stops", "Changed in play, not pinned" (both lines when
  both show), or "Changed in play, every change pinned". `hierarchy_cache` rebuilds its rows when `marker_version()` or
  the edit log's `places_version()` moves, never for a repeat of a place already logged, so it never diffs the scene. A
  gizmo drag sends only the transform members it changed (`transform.position`, `transform.rotation`,
  `transform.scale`), so pinning the rotation a rotate drag changed leaves nothing of the drag unpinned.
- **The Persist panel** (`ui/panels/persist_panel`) lists every pin in a selectable `kit::table_view`: the entity,
  what the pin keeps in the inspector's names, the value when play started and now (`before_summary`,
  `value_summary`), who changed it last in play (`changed_by_text` of `play_controller::changed_by`, read from the
  play edit log) and an unpin button. Unpin all sits in its tool row, and the tab's badge counts the pins in the
  persist tone. A row's click or activation (a double click, or Enter on the row the keyboard is on) selects its
  entity with `selection.set` from the UI client; the workspace then takes the go-to request
  (`take_go_to_request`), brings the Inspector forward with the focus (`show_panel`) and sends it to the pin
  (`inspector_panel::reveal_pin`), which opens the section and the groups on the way, scrolls to the row and lights
  it in the persist tone. A pin whose entity was destroyed in play goes nowhere. The rows of the primary selection's
  entity draw selected, and a row's unpin takes its own click without pressing the row. While editing the panel shows
  what the last stop did with the pins (`last_persist_report()`) until the next `play.start`.
- **A new pin** brings the Persist panel forward. While playing or paused, when `play_controller::pins_added()` has
  grown since the last frame (a pin that added an entry: from the Inspector, an Alt + left click, the entity pin or
  the protocol's `play.persist`), the workspace calls `bring_forward`: the panel opens if it was closed and its tab
  is selected in its dock node without taking the focus. The focus moves with the tab only when the focused window
  shares that node, as a click on the tab would move it, and a floating panel is put in front of the others.

### Themes in the UI

The theme data model, the library and the theme commands are in `editor_core` (see
[Editor Architecture](editor.md#themes)); `theme_applier` (`conjure/editor/ui/theme_applier.h`) keeps one ImGui
context showing the theme the editor shows: the active theme, or the Theme editor's working copy while it previews
one. `editor_layer` owns it, next to its kit context.

- **Applying.** `apply_style()` runs before the workspace draws each frame. It writes the shown theme into the
  context's style through the attached kit context (`kit_context::apply_theme`, which also resolves the kit's tokens)
  when a refresh was requested, the library's `revision()` moved, the preview changed, the ImGui context is another
  one, or `editor_ui_scale()` differs from the scale it last applied. Each application also colours ImGuizmo
  (`apply_gizmo_style`) and sets the renderer's back-buffer clear to the theme's panel colour (`back_buffer_colour`).
  The applier follows the ImGui context it styled through an `ImGuiContextHookType_Shutdown` hook, so a dead context,
  or another one at the same address, is never mistaken for it, and the hook also releases the typography's fonts.
- **The UI scale.** `editor_ui_scale(context)` is `editor_ui_scale_for(uiScale, monitorScale, density)`:
  `uiScale / 100` (the user setting, clamped to `MIN_UI_SCALE` to `MAX_UI_SCALE`) times the OS UI scale of the
  monitor under the window's centre (`engine::monitor_ui_scale`) over the window's rasterizer density
  (`editor_rasterizer_density`: framebuffer width over window width). ImGui works in window coordinates, so a display
  whose framebuffer is finer than its window (a Retina screen) gets a finer raster rather than larger sizes, while a
  Windows display at 150 % gets sizes 1.5 times larger. The window's own `content_scale()` is the framebuffer to window
  ratio, not the OS scale. The scale is read again every frame, because Windows raises no event when a window moves
  to a monitor with another scale; without a window both factors are 1.
- **Fonts.** `load_fonts()` runs when the layer attaches and at the end of every frame, outside the ImGui frame. When
  `fonts_due()` (another context, other families or size, another UI scale, framebuffer scale or texture limit,
  another typography, or `reload_fonts()`), it rebuilds the atlas through the typography the applier uses
  (`set_typography`'s, else the attached kit context's, else its own) at `editor_ui_scale()`,
  `editor_rasterizer_density()` and `font_texture_limit()`, then calls `imgui_renderer::invalidate_font_atlas()` so the
  backend uploads it. The limit is `editor_max_texture_size()`, the RHI device's `maxTextureDimension2d` (16384
  without a device), lowered by `set_font_texture_cap`. The font folders are `<user config>/fonts` and then
  `<executable>/fonts`, unless `set_font_folders` replaced them. The applier hands the `codeLigatures` setting to the
  typography every frame. Characters outside the baked ones join the atlas when a text first shows them:
  `upload_glyphs()` has the backend upload the texture again at the end of a frame that added any, and
  `ready_glyphs()`, which `load_fonts()` calls, keeps room for the next frame's. How the atlas is baked and grows is on
  [Typography](widget-kit.md#typography).
- **Reaching the shown theme.** Panels call `support::shown_theme(context)` or `theme_roles(context)`
  (`ui/ui_common.h`): the attached layer's applier's `shown()`, or the library's active theme without a layer. The
  Theme editor reaches the applier to preview through with `support::theme_applier_of(context)`.
- **ImGuizmo.** Its state and style are one per process. `gizmo_controller` remembers the ImGui context ImGuizmo last
  ran in (cleared by that context's shutdown hook) and, in another one, ends any interaction and clears the old
  context's hover before drawing; each draw sets the style from the shown theme in the highlight's role: accent while
  editing, and play or persist while playing or paused, persist when every dragged entity has an entity pin of its
  own.
- **The Theme editor** (`ui/panels/theme_editor_panel`, opened from the Themes page in Preferences) lists every theme,
  sets the active one, and edits a working copy: Duplicate makes a copy under a new name, and changing a built-in
  makes a duplicate, since built-ins are read-only. While it has a copy, the whole editor previews the last version of
  it that passes `validate_theme`, so a value typed half-way never makes the editor unreadable. Everything that lasts
  goes through the `editor.theme.*` commands; Export writes a theme file atomically to a typed or chosen path.
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
The workspace, the panels, the theme applier and every UI helper run on the main thread. `editor_layer` draws inside
the ImGui frame the engine's `imgui_layer` opened, in the one ImGui context that layer owns, with its kit context
current; the font atlas is rebuilt only in `on_attach` and `on_frame_end`, outside that frame. The layout file is
read and written on the main thread through the project's virtual file system.

Per-context state (the layout handler, the theme applier, ImGuizmo's context, the edit session) follows its ImGui
context through shutdown hooks, so the UI tests can make and destroy contexts in one process.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
- **Built-in panels.** An `editor_panel` subclass in `ui/panels/`, drawn with the kit alone, and an entry in
  `BUILTIN_PANELS` (registry name, title, open by default, factory). Add it to a region of the default layout in
  `editor_workspace_layout.cpp` when it belongs there, and give it a `test_<panel>.cpp` with a `[kit_conformance]`
  sweep.
- **Module panels.** A module registers a `kit_panel_desc` (`conjure/editor/kit_panel_desc.h`); see
  [Extension Points](widget-kit.md#extension-points) of the widget kit.
- **Property drawers.** `property_drawer_registry::set(kind, drawer)` replaces the drawer of a reflection field kind;
  a module's `kit_drawer_desc` draws the values of one reflected type.
- **Menus and shortcuts.** A menu item that sends a fixed command is a row of the menu-command table in
  `editor_workspace_menus.cpp`, so the menus, the shortcuts and `menu_requests()` cannot disagree. An item that
  needs its command's answer, a parked one included, starts it through a `support::tracked_command` and takes the
  answer once per frame before the dialogs draw, as `editor_workspace_script_menus.cpp` does.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
The UI tests are in `tests/editor/ui/` and `tests/editor/ui/panels/`, one `test_<header>.cpp` per public header of
`conjure/editor/ui/`, in `conjure_editor_tests`. They draw every panel inside `imgui_frame_scope` on the null RHI,
without the engine's `imgui_layer`; the folders and labels are described in
[Editor and widget kit tests](../development/testing-and-benchmarks.md#editor-and-widget-kit-tests).

| Support | Gives |
|---|---|
| `draw_test_support.h` | `ui_kit` (a current kit context with the canary on, and fixed text metrics until fonts load) and `kit_frame` (one kit frame, the shown theme applied when it changed), the vertices of a window's draw list in a theme colour, `drawn_in` (the bounds of what a window drew in one colour inside an area, such as a divider's line) and `drawn_runs` (the unbroken runs of one colour down a column, in one window or merged over every window whose name holds a given part, so a test sees where a line breaks), and two test fonts told apart by their glyphs |
| `font_test_support.h` | a TrueType font built in memory, with the tables ImGui's rasteriser reads |
| `panel_test_support.h` | one frame of a panel in a window at the origin, a widget's ImGui id from the scopes the panel pushes, a click through `ImGui::ActivateItemByID`, and the text a frame showed; and input as a backend sends it: `alt_click`, plus `drag_with_mouse` (a left-button drag between two points) and `double_click`, which first rest `DOUBLE_CLICK_PAUSE` frames so that an earlier click does not pair with their first press |
| `picture_test_support.h` | an `editor_context` over an engine rendering on the null device, plus a second renderer with a null swapchain, so an ImGui renderer exists as in a windowed editor |
| `module_test_support.h` | a static module with a kit panel, a legacy panel, a kit icon and a kit drawer |

`test_editor_workspace.cpp` draws the workspace in a `ui_kit` frame, as the layer brackets it, and sweeps every menu
and dialog for canary ink and stock items in all 15 built-in themes at 100 and 150 %. `test_default_layout.cpp`
builds the default layout over the Grid Sweeper fixture, sweeps its panels for canary ink and stock items in all 15
built-in themes at 100 and 150 %, and compares its frame record, in the six original themes, with the structural
references in `tests/editor/data/kit_layout/`, which were captured from the reviewed and approved editor.
`test_theme_applier.cpp` drives the UI scale with `editor_ui_scale_for`, the texture limit with a null device
created with a smaller `maxTextureDimension2d`, and the font folders with `set_font_folders`.

```
bin/conjure_editor_tests -ts="editor/ui/*"
```
<!-- doc-content:testing:end -->
