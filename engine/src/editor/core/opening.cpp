#include "editor/core/opening.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/log.h"

#include <utility>

namespace conjure::editor {

    opening::opening() = default;

    opening::~opening() {
        end();
    }

    void opening::start(const editor_options &options, std::shared_ptr<startup_window> window) {
        end();
        mWindow.reset();
        if (options.headless || options.showHelp || options.aiStdio || options.aiPort.has_value() ||
            !options.execFile.empty() || !options.exportDirectory.empty() || !options.aiToken.empty() ||
            !options.aiInspectToken.empty()) {
            return;
        }
        mWindow = std::move(window);
        restart(nullptr);
    }

    void opening::restart(const platform::window *previous) {
        if (mWindow && !mActivity) {
            mRetry = false;
            mActivity = std::make_shared<engine::startup_activity>();
            mWindow->open(mActivity, previous);
        }
    }

    void opening::follow(std::string_view project, const platform::window *window) {
        if (mActivity) {
            mWindow->follow(project, window);
        }
    }

    bool opening::handoff(bool presented) {
        if (!mActivity) {
            return false;
        }
        if (!mActivity->failed.load()) {
            if (!mActivity->drawn) {
                return false;
            }
            if (!presented) {
                // Allow the renderer to resize once. A surface that cannot present until mapped must
                // still get its window. Do not keep the splash up waiting for an invisible swapchain.
                if (!mRetry) {
                    mRetry = true;
                    return false;
                }
            }
        }
        const auto activity = mActivity;
        end();
        // A genuine card failure has its own warning in end(), including one observed during the join.
        if (!presented && !activity->failed.load()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "Couldn't draw into the editor's window while it was hidden, so it opens now."
            );
        }
        return true;
    }

    void opening::end() {
        if (mActivity) {
            mWindow->close();
            if (mActivity->failed.load()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Could not display the startup card. Conjure will open without it.");
            }
            mActivity.reset();
        }
    }
}
