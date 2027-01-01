// Compiled into editor_core only. The player has no WinHTTP dependency.
#include "editor/core/example_transfer.h"

#include "conjure/core/error.h"

#include <array>
#include <chrono>
#include <memory>
#include <semaphore>
#include <stop_token>
#include <utility>

#include <windows.h>
#include <winhttp.h>

namespace conjure::editor::examples {
    namespace {
        using http_handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

        // A single operation at a time. Both its completion and a racing stop can signal the worker.
        // WinHTTP can still use the read buffer after CloseHandle returns, but never the editor or receiver.
        struct request_io {
            std::shared_ptr<request_io> untilClosing = {};
            std::counting_semaphore<2> ready{0};
            std::array<char, 32768> block = {};
            DWORD event = 0;
            DWORD bytes = 0;
        };

        void CALLBACK notify(HINTERNET, DWORD_PTR context, DWORD event, void *, DWORD length) {
            auto &io = *reinterpret_cast<request_io *>(context);
            if (event == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
                // This is the final callback. The worker may already have returned on cancellation.
                [[maybe_unused]] auto last = std::move(io.untilClosing);
            } else if (event == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE ||
                       event == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE ||
                       event == WINHTTP_CALLBACK_STATUS_READ_COMPLETE ||
                       event == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
                io.event = event;
                io.bytes = length;
                io.ready.release();
            }
        }

        // Only arm the stop callback AFTER the async call has returned. It temporarily owns the sole right
        // to close the request. Its destructor synchronises with a racing stop before the worker touches the
        // handle again. A stop wakes the worker even if the final WinHTTP callbacks are delayed.
        bool completed(http_handle &request, request_io &io, std::stop_token stop, DWORD expected) {
            {
                const std::stop_callback cancel(stop, [&]() {
                    request.reset();
                    io.ready.release();
                });
                if (!io.ready.try_acquire_for(std::chrono::seconds(20))) {
                    return false;
                }
            }
            return request && !stop.stop_requested() && io.event == expected;
        }

        core::result<response> get(const std::string &url, receiver &out) {
            // The common loop has already checked the HTTPS scheme, exact host and ASCII address.
            const std::wstring address(url.begin(), url.end());
            const auto slash = address.find(L'/', 8);
            const auto host = address.substr(8, slash - 8);
            const auto failure = core::make_error(core::error_code::IO_FAILURE, "The example transfer failed.");
            constexpr int STEP_MS = 5000;
            http_handle session(WinHttpOpen(
              L"Conjure", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
              WINHTTP_FLAG_ASYNC
            ), &WinHttpCloseHandle);
            DWORD attempts = 1;
            if (!session || !WinHttpSetTimeouts(session.get(), STEP_MS, STEP_MS, STEP_MS, STEP_MS) ||
                !WinHttpSetOption(session.get(), WINHTTP_OPTION_CONNECT_RETRIES, &attempts, sizeof(attempts))) {
                return failure;
            }
            http_handle server(WinHttpConnect(
              session.get(), host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0
            ), &WinHttpCloseHandle);
            if (!server || out.stop.stop_requested()) {
                return failure;
            }
            http_handle request(WinHttpOpenRequest(
              server.get(), L"GET", address.c_str() + slash, nullptr, WINHTTP_NO_REFERER,
              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE
            ), &WinHttpCloseHandle);
            DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
            auto io = std::make_shared<request_io>();
            auto context = reinterpret_cast<DWORD_PTR>(io.get());
            constexpr DWORD EVENTS = WINHTTP_CALLBACK_FLAG_HANDLES | WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS;
            if (!request || !WinHttpSetOption(
                  request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)
                ) || !WinHttpSetOption(request.get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ||
                WinHttpSetStatusCallback(request.get(), &notify, EVENTS, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
                return failure;
            }
            io->untilClosing = io;
            if (out.stop.stop_requested() || !WinHttpSendRequest(
                  request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, context
                ) || !completed(request, *io, out.stop, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) ||
                !WinHttpReceiveResponse(request.get(), nullptr) ||
                !completed(request, *io, out.stop, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)) {
                return failure;
            }
            DWORD status = 0;
            DWORD length = sizeof(status);
            if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                  nullptr, &status, &length, nullptr)) {
                return failure;
            }
            response reply = {};
            reply.code = static_cast<i32>(status);
            if (status != 200) {
                std::array<wchar_t, 8193> target = {};
                length = sizeof(target);
                if (WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_LOCATION, nullptr, target.data(), &length,
                      nullptr)) {
                    for (const auto c : std::wstring_view(target.data(), length / sizeof(wchar_t))) {
                        if (c > 127) {
                            return failure;
                        }
                        reply.location.push_back(static_cast<char>(c));
                    }
                }
                return reply;
            }

            while (!out.stop.stop_requested()) {
                if (!WinHttpReadData(
                      request.get(), io->block.data(), static_cast<DWORD>(io->block.size()), nullptr
                    ) || !completed(request, *io, out.stop, WINHTTP_CALLBACK_STATUS_READ_COMPLETE)) {
                    return failure;
                }
                if (io->bytes == 0) {
                    return reply;
                }
                if (!out.append({io->block.data(), io->bytes})) {
                    return failure;
                }
            }
            return failure;
        }
    }

    source system_source() {
        return get;
    }
}
