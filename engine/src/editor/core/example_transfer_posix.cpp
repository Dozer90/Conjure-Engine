#include "editor/core/example_transfer.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/error.h"

#include <memory>
#include <utility>

namespace conjure::editor::examples {
    namespace {
        // Stable values from libcurl's easy ABI. No build-time dependency or libcurl in the player.
        constexpr int URL = 10002;
        constexpr int USER_AGENT = 10018;
        constexpr int FOLLOW_LOCATION = 52;
        constexpr int VERIFY_PEER = 64;
        constexpr int VERIFY_HOST = 81;
        constexpr int NO_SIGNAL = 99;
        constexpr int CONNECT_TIMEOUT_MS = 156;
        constexpr int LOW_SPEED_LIMIT = 19;
        constexpr int LOW_SPEED_TIME = 20;
        constexpr int WRITE_FUNCTION = 20011;
        constexpr int WRITE_DATA = 10001;
        constexpr int NO_PROGRESS = 43;
        constexpr int PROGRESS_FUNCTION = 20219;
        constexpr int PROGRESS_DATA = 10057;
        constexpr int RESPONSE_CODE = 0x200002;
        constexpr int REDIRECT_URL = 0x10001f;

        using get_info = int (*)(void *, int, ...);

        struct body_sink {
            void *handle = nullptr;
            get_info info = nullptr;
            receiver &out;
        };

        usize receive(char *bytes, usize size, usize count, void *target) {
            const auto &sink = *static_cast<body_sink *>(target);
            long status = 0;
            if (sink.info(sink.handle, RESPONSE_CODE, &status) != 0) {
                return 0;
            }
            return sink.out.body(status, {bytes, size * count});
        }

        int cancelled(void *target, i64, i64, i64, i64) {
            return static_cast<receiver *>(target)->stop.stop_requested() ? 1 : 0;
        }

        struct curl_api {
            // Keep the ellipses. On Apple silicon variadic arguments are passed on the stack.
            core::dynamic_library library;
            int (*initialise)(long) = library.symbol_as<int (*)(long)>("curl_global_init");
            void (*finish)() = library.symbol_as<void (*)()>("curl_global_cleanup");
            void *(*open)() = library.symbol_as<void *(*)()>("curl_easy_init");
            void (*close)(void *) = library.symbol_as<void (*)(void *)>("curl_easy_cleanup");
            int (*set)(void *, int, ...) = library.symbol_as<int (*)(void *, int, ...)>("curl_easy_setopt");
            get_info info = library.symbol_as<get_info>("curl_easy_getinfo");
            int (*perform)(void *) = library.symbol_as<int (*)(void *)>("curl_easy_perform");
            bool ready = initialise && finish && open && close && set && info && perform && initialise(3L) == 0;

            explicit curl_api(core::dynamic_library handle) : library(std::move(handle)) {}
            ~curl_api() {
                if (ready) {
                    finish();
                }
            }

            core::result<response> get(const std::string &url, receiver &out) const {
                auto *handle = open();
                if (!handle) {
                    return core::make_error(core::error_code::IO_FAILURE, "Cannot start a download.");
                }
                long status = 0;
                char *redirect = nullptr;
                body_sink sink{handle, info, out};
                // Bound setup and stalls, not the time a working connection takes to deliver a pack.
                const bool ok = set(handle, URL, url.c_str()) == 0 && set(handle, USER_AGENT, "Conjure") == 0 &&
                  set(handle, FOLLOW_LOCATION, 0L) == 0 && set(handle, VERIFY_PEER, 1L) == 0 &&
                  set(handle, VERIFY_HOST, 2L) == 0 && set(handle, NO_SIGNAL, 1L) == 0 &&
                  set(handle, CONNECT_TIMEOUT_MS, 5000L) == 0 && set(handle, LOW_SPEED_LIMIT, 1L) == 0 &&
                  set(handle, LOW_SPEED_TIME, 5L) == 0 && set(handle, WRITE_FUNCTION, &receive) == 0 &&
                  set(handle, WRITE_DATA, &sink) == 0 && set(handle, NO_PROGRESS, 0L) == 0 &&
                  set(handle, PROGRESS_FUNCTION, &cancelled) == 0 && set(handle, PROGRESS_DATA, &out) == 0 &&
                  perform(handle) == 0 && info(handle, RESPONSE_CODE, &status) == 0 &&
                  info(handle, REDIRECT_URL, &redirect) == 0;
                response reply{static_cast<i32>(status), redirect ? redirect : ""};
                close(handle);
                if (!ok) {
                    return core::make_error(core::error_code::IO_FAILURE, "The example transfer failed.");
                }
                return reply;
            }
        };
    }

    source system_source() {
        auto library = core::dynamic_library::load(CONJURE_EXAMPLE_CURL);
        if (!library.has_value()) {
            return {};
        }
        auto api = std::make_shared<curl_api>(std::move(library.value()));
        if (!api->ready) {
            return {};
        }
        return [api](const std::string &url, receiver &out) { return api->get(url, out); };
    }
}
