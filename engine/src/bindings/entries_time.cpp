#include "bindings/entry_support.h"

#include "conjure/core/result.h"
#include "conjure/engine/application.h"
#include "conjure/scripting/script_runtime.h"

#include <cstdint>

// time_* (docs/design/19_ui_system.md 4.6, D37): a game script's time scale. set_scale never writes engine_time
// itself: it asks the application for the next frame's scale (application::request_time_scale), which the frame loop
// applies at frame step 1, so the frame that asked keeps its scale and the configured scale stays as it was for the
// editor's next Play. A negative or non-finite scale is refused with INVALID_ARGUMENT, and nothing changes then. The
// frame block's time_scale shows the new scale from the next frame on; its pending_time_scale shows it at once, so
// Time.TimeScale reads its own write.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

int32_t conjure::bindings::entries::time_set_scale(float scale) {
    constexpr native_function_id ID = native_function_id::time_set_scale;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const binding_context &context = active_context();
    if (context.app == nullptr) {
        return unavailable(ID, "application");
    }
    const core::result<void> requested = context.app->request_time_scale(scale);
    if (!requested.has_value()) {
        return fail_entry(ID, requested.get_error());
    }
    if (context.scripting != nullptr) {
        context.scripting->frame_block().pending_time_scale = scale;
    }
    return 0;
}
