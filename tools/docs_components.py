"""Functional editor documentation components, independent of engine build modules."""

from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class Component:
    slug: str
    title: str
    description: str
    libraries: tuple[str, ...]
    # The overview's metadata; a component whose headers share a namespace and folders of their own names them.
    namespace: str = "conjure::editor"
    include_path: str = "engine/include/conjure/editor"
    source_path: str = "engine/src/editor"

    @property
    def page(self):
        return Path("handbook/editor") / (self.slug + ".md")


EDITOR_COMPONENTS = (
    Component("applications", "Applications",
              "Editor startup, application state, per-user settings, project trust, play mode, Persist, the play "
              "edit log, and headless execution.",
              ("conjure_editor", "conjure::editor_core")),
    Component("commands-and-undo", "Commands and Undo",
              "Command registration, validation, dispatch, entity and property references, and undo history.",
              ("conjure::editor_core",)),
    Component("protocol", "Protocol",
              "Editor requests, responses, events, transports, access tokens, and audit records.",
              ("conjure::editor_core",)),
    Component("user-interface", "User Interface",
              "The docking workspace and its shell (menus, toolbar, status bar, and start screen), panels, themes, "
              "selection, camera, picking, screenshots, and property editing.",
              ("conjure::editor_core", "conjure::editor_ui")),
    Component("widget-kit", "Widget Kit",
              "The widget kit every panel and module draws with: tokens, typography, icons, painting, layout, "
              "controls, fields, containers, and views.",
              ("conjure::editor_kit", "conjure::editor_kit_hooks"), namespace="conjure::editor::kit",
              include_path="engine/include/conjure/editor/kit", source_path="engine/src/editor/kit"),
)
BY_SLUG = {item.slug: item for item in EDITOR_COMPONENTS}
APPLICATION_HEADERS = {
    "background_imports.h", "editor_application.h", "editor_context.h", "editor_error.h", "editor_module_consumer.h",
    "editor_options.h", "example_packs.h", "headless_runner.h", "log_category.h", "persist_list.h", "play_controller.h",
    "play_edit_log.h", "project_trust.h", "scene_assets.h", "user_settings.h",
}
COMMAND_HEADERS = {
    "builtin_commands.h", "command_desc.h", "command_dispatcher.h", "command_registry.h", "editor_command.h",
    "entity_ref.h", "reflection_path.h", "schema_validator.h", "undo_stack.h",
}
UI_HEADERS = {
    "console_buffer.h", "editor_camera.h", "editor_ui_host.h", "kit_panel_desc.h", "panel_desc.h", "picker.h",
    "screenshot_service.h", "selection_set.h", "theme.h", "theme_library.h",
}


def editor_component(relative):
    """Classify a path relative to conjure/editor; require deliberate placement of new root headers."""
    path = Path(relative)
    if path.parts[0] == "protocol" or path.as_posix() == "event_broadcaster.h":
        return BY_SLUG["protocol"]
    if path.parts[0] == "kit":
        return BY_SLUG["widget-kit"]
    if path.parts[0] == "ui" or path.as_posix() in UI_HEADERS:
        return BY_SLUG["user-interface"]
    if path.as_posix() in COMMAND_HEADERS:
        return BY_SLUG["commands-and-undo"]
    if path.as_posix() in APPLICATION_HEADERS:
        return BY_SLUG["applications"]
    raise ValueError("Assign the editor header to a documentation component: " + path.as_posix())


def component_pages(root):
    headers = (Path(root) / "engine/include/conjure/editor").rglob("*.h")
    return {editor_component(path.relative_to(Path(root) / "engine/include/conjure/editor")).page for path in headers}
