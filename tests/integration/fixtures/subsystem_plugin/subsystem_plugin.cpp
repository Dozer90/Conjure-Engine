// The subsystem plugin of test_module_plugin's code sweep F073 cases: a module that hands the engine a subsystem
// through the application service, which a module cannot do yet (issue #351). tests/integration/CMakeLists.txt builds
// it twice with conjure_add_game_module, each under a module root of its own: subsystem_entry_plugin adds the
// subsystem from its entry, subsystem_activated_plugin (SUBSYSTEM_PLUGIN_FROM_ACTIVATED) from its onActivated.
// Whenever code of the subsystem runs it says so with a WARN line (the headless test engine records nothing below
// WARN), its destructor included: that destructor is this library's code, so it has to run while the library is
// mapped.

#include "conjure/modules/modules.h"

#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_subsystem.h"

#include <memory>
#include <string_view>
#include <utility>

namespace {
    using namespace conjure;
    using namespace conjure::modules;

    CONJURE_DEFINE_LOG_CATEGORY(LOG_SUBSYSTEM_PLUGIN, "subsystem_plugin");

    // What the plugin keeps of the subsystem it handed over, as a plugin that uses it later does, and whether that
    // is gone: the pointer is only followed while there is an object behind it.
    const engine::engine_subsystem *sHandedOver = nullptr;
    bool sDestroyed = false;

    class plugin_subsystem final : public engine::engine_subsystem {
        public:
            plugin_subsystem() = default;

            ~plugin_subsystem() override {
                sDestroyed = true;
                CONJURE_LOG_WARN(LOG_SUBSYSTEM_PLUGIN, "the plugin's subsystem was destroyed");
            }

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "plugin_subsystem";
            }

            [[nodiscard]] core::result<void> startup(engine::engine_context &context) override {
                (void) context;
                CONJURE_LOG_WARN(LOG_SUBSYSTEM_PLUGIN, "the plugin's subsystem started");
                return core::result<void>::success();
            }

            void shutdown(engine::engine_context &context) override {
                (void) context;
                CONJURE_LOG_WARN(LOG_SUBSYSTEM_PLUGIN, "the plugin's subsystem shut down");
            }
    };

    void hand_over_subsystem(module_context &context, std::string_view moment) {
        engine::application *app = context.try_service<engine::application>();
        if (app == nullptr) {
            return;
        }
        std::unique_ptr<plugin_subsystem> subsystem = std::make_unique<plugin_subsystem>();
        sHandedOver = subsystem.get();
        app->add_subsystem(std::move(subsystem));
        CONJURE_LOG_WARN(LOG_SUBSYSTEM_PLUGIN, "add_subsystem returned to the plugin's {}", moment);
    }

    void on_activated(module_context &context) {
#if defined(SUBSYSTEM_PLUGIN_FROM_ACTIVATED)
        hand_over_subsystem(context, "onActivated");
#else
        (void) context;
#endif
    }

    void on_deactivating(module_context &context) {
        (void) context;
        const bool readable = sHandedOver != nullptr && !sDestroyed;
        CONJURE_LOG_WARN(
          LOG_SUBSYSTEM_PLUGIN,
          "the plugin deactivated and read {}",
          readable ? sHandedOver->name() : "nothing: its subsystem is gone"
        );
    }

    module_entry_status plugin_entry(module_context &context) {
        context.registrar().set_lifecycle({&on_activated, &on_deactivating});
#if !defined(SUBSYSTEM_PLUGIN_FROM_ACTIVATED)
        hand_over_subsystem(context, "entry");
#endif
        return module_entry_status::OK;
    }
}

CONJURE_DECLARE_MODULE(plugin_entry)
