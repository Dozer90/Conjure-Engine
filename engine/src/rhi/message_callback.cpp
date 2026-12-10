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
            // NVRHI reports a removed device as this Error, not as Fatal (code sweep A5-2). On Vulkan nothing else
            // may see the loss before the next semaphore query throws, so the device is unusable from here on.
            if (text == NVRHI_DEVICE_REMOVED_MESSAGE) {
                mark_lost();
                CONJURE_LOG_ERROR(LOG_RHI, "nvrhi: {} (device lost)", text);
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
