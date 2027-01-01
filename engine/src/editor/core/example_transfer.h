#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <atomic>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace conjure::editor::examples {
    struct receiver {
        std::stop_token stop = {};
        std::atomic<u64> &received;
        u64 limit = 0;
        std::string data = {};
        bool overflow = false;

        [[nodiscard]] bool append(std::string_view bytes) {
            if (stop.stop_requested()) {
                return false;
            }
            if (bytes.size() > limit - data.size()) {
                overflow = true;
                return false;
            }
            data.append(bytes);
            received.store(data.size(), std::memory_order_relaxed);
            return true;
        }

        // A redirect or an error can have a body larger than the entire example. Consume it without
        // touching the archive, its length limit or the progress shown to the user.
        [[nodiscard]] usize body(long status, std::string_view bytes) {
            if (status != 200) {
                return bytes.size();
            }
            return append(bytes) ? bytes.size() : 0;
        }
    };

    // One HTTP response. The common transfer loop validates the next destination before making any further request.
    struct response {
        i32 code = 0;
        std::string location = {};
    };

    using source = std::function<core::result<response>(const std::string &, receiver &)>;

    [[nodiscard]] source system_source();
}
