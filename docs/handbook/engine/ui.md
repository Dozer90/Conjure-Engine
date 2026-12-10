---
kind: module
---

[Engine](../engine.md)

# UI
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::ui` |
| Include Folder Path | `engine/include/conjure/ui` |
| Source Folder Path | `engine/src/ui` |

<!-- doc-content:purpose:start -->
The UI module will hold the game UI runtime: documents, the presentation store, layout, input routing and focus, and painting to draw data. It depends on core, assets, platform and text, and its CMake rules refuse any link to the ECS, the scene, scripting, physics, the renderer or audio. It ships in every build.
<!-- doc-content:purpose:end -->

## Dependency Graph

![UI module dependencies](../../assets/diagrams/engine-ui-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [log_category.h](ui/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |

## Breakdown

<!-- doc-content:breakdown:start -->
Today the module holds only its log category. The runtime follows with the UI system.
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Nothing is shared yet.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
None yet.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/ui/` builds `conjure_ui_tests` (the log category) and the configure probes that hold the dependency rule.
<!-- doc-content:testing:end -->
