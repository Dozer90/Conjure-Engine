#include "editor/ui/scale_lock.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/platform/key.h"

namespace conjure::editor::ui {

    bool scale_locked(editor_context &context) noexcept {
        return context.user_settings().scaleLock !=
          has_flag(kit::modifiers_held(), platform::key_modifier_flags::ALT);
    }

    void toggle_scale_lock(editor_context &context) {
        const bool locked = !context.user_settings().scaleLock;
        context.user_settings().scaleLock = locked;
        if (!context.keeps_column_widths()) {
            return;
        }
        const core::result<editor_user_settings> saved = update_user_settings(
          context.user_config_directory(),
          [locked](editor_user_settings &settings) { settings.scaleLock = locked; }
        );
        if (!saved.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Could not save the lock of the Scale row. {}", saved.get_error().message());
        }
    }
}
