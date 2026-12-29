#include "editor/ui/splash.h"

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#include <Windows.h>

namespace conjure::editor::ui {

    namespace {
        constexpr wchar_t CARD_CLASS[] = L"ConjureStartupCard";

        // The frame is owned by this thread. No paint, including one requested by the system, uses a
        // surface, message pump or device belonging to the main window.
        bool paint_card(HWND window, const splash_frame &frame) {
            PAINTSTRUCT paint = {};
            HDC dc = BeginPaint(window, &paint);
            if (dc == nullptr) {
                return false;
            }
            BITMAPINFO info = {};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = frame.width;
            info.bmiHeader.biHeight = -frame.height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            const int rows = SetDIBitsToDevice(
              dc, 0, 0, static_cast<DWORD>(frame.width), static_cast<DWORD>(frame.height), 0, 0, 0,
              static_cast<UINT>(frame.height), frame.pixels.data(), &info, DIB_RGB_COLORS
            );
            EndPaint(window, &paint);
            return rows != 0;
        }

        struct card_paint {
            const splash_frame *frame = nullptr;
            bool failed = false;
            bool closed = false;
        };

        LRESULT CALLBACK card_proc(HWND window, UINT message, WPARAM first, LPARAM second) {
            auto *state = reinterpret_cast<card_paint *>(GetWindowLongPtrW(window, GWLP_USERDATA));
            if (message == WM_NCCREATE) {
                state = static_cast<card_paint *>(reinterpret_cast<CREATESTRUCTW *>(second)->lpCreateParams);
                SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            }
            if (message == WM_MOUSEACTIVATE) {
                return MA_NOACTIVATEANDEAT;
            }
            if (message == WM_CLOSE && state != nullptr) {
                state->closed = true;
                ShowWindow(window, SW_HIDE);
                return 0;
            }
            if (message == WM_PAINT && state != nullptr && state->frame != nullptr) {
                if (!paint_card(window, *state->frame)) {
                    state->failed = true;
                }
                return 0;
            }
            return DefWindowProcW(window, message, first, second);
        }

        class windows_card final : public splash_surface {
            private:
                HINSTANCE mInstance = GetModuleHandleW(nullptr);
                ATOM mClass = 0;
                HWND mWindow = nullptr;
                card_paint mPaint = {};
                RECT mBounds = {};

            public:
                windows_card() = default;
                ~windows_card() override {
                    mPaint.frame = nullptr;
                    if (mWindow != nullptr) {
                        DestroyWindow(mWindow);
                    }
                    if (mClass != 0) {
                        UnregisterClassW(CARD_CLASS, mInstance);
                    }
                }

            public:
                bool create() {
                    // Match the editor manifest even when another host loads the editor UI.
                    (void) SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
                    WNDCLASSEXW descriptor = {};
                    descriptor.cbSize = sizeof(descriptor);
                    descriptor.style = CS_DROPSHADOW;
                    descriptor.lpfnWndProc = card_proc;
                    descriptor.hInstance = mInstance;
                    descriptor.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
                    descriptor.lpszClassName = CARD_CLASS;
                    mClass = RegisterClassExW(&descriptor);
                    if (mClass == 0) {
                        return false;
                    }
                    mWindow = CreateWindowExW(
                      WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, CARD_CLASS, L"Conjure", WS_POPUP,
                      0, 0, 1, 1, nullptr, nullptr, mInstance, &mPaint
                    );
                    return mWindow != nullptr;
                }

                splash_screen initial_screen() const override {
                    MONITORINFO monitor = {};
                    monitor.cbSize = sizeof(monitor);
                    if (!GetMonitorInfoW(MonitorFromWindow(mWindow, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
                        return {};
                    }
                    const auto &area = monitor.rcMonitor;
                    return {
                      static_cast<i32>((area.left + area.right) / 2),
                      static_cast<i32>((area.top + area.bottom) / 2),
                      static_cast<f32>(GetDpiForWindow(mWindow)) / 96.0f
                    };
                }

                bool paint(const splash_frame &frame, const splash_screen &screen, bool followed) override {
                    mPaint.frame = &frame;
                    MSG message = {};
                    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                        if (message.message == WM_QUIT) {
                            mPaint.closed = true;
                            break;
                        }
                        DispatchMessageW(&message);
                        if (mPaint.failed) {
                            return false;
                        }
                    }
                    if (mPaint.closed) {
                        return true;  // A dismissed card stays dismissed until the editor takes over.
                    }
                    const int x = screen.x - frame.width / 2;
                    const int y = screen.y - frame.height / 2;
                    const RECT bounds = {x, y, x + frame.width, y + frame.height};
                    const bool moved = !EqualRect(&bounds, &mBounds);
                    if (moved) {
                        const int diameter = static_cast<int>(12.0f * screen.scale);
                        HRGN shape = CreateRoundRectRgn(0, 0, frame.width + 1, frame.height + 1, diameter, diameter);
                        if (shape != nullptr && !SetWindowRgn(mWindow, shape, FALSE)) {
                            DeleteObject(shape);
                        }
                    }
                    // Closing the old editor can bring another program forward. Raise the card on this
                    // handover even on the same monitor, then leave the stacking order alone as it animates.
                    if (moved || followed) {
                        if (!SetWindowPos(
                              mWindow, HWND_TOP, x, y, frame.width, frame.height, SWP_NOACTIVATE | SWP_SHOWWINDOW
                            )) {
                            return false;
                        }
                        mBounds = bounds;
                    }
                    if (!InvalidateRect(mWindow, nullptr, FALSE) || !UpdateWindow(mWindow)) {
                        return false;
                    }
                    return !mPaint.failed;
                }
        };
    }

    std::unique_ptr<splash_surface> open_splash_surface() {
        auto window = std::make_unique<windows_card>();
        if (!window->create()) {
            return {};
        }
        return window;
    }
}
