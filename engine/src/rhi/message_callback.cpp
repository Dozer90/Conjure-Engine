#include "rhi/message_callback.h"

#include "conjure/rhi/log_category.h"

#include "conjure/core/log.h"

using namespace conjure;
using namespace conjure::rhi;

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

message_callback::message_callback() {}

message_callback::~message_callback() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

void message_callback::message(nvrhi::MessageSeverity severity, const char *messageText) {
    const char *text = messageText != nullptr ? messageText : "";
    switch (severity) {
        case nvrhi::MessageSeverity::Info: {
            CONJURE_LOG_INFO(LOG_RHI, "nvrhi: {}", text);
            return;
        }
        case nvrhi::MessageSeverity::Warning: {
            CONJURE_LOG_WARN(LOG_RHI, "nvrhi: {}", text);
            return;
        }
        case nvrhi::MessageSeverity::Error: {
            // Collection can report the same loss on several queues. A backend can also mark the device lost
            // silently before the first report. The log gate is independent of the published device state.
            if (text == NVRHI_DEVICE_REMOVED_MESSAGE) {
                mark_lost();
                if (!mRemovalReported.exchange(true, std::memory_order_relaxed)) {
                    CONJURE_LOG_ERROR(LOG_RHI, "nvrhi: {} (device lost)", text);
                }
                return;
            }
            CONJURE_LOG_ERROR(LOG_RHI, "nvrhi: {}", text);
            return;
        }
        case nvrhi::MessageSeverity::Fatal: {
            // The pinned NVRHI sends no Fatal message; one from a later NVRHI is treated as a removal too.
            mark_lost();
            CONJURE_LOG_ERROR(LOG_RHI, "nvrhi fatal (device lost): {}", text);
            return;
        }
    }
    CONJURE_LOG_WARN(LOG_RHI, "nvrhi (unknown severity): {}", text);
}
