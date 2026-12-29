#pragma once

#include "editor/core/opening.h"

#include "conjure/core/types.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor::ui {

    struct splash_screen {
        i32 x = 0;    // monitor centre, in desktop pixels
        i32 y = 0;
        f32 scale = 1.0f;
    };

    // The card lock covers this pending change. A name can arrive before the new window has a monitor.
    struct splash_target {
        std::optional<splash_screen> screen = {};
        std::string name = {};
        bool changed = false;

        void follow(std::string_view project, std::optional<splash_screen> monitor);
        [[nodiscard]] bool take(splash_screen &destination, std::string &project);
    };

    struct splash_frame {
        i32 width = 0;
        i32 height = 0;
        std::vector<u32> pixels = {};  // top down, 0x00RRGGBB
    };

    [[nodiscard]] std::string splash_label(
      engine::startup_stage stage, std::string_view project, f32 available,
      const std::function<f32(std::string_view)> &measure
    );
    [[nodiscard]] i32 splash_highlight(u64 milliseconds) noexcept;
    [[nodiscard]] bool splash_on_x11(
      std::string_view session, std::string_view display, std::string_view wayland
    ) noexcept;

#if defined(CONJURE_EDITOR_X11_CARD) && CONJURE_EDITOR_X11_CARD
    [[nodiscard]] bool using_x11_session();
    [[nodiscard]] bool prepare_x11_card();
#endif

    class splash_picture {
        private:
            struct data;
            std::unique_ptr<data> mData{};

        public:
            splash_picture();
            ~splash_picture();

        public:
            [[nodiscard]] bool prepare(f32 scale);
            [[nodiscard]] const splash_frame &draw(
              engine::startup_stage stage, std::string_view project, u64 milliseconds
            );
    };

    // Owned entirely by the card thread, including construction and destruction.
    class splash_surface {
        public:
            virtual ~splash_surface() = default;
            [[nodiscard]] virtual splash_screen initial_screen() const = 0;
            [[nodiscard]] virtual bool paint(
              const splash_frame &frame, const splash_screen &screen, bool followed
            ) = 0;
    };

    [[nodiscard]] std::unique_ptr<splash_surface> open_splash_surface();
}
