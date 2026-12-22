// The failing-entry plugin of test_module_plugin's issue #354 cases: a module whose entry queues three main-thread
// tasks, one on the application's queue and two on core's process-wide one, and then fails. The module manager
// closes the library of a module that never loaded, with those tasks still queued. Each task that runs says so
// with a WARN line (the headless test engine records nothing below WARN), so a test counts which ones ran. Built
// by tests/integration/CMakeLists.txt with conjure_add_game_module, under a module root of its own.

#include "conjure/modules/modules.h"

#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/engine/application.h"

#include <string_view>

namespace {
    using namespace conjure;
    using namespace conjure::modules;

    CONJURE_DEFINE_LOG_CATEGORY(LOG_FAILING_ENTRY_PLUGIN, "failing_entry_plugin");

    void report(std::string_view kind) {
        CONJURE_LOG_WARN(LOG_FAILING_ENTRY_PLUGIN, "ran a task queued by the failed entry: {}", kind);
    }

    void entry_function_task() {
        report("a function, core's queue");
    }

    module_entry_status plugin_entry(module_context &context) {
        if (engine::application *app = context.try_service<engine::application>(); app != nullptr) {
            app->post_to_main_thread([] { report("a lambda, the application's queue"); });
        }
        core::jobs::post_to_main_thread([] { report("a lambda, core's queue"); });
        core::jobs::post_to_main_thread(&entry_function_task);
        return module_entry_status::FAILED;
    }
}

CONJURE_DECLARE_MODULE(plugin_entry)
