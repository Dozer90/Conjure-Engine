#include "editor/ui/splash.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/runtime_loading.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/shape.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        std::string_view environment_value(const char *name) {
            const char *value = std::getenv(name);
            return value != nullptr ? std::string_view(value) : std::string_view();
        }

        // Keep the same system libraries as GLFW optional. In particular, starting the editor on
        // Wayland needs neither a running X server nor an installed Xlib.
        core::dynamic_library system_x11(const char *name) {
            if (!core::runtime_loading::admit(core::runtime_component::WINDOW_SYSTEM, name)) {
                return {};
            }
            auto module = core::dynamic_library::load(name);
            return module ? std::move(module).value() : core::dynamic_library();
        }

        struct x11_functions {
            core::dynamic_library xlib = system_x11("libX11.so.6");
            core::dynamic_library xext = system_x11("libXext.so.6");
            core::dynamic_library xinerama = system_x11("libXinerama.so.1");
            decltype(&XInitThreads) init = xlib.symbol_as<decltype(&XInitThreads)>("XInitThreads");
            decltype(&XOpenDisplay) open = xlib.symbol_as<decltype(&XOpenDisplay)>("XOpenDisplay");
            decltype(&XCloseDisplay) close = xlib.symbol_as<decltype(&XCloseDisplay)>("XCloseDisplay");
            decltype(&XCreateWindow) create = xlib.symbol_as<decltype(&XCreateWindow)>("XCreateWindow");
            decltype(&XDestroyWindow) destroy = xlib.symbol_as<decltype(&XDestroyWindow)>("XDestroyWindow");
            decltype(&XInternAtom) atom = xlib.symbol_as<decltype(&XInternAtom)>("XInternAtom");
            decltype(&XChangeProperty) property = xlib.symbol_as<decltype(&XChangeProperty)>("XChangeProperty");
            decltype(&XSetWMHints) hints = xlib.symbol_as<decltype(&XSetWMHints)>("XSetWMHints");
            decltype(&XSetWMNormalHints) normal = xlib.symbol_as<decltype(&XSetWMNormalHints)>("XSetWMNormalHints");
            decltype(&XSetWMProtocols) protocols = xlib.symbol_as<decltype(&XSetWMProtocols)>("XSetWMProtocols");
            decltype(&XMapWindow) map = xlib.symbol_as<decltype(&XMapWindow)>("XMapWindow");
            decltype(&XMoveResizeWindow) place = xlib.symbol_as<decltype(&XMoveResizeWindow)>("XMoveResizeWindow");
            decltype(&XCreateImage) image = xlib.symbol_as<decltype(&XCreateImage)>("XCreateImage");
            decltype(&XPutImage) put = xlib.symbol_as<decltype(&XPutImage)>("XPutImage");
            decltype(&XFlush) flush = xlib.symbol_as<decltype(&XFlush)>("XFlush");
            decltype(&XPending) pending = xlib.symbol_as<decltype(&XPending)>("XPending");
            decltype(&XNextEvent) next = xlib.symbol_as<decltype(&XNextEvent)>("XNextEvent");
            decltype(&XFree) release = xlib.symbol_as<decltype(&XFree)>("XFree");
            decltype(&XResourceManagerString) resources =
              xlib.symbol_as<decltype(&XResourceManagerString)>("XResourceManagerString");
            decltype(&XineramaIsActive) active = xinerama.symbol_as<decltype(&XineramaIsActive)>("XineramaIsActive");
            decltype(&XineramaQueryScreens) screens =
              xinerama.symbol_as<decltype(&XineramaQueryScreens)>("XineramaQueryScreens");
            decltype(&XShapeQueryExtension) shapes =
              xext.symbol_as<decltype(&XShapeQueryExtension)>("XShapeQueryExtension");
            decltype(&XShapeCombineRectangles) shape =
              xext.symbol_as<decltype(&XShapeCombineRectangles)>("XShapeCombineRectangles");

            bool ready() const {
                return init && open && close && create && destroy && atom && property && hints && normal && protocols &&
                  map && place && image && put && flush &&
                  pending && next && release && resources && active && screens && shapes && shape;
            }
        };

        const x11_functions &x11() {
            static const x11_functions functions = {};
            return functions;
        }

        f32 x11_scale(const char *resources) {
            // GLFW reads Xft.dpi too. Once the editor exists its own monitor snapshot takes precedence.
            if (resources != nullptr) {
                const std::string_view text(resources);
                constexpr std::string_view KEY = "Xft.dpi:";
                const usize found = text.find(KEY);
                if (found != std::string_view::npos) {
                    const usize start = text.find_first_not_of(" \t", found + KEY.size());
                    if (start != std::string_view::npos) {
                        f32 dpi = 0.0f;
                        const auto parsed = std::from_chars(text.data() + start, text.data() + text.size(), dpi);
                        if (parsed.ec == std::errc() && dpi >= 48.0f && dpi <= 768.0f) {
                            return dpi / 96.0f;
                        }
                    }
                }
            }
            return 1.0f;
        }

        class x11_card final : public splash_surface {
            private:
                const x11_functions &mX = x11();
                Display *mDisplay = nullptr;
                Screen *mScreen = nullptr;
                Window mWindow = 0;
                Atom mProtocols = 0;
                Atom mDelete = 0;
                i32 mXPos = 0;
                i32 mYPos = 0;
                i32 mWidth = 0;
                bool mClosed = false;

            public:
                x11_card() = default;
                ~x11_card() override {
                    if (mWindow != 0) {
                        mX.destroy(mDisplay, mWindow);
                    }
                    if (mDisplay != nullptr) {
                        mX.close(mDisplay);
                    }
                }

            public:
                bool connect() {
                    // Only the card thread uses this connection. Never change the process error handler,
                    // use GLFW's display or touch its queue, even while GLFW is being restarted.
                    mDisplay = mX.open(nullptr);
                    if (mDisplay == nullptr) {
                        return false;
                    }
                    mScreen = DefaultScreenOfDisplay(mDisplay);
                    const auto *visual = DefaultVisualOfScreen(mScreen);
                    int base = 0;
                    int error = 0;
                    return DefaultDepthOfScreen(mScreen) == 24 && visual->c_class == TrueColor &&
                      visual->red_mask == 0xff0000 && visual->green_mask == 0xff00 && visual->blue_mask == 0xff &&
                      mX.shapes(mDisplay, &base, &error) != 0;
                }

                splash_screen initial_screen() const override {
                    const f32 scale = x11_scale(mX.resources(mDisplay));
                    splash_screen result = {WidthOfScreen(mScreen) / 2, HeightOfScreen(mScreen) / 2, scale};
                    int count = 0;
                    auto *monitors = mX.active(mDisplay) ? mX.screens(mDisplay, &count) : nullptr;
                    if (monitors != nullptr) {
                        if (count > 0) {
                            result.x = monitors[0].x_org + monitors[0].width / 2;
                            result.y = monitors[0].y_org + monitors[0].height / 2;
                        }
                        mX.release(monitors);
                    }
                    return result;
                }

                bool paint(const splash_frame &frame, const splash_screen &screen, bool) override {
                    while (mX.pending(mDisplay) > 0) {
                        XEvent event = {};
                        mX.next(mDisplay, &event);
                        if (event.type == DestroyNotify && event.xdestroywindow.window == mWindow) {
                            mWindow = 0;
                            mClosed = true;
                        } else if (event.type == ClientMessage && event.xclient.window == mWindow &&
                          event.xclient.message_type == mProtocols && event.xclient.format == 32 &&
                          static_cast<Atom>(event.xclient.data.l[0]) == mDelete) {
                            mClosed = true;
                        }
                    }
                    if (mClosed) {
                        if (mWindow != 0) {
                            mX.destroy(mDisplay, mWindow);
                            mWindow = 0;
                            mX.flush(mDisplay);
                        }
                        return true;
                    }
                    const int x = screen.x - frame.width / 2;
                    const int y = screen.y - frame.height / 2;
                    const auto width = static_cast<unsigned int>(frame.width);
                    const auto height = static_cast<unsigned int>(frame.height);
                    const bool first = mWindow == 0;
                    if (first) {
                        // Let the window manager stack the card normally so another program can cover it.
                        XSetWindowAttributes attrs = {};
                        attrs.event_mask = StructureNotifyMask;
                        attrs.background_pixel = frame.pixels.front();
                        mWindow = mX.create(
                          mDisplay, RootWindowOfScreen(mScreen), x, y, width, height, 0, CopyFromParent, InputOutput,
                          DefaultVisualOfScreen(mScreen), CWEventMask | CWBackPixel, &attrs
                        );
                        if (mWindow == 0 || !set_hints(x, y)) {
                            return false;
                        }
                    } else if (x != mXPos || y != mYPos || frame.width != mWidth) {
                        mX.place(mDisplay, mWindow, x, y, width, height);
                    }
                    if (frame.width != mWidth) {
                        round_edges(frame, screen.scale);
                    }
                    mXPos = x;
                    mYPos = y;
                    mWidth = frame.width;
                    // Xlib splits the transfer to the server's request size. It only reads the source.
                    XImage *image = mX.image(
                      mDisplay, DefaultVisualOfScreen(mScreen), 24, ZPixmap, 0, nullptr, width, height, 32, 0
                    );
                    if (image == nullptr) {
                        return false;
                    }
                    const bool supported = image->bits_per_pixel == 32 && image->bytes_per_line == frame.width * 4;
                    if (supported) {
                        if (first) {
                            mX.map(mDisplay, mWindow);
                        }
                        image->data = reinterpret_cast<char *>(const_cast<u32 *>(frame.pixels.data()));
                        mX.put(mDisplay, mWindow, DefaultGCOfScreen(mScreen), image, 0, 0, 0, 0, width, height);
                        image->data = nullptr;
                        mX.flush(mDisplay);
                    }
                    XDestroyImage(image);
                    return supported;
                }

            private:
                bool set_hints(int x, int y) {
                    const Atom type = mX.atom(mDisplay, "_NET_WM_WINDOW_TYPE", False);
                    const Atom splash = mX.atom(mDisplay, "_NET_WM_WINDOW_TYPE_SPLASH", False);
                    const Atom state = mX.atom(mDisplay, "_NET_WM_STATE", False);
                    const Atom skipped[] = {
                      mX.atom(mDisplay, "_NET_WM_STATE_SKIP_TASKBAR", False),
                      mX.atom(mDisplay, "_NET_WM_STATE_SKIP_PAGER", False)
                    };
                    mProtocols = mX.atom(mDisplay, "WM_PROTOCOLS", False);
                    mDelete = mX.atom(mDisplay, "WM_DELETE_WINDOW", False);
                    if (!type || !splash || !state || !skipped[0] || !skipped[1] || !mProtocols || !mDelete) {
                        return false;
                    }
                    mX.property(
                      mDisplay, mWindow, type, XA_ATOM, 32, PropModeReplace,
                      reinterpret_cast<const unsigned char *>(&splash), 1
                    );
                    mX.property(
                      mDisplay, mWindow, state, XA_ATOM, 32, PropModeReplace,
                      reinterpret_cast<const unsigned char *>(skipped), 2
                    );
                    XSizeHints position = {};
                    position.flags = PPosition;
                    position.x = x;
                    position.y = y;
                    mX.normal(mDisplay, mWindow, &position);
                    // Request no keyboard input. Advertise only close, so the WM never has to kill our client.
                    XWMHints hints = {};
                    hints.flags = InputHint;
                    hints.input = False;
                    return mX.hints(mDisplay, mWindow, &hints) != 0 &&
                      mX.protocols(mDisplay, mWindow, &mDelete, 1) != 0;
                }

                void round_edges(const splash_frame &frame, f32 scale) const {
                    std::vector<XRectangle> rows = {};
                    const int radius = static_cast<int>(std::round(6.0f * scale));
                    for (int y = 0; y < frame.height; ++y) {
                        const int dy = std::max(0, radius - 1 - std::min(y, frame.height - 1 - y));
                        const int inset = radius - static_cast<int>(std::sqrt(radius * radius - dy * dy));
                        rows.push_back({
                          static_cast<short>(inset), static_cast<short>(y),
                          static_cast<unsigned short>(frame.width - 2 * inset), 1
                        });
                    }
                    mX.shape(
                      mDisplay, mWindow, ShapeBounding, 0, 0, rows.data(), frame.height, ShapeSet, YXBanded
                    );
                }
        };
    }

    bool using_x11_session() {
        return splash_on_x11(
          environment_value("XDG_SESSION_TYPE"), environment_value("DISPLAY"), environment_value("WAYLAND_DISPLAY")
        );
    }

    bool prepare_x11_card() {
        const auto &functions = x11();
        static const bool ready = functions.ready() && functions.init() != 0;
        return ready;
    }

    std::unique_ptr<splash_surface> open_splash_surface() {
        auto window = std::make_unique<x11_card>();
        if (!window->connect()) {
            return {};
        }
        return window;
    }
}
