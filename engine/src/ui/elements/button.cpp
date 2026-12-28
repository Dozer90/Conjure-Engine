#include "ui/elements/elements.h"

namespace conjure::ui::detail {

    bool button_takes_pointer(const element &button, bool shown, bool enabled) noexcept {
        return button.type == node_type::BUTTON && !button.readOnly && shown && enabled;
    }
}
