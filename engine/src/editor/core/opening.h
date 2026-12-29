#pragma once

#include "conjure/editor/editor_options.h"

#include "conjure/engine/application_desc.h"
#include "conjure/platform/window.h"

#include <memory>
#include <string_view>

namespace conjure::editor {

    // Only the executable provides a display. The UI copies the monitor and name here on the main thread.
    class startup_window {
        public:
            virtual ~startup_window() = default;
            virtual void open(std::shared_ptr<engine::startup_activity> activity, const platform::window *previous) = 0;
            virtual void follow(std::string_view project, const platform::window *window) = 0;
            virtual void close() = 0;
    };

    class opening {
        private:
            std::shared_ptr<startup_window> mWindow = {};
            std::shared_ptr<engine::startup_activity> mActivity = {};
            bool mRetry = false;

        public:
            opening();
            ~opening();
            opening(const opening &) = delete;
            opening &operator=(const opening &) = delete;

        public:
            void start(const editor_options &options, std::shared_ptr<startup_window> window);
            void restart(const platform::window *previous);
            void follow(std::string_view project, const platform::window *window);
            [[nodiscard]] const std::shared_ptr<engine::startup_activity> &activity() const noexcept {
                return mActivity;
            }
            [[nodiscard]] bool handoff(bool presented);
            void end();
    };
}
