// The posting plugin of test_module_plugin's issue #354 cases: a module whose code queues main-thread tasks on both
// of the engine's queues, the application's own and core's process-wide one. Two as it activates, which a loaded
// module's next frame runs like any other task, and six as it deactivates, which are still queued when an unload
// or a full reload closes this library. Each task that runs says so with a WARN line (the headless test engine
// records nothing below WARN), so a test counts which ones ran. Built by tests/integration/CMakeLists.txt with
// conjure_add_game_module, under a module root of its own.

#include "conjure/modules/modules.h"

#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/engine/application.h"

#include <memory>
#include <string_view>

namespace {
    using namespace conjure;
    using namespace conjure::modules;

    CONJURE_DEFINE_LOG_CATEGORY(LOG_POSTING_PLUGIN, "posting_plugin");

    void report(std::string_view moment, std::string_view kind) {
        CONJURE_LOG_WARN(LOG_POSTING_PLUGIN, "ran a task queued at {}: {}", moment, kind);
    }

    void activation_function_task() {
        report("activation", "a function, core's queue");
    }

    void deactivation_function_task_own_queue() {
        report("deactivation", "a function, the application's queue");
    }

    void deactivation_function_task_core_queue() {
        report("deactivation", "a function, core's queue");
    }

    /// <summary>
    /// Queues one more task when the task that holds it goes, run or dropped: what a captured object's destructor
    /// may do.
    /// </summary>
    struct posts_when_released {
        posts_when_released() = default;
        posts_when_released(const posts_when_released &) = delete;
        posts_when_released &operator=(const posts_when_released &) = delete;

        ~posts_when_released() {
            core::jobs::post_to_main_thread([] { report("deactivation", "a lambda queued by a destructor"); });
        }
    };

    void on_activated(module_context &context) {
        if (engine::application *app = context.try_service<engine::application>(); app != nullptr) {
            app->post_to_main_thread([] { report("activation", "a lambda, the application's queue"); });
        }
        core::jobs::post_to_main_thread(&activation_function_task);
    }

    void on_deactivating(module_context &context) {
        const std::string_view moment = "deactivation";
        if (engine::application *app = context.try_service<engine::application>(); app != nullptr) {
            app->post_to_main_thread([moment] { report(moment, "a lambda, the application's queue"); });
            app->post_to_main_thread(&deactivation_function_task_own_queue);
        }
        core::jobs::post_to_main_thread([moment] { report(moment, "a lambda, core's queue"); });
        core::jobs::post_to_main_thread(&deactivation_function_task_core_queue);
        core::jobs::post_to_main_thread([moment, held = std::make_shared<posts_when_released>()] {
            (void) held;
            report(moment, "a lambda that holds an object, core's queue");
        });
    }

    module_entry_status plugin_entry(module_context &context) {
        context.registrar().set_lifecycle({&on_activated, &on_deactivating});
        return module_entry_status::OK;
    }
}

CONJURE_DECLARE_MODULE(plugin_entry)
