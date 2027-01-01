// Compiled into editor_core only. The player has no WinHTTP dependency.
#include "editor/core/example_transfer.h"

#include "conjure/core/error.h"

#include <array>
#include <memory>

#include <windows.h>
#include <winhttp.h>

namespace conjure::editor::examples {
    namespace {
        using http_handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

        core::result<response> get(const std::string &url, receiver &out) {
            // The common loop has already checked the HTTPS scheme, exact host and ASCII address.
            const std::wstring address(url.begin(), url.end());
            const auto slash = address.find(L'/', 8);
            const auto host = address.substr(8, slash - 8);
            const auto failure = core::make_error(core::error_code::IO_FAILURE, "The example transfer failed.");
            constexpr int STEP_MS = 5000;
            http_handle session(WinHttpOpen(
              L"Conjure", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0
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
            if (!request || !WinHttpSetOption(
                  request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)
                ) || out.stop.stop_requested() || !WinHttpSendRequest(
                  request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0
                ) || out.stop.stop_requested() || !WinHttpReceiveResponse(request.get(), nullptr)) {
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

            std::array<char, 32768> block = {};
            while (!out.stop.stop_requested()) {
                DWORD count = 0;
                if (!WinHttpReadData(request.get(), block.data(), static_cast<DWORD>(block.size()), &count)) {
                    return failure;
                }
                if (count == 0) {
                    return reply;
                }
                if (!out.append({block.data(), count})) {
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
