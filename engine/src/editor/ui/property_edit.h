#pragma once

#include "editor/ui/panels/inspector_selection.h"

#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string_view>

// One row's edit of several selected objects. A row that draws one value has this from draw_row_with
// (property_drawer.cpp). A row that draws more than the value beside its label, the tick of a Post Process Volume's
// setting (volume_rows.cpp), calls the same two functions before and after it draws the value.

namespace conjure::editor::ui {

    // Per-row details needed to replay a gesture on other objects. A committed number can
    // equal the primary value and still change another selected object.
    struct property_edit {
        enum class representation : u8 { DIRECT, ANGLES, QUATERNION, CORNERS, HSV };

        representation form = representation::DIRECT;
        std::optional<kit::edit_result> gesture = {};
        std::array<f32, 4> entered = {};
        inspector_memory primary = {};                  // the last selected object's angles, as the row shows them
        std::optional<std::array<f32, 4>> pickerStart = {};
        kit::hsv_colour hsv = {};
        u8 axes = 0;
        u8 mixed = 0;
        bool differs = false;
        bool proportional = false;                      // the other numbers keep their proportions to the edited one
        const core::reflect::enum_info *flags = nullptr;    // whose names the value is stored as; a script's are a
                                                            // number, and their names end with the row
        i64 mixedFlags = 0;
        i64 toggle = 0;
        bool enable = false;
        inspector_values *selection = nullptr;
        std::string_view pointer = {};
        std::string_view member = {};                   // the part of a transform it edits; empty: the whole value
        // A committed text, read for one object.
        std::function<bool(core::json::document &, inspector_memory &)> typed = {};

        template <typename Props>
        void describe(Props &props) {
            props.mixed = mixed;
            props.editedAxes = &axes;
        }

        void record(const kit::edit_result &step, std::span<const f32> numbers = {}) {
            gesture = step;
            std::copy_n(numbers.begin(), std::min(numbers.size(), entered.size()), entered.begin());
        }
    };

    /// <summary>
    /// Before a row draws its value for several objects: compares what they hold at 'pointer', marks the row's fields
    /// ('context') where they differ, and shows the drag in progress in place of the last selected object's 'value'.
    /// 'scope' is the id scope the row's fields are drawn in. The context keeps a pointer to 'edit', which the drawer
    /// fills in.
    /// </summary>
    void prepare_edit(
      inspector_values &selection,
      std::string_view path,
      std::string_view pointer,
      core::reflect::field_kind kind,
      std::string_view scope,
      property_draw_context &context,
      core::json::document &value,
      property_edit &edit
    );

    /// <summary>
    /// After it: queues what the drawer did to the value ('changed') for every selected object, once a drag or a text
    /// is committed. 'fromMenu' is for a value from the row's menu or the clipboard, which all of them take as it is.
    /// </summary>
    void collect_edit(
      inspector_values &selection,
      std::string_view path,
      std::string_view pointer,
      const core::json::document &value,
      property_edit &edit,
      bool changed,
      bool fromMenu
    );
}
