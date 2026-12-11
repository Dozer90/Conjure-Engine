#pragma once

#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"

// The editor widget kit (docs/design/04b_editor_widget_kit.md): the one header modules include to draw editor UI with
// the kit. Widgets and panels are drawn through the kit's tokens, painter and widget_scope, never with ImGui's stock
// widgets, so every panel looks like the approved editor in every theme.
//
// The C++ guide is docs/handbook/editor/editor/guides/widget-kit.md.
