#include "editor/ui/splash.h"

#include "conjure/editor/ui/editor_layer.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/engine/game_screen.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <stop_token>
#include <utility>

namespace conjure::editor::ui {

    std::string splash_label(
      engine::startup_stage stage, std::string_view project, f32 available,
      const std::function<f32(std::string_view)> &measure
    ) {
        if (stage == engine::startup_stage::STARTING || project.empty()) {
            return "Starting Conjure...";
        }
        std::string line = stage == engine::startup_stage::SCANNING ? "Scanning assets for " : "Compiling scripts for ";
        // The suffix belongs even to an uncut name. Keep complete UTF-8 characters and measure the actual face.
        line += "...";
        while (!project.empty()) {
            usize bytes = 1;
            while (bytes < project.size() && (static_cast<u8>(project[bytes]) & 0xc0u) == 0x80u) {
                ++bytes;
            }
            const usize at = line.size() - 3;
            line.insert(at, project.substr(0, bytes));
            if (measure(line) > available) {
                line.erase(at, bytes);
                break;
            }
            project.remove_prefix(bytes);
        }
        return line;
    }

    bool splash_on_x11(std::string_view session, std::string_view display, std::string_view wayland) noexcept {
        return !display.empty() && session != "wayland" && (session == "x11" || wayland.empty());
    }

    i32 splash_highlight(u64 milliseconds) noexcept {
        const u64 phase = milliseconds % 2400u;
        const u64 distance = std::min(phase, 2400u - phase);
        return static_cast<i32>((distance * 251u + 600u) / 1200u);
    }

    void splash_target::follow(std::string_view project, std::optional<splash_screen> monitor) {
        name = project;
        if (monitor) {
            screen = monitor;
        }
        changed = true;
    }

    bool splash_target::take(splash_screen &destination, std::string &project) {
        if (!changed) {
            return false;
        }
        destination = screen.value_or(destination);
        project = std::move(name);
        changed = false;
        return true;
    }

#if defined(CONJURE_EDITOR_STARTUP_WINDOW) && CONJURE_EDITOR_STARTUP_WINDOW
    namespace {
        // A snapshot taken only by the main thread. The card never calls GLFW or follows a project pointer.
        std::optional<splash_screen> screen_for_card(const platform::window *window) {
            if (window == nullptr || window->monitors().empty()) {
                return std::nullopt;
            }
            const auto all = window->monitors();
            const auto position = window->position();
            const auto size = window->window_size();
            const auto index = engine::monitor_at(all, position, size);
            const auto *target = &all[index.value_or(0)];
            if (!index) {
                for (const auto &candidate : all) {
                    if (candidate.isPrimary) {
                        target = &candidate;
                        break;
                    }
                }
            }
            const auto &monitor = *target;
            return splash_screen{
              monitor.position.x + static_cast<i32>(monitor.currentMode.width / 2u),
              monitor.position.y + static_cast<i32>(monitor.currentMode.height / 2u),
              engine::monitor_ui_scale(all, position, size)
            };
        }

        class desktop_card final : public startup_window {
            private:
                std::mutex mMutex = {};
                std::condition_variable_any mWake = {};
                splash_target mTarget = {};
                std::unique_ptr<core::jobs::dedicated_thread> mThread{};

            public:
                desktop_card() = default;
                ~desktop_card() override {
                    close();
                }

            public:
                void open(
                  std::shared_ptr<engine::startup_activity> activity, const platform::window *previous
                ) override {
                    close();
#if defined(CONJURE_EDITOR_X11_CARD) && CONJURE_EDITOR_X11_CARD
                    // After filtering command launches, before any other thread (including GLFW) can use Xlib.
                    if (!prepare_x11_card()) {
                        activity->failed = true;
                        return;
                    }
#endif
                    mTarget = {.screen = screen_for_card(previous), .changed = true};
                    mThread = std::make_unique<core::jobs::dedicated_thread>(
                      "startup-card",
                      [this, activity = std::move(activity)](std::stop_token stop) {
                          if (!run(stop, *activity) && !stop.stop_requested()) {
                              activity->failed = true;
                          }
                      }
                    );
                }

                void follow(std::string_view project, const platform::window *window) override {
                    const auto screen = screen_for_card(window);
                    {
                        const std::lock_guard guard(mMutex);
                        mTarget.follow(project, screen);
                    }
                    mWake.notify_one();
                }

                void close() override {
                    // The dedicated thread requests stop and joins. The stop-aware wait wakes immediately.
                    mThread.reset();
                }

            private:
                bool run(std::stop_token stop, const engine::startup_activity &activity) {
                    using card_clock = std::chrono::steady_clock;
                    using milliseconds = std::chrono::milliseconds;
                    const auto start = card_clock::now();
                    splash_picture picture = {};
                    auto surface = open_splash_surface();
                    if (!surface) {
                        return false;
                    }
                    splash_screen screen = surface->initial_screen();
                    std::string name = {};
                    f32 scale = 0.0f;
                    while (!stop.stop_requested()) {
                        bool followed = false;
                        {
                            const std::lock_guard guard(mMutex);
                            followed = mTarget.take(screen, name);
                        }
                        if (screen.scale != scale) {
                            if (!picture.prepare(screen.scale)) {
                                return false;
                            }
                            scale = screen.scale;
                        }
                        if (stop.stop_requested()) {
                            break;
                        }
                        const auto elapsed = std::chrono::duration_cast<milliseconds>(card_clock::now() - start);
                        const auto &frame = picture.draw(activity.stage(), name, static_cast<u64>(elapsed.count()));
                        if (!stop.stop_requested() && !surface->paint(frame, screen, followed)) {
                            return false;
                        }
                        std::unique_lock lock(mMutex);
                        mWake.wait_for(lock, stop, milliseconds(16), [this]() { return mTarget.changed; });
                    }
                    return true;
                }
        };
    }

#endif

    std::shared_ptr<startup_window> create_startup_window() {
#if defined(CONJURE_EDITOR_STARTUP_WINDOW) && CONJURE_EDITOR_STARTUP_WINDOW
    #if defined(CONJURE_EDITOR_X11_CARD) && CONJURE_EDITOR_X11_CARD
        if (!using_x11_session()) {
            return {};
        }
    #endif
        return std::make_shared<desktop_card>();
#else
        return {};
#endif
    }
}
