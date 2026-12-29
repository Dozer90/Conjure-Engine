#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/fake_ui_router.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/image.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/result.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/modules/module_consumer.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "text/glyph_rasteriser.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
#include "conjure/core/json/document.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_runtime.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "gltf_test_builder.h"
    #include "conjure/assets/asset_cache.h"
    #include "conjure/assets/asset_cooker.h"
    #include "conjure/assets/asset_database.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/core/json/writer.h"
    #include "conjure/core/uuid.h"
    #include "conjure/engine/model_prefab.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/gpu_ids.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/model_asset.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/backend.h"
    #include "conjure/rhi/device.h"
    #include "conjure/scene/components.h"
    #include "conjure/scene/prefab.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// application.h (docs/design/06_engine_loop.md 4.2, R13): the state machine, the simulation modes, the
// step variants, quit codes, the main-thread queue, the injected clock, the kept startup-scene failure and the
// anti-aliasing a project starts the renderer with (anti-aliasing design 2.5), and read_back_offscreen
// (W5-GOLDEN-NIGHTLY-B): its refusals everywhere, and on D3D12's software adapter (WARP) the picture a headless
// runtime's camera draws into the off-screen target, lit and as the ambient-occlusion debug view. The [gpu] cases
// name D3D12 explicitly and need the probe of engine_test_support.cpp: they skip (77) where D3D12 is not compiled.
// Also the module requests a frame applies at its sync point (code sweep A14-1) and the runtime-loading startup
// window the runtime host's application opens and closes (#222), and a runtime component's load and removal.

namespace {

    /// <summary>
    /// A module component that is not trivially copyable: its ops are the module binary's code.
    /// </summary>
    struct requested_label {
        std::string text = "label";
    };
}

CONJURE_REFLECT_STRUCT(requested_label, "test.requested_label", CONJURE_FIELD(text));
CONJURE_COMPONENT(requested_label, "test.requested_label");

namespace {

    /// <summary>
    /// The payload of the asset type the asset module registers. It stands for a type a plugin's library
    /// defines: while one is loaded, the module cannot unload.
    /// </summary>
    struct held_note {
        std::string text = {};
    };
}

CONJURE_DECLARE_ASSET_TYPE(held_note, "test.application.held_note");

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// Runs of request_module_entry, and the calls each of its "binaries" made through requested_label's ops:
    /// the entry's first run is binary 0, every later run (a reload) binary 1.
    /// </summary>
    u32 sRequestModuleEntries = 0;
    std::array<u32, 2> sRequestedLabelOps = {};

    template <usize Binary>
    struct requested_label_binary {
        static void construct(void *destination, u32 count) {
            ++sRequestedLabelOps[Binary];
            ecs::make_component_ops<requested_label>().constructDefault(destination, count);
        }

        static void destruct(void *object, u32 count) {
            ++sRequestedLabelOps[Binary];
            ecs::make_component_ops<requested_label>().destruct(object, count);
        }

        static void relocate(void *destination, void *source, u32 count) {
            ++sRequestedLabelOps[Binary];
            ecs::make_component_ops<requested_label>().relocate(destination, source, count);
        }

        static void copy(void *destination, const void *source, u32 count) {
            ++sRequestedLabelOps[Binary];
            ecs::make_component_ops<requested_label>().copy(destination, source, count);
        }

        [[nodiscard]] static ecs::component_type_desc desc() {
            ecs::component_type_desc described = ecs::describe_component<requested_label>();
            described.ops = ecs::component_ops{&construct, &destruct, &relocate, &copy};
            return described;
        }
    };

    /// <summary>
    /// The entry of the static module the request cases load: it registers requested_label with the ops of
    /// the binary this run stands for.
    /// </summary>
    modules::module_entry_status request_module_entry(modules::module_context &context) {
        ++sRequestModuleEntries;
        const ecs::component_type_desc label =
          sRequestModuleEntries == 1 ? requested_label_binary<0>::desc() : requested_label_binary<1>::desc();
        context.registrar().register_extension(label);
        return modules::module_entry_status::OK;
    }

    constexpr const char *REQUEST_MODULE_MANIFEST =
      R"({"schema": 1, "name": "test.requests", "version": "1.0.0", "engine": "*"})";

    constexpr const char *READER_MODULE_MANIFEST =
      R"({"schema": 1, "name": "test.reader_requests", "version": "1.0.0", "engine": "*"})";

    /// <summary>
    /// The registry an off-thread reader opens on while the reader module deactivates (null: no reader), the
    /// reader's progress, and whether it was reading when onDeactivating returned.
    /// </summary>
    const ecs::component_registry *sReaderRegistry = nullptr;
    std::atomic<bool> sReaderStarted = false;
    std::atomic<bool> sReaderEntered = false;
    bool sReaderEnteredDuringDeactivation = false;
    std::optional<core::jobs::dedicated_thread> sDeactivationReader = std::nullopt;

    /// <summary>
    /// onDeactivating of the reader module (code sweep A14-3 review S1). It runs after the consumers' can_detach
    /// and before their detach: an asset loader that starts reading component descriptions there, on a job
    /// thread, and keeps reading until the case stops it. It waits until the reader has started and, bounded,
    /// until it reads.
    /// </summary>
    void open_reader_while_deactivating(modules::module_context &context) {
        CONJURE_UNUSED(context);
        if (sReaderRegistry == nullptr || sDeactivationReader.has_value()) {
            return;
        }
        const ecs::component_registry *registry = sReaderRegistry;
        sDeactivationReader.emplace("deactivation reader", [registry](std::stop_token stop) {
            sReaderStarted.store(true, std::memory_order_release);
            const ecs::registry_read_scope reading(*registry);
            sReaderEntered.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
        });
        while (!sReaderStarted.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (u32 spin = 0; spin < 100000 && !sReaderEntered.load(std::memory_order_acquire); ++spin) {
            std::this_thread::yield();
        }
        sReaderEnteredDuringDeactivation = sReaderEntered.load(std::memory_order_acquire);
    }

    /// <summary>
    /// request_module_entry, plus the reader that starts while the module deactivates.
    /// </summary>
    modules::module_entry_status reader_module_entry(modules::module_context &context) {
        const modules::module_entry_status status = request_module_entry(context);
        context.registrar().set_lifecycle(modules::module_lifecycle{.onDeactivating = &open_reader_while_deactivating});
        return status;
    }

    /// <summary>
    /// A user subsystem that records whether the runtime-loading startup window was open when it started.
    /// </summary>
    class loading_window_probe final : public engine_subsystem {
        private:
            bool *mOpenAtStartup = nullptr;

        public:
            explicit loading_window_probe(bool &openAtStartup) :
                mOpenAtStartup(&openAtStartup) {}
            ~loading_window_probe() override = default;

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "loading_window_probe";
            }

            [[nodiscard]] core::result<void> startup(engine_context &) override {
                *mOpenAtStartup = core::runtime_loading::is_startup_window_open();
                return core::result<void>::success();
            }

            void shutdown(engine_context &) override {}
    };

    /// <summary>
    /// A layer that keeps every event from the game while a case says so.
    /// </summary>
    class keeping_layer final : public layer {
        public:
            bool mKeeps = false;        // as a host's ImGui keeps the mouse

        public:
            keeping_layer() :
                layer("keeping") {}
            ~keeping_layer() override = default;

        public:
            [[nodiscard]] bool on_event(engine_context &, const platform::event &) override {
                return mKeeps;
            }
    };

    /// <summary>
    /// A layer that quits with a code on its first update.
    /// </summary>
    class quitting_layer final : public layer {
        private:
            exit_code mCode = exit_code::OK;

        public:
            explicit quitting_layer(exit_code code) :
                layer("quitter"),
                mCode(code) {}
            ~quitting_layer() override = default;

        public:
            void on_update(engine_context &context) override {
                context.app->request_quit(mCode);
            }
    };

    /// <summary>
    /// A layer that requests a time scale in the update of one frame, between UPDATE and LATE_UPDATE as a script's
    /// OnUpdate would, and records the scale engine_time holds at that frame's end.
    /// </summary>
    class time_scale_request_layer final : public layer {
        private:
            u64 mFrame = 0;
            f32 mRequested = 1.0f;
            f32 mScaleAtFrameEnd = -1.0f;

        public:
            time_scale_request_layer(u64 frame, f32 requested) :
                layer("time_scale_request"),
                mFrame(frame),
                mRequested(requested) {}
            ~time_scale_request_layer() override = default;

        public:
            void on_update(engine_context &context) override {
                if (context.time->frameIndex == mFrame) {
                    CONJURE_CHECK_OK(context.app->request_time_scale(mRequested));
                }
            }

            void on_frame_end(engine_context &context) override {
                if (context.time->frameIndex == mFrame) {
                    mScaleAtFrameEnd = context.time->timeScale;
                }
            }

            [[nodiscard]] f32 scale_at_frame_end() const noexcept {
                return mScaleAtFrameEnd;
            }
    };

    /// <summary>
    /// A glyph rasteriser that makes no context: it stands in for the one a holder of conjure_freetype installs.
    /// </summary>
    class application_test_rasteriser final : public text::detail::glyph_rasteriser {
        public:
            [[nodiscard]] core::result<std::unique_ptr<text::detail::glyph_rasteriser_context>> create_context()
              override {
                return core::make_error(core::error_code::UNSUPPORTED, "the stand-in rasteriser draws nothing");
            }
    };

    /// <summary>
    /// Uninstalls the process's rasteriser when it goes out of scope, so a case that installs one and then fails a
    /// REQUIRE leaves none behind for the later cases of the same run.
    /// </summary>
    class uninstall_rasteriser_at_exit {
        public:
            uninstall_rasteriser_at_exit() = default;
            ~uninstall_rasteriser_at_exit() {
                text::detail::install_glyph_rasteriser(nullptr);
            }

            uninstall_rasteriser_at_exit(const uninstall_rasteriser_at_exit &) = delete;
            uninstall_rasteriser_at_exit &operator=(const uninstall_rasteriser_at_exit &) = delete;
            uninstall_rasteriser_at_exit(uninstall_rasteriser_at_exit &&) = delete;
            uninstall_rasteriser_at_exit &operator=(uninstall_rasteriser_at_exit &&) = delete;
    };

    /// <summary>
    /// What a queued main-thread task holds: it writes "<name>.destroyed" to the log when the last task holding it
    /// is destroyed, whether that task ran or was dropped.
    /// </summary>
    class task_cargo final {
        private:
            std::vector<std::string> *mLog = nullptr;
            std::string mName = {};

        public:
            task_cargo(std::vector<std::string> &log, std::string name) :
                mLog(&log),
                mName(std::move(name)) {}
            ~task_cargo() {
                mLog->push_back(mName + ".destroyed");
            }

            task_cargo(const task_cargo &) = delete;
            task_cargo &operator=(const task_cargo &) = delete;

        public:
            void ran() const {
                mLog->push_back(mName + ".ran");
            }
    };

    /// <summary>
    /// Calls 'atExit' when it is destroyed: what a queued task holds may post another task as it goes.
    /// </summary>
    class calls_when_destroyed final {
        private:
            std::function<void()> mAtExit = {};

        public:
            explicit calls_when_destroyed(std::function<void()> atExit) :
                mAtExit(std::move(atExit)) {}
            ~calls_when_destroyed() {
                mAtExit();
            }

            calls_when_destroyed(const calls_when_destroyed &) = delete;
            calls_when_destroyed &operator=(const calls_when_destroyed &) = delete;
    };

    /// <summary>
    /// A subsystem whose first shutdown posts one task to core's main-thread queue, as a subsystem does that
    /// finishes work on another thread while it stops. The queue then holds the only copy of the task.
    /// </summary>
    class late_post_subsystem final : public engine_subsystem {
        private:
            std::function<void()> mTask = {};

        public:
            explicit late_post_subsystem(std::function<void()> task) :
                mTask(std::move(task)) {}
            ~late_post_subsystem() override = default;

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "late_post";
            }

            [[nodiscard]] core::result<void> startup(engine_context &context) override {
                (void) context;
                return core::result<void>::success();
            }

            void shutdown(engine_context &context) override {
                (void) context;
                if (mTask) {
                    core::jobs::post_to_main_thread(std::exchange(mTask, nullptr));
                }
            }
    };

    /// <summary>
    /// Runs what is left in core's main-thread queue when it goes out of scope. The queue is the process's, so a
    /// case that fails must not leave the next one a task that points into its stack. Declare it after what the
    /// tasks of the case refer to.
    /// </summary>
    class run_core_queue_at_exit {
        public:
            run_core_queue_at_exit() = default;
            ~run_core_queue_at_exit() {
                core::jobs::set_main_thread();
                while (core::jobs::drain_main_thread_queue() > 0) {
                }
            }

            run_core_queue_at_exit(const run_core_queue_at_exit &) = delete;
            run_core_queue_at_exit &operator=(const run_core_queue_at_exit &) = delete;
            run_core_queue_at_exit(run_core_queue_at_exit &&) = delete;
            run_core_queue_at_exit &operator=(run_core_queue_at_exit &&) = delete;
    };

    /// <summary>
    /// Index of 'entry' in 'log', or log.size() when it is not there.
    /// </summary>
    [[nodiscard]] usize position_in(const std::vector<std::string> &log, std::string_view entry) {
        return static_cast<usize>(std::distance(log.begin(), std::find(log.begin(), log.end(), entry)));
    }

    /// <summary>
    /// Index of the first of 'messages' that contains 'text', or messages.size() when none does.
    /// </summary>
    [[nodiscard]] usize first_message_with(const std::vector<std::string> &messages, std::string_view text) {
        const auto found = std::find_if(messages.begin(), messages.end(), [text](const std::string &message) {
            return message.find(text) != std::string::npos;
        });
        return static_cast<usize>(std::distance(messages.begin(), found));
    }

    /// <summary>
    /// What a queued task holds in the cases that place its end among the engine's own log lines: it logs
    /// "<name> is destroyed" when the last task holding it is destroyed. A module logs "unloaded module" once
    /// its binary is closed, and what a task of that module holds has to be destroyed before then.
    /// </summary>
    [[nodiscard]] std::shared_ptr<calls_when_destroyed> logs_when_destroyed(std::string name) {
        return std::make_shared<calls_when_destroyed>([name = std::move(name)]() {
            CONJURE_LOG_INFO(LOG_ENGINE, "{} is destroyed", name);
        });
    }

    /// <summary>
    /// inline_config() with INFO lines logged: "unloaded module" and the line of logs_when_destroyed are INFO.
    /// </summary>
    [[nodiscard]] engine_config config_with_info_lines() {
        engine_config config = engine_test::inline_config();
        config.logLevel = core::log_level::INFO;
        return config;
    }

    /// <summary>
    /// A subsystem whose startup runs the function the case gives it, as a game's own subsystem does its work
    /// when it starts: after the modules have loaded.
    /// </summary>
    class startup_call_subsystem final : public engine_subsystem {
        private:
            std::function<void(engine_context &)> mAtStartup = {};

        public:
            explicit startup_call_subsystem(std::function<void(engine_context &)> atStartup) :
                mAtStartup(std::move(atStartup)) {}
            ~startup_call_subsystem() override = default;

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "startup_call";
            }

            [[nodiscard]] core::result<void> startup(engine_context &context) override {
                mAtStartup(context);
                return core::result<void>::success();
            }

            void shutdown(engine_context &context) override {
                (void) context;
            }
    };

    /*-----------------------------------------------------------------------*/
    // A static module that hands the engine a subsystem, from its entry or from its onActivated.

    /// <summary>
    /// What the subsystem-adding module does. A case sets it before the module loads: the log its probe subsystem
    /// and its own code write to, and whether the subsystem is added from onActivated (from the entry otherwise).
    /// </summary>
    struct subsystem_adder_setup {
        std::vector<std::string> *log = nullptr;
        bool fromActivated = false;
        const engine_subsystem *added = nullptr;        // what the module keeps of the subsystem it handed over
    };

    subsystem_adder_setup sSubsystemAdder = {};

    void hand_over_probe_subsystem(modules::module_context &context, std::string_view moment) {
        application *app = context.try_service<application>();
        if (app == nullptr || sSubsystemAdder.log == nullptr) {
            return;
        }
        std::unique_ptr<engine_subsystem> subsystem =
          std::make_unique<engine_test::probe_subsystem>("of_module", *sSubsystemAdder.log);
        sSubsystemAdder.added = subsystem.get();
        app->add_subsystem(std::move(subsystem));
        sSubsystemAdder.log->push_back(std::string(moment) + ": add_subsystem returned");
    }

    /// <summary>
    /// What the module finds of its subsystem as it deactivates. Whether it is gone is read from the log, which the
    /// subsystem's destructor writes to, so the pointer is only followed while there is an object behind it.
    /// </summary>
    [[nodiscard]] std::string subsystem_seen_by_module() {
        const std::vector<std::string> &log = *sSubsystemAdder.log;
        if (std::find(log.begin(), log.end(), "of_module.destroyed") != log.end()) {
            return "a destroyed subsystem";
        }
        return sSubsystemAdder.added != nullptr ? std::string(sSubsystemAdder.added->name()) : "no subsystem";
    }

    void subsystem_adder_activated(modules::module_context &context) {
        if (sSubsystemAdder.fromActivated) {
            hand_over_probe_subsystem(context, "onActivated");
        }
    }

    void subsystem_adder_deactivating(modules::module_context &context) {
        CONJURE_UNUSED(context);
        if (sSubsystemAdder.log != nullptr) {
            sSubsystemAdder.log->push_back("onDeactivating reads " + subsystem_seen_by_module());
        }
    }

    modules::module_entry_status subsystem_adder_entry(modules::module_context &context) {
        context.registrar().set_lifecycle(
          modules::module_lifecycle{&subsystem_adder_activated, &subsystem_adder_deactivating}
        );
        if (!sSubsystemAdder.fromActivated) {
            hand_over_probe_subsystem(context, "entry");
        }
        return modules::module_entry_status::OK;
    }

    constexpr std::string_view SUBSYSTEM_ADDER = "test.f073_subsystem";
    constexpr const char *SUBSYSTEM_ADDER_MANIFEST =
      R"({"schema": 1, "name": "test.f073_subsystem", "version": "1.0.0", "engine": "*"})";

    [[nodiscard]] modules::static_module_desc subsystem_adder_desc() {
        modules::static_module_desc desc = {};
        desc.identifier = "test.f073_subsystem";
        desc.manifestJson = SUBSYSTEM_ADDER_MANIFEST;
        desc.entry = &modules::detail::entry_thunk<&subsystem_adder_entry>;
        return desc;
    }

    /// <summary>
    /// Sets what the subsystem-adding module does for one case, and clears it when the case ends.
    /// </summary>
    struct subsystem_adder_scope {
        subsystem_adder_scope(std::vector<std::string> &log, bool fromActivated) {
            sSubsystemAdder = {&log, fromActivated};
        }

        ~subsystem_adder_scope() {
            sSubsystemAdder = {};
        }

        subsystem_adder_scope(const subsystem_adder_scope &) = delete;
        subsystem_adder_scope &operator=(const subsystem_adder_scope &) = delete;
    };

    /// <summary>
    /// A consumer that never lets go of the module 'keeps': the module manager then marks the module FAULTED as it
    /// detaches and never closes it.
    /// </summary>
    class keeping_consumer final : public modules::module_consumer {
        public:
            modules::module_id keeps = {};

        public:
            keeping_consumer() = default;
            ~keeping_consumer() override = default;

        public:
            [[nodiscard]] core::string_id name() const noexcept override {
                return core::string_id("test.keeping");
            }

            [[nodiscard]] core::result<void> validate(
              modules::module_id,
              const modules::module_registration_set &,
              const modules::module_registry &
            ) override {
                return {};
            }

            void attach(
              modules::module_id,
              modules::module_context &,
              const modules::module_registration_set &
            ) override {}

            [[nodiscard]] core::result<void> can_detach(modules::module_id, modules::unload_policy) override {
                return {};
            }

            void detach(modules::module_id, modules::reload_context *) override {}
            void restore(modules::module_id, const modules::reload_context &) override {}

            [[nodiscard]] u32 live_use_count(modules::module_id id) const override {
                return keeps.is_valid() && id == keeps ? 1 : 0;
            }
    };

    /*-----------------------------------------------------------------------*/
    // A static module that registers nothing: something to load.

    modules::module_entry_status plain_module_entry(modules::module_context &context) {
        CONJURE_UNUSED(context);
        return modules::module_entry_status::OK;
    }

    [[nodiscard]] modules::static_module_desc plain_module_desc() {
        modules::static_module_desc desc = {};
        desc.identifier = "test.plain_module";
        desc.manifestJson = R"({"schema": 1, "name": "test.plain_module", "version": "1.0.0", "engine": "*"})";
        desc.entry = &modules::detail::entry_thunk<&plain_module_entry>;
        return desc;
    }

    /*-----------------------------------------------------------------------*/
    // A static module that posts a task to core's main-thread queue as it deactivates.

    /// <summary>
    /// The task the posting module posts from its onDeactivating (empty: none). A plugin that tells the main
    /// thread something as it goes posts the same way, and the task's code is then the plugin's.
    /// </summary>
    std::function<void()> sDeactivationTask = {};

    void post_while_deactivating(modules::module_context &context) {
        CONJURE_UNUSED(context);
        if (sDeactivationTask) {
            core::jobs::post_to_main_thread(std::exchange(sDeactivationTask, nullptr));
        }
    }

    modules::module_entry_status posting_module_entry(modules::module_context &context) {
        context.registrar().set_lifecycle(modules::module_lifecycle{.onDeactivating = &post_while_deactivating});
        return modules::module_entry_status::OK;
    }

    constexpr const char *POSTING_MODULE_MANIFEST =
      R"({"schema": 1, "name": "test.f582_posting", "version": "1.0.0", "engine": "*"})";

    /*-----------------------------------------------------------------------*/
    // A static module that registers the held_note asset type, and its one asset.

    class held_note_loader final : public assets::typed_asset_loader<held_note, held_note> {
        public:
            held_note_loader() {}
            ~held_note_loader() override {}

        protected:
            [[nodiscard]] core::result<held_note> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override {
                CONJURE_UNUSED(context);
                CONJURE_UNUSED(payloadBytes);
                return held_note{};
            }

            [[nodiscard]] core::result<held_note> finalise_typed(
              const assets::finalise_context &context,
              held_note &&intermediate
            ) const override {
                CONJURE_UNUSED(context);
                return std::move(intermediate);
            }
    };

    [[nodiscard]] std::unique_ptr<assets::asset_loader> create_held_note_loader() {
        return std::make_unique<held_note_loader>();
    }

    modules::module_entry_status held_note_module_entry(modules::module_context &context) {
        assets::asset_type_extension_desc type = {};
        type.name = "test.application.held_note";
        type.version = 1;
        type.createLoader = &create_held_note_loader;
        context.registrar().register_extension(type);
        return modules::module_entry_status::OK;
    }

    constexpr const char *HELD_NOTE_MODULE_MANIFEST =
      R"({"schema": 1, "name": "test.f582_assets", "version": "1.0.0", "engine": "*"})";

    [[nodiscard]] modules::static_module_desc held_note_module_desc() {
        modules::static_module_desc desc = {};
        desc.identifier = "test.f582_assets";
        desc.manifestJson = HELD_NOTE_MODULE_MANIFEST;
        desc.entry = &modules::detail::entry_thunk<&held_note_module_entry>;
        return desc;
    }

    [[nodiscard]] assets::asset_id held_note_id() noexcept {
        return assets::asset_id(0x5820000000000001ull, 0x4000000000000001ull);
    }

    /// <summary>
    /// Loads the asset module into a started engine, then its one asset, and returns the handle that keeps the
    /// asset LOADED. Until that handle is gone and the asset collected, the module's type is in use.
    /// </summary>
    [[nodiscard]] core::result<assets::asset_handle> load_held_note(
      const engine_context &context,
      const modules::static_module_desc &moduleDesc
    ) {
        if (context.modules == nullptr) {
            return core::make_error(core::error_code::INVALID_STATE, "no module manager for the held note");
        }
        CONJURE_TRY_ASSIGN(const modules::module_id added, context.modules->add_static_module(moduleDesc));
        CONJURE_TRY(context.modules->load(added));

        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<held_note>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = held_note_id();
        std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
        source->add(assets::make_cooked_blob(header, {}, {std::byte{1}}), "assets://held.note");
        if (context.assets == nullptr) {
            return core::make_error(core::error_code::INVALID_STATE, "no asset manager for the held note");
        }
        assets::asset_manager &assetManager = *context.assets;
        assetManager.add_source(std::move(source));
        assets::asset_handle handle = assetManager.load(held_note_id());
        assetManager.flush();
        if (handle.state() != assets::asset_state::LOADED) {
            return core::make_error(core::error_code::INVALID_STATE, "the held note did not load");
        }
        return handle;
    }

    /// <summary>
    /// The descriptor of a project boot: the project's settings (its startup scene among them) applied over the
    /// inline configuration, as an editor or as a runtime.
    /// </summary>
    [[nodiscard]] application_desc project_desc(project loaded, bool editor) {
        engine_config config = engine_test::inline_config();
        config.projectPath = loaded.root_directory();
        config.editor = editor;
        loaded.apply_to(config);
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        return desc;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// The renderer of a running application; REQUIREs one.
    /// </summary>
    [[nodiscard]] renderer::renderer &running_renderer(application &app) {
        REQUIRE(app.context().renderer != nullptr);
        return *app.context().renderer;
    }

    /// <summary>
    /// Steps one frame that renders one view into a 32 x 32 target (headless there is no swapchain, so a scene
    /// camera draws nowhere and render_stats::msaaSampleCount would stay 1), then destroys the target.
    /// </summary>
    void step_one_view(application &app) {
        renderer::renderer &instance = running_renderer(app);
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        const core::result<renderer::render_target_id> target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_view view = {};
        view.target = target.value();
        instance.submit_view(view);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(instance.stats().viewsRendered == 1);
        instance.destroy_render_target(target.value());
    }

    // The side of the square off-screen target of the [gpu] read-back cases.
    constexpr u32 OFFSCREEN_SIDE = 64;

    /// <summary>
    /// An entity at the origin scaled by 'scale' showing mesh_asset::quad (the XY plane, facing +Z) in an unlit
    /// material of emissive (1, 0.5, 0), uploaded straight into the renderer under fresh asset ids, and a camera
    /// without post-processing 3 m in front of it on +Z (a camera looks down -Z), so the picture is the emissive
    /// colour at exposure 1 without a tonemap curve.
    /// </summary>
    void add_emissive_quad_and_camera(application &app, const math::vec3 &scale) {
        renderer::renderer &instance = running_renderer(app);
        const assets::asset_id meshId = core::uuid::generate();
        const assets::asset_id materialId = core::uuid::generate();
        renderer::material_asset glowing = {};
        glowing.desc().unlit = true;
        glowing.desc().baseColourFactor = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        glowing.desc().emissiveFactor = math::vec3(1.0f, 0.5f, 0.0f);
        glowing.desc().emissiveStrength = 1.0f;
        REQUIRE(instance.upload_mesh(meshId, renderer::mesh_asset::quad(0.5f)).is_valid());
        REQUIRE(instance.upload_material(materialId, glowing).is_valid());

        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> quad = active.create_entity(core::string_id("quad"));
        CONJURE_REQUIRE_OK(quad);
        scene::local_transform quadPlace = {};
        quadPlace.scale = scale;
        CONJURE_REQUIRE_OK(active.set_local_transform(quad.value(), quadPlace));
        renderer::mesh_renderer_component meshRenderer = {};
        meshRenderer.mesh = assets::asset_ref<renderer::mesh_asset>(meshId);
        meshRenderer.materials[0] = assets::asset_ref<renderer::material_asset>(materialId);
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::mesh_renderer_component>(quad.value(), meshRenderer));

        const core::result<ecs::entity> camera = active.create_entity(core::string_id("camera"));
        CONJURE_REQUIRE_OK(camera);
        scene::local_transform cameraPlace = {};
        cameraPlace.position = math::vec3(0.0f, 0.0f, 3.0f);
        CONJURE_REQUIRE_OK(active.set_local_transform(camera.value(), cameraPlace));
        renderer::camera_component lens = {};
        lens.postProcess = false;
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::camera_component>(camera.value(), lens));
    }

    /// <summary>
    /// True when every colour channel of 'actual' lies within 'tolerance' levels of 'expected'.
    /// </summary>
    [[nodiscard]] bool near_colour(const core::rgba8 &actual, const core::rgba8 &expected, i32 tolerance) {
        return std::abs(static_cast<i32>(actual.r) - static_cast<i32>(expected.r)) <= tolerance
          && std::abs(static_cast<i32>(actual.g) - static_cast<i32>(expected.g)) <= tolerance
          && std::abs(static_cast<i32>(actual.b) - static_cast<i32>(expected.b)) <= tolerance;
    }
#endif
}

TEST_SUITE("engine/application") {

    TEST_CASE("application - state names") {
        CHECK(to_string(application_state::CREATED) == "CREATED");
        CHECK(to_string(application_state::STARTING) == "STARTING");
        CHECK(to_string(application_state::RUNNING) == "RUNNING");
        CHECK(to_string(application_state::STOPPING) == "STOPPING");
        CHECK(to_string(application_state::STOPPED) == "STOPPED");
        CHECK(to_string(simulation_mode::RUNNING) == "RUNNING");
        CHECK(to_string(simulation_mode::PAUSED) == "PAUSED");
        CHECK(to_string(simulation_mode::STEP_ONCE) == "STEP_ONCE");
    }

    TEST_CASE("application - the state machine runs CREATED, RUNNING, STOPPED and starts again") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK(app.state() == application_state::CREATED);
        CHECK(app.subsystems().empty());
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.state() == application_state::RUNNING);
        CHECK_FALSE(app.subsystems().empty());
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::ALREADY_INITIALISED);
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
        CHECK(app.state() == application_state::STOPPED);
        CHECK(app.subsystems().empty());
        app.shutdown();
        CHECK(app.state() == application_state::STOPPED);
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.state() == application_state::RUNNING);
        CHECK(app.time().frameIndex == 0);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().frameIndex == 1);
        app.shutdown();
    }

    TEST_CASE("application - the startup cover sees the actual hidden window unless the cover failed") {
        application_desc desc = engine_test::make_desc(engine_test::inline_config());
        desc.opening = std::make_shared<startup_activity>();
        bool failed = false;
        SUBCASE("hidden until handoff") {}
        SUBCASE("an unavailable cover leaves the window visible") { failed = true; }
        desc.opening->failed = failed;
        int placements = 0;
        const platform::window *placed = nullptr;
        desc.opening->placed = [&](const engine_context &context) {
            ++placements;
            placed = context.window;
        };
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(placed != nullptr);
        CHECK(placed == app.context().window);
        CHECK(placed->is_visible() == failed);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(placements == 1);
        app.context().window->show();
        CHECK(placed->is_visible());
        app.shutdown();
    }

    TEST_CASE("application - an invalid configuration is refused before anything starts") {
        engine_config config = engine_test::inline_config();
        config.time.fixedDeltaSeconds = -1.0f;
        application app(engine_test::make_desc(config));
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::INVALID_CONFIG);
        CHECK(app.state() == application_state::CREATED);
        CHECK(app.context().world == nullptr);
    }

    TEST_CASE("application - step_frame before initialise asserts and reports NOT_INITIALISED") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        core::result<void> stepped = core::result<void>::success();
        {
            testing::expect_assert guard = {};
            stepped = app.step_frame();
            CHECK(guard.count() == testing::expected_asserts(1));
        }
        CONJURE_CHECK_ERROR(stepped, engine_error::NOT_INITIALISED);
    }

    TEST_CASE("application - run without initialise returns INIT_FAILURE") {
        log_capture logs = {};
        logs.allow_errors();
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK(app.run() == static_cast<int>(exit_code::INIT_FAILURE));
    }

    TEST_CASE("application - request_quit keeps the worst code and run returns it") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        app.request_quit(exit_code::OK);
        CHECK(app.is_quit_requested());
        app.request_quit(exit_code::RUNTIME_FAILURE);
        app.request_quit(exit_code::OK);
        CHECK(app.current_exit_code() == exit_code::RUNTIME_FAILURE);
        CHECK(app.run() == static_cast<int>(exit_code::RUNTIME_FAILURE));
        CHECK(app.state() == application_state::STOPPED);
    }

    TEST_CASE("application - a layer may quit with a code from inside a frame") {
        engine_config config = engine_test::inline_config();
        application app(engine_test::make_desc(config));
        app.layers().push_layer(std::make_unique<quitting_layer>(exit_code::DEVICE_LOST));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.run() == static_cast<int>(exit_code::DEVICE_LOST));
        CHECK(app.time().frameIndex == 1);
    }

    TEST_CASE("application - set_time_scale clamps at zero and reaches engine_time next frame") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        app.set_time_scale(0.5f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.5f);
        CHECK(std::abs(app.time().deltaTime - 0.5f / 60.0f) < 1.0e-6f);
        app.set_time_scale(-3.0f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.0f);
        CHECK(app.time().deltaTime == 0.0f);
        CHECK(app.time().fixedStepsThisFrame == 0);
        app.shutdown();
    }

    TEST_CASE("application - set_time_scale treats NaN and infinity as zero") {
        for (const f32 scale : {std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::infinity()}) {
            CAPTURE(scale);
            application app(engine_test::make_desc(engine_test::inline_config()));
            CONJURE_REQUIRE_OK(app.initialise());
            CONJURE_REQUIRE_OK(app.step_frame());
            app.set_time_scale(scale);
            CHECK(app.time().timeScale == 0.0f);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(app.time().timeScale == 0.0f);
            CHECK(app.time().deltaTime == 0.0f);
            CHECK(std::isfinite(app.time().time));
            CHECK(std::isfinite(app.time().fixedTime));
            app.shutdown();
        }
    }

    TEST_CASE("application - request_time_scale applies from the next frame and keeps the configured scale") {
        engine_config config = engine_test::inline_config();
        config.time.timeScale = 2.0f;
        application app(engine_test::make_desc(config));
        auto *requester = static_cast<time_scale_request_layer *>(
          app.layers().push_layer(std::make_unique<time_scale_request_layer>(2, 0.5f))
        );
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 2.0f);

        // A request made inside frame 2 leaves that frame's engine_time as it started.
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.time().frameIndex == 2);
        CHECK(requester->scale_at_frame_end() == 2.0f);
        CHECK(app.time().timeScale == 2.0f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.5f);
        CHECK(std::abs(app.time().deltaTime - 0.5f / 60.0f) < 1.0e-6f);
        CHECK(app.desc().config.time.timeScale == 2.0f);

        // The last request before a frame wins; a scale of 0 is a pause, not a refusal.
        CONJURE_REQUIRE_OK(app.request_time_scale(3.0f));
        CONJURE_REQUIRE_OK(app.request_time_scale(0.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.0f);

        // restore_configured_time_scale replaces a pending request with the configured scale.
        CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
        app.restore_configured_time_scale();
        CHECK(app.time().timeScale == 0.0f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 2.0f);
        app.shutdown();
    }

    TEST_CASE("application - request_time_scale refuses negative and non-finite scales and changes nothing") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.request_time_scale(0.5f));
        for (const f32 scale :
             {-1.0f, std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::infinity(),
              -std::numeric_limits<f32>::infinity()}) {
            CAPTURE(scale);
            CONJURE_CHECK_ERROR(app.request_time_scale(scale), core::error_code::INVALID_ARGUMENT);
        }
        // The earlier, valid request still stands.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.5f);
        app.shutdown();
    }

    TEST_CASE("regression - exit sweep ES3 set_time_scale wins over a request or restore no frame has applied") {
        engine_config config = engine_test::inline_config();
        config.time.timeScale = 2.0f;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.time().timeScale == 2.0f);

        SUBCASE("a request, then set_time_scale") {
            CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
            app.set_time_scale(0.5f);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(app.time().timeScale == 0.5f);
            CHECK(app.desc().config.time.timeScale == 0.5f);
        }
        SUBCASE("a restore (Play or Stop), then set_time_scale") {
            CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
            CONJURE_REQUIRE_OK(app.step_frame());
            REQUIRE(app.time().timeScale == 0.25f);
            app.restore_configured_time_scale();
            app.set_time_scale(0.5f);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(app.time().timeScale == 0.5f);
            CHECK(app.desc().config.time.timeScale == 0.5f);
        }
        SUBCASE("set_time_scale, then a request: the later call wins") {
            app.set_time_scale(0.5f);
            CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(app.time().timeScale == 0.25f);
            CHECK(app.desc().config.time.timeScale == 0.5f);
        }
        SUBCASE("set_time_scale, then a restore: the later call wins, to the scale just set") {
            app.set_time_scale(0.5f);
            app.restore_configured_time_scale();
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(app.time().timeScale == 0.5f);
        }

        // Later frames keep the scale: nothing pending is left behind.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale != 2.0f);
        app.shutdown();
    }

    TEST_CASE("application - pending_time_scale reads the configured scale, a pending request, then the applied one") {
        engine_config config = engine_test::inline_config();
        config.time.timeScale = 0.5f;
        application app(engine_test::make_desc(config));
        CHECK(app.pending_time_scale() == 0.5f);
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.pending_time_scale() == 0.5f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.pending_time_scale() == 0.5f);

        // A request reads at once; the running scale changes only with the next frame.
        CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
        CHECK(app.pending_time_scale() == 0.25f);
        CHECK(app.time().timeScale == 0.5f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.25f);
        CHECK(app.pending_time_scale() == 0.25f);

        // set_time_scale drops a pending request and reads at once.
        CONJURE_REQUIRE_OK(app.request_time_scale(3.0f));
        app.set_time_scale(1.5f);
        CHECK(app.pending_time_scale() == 1.5f);
        app.shutdown();
    }

    TEST_CASE("application - a re-initialised application does not read the last session's time scale request") {
        engine_config config = engine_test::inline_config();
        config.time.timeScale = 0.5f;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.request_time_scale(0.25f));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.time().timeScale == 0.25f);
        CONJURE_REQUIRE_OK(app.request_time_scale(3.0f)); // still pending when the session ends
        app.shutdown();

        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.pending_time_scale() == 0.5f);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().timeScale == 0.5f);
        CHECK(app.pending_time_scale() == 0.5f);
        app.shutdown();
    }

    TEST_CASE("application - at a requested time scale of 0 no fixed step runs while the unscaled delta moves") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.request_time_scale(0.0f));
        const u64 steps = app.time().fixedStepIndex;
        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame(1.0 / 30.0));
            CHECK(app.time().fixedStepsThisFrame == 0);
            CHECK(app.time().deltaTime == 0.0f);
            CHECK(app.time().unscaledDeltaTime > 0.0f);
            CHECK(app.time().simulatedThisFrame);
        }
        CHECK(app.time().fixedStepIndex == steps);
        app.shutdown();
    }

    TEST_CASE("application - simulatedThisFrame is true under RUNNING, STEP_ONCE and step_fixed, false under PAUSED") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().simulatedThisFrame);
        app.set_simulation_mode(simulation_mode::PAUSED);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.time().simulatedThisFrame);
        app.set_simulation_mode(simulation_mode::STEP_ONCE);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().simulatedThisFrame);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.time().simulatedThisFrame);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().simulatedThisFrame);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.time().simulatedThisFrame);
        app.shutdown();
    }

    TEST_CASE("application - the game UI surface holds what was set until shutdown restores the window") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK(app.current_game_ui_surface() == game_ui_surface{});
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.current_game_ui_surface().mode == game_ui_surface_mode::WINDOW);

        const math::rect picture{math::vec2(20.0f, 40.0f), math::vec2(340.0f, 220.0f)};
        const game_ui_surface surface = make_game_ui_surface(picture, math::vec2(480.0f, 270.0f));
        REQUIRE(surface.mode == game_ui_surface_mode::PICTURE);
        app.set_game_ui_surface(surface);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.current_game_ui_surface() == surface);

        // A hidden surface replaces it (a hidden Game panel, Play stopped).
        app.set_game_ui_surface(game_ui_surface::hidden());
        CHECK(app.current_game_ui_surface().mode == game_ui_surface_mode::HIDDEN);
        CHECK(app.current_game_ui_surface().is_empty());

        app.set_game_ui_surface(surface);
        app.shutdown();
        CHECK(app.current_game_ui_surface() == game_ui_surface{});
    }

    TEST_CASE("application - a released cursor is the host's until it is returned, in the mode asked for last") {
        using platform::cursor_mode;
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK(app.game_cursor_mode() == cursor_mode::NORMAL);
        CONJURE_CHECK_ERROR(app.set_game_cursor_mode(cursor_mode::HIDDEN), engine_error::NOT_AVAILABLE);
        CONJURE_REQUIRE_OK(app.initialise());
        const platform::window &window = *app.context().window;
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(cursor_mode::DISABLED));
        CHECK(window.current_cursor_mode() == cursor_mode::DISABLED);
        CHECK(app.game_cursor_mode() == cursor_mode::DISABLED);
        CONJURE_REQUIRE_OK(app.return_game_cursor());               // nothing to return
        CHECK(window.current_cursor_mode() == cursor_mode::DISABLED);

        CONJURE_REQUIRE_OK(app.release_game_cursor());
        CHECK(app.game_cursor_released());
        CHECK(window.current_cursor_mode() == cursor_mode::NORMAL);
        CHECK(app.game_cursor_mode() == cursor_mode::DISABLED);
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(cursor_mode::CAPTURED));
        CONJURE_REQUIRE_OK(app.release_game_cursor());              // released already: the game's mode stays
        CHECK(window.current_cursor_mode() == cursor_mode::NORMAL);
        CHECK(app.game_cursor_mode() == cursor_mode::CAPTURED);
        CONJURE_REQUIRE_OK(app.return_game_cursor());
        CHECK_FALSE(app.game_cursor_released());
        CHECK(window.current_cursor_mode() == cursor_mode::CAPTURED);

        // The game ends: its mode goes, released or not.
        CONJURE_REQUIRE_OK(app.release_game_cursor());
        app.end_game_cursor();
        CHECK_FALSE(app.game_cursor_released());
        CHECK(app.game_cursor_mode() == cursor_mode::NORMAL);
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(cursor_mode::HIDDEN));
        CHECK(window.current_cursor_mode() == cursor_mode::HIDDEN);
        app.end_game_cursor();
        CHECK(window.current_cursor_mode() == cursor_mode::NORMAL);
        CONJURE_REQUIRE_OK(app.release_game_cursor());
        app.shutdown();
        CHECK_FALSE(app.game_cursor_released());
    }

    TEST_CASE("application - a returned cursor has its place and no jump, in every mode the game may have asked for") {
        using platform::cursor_mode;
        for (const cursor_mode mode : {cursor_mode::NORMAL, cursor_mode::HIDDEN, cursor_mode::CAPTURED,
                                       cursor_mode::DISABLED}) {
            CAPTURE(static_cast<u32>(mode));
            testing::fake_ui_router router = {};
            application app(engine_test::make_desc(engine_test::inline_config()));
            keeping_layer *host = nullptr;
            {
                std::unique_ptr<keeping_layer> made = std::make_unique<keeping_layer>();
                host = made.get();
                REQUIRE(app.layers().push_layer(std::move(made)) != nullptr);
            }
            app.set_ui_event_router(&router);
            CONJURE_REQUIRE_OK(app.initialise());
            platform::null_backend &window = CONJURE_REQUIRE_NOT_NULL(app.context().window->as_null());
            const platform::input &input = *app.context().input;
            const auto move = [&](f32 x, f32 y) {
                window.push_event(platform::mouse_move_event{.position = math::vec2(x, y)});
                CONJURE_REQUIRE_OK(app.step_frame());
                return input.snapshot().mouseDelta;
            };
            CONJURE_REQUIRE_OK(app.set_game_cursor_mode(cursor_mode::DISABLED));
            (void) move(100.0f, 100.0f);
            CONJURE_REQUIRE_OK(app.release_game_cursor());
            // One move still reaches the game, as in the pump after the release; it uses up the delta skipped there.
            (void) move(110.0f, 100.0f);
            CONJURE_REQUIRE_OK(app.set_game_cursor_mode(mode));
            host->mKeeps = true;
            (void) move(700.0f, 400.0f);
            CHECK(input.snapshot().mousePosition == math::vec2(110.0f, 100.0f));
            host->mKeeps = false;
            router.clear();

            CONJURE_REQUIRE_OK(app.return_game_cursor());
            CONJURE_REQUIRE_OK(app.step_frame());
            const bool places = mode != cursor_mode::DISABLED;
            CHECK(input.snapshot().mouseDelta == math::vec2(0.0f));
            CHECK(input.snapshot().mousePosition == (places ? math::vec2(700.0f, 400.0f) : math::vec2(110.0f, 100.0f)));
            CHECK(router.mRouteCount == (places ? 1u : 0u));
            CHECK(move(720.0f, 390.0f) == math::vec2(0.0f));
            CHECK(move(725.0f, 393.0f) == math::vec2(5.0f, 3.0f));
            app.set_ui_event_router(nullptr);
            app.shutdown();
        }
    }

    TEST_CASE("application - a runtime component is installed while an application runs and removed when it stops") {
        // A run from sources loads conjure_freetype from beside the executable at startup. The rasteriser it installs
        // is process-wide, so the application's stop removes it (the glyph pool is gone by then) before the library
        // unloads, and the next application loads the component again.
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        config.logLevel = core::log_level::INFO;
        const auto loads = [&logs] {
            usize count = 0;
            for (const std::string &message : logs.messages()) {
                if (message.find("runtime component 'freetype' loaded from '") != std::string::npos) {
                    ++count;
                }
            }
            return count;
        };

        {
            application first(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(first.initialise());
            CHECK(loads() == 1);
            REQUIRE(text::detail::installed_glyph_rasteriser() != nullptr);
            first.shutdown();
            CHECK(text::detail::installed_glyph_rasteriser() == nullptr);
        }
        {
            application second(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(second.initialise());
            CHECK(loads() == 2);
            CHECK_FALSE(logs.contains(core::log_level::INFO, "is loaded already"));
            CHECK(text::detail::installed_glyph_rasteriser() != nullptr);
            second.shutdown();
            CHECK(text::detail::installed_glyph_rasteriser() == nullptr);
        }
    }

    TEST_CASE("application - an application that does not hold conjure_freetype never takes the process's rasteriser") {
        // The rasteriser is process-wide, but its library unloads when the last application holding the component
        // stops. An exported game whose project.json lists no component holds none, so its glyph pool must never
        // keep the rasteriser: a stand-in rasteriser installed here plays the holder's.
        temp_directory directory("engine_application_component_non_holder");
        std::filesystem::create_directories(directory.path() / "cooked");
        {
            // An export of no assets: an empty pack.
            core::vfs::native_file_system cooked(directory.path() / "cooked", false);
            const assets::pack_writer pack = {};
            CONJURE_REQUIRE_OK(pack.write(cooked, "content.cpak"));
            CONJURE_REQUIRE_OK(pack.write_manifest(cooked, "manifest.json"));
        }
        const project exported = engine_test::write_project(
          directory.path(),
          "exported",
          "",
          R"("cooked": true, "cooked_root": "cooked", "runtime_components": [])"
        );
        REQUIRE(text::detail::installed_glyph_rasteriser() == nullptr);
        const uninstall_rasteriser_at_exit uninstallAtExit = {};
        std::shared_ptr<application_test_rasteriser> installed = std::make_shared<application_test_rasteriser>();
        const std::weak_ptr<application_test_rasteriser> rasteriser = installed;
        text::detail::install_glyph_rasteriser(std::move(installed));
        REQUIRE(rasteriser.use_count() == 1);

        application game(project_desc(exported, false));
        CONJURE_REQUIRE_OK(game.initialise());
        CONJURE_REQUIRE_OK(game.step_frame());
        CONJURE_REQUIRE_OK(game.step_frame());
        CHECK(rasteriser.use_count() == 1);

        // The holder stops: once uninstalled, nothing keeps the rasteriser, so its library could unload here.
        text::detail::install_glyph_rasteriser(nullptr);
        CHECK(rasteriser.expired());
        CONJURE_REQUIRE_OK(game.step_frame());
        game.shutdown();
    }

    TEST_CASE("application - Safe Mode opens an exported game without the libraries it brings") {
        temp_directory directory("engine_application_safe_component");
        std::filesystem::create_directories(directory.path() / "cooked");
        {
            core::vfs::native_file_system cooked(directory.path() / "cooked", false);
            const assets::pack_writer pack = {};
            CONJURE_REQUIRE_OK(pack.write(cooked, "content.cpak"));
            CONJURE_REQUIRE_OK(pack.write_manifest(cooked, "manifest.json"));
        }
        CONJURE_REQUIRE_OK(directory.write_text("brought_along.dll", "this is not a shared library"));
        const project exported = engine_test::write_project(
          directory.path(),
          "exported",
          "",
          R"("cooked": true, "cooked_root": "cooked", "runtime_components": )"
          R"([{"component": "freetype", "file": "brought_along.dll", "identity": "fnv1a64:0123456789abcdef"}])"
        );
        log_capture logs = {};
        logs.allow_errors();    // the component itself may be missing beside this test program

        // The control: opened normally, the listed file is what the start tries to load.
        application normal(project_desc(exported, true));
        const core::result<void> tried = normal.initialise();
        REQUIRE_FALSE(tried.has_value());
        CHECK(tried.get_error().is(engine_error::RUNTIME_COMPONENT_FAILED));
        CHECK(tried.get_error().message().find("brought_along") != std::string::npos);

        application_desc desc = project_desc(exported, true);
        desc.config.runsProjectCode = false;
        application safe(std::move(desc));
        CONJURE_REQUIRE_OK(safe.initialise());
        CONJURE_REQUIRE_OK(safe.step_frame());
        for (const core::log_level level : {core::log_level::INFO, core::log_level::WARN, core::log_level::ERR}) {
            CHECK_FALSE(logs.contains(level, "brought_along"));
        }
        safe.shutdown();
    }

    TEST_CASE("application - starting and stopping the game UI without a registry creates nothing and draws nothing") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK_FALSE(app.game_ui_has_list());
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_project_settings{}));
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_project_settings{}));     // again: nothing more
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.game_ui_has_list());
        app.stop_game_ui();
        app.stop_game_ui();                             // nothing left to stop
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.game_ui_has_list());
        app.shutdown();
        CHECK_FALSE(app.game_ui_has_list());
    }

    TEST_CASE("application - PAUSED skips the fixed loop, STEP_ONCE runs one frame then pauses") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        const u64 steps = app.time().fixedStepIndex;
        app.set_simulation_mode(simulation_mode::PAUSED);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepIndex == steps);
        CHECK(app.time().fixedStepsThisFrame == 0);
        app.set_simulation_mode(simulation_mode::STEP_ONCE);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepIndex == steps + 1);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        app.shutdown();
    }

    TEST_CASE("application - step_fixed runs exactly n fixed steps and leaves the mode paused") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        const u64 steps = app.time().fixedStepIndex;
        const f64 fixedTime = app.time().fixedTime;
        app.step_fixed(3);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 3);
        CHECK(app.time().fixedStepIndex == steps + 3);
        CHECK(std::abs(app.time().deltaTime - 3.0f / 60.0f) < 1.0e-6f);
        CHECK(std::abs(app.time().fixedTime - (fixedTime + 3.0 / 60.0)) < 1.0e-6);
        CHECK(app.time().interpolationAlpha == 0.0f);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        // The request is consumed: the next frame stays paused and runs no fixed step.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 0);
        app.shutdown();
    }

    TEST_CASE("regression - N1 cancel_fixed_steps drops a step_fixed request before the next frame") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_simulation_mode(simulation_mode::PAUSED);
        const u64 steps = app.time().fixedStepIndex;
        app.step_fixed(3);
        app.cancel_fixed_steps();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 0);
        CHECK(app.time().fixedStepIndex == steps);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);

        // Without a request it changes nothing, and a later request still runs in full.
        app.cancel_fixed_steps();
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 2);
        CHECK(app.time().fixedStepIndex == steps + 2);
        app.shutdown();
    }

    TEST_CASE("regression - review finding 5: step_fixed at the step cap keeps time and fixedTime together") {
        engine_config config = engine_test::inline_config();
        REQUIRE(config.time.maxFixedStepsPerFrame == 8);
        REQUIRE(config.time.maxFrameDeltaSeconds < 8.0f * config.time.fixedDeltaSeconds);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        const f64 time = app.time().time;
        const f64 fixedTime = app.time().fixedTime;

        // Eight steps at 60 Hz are 0.133 s, above the 0.1 s frame clamp: the forced frame keeps the whole delta.
        app.step_fixed(8);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 8);
        CHECK(std::abs(app.time().deltaTime - 8.0f / 60.0f) < 1.0e-6f);
        CHECK(std::abs(app.time().unscaledDeltaTime - 8.0f / 60.0f) < 1.0e-6f);
        CHECK(std::abs((app.time().time - time) - 8.0 / 60.0) < 1.0e-6);
        CHECK(std::abs((app.time().fixedTime - fixedTime) - 8.0 / 60.0) < 1.0e-6);
        CHECK(std::abs(app.time().time - app.time().fixedTime) < 1.0e-6);
        CHECK(app.time().interpolationAlpha == 0.0f);
        app.shutdown();
    }

    TEST_CASE("application - fixed_steps_pending holds from step_fixed until the forced frame takes the request") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK_FALSE(app.fixed_steps_pending());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.step_fixed(1);
        CHECK(app.fixed_steps_pending());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.fixed_steps_pending());
        app.step_fixed(1);
        app.cancel_fixed_steps();
        CHECK_FALSE(app.fixed_steps_pending());
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F146 step_fixed at a time scale of zero advances nothing and pauses") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_time_scale(0.0f);
        const engine_time before = app.time();
        app.step_fixed(3);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.fixed_steps_pending());
        CHECK(app.time().frameIndex == before.frameIndex + 1);
        CHECK(app.time().fixedStepsThisFrame == 0);
        CHECK(app.time().fixedStepIndex == before.fixedStepIndex);
        CHECK(app.time().deltaTime == 0.0f);
        CHECK(app.time().time == before.time);
        CHECK(app.time().fixedTime == before.fixedTime);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F146 step_fixed at a time scale of one half carries the half step") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_simulation_mode(simulation_mode::PAUSED);
        app.set_time_scale(0.5f);
        const u64 steps = app.time().fixedStepIndex;
        const f64 time = app.time().time;
        const f64 fixedTime = app.time().fixedTime;

        // Half a step is owed after the first forced step, and paid by the second.
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 0);
        CHECK(app.time().fixedStepIndex == steps);
        CHECK(app.time().interpolationAlpha == 0.5f);
        CHECK(std::abs((app.time().time - time) - 0.5 / 60.0) < 1.0e-6);
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 1);
        CHECK(app.time().fixedStepIndex == steps + 1);
        CHECK(app.time().interpolationAlpha == 0.0f);
        CHECK(std::abs((app.time().time - time) - 1.0 / 60.0) < 1.0e-6);
        CHECK(std::abs((app.time().fixedTime - fixedTime) - 1.0 / 60.0) < 1.0e-6);

        // Three steps owe one and a half: one runs, and the half carries into the next request.
        app.step_fixed(3);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 1);
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 1);
        CHECK(app.time().fixedStepIndex == steps + 3);
        CHECK(std::abs(app.time().time - app.time().fixedTime - (time - fixedTime)) < 1.0e-6);

        // cancel_fixed_steps drops the carried fraction with the request.
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 0);
        app.cancel_fixed_steps();
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 0);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F146 step_fixed at a time scale of two runs twice the steps uncapped") {
        engine_config config = engine_test::inline_config();
        REQUIRE(config.time.maxFixedStepsPerFrame == 8);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_time_scale(2.0f);
        const u64 steps = app.time().fixedStepIndex;
        const f64 time = app.time().time;
        const f64 fixedTime = app.time().fixedTime;
        app.step_fixed(6);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 12);
        CHECK(app.time().fixedStepIndex == steps + 12);
        CHECK_FALSE(app.time().droppedFixedTime);
        CHECK(std::abs((app.time().time - time) - 12.0 / 60.0) < 1.0e-6);
        CHECK(std::abs((app.time().fixedTime - fixedTime) - 12.0 / 60.0) < 1.0e-6);
        CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        app.shutdown();
    }

    TEST_CASE("regression - exit sweep ES2 step_fixed at a huge time scale stops at MAX_SCALED_FIXED_STEPS [slow]") {
        // Time.TimeScale = 1e9, then Pause and Step: one forced frame used to run about 1e9 fixed steps.
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_simulation_mode(simulation_mode::PAUSED);
        // 150000.5 (exact in f32) asks for a whole number and a half: the cap must drop that half too.
        for (const f32 scale : {1.0e9f, std::numeric_limits<f32>::max(), 150000.5f}) {
            CAPTURE(scale);
            CONJURE_REQUIRE_OK(app.request_time_scale(scale));
            const u64 steps = app.time().fixedStepIndex;
            const u32 warnings = logs.count(core::log_level::WARN);
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(app.time().timeScale == scale);
            CHECK(app.time().fixedStepsThisFrame == MAX_SCALED_FIXED_STEPS);
            CHECK(app.time().fixedStepIndex == steps + MAX_SCALED_FIXED_STEPS);
            CHECK(app.time().droppedFixedTime);
            CHECK(app.time().interpolationAlpha == 0.0f);
            CHECK(std::isfinite(app.time().time));
            CHECK(logs.count(core::log_level::WARN) == warnings + 1);
            CHECK(logs.contains(core::log_level::WARN, "stopped at 100000 steps"));
            CHECK(app.current_simulation_mode() == simulation_mode::PAUSED);
        }

        // The cap dropped the carried half: the next request of half a step starts from zero (a kept carry of 0.5
        // would make it one whole step).
        CONJURE_REQUIRE_OK(app.request_time_scale(0.5f));
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == 0);
        CHECK(app.time().interpolationAlpha == 0.5f);
        CHECK_FALSE(app.time().droppedFixedTime);
        app.shutdown();
    }

    TEST_CASE(
      "regression - exit sweep ES2 step_fixed above a time scale of one keeps a request past the cap whole [slow]"
    ) {
        // The cap never runs fewer steps than the same request at a scale of one would: a request above
        // MAX_SCALED_FIXED_STEPS keeps its own count, and below the cap a scale above one stays exact.
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_simulation_mode(simulation_mode::PAUSED);
        app.set_time_scale(1.5f);
        app.step_fixed(MAX_SCALED_FIXED_STEPS / 2);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == MAX_SCALED_FIXED_STEPS / 4 * 3);
        CHECK_FALSE(app.time().droppedFixedTime);
        app.step_fixed(MAX_SCALED_FIXED_STEPS + 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().fixedStepsThisFrame == MAX_SCALED_FIXED_STEPS + 1);
        CHECK(app.time().droppedFixedTime);
        CHECK(logs.count(core::log_level::WARN) == 1);
        app.shutdown();
    }

    TEST_CASE("regression - review finding 15: step_frame with a negative or NaN delta is a zero-length frame") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame(-1.0));
        CHECK(app.time().frameIndex == 2);
        CHECK(app.time().unscaledDeltaTime == 0.0f);
        CHECK(app.time().deltaTime == 0.0f);
        CHECK(app.time().fixedStepsThisFrame == 0);
        CONJURE_REQUIRE_OK(app.step_frame(std::numeric_limits<f64>::quiet_NaN()));
        CHECK(app.time().frameIndex == 3);
        CHECK(app.time().unscaledDeltaTime == 0.0f);
        CHECK(app.time().fixedStepsThisFrame == 0);
        app.shutdown();
    }

    TEST_CASE("application - step_frame with a delta replaces the forced delta and is clamped") {
        engine_config config = engine_test::inline_config();
        config.time.maxFrameDeltaSeconds = 0.1f;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame(0.055));
        CHECK(std::abs(app.time().unscaledDeltaTime - 0.055f) < 1.0e-6f);
        CHECK(app.time().fixedStepsThisFrame == 3);
        CONJURE_REQUIRE_OK(app.step_frame(5.0));
        CHECK(app.time().unscaledDeltaTime == 0.1f);
        CHECK(app.time().fixedStepsThisFrame >= 5);
        CHECK(app.time().fixedStepsThisFrame <= 6);
        app.shutdown();
    }

    TEST_CASE("application - a manual clock drives the frame delta when no delta is forced") {
        engine_config config = engine_test::inline_config();
        config.time.forcedFrameDeltaSeconds = 0.0f;
        config.pacing.targetHz = 0;
        core::manual_clock clock(100.0);
        application_desc desc = engine_test::make_desc(config);
        desc.clockOverride = &clock;
        application app(std::move(desc));
        CHECK(&app.clock() == &clock);
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        // Headless pacing sleeps the manual clock to the fixed rate at the end of a frame (06 3.3); the next
        // frame measures that sleep plus whatever the test advanced.
        const f64 slept = static_cast<f64>(app.stats().latest().pacerSleepMilliseconds) / 1000.0;
        clock.advance(0.025);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(std::abs(static_cast<f64>(app.time().unscaledDeltaTime) - (0.025 + slept)) < 1.0e-5);
        clock.advance(0.2);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.time().unscaledDeltaTime == config.time.maxFrameDeltaSeconds);
        app.shutdown();
    }

    TEST_CASE("application - tasks posted to the main thread run before FRAME_BEGIN of the next frame") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        std::vector<std::string> log = {};
        ecs::system_desc probe = {};
        probe.name = core::string_id::intern("probe.main_thread_queue");
        probe.phase = ecs::system_phase::FRAME_BEGIN;
        probe.flags = ecs::system_flags::EXCLUSIVE;
        probe.run = [&log](ecs::system_context &) {
            log.emplace_back("frame_begin");
        };
        CONJURE_REQUIRE_OK(app.context().scheduler->add_system(std::move(probe)));
        CONJURE_REQUIRE_OK(app.context().scheduler->finalise());
        app.post_to_main_thread([&log, &app]() {
            log.emplace_back("task");
            CHECK(app.is_inside_frame());
        });
        CHECK(log.empty());
        CONJURE_REQUIRE_OK(app.step_frame());
        const std::vector<std::string> expected = {"task", "frame_begin"};
        CHECK(log == expected);
        CHECK_FALSE(app.is_inside_frame());
        app.shutdown();
    }

    TEST_CASE("application - engine_directory is the executable's directory before, during and after a run") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        const std::filesystem::path expected = core::executable_directory();
        CHECK(expected.is_absolute());
        CHECK(app.engine_directory() == expected);
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.engine_directory() == expected);
        app.shutdown();
        CHECK(app.engine_directory() == expected);
    }

    TEST_CASE("regression - code sweep F084 managed_directory is absolute and is what the script host is given") {
        // Unset: the SDK that ships next to the executable.
        engine_config config = engine_test::inline_config();
        config.scripting.managedDirectory.clear();
        application defaults(engine_test::make_desc(config));
        CHECK(defaults.managed_directory() == core::executable_directory() / "managed");
        CHECK(defaults.managed_directory().is_absolute());

        // An absolute setting is used as given.
        const std::filesystem::path elsewhere = std::filesystem::temp_directory_path() / "conjure_sdk";
        config.scripting.managedDirectory = elsewhere;
        application configured(engine_test::make_desc(config));
        CHECK(configured.managed_directory() == elsewhere);

        // A relative one is made absolute once, against the current directory, so the script host and a build
        // tool that resolves paths against its own project directory still mean the same place.
        config.scripting.managedDirectory = std::filesystem::path("sdk") / "managed";
        application relative(engine_test::make_desc(config));
        CHECK(relative.managed_directory().is_absolute());
        CHECK(relative.managed_directory() == std::filesystem::current_path() / "sdk" / "managed");
    }

    TEST_CASE("application - startup_scene_failure is empty when no startup scene is named") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK_FALSE(app.startup_scene_failure().has_value());
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK_FALSE(app.startup_scene_failure().has_value());
        app.shutdown();
        CHECK_FALSE(app.startup_scene_failure().has_value());
    }

    TEST_CASE("regression - code sweep F659 an editor application keeps the startup scene failure it carried on from") {
        log_capture logs = {};
        temp_directory directory("engine_startup_scene_failure");
        project loaded = engine_test::write_project(directory.path(), "kept", "scenes/start.scene.json");
        const std::filesystem::path assetsDirectory = loaded.assets_directory();

        application app(project_desc(std::move(loaded), true));
        CHECK_FALSE(app.startup_scene_failure().has_value());
        // The editor starts over an empty world; until now only the log said why.
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.startup_scene_failure().has_value());
        CHECK(app.startup_scene_failure()->is(engine_error::STARTUP_SCENE_FAILED));
        CHECK(app.startup_scene_failure()->message().find("assets://scenes/start.scene.json") != std::string::npos);
        CHECK(logs.contains(core::log_level::WARN, app.startup_scene_failure()->message()));
        CHECK(app.context().world->entity_count() == 0);

        // Author the missing scene with this application, then stop: the failure outlives the shutdown.
        scene::scene &draft = app.context().scenes->active();
        draft.set_name("start");
        CONJURE_REQUIRE_OK(draft.create_entity(core::string_id("root")));
        core::vfs::native_file_system files(assetsDirectory, false);
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(draft, files, "scenes/start.scene.json"));
        app.shutdown();
        CHECK(app.startup_scene_failure().has_value());

        // The next start finds the scene: the failure of the start before is gone.
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK_FALSE(app.startup_scene_failure().has_value());
        CHECK(app.context().world->entity_count() == 1);
        app.shutdown();
    }

    TEST_CASE("application - a runtime keeps the startup scene failure its initialise returned") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_startup_scene_fatal");
        project loaded = engine_test::write_project(directory.path(), "fatal", "scenes/missing.scene.json");

        application app(project_desc(std::move(loaded), false));
        const core::result<void> initialised = app.initialise();
        CONJURE_CHECK_ERROR(initialised, engine_error::STARTUP_SCENE_FAILED);
        REQUIRE_FALSE(initialised.has_value());
        CHECK(app.state() == application_state::CREATED);
        REQUIRE(app.startup_scene_failure().has_value());
        CHECK(app.startup_scene_failure()->is(engine_error::STARTUP_SCENE_FAILED));
        CHECK(app.startup_scene_failure()->message() == initialised.get_error().message());
    }

    TEST_CASE("application - a startup that fails before the scene step keeps no startup scene failure") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_startup_scene_unreached");
        project loaded = engine_test::write_project(directory.path(), "unreached", "scenes/missing.scene.json");
        std::vector<std::string> log = {};

        application app(project_desc(std::move(loaded), true));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("failing", log, true));
        CHECK_FALSE(app.initialise().has_value());
        CHECK_FALSE(app.startup_scene_failure().has_value());
    }

    TEST_CASE("regression - real-window RW1: an application started after another over the same log file appends") {
        // Each application opened engine_config::logFile itself and emptied it, so the editor's engine restart
        // left a file that began at the restart (and, flushed from ERROR up only, ended mid-line).
        log_capture logs = {};
        temp_directory directory("engine_log_file_restart");
        engine_config config = engine_test::inline_config();
        config.logFile = directory.path() / "engine.log";
        {
            application first(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(first.initialise());
            CONJURE_LOG_WARN(LOG_ENGINE, "a line of the first application");
            first.shutdown();
        }
        {
            application second(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(second.initialise());
            CONJURE_LOG_WARN(LOG_ENGINE, "a line of the second application");
            second.shutdown();
        }

        core::vfs::native_file_system files(directory.path(), true);
        const core::result<std::string> text = files.read_text_file("engine.log");
        CONJURE_REQUIRE_OK(text);
        const usize firstAt = text.value().find("[WARN ] [engine] a line of the first application");
        const usize secondAt = text.value().find("[WARN ] [engine] a line of the second application");
        REQUIRE(firstAt != std::string::npos);
        REQUIRE(secondAt != std::string::npos);
        CHECK(firstAt < secondAt);
    }

    TEST_CASE("application - a log file a host holds goes on through the host's sink and outlives the shutdown") {
        log_capture logs = {};
        temp_directory directory("engine_log_file_hosted");
        engine_config config = engine_test::inline_config();
        config.logFile = directory.path() / "engine.log";
        std::shared_ptr<core::file_log_sink> host = core::log::hold_log_file(config.logFile);
        REQUIRE(host != nullptr);
        CONJURE_LOG_WARN(LOG_ENGINE, "the host before the application");
        {
            application app(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(app.initialise());
            CONJURE_LOG_WARN(LOG_ENGINE, "the application");
            app.shutdown();
        }
        CONJURE_LOG_WARN(LOG_ENGINE, "the host after the application");
        core::log::release_log_file(host);
        host.reset();
        CONJURE_LOG_WARN(LOG_ENGINE, "nobody holds the file");

        core::vfs::native_file_system files(directory.path(), true);
        const core::result<std::string> text = files.read_text_file("engine.log");
        CONJURE_REQUIRE_OK(text);
        const std::string_view applicationLine = "[WARN ] [engine] the application";
        const usize applicationAt = text.value().find(applicationLine);
        REQUIRE(applicationAt != std::string::npos);
        // One sink for host and application: the application's line is there once, not once per opener.
        CHECK(text.value().find(applicationLine, applicationAt + applicationLine.size()) == std::string::npos);
        CHECK(text.value().find("[WARN ] [engine] the host before the application") != std::string::npos);
        CHECK(text.value().find("[WARN ] [engine] the host after the application") != std::string::npos);
        CHECK(text.value().find("nobody holds the file") == std::string::npos);
    }

    TEST_CASE("application - a failed initialise gives the log file back after logging why") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_log_file_failed");
        engine_config config = engine_test::inline_config();
        config.logFile = directory.path() / "engine.log";
        std::vector<std::string> log = {};

        application app(engine_test::make_desc(config));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("failing", log, true));
        CHECK_FALSE(app.initialise().has_value());
        CONJURE_LOG_WARN(LOG_ENGINE, "after the failed start");

        core::vfs::native_file_system files(directory.path(), true);
        const core::result<std::string> text = files.read_text_file("engine.log");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value().find("[ERROR] [engine] startup failed") != std::string::npos);
        CHECK(text.value().find("after the failed start") == std::string::npos);
    }

    TEST_CASE("application - add_subsystem rejects null and late additions") {
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_CHECK_ASSERTS(app.add_subsystem(nullptr));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_CHECK_ASSERTS(app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("late", log)));
        CHECK(engine_test::filter_log(log, "late.startup").empty());
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F073 a module that adds an engine subsystem fails to load, and the "
              "subsystem lives until the module's last code has run") {
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc moduleDesc = subsystem_adder_desc();
        std::vector<std::string> log = {};
        bool fromActivated = false;
        // The subsystem goes once the module has run its last code, and only its destructor ever runs.
        std::vector<std::string> expected = {"entry: add_subsystem returned", "of_module.destroyed"};
        SUBCASE("from its entry") {}
        SUBCASE("from its onActivated") {
            fromActivated = true;
            // The module had activated, so it is taken out as an unload takes a module out: its onDeactivating runs,
            // and may still use the subsystem it handed over.
            expected = {
                "onActivated: add_subsystem returned", "onDeactivating reads of_module", "of_module.destroyed"
            };
        }
        const subsystem_adder_scope setup(log, fromActivated);
        log_capture logs = {};
        logs.allow_errors();   // the refused load is an ERROR line of the module manager
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        const core::result<modules::module_id> added = manager.add_static_module(moduleDesc);
        CONJURE_REQUIRE_OK(added);
        const usize subsystemsBefore = app.subsystems().size();

        const expect_assert asserts;
        const core::result<void> loaded = manager.load(added.value());

        CHECK(asserts.count() == 0);
        CONJURE_CHECK_ERROR(loaded, modules::module_error::ENTRY_FAILED);
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.get_error().message().find(SUBSYSTEM_ADDER) != std::string::npos);
        CHECK(loaded.get_error().message().find("adds an engine subsystem") != std::string::npos);
        CHECK(loaded.get_error().message().find("#351") != std::string::npos);
        REQUIRE(manager.registry().is_valid(added.value()));
        CHECK(manager.registry().state(added.value()) == modules::module_state::FAILED);
        CHECK_FALSE(manager.loading().is_valid());
        CHECK(app.subsystems().size() == subsystemsBefore);
        CHECK(log == expected);

        // The session goes on without the module and stops; the log gains nothing of the refused subsystem.
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
        CHECK(log == expected);
    }

    TEST_CASE("regression - code sweep F073 a module loaded while the engine starts adds no subsystem either") {
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc moduleDesc = subsystem_adder_desc();
        std::vector<std::string> log = {};
        const subsystem_adder_scope setup(log, false);
        log_capture logs = {};
        logs.allow_errors();   // the refused load is an ERROR line of the module manager
        core::result<void> loaded = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        // A game's subsystem loads the module as it starts: the engine is still starting, as it is while the
        // project's plugins load.
        app.add_subsystem(std::make_unique<startup_call_subsystem>([&moduleDesc, &loaded](engine_context &context) {
            if (context.modules == nullptr) {
                return;
            }
            const core::result<modules::module_id> added = context.modules->add_static_module(moduleDesc);
            if (added.has_value()) {
                loaded = context.modules->load(added.value());
            }
        }));

        const expect_assert asserts;
        CONJURE_REQUIRE_OK(app.initialise());

        CHECK(asserts.count() == 0);
        CONJURE_CHECK_ERROR(loaded, modules::module_error::ENTRY_FAILED);
        const std::vector<std::string> expected = {"entry: add_subsystem returned", "of_module.destroyed"};
        CHECK(log == expected);
        for (const std::unique_ptr<engine_subsystem> &subsystem : app.subsystems()) {
            CHECK(subsystem->name() != "of_module");
        }
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
        CHECK(log == expected);
    }

    TEST_CASE("application - a refused subsystem whose module is never closed is destroyed at the shutdown") {
        // The descriptor and the consumer must outlive the manager, so they are declared first.
        const modules::static_module_desc moduleDesc = subsystem_adder_desc();
        keeping_consumer keeping = {};
        std::vector<std::string> log = {};
        const subsystem_adder_scope setup(log, true);
        log_capture logs = {};
        logs.allow_errors();   // the FAULTED module is an ERROR line of the module manager
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        CONJURE_REQUIRE_OK(manager.add_late_consumer(keeping));
        const core::result<modules::module_id> added = manager.add_static_module(moduleDesc);
        CONJURE_REQUIRE_OK(added);
        keeping.keeps = added.value();

        const expect_assert asserts;
        CONJURE_CHECK_ERROR(manager.load(added.value()), modules::module_error::FAULTED);
        CHECK(asserts.count() == testing::expected_asserts(1));
        // Something still uses the module, so its library would stay mapped, and the subsystem stays with it.
        std::vector<std::string> expected = {"onActivated: add_subsystem returned", "onDeactivating reads of_module"};
        CHECK(log == expected);

        app.shutdown();
        expected.push_back("of_module.destroyed");
        CHECK(log == expected);
    }

    TEST_CASE("application - its module manager refuses a load inside a frame and loads between frames") {
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc moduleDesc = plain_module_desc();
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        const core::result<modules::module_id> added = manager.add_static_module(moduleDesc);
        CONJURE_REQUIRE_OK(added);

        // The manager asks the application that owns it (module_manager_desc::isInsideFrame with the application
        // as its user pointer, code sweep F632). A main-thread task runs inside the frame (frame step 4).
        bool ran = false;
        core::result<void> loadedInFrame = {};
        const expect_assert asserts;
        app.post_to_main_thread([&]() {
            ran = true;
            loadedInFrame = manager.load(added.value());
        });
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(ran);
        CHECK(asserts.count() == testing::expected_asserts(1));
        CONJURE_CHECK_ERROR(loadedInFrame, core::error_code::INVALID_STATE);
        CHECK(manager.registry().state(added.value()) != modules::module_state::LOADED);

        // Between frames the same call loads the module.
        CONJURE_CHECK_OK(manager.load(added.value()));
        CHECK(asserts.count() == testing::expected_asserts(1));
        CHECK(manager.registry().state(added.value()) == modules::module_state::LOADED);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F582 a task left in core's main-thread queue does not run in the next "
              "application") {
        int runs = 0;
        const run_core_queue_at_exit emptied = {};
        {
            application first(engine_test::make_desc(engine_test::inline_config()));
            CONJURE_REQUIRE_OK(first.initialise());
            CONJURE_REQUIRE_OK(first.step_frame());
            // Posted after the last frame, as a build or an encode that ends while the session closes posts.
            core::jobs::post_to_main_thread([&runs]() {
                ++runs;
            });
            first.shutdown();
        }
        CHECK(core::jobs::main_thread_queue_size() == 0);

        // The editor's project.open starts the next engine in the same process, and its first frame drains the
        // queue.
        application second(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(second.initialise());
        CONJURE_REQUIRE_OK(second.step_frame());
        CHECK(runs == 0);
        second.shutdown();
    }

    TEST_CASE("regression - code sweep F582 shutdown drops the queued main-thread tasks before the subsystems stop") {
        std::vector<std::string> log = {};
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("probe", log));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        log.clear();

        // One task in each queue. What a task holds may come from a module, and the modules unload while the
        // subsystems stop: it has to be destroyed before that.
        app.post_to_main_thread([cargo = std::make_shared<task_cargo>(log, "application")]() {
            cargo->ran();
        });
        core::jobs::post_to_main_thread([cargo = std::make_shared<task_cargo>(log, "core")]() {
            cargo->ran();
        });
        app.shutdown();

        const usize stopped = position_in(log, "probe.shutdown");
        REQUIRE(stopped < log.size());
        CHECK(position_in(log, "application.destroyed") < stopped);
        CHECK(position_in(log, "core.destroyed") < stopped);
        CHECK(position_in(log, "application.ran") == log.size());
        CHECK(position_in(log, "core.ran") == log.size());
        CHECK(core::jobs::main_thread_queue_size() == 0);
    }

    TEST_CASE("regression - code sweep F582 a task posted while the subsystems stop does not run in the next "
              "application") {
        int runs = 0;
        const run_core_queue_at_exit emptied = {};
        {
            application first(engine_test::make_desc(engine_test::inline_config()));
            first.add_subsystem(std::make_unique<late_post_subsystem>([&runs]() {
                ++runs;
            }));
            CONJURE_REQUIRE_OK(first.initialise());
            CONJURE_REQUIRE_OK(first.step_frame());
            first.shutdown();
        }
        CHECK(core::jobs::main_thread_queue_size() == 0);

        application second(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(second.initialise());
        CONJURE_REQUIRE_OK(second.step_frame());
        CHECK(runs == 0);
        second.shutdown();
    }

    TEST_CASE("regression - code sweep F582 a task that a dropped task posts as it goes is dropped too") {
        int runs = 0;
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        // Posted while the subsystems stop, so only the last drop sees it: a task in core's queue that posts to the
        // application's queue when it is destroyed.
        app.add_subsystem(std::make_unique<late_post_subsystem>(
          [held = std::make_shared<calls_when_destroyed>([&app, &runs]() {
              app.post_to_main_thread([&runs]() {
                  ++runs;
              });
          })]() {
              (void) held;
          }
        ));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
        CHECK(core::jobs::main_thread_queue_size() == 0);

        // The same application starts again: nothing its first session left runs.
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(runs == 0);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F582 a task posted while the subsystems stop is dropped before the modules "
              "unload") {
        const log_capture logs = {};
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(config_with_info_lines()));
        // The subsystems a game adds stop first, and the modules after them. A task one of them posts as it stops
        // may be a module's, so it cannot wait for the drop that follows the last subsystem.
        app.add_subsystem(std::make_unique<late_post_subsystem>([held = logs_when_destroyed("the late task")]() {
            (void) held;
        }));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();

        const std::vector<std::string> messages = logs.messages();
        const usize unloaded = first_message_with(messages, "unloaded module");
        REQUIRE(unloaded < messages.size());
        const usize destroyed = first_message_with(messages, "the late task is destroyed");
        REQUIRE(destroyed < messages.size());
        CHECK(destroyed < unloaded);
        CHECK(core::jobs::main_thread_queue_size() == 0);
    }

    TEST_CASE("regression - code sweep F582 a task a module posts as it deactivates is dropped before the module "
              "unloads") {
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        modules::static_module_desc moduleDesc = {};
        moduleDesc.identifier = "test.f582_posting";
        moduleDesc.manifestJson = POSTING_MODULE_MANIFEST;
        moduleDesc.entry = &modules::detail::entry_thunk<&posting_module_entry>;
        const log_capture logs = {};
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(config_with_info_lines()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        const core::result<modules::module_id> added = manager.add_static_module(moduleDesc);
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));

        // Posted from inside the unload, after every drop that runs between two subsystems.
        sDeactivationTask = [held = logs_when_destroyed("the deactivation task")]() {
            (void) held;
        };
        app.shutdown();
        sDeactivationTask = nullptr;

        const std::vector<std::string> messages = logs.messages();
        const usize unloaded = first_message_with(messages, "unloaded module 'test.f582_posting'");
        REQUIRE(unloaded < messages.size());
        const usize destroyed = first_message_with(messages, "the deactivation task is destroyed");
        REQUIRE(destroyed < messages.size());
        CHECK(destroyed < unloaded);
        CHECK(core::jobs::main_thread_queue_size() == 0);
    }

    TEST_CASE("regression - code sweep F582 a start that fails in the modules step drops the queued tasks before the "
              "modules unload") {
        log_capture logs = {};
        logs.allow_errors();   // the failed start is logged as an error
        const run_core_queue_at_exit emptied = {};
        engine_config config = config_with_info_lines();
        config.modules.required = {"test.f582_missing"};
        application app(engine_test::make_desc(config));

        // Queued when the step fails, as the task of a plugin's entry is when a module after it does not load. The
        // failed step unloads the modules itself, before initialise() gets to clean up.
        app.post_to_main_thread([held = logs_when_destroyed("the application's task")]() {
            (void) held;
        });
        core::jobs::post_to_main_thread([held = logs_when_destroyed("core's task")]() {
            (void) held;
        });
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::MODULE_LOAD_FAILED);

        const std::vector<std::string> messages = logs.messages();
        const usize unloaded = first_message_with(messages, "unloaded module");
        REQUIRE(unloaded < messages.size());
        const usize ownDestroyed = first_message_with(messages, "the application's task is destroyed");
        const usize coreDestroyed = first_message_with(messages, "core's task is destroyed");
        REQUIRE(ownDestroyed < messages.size());
        REQUIRE(coreDestroyed < messages.size());
        CHECK(ownDestroyed < unloaded);
        CHECK(coreDestroyed < unloaded);
        CHECK(core::jobs::main_thread_queue_size() == 0);
    }

    TEST_CASE("regression - code sweep F582 a failed start drops the queued tasks before the started subsystems "
              "stop") {
        std::vector<std::string> log = {};
        log_capture logs = {};
        logs.allow_errors();   // the failed start is logged as an error
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("probe", log));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("failing", log, true));
        app.post_to_main_thread([cargo = std::make_shared<task_cargo>(log, "application")]() {
            cargo->ran();
        });
        core::jobs::post_to_main_thread([cargo = std::make_shared<task_cargo>(log, "core")]() {
            cargo->ran();
        });
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::LAYER_ATTACH_FAILED);

        const usize stopped = position_in(log, "probe.shutdown");
        REQUIRE(stopped < log.size());
        CHECK(position_in(log, "application.destroyed") < stopped);
        CHECK(position_in(log, "core.destroyed") < stopped);
        CHECK(position_in(log, "application.ran") == log.size());
        CHECK(position_in(log, "core.ran") == log.size());
        CHECK(core::jobs::main_thread_queue_size() == 0);
    }

    TEST_CASE("regression - code sweep F582 what a dropped task of the application's queue holds may post to that "
              "queue") {
        int runs = 0;
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        app.post_to_main_thread([held = std::make_shared<calls_when_destroyed>([&app, &runs]() {
            app.post_to_main_thread([&runs]() {
                ++runs;
            });
        })]() {
            (void) held;
        });
        app.shutdown();

        // The same application starts again: the task posted from the destructor went too.
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(runs == 0);
        app.shutdown();
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("application - a script holding a module asset releases it before shutdown detaches the module") {
        const modules::static_module_desc moduleDesc = held_note_module_desc();
        log_capture logs = {};
        logs.allow_errors();
        auto config = config_with_info_lines();
        config.scripting.enabled = true;
        config.scripting.required = true;
        config.scripting.useNullHost = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        auto note = load_held_note(app.context(), moduleDesc);
        CONJURE_REQUIRE_OK(note);
        auto &scripts = CONJURE_REQUIRE_NOT_NULL(app.context().scripting);
        REQUIRE(scripts.backend() == scripting::script_backend::NULL_HOST);
        scripting::script_class_info info = {};
        info.fullName = "Game.Holder";
        info.hash = scripting::script_name_hash(info.fullName);
        const auto fields = core::json::object({{"Note", held_note_id().to_string()}});
        info.fields.push_back({
            .hash = scripting::script_name_hash("Note"),
            .name = "Note",
            .kind = scripting::script_field_kind::ASSET,
            .defaultValue = core::json::document::from_value(fields.root()["Note"]),
        });
        static_cast<scripting::null_script_host &>(scripts.host()).add_fake_class(info);
        CONJURE_REQUIRE_OK(scripts.load_game_assembly({}));
        const auto entity = app.context().scenes->active().create_entity(core::string_id("Holder"));
        CONJURE_REQUIRE_OK(entity);
        SUBCASE("loaded by a running script") {
            REQUIRE(scripts.add_script(entity.value(), info.hash, {}).is_valid());
            scripts.flush_pending();
            note.value().reset();
            (void) app.context().assets->collect();
            REQUIRE(app.context().assets->state_of(held_note_id()) == assets::asset_state::LOADED);
        }
        SUBCASE("still queued by a script in the editor") {
            scripts.set_mode(scripting::script_mode::EDIT);
            note.value().reset();
            (void) app.context().assets->collect();
            REQUIRE(app.context().assets->state_of(held_note_id()) == assets::asset_state::UNLOADED);
            REQUIRE(scripts.add_script(entity.value(), info.hash, {}).is_valid());
            scripts.on_late_writes();
            REQUIRE(app.context().assets->state_of(held_note_id()) == assets::asset_state::QUEUED);
        }

        const expect_assert asserts;
        app.shutdown();
        CHECK(asserts.count() == 0);
        CHECK_FALSE(logs.contains(core::log_level::ERR, "is faulted"));
        CHECK(logs.contains(core::log_level::INFO, "unloaded module 'test.f582_assets'"));
    }
#endif

    TEST_CASE("regression - code sweep F582 a dropped task that held the last handle of a module's asset lets the "
              "module unload") {
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc moduleDesc = held_note_module_desc();
        bool inOwnQueue = false;
        SUBCASE("in the application's queue") {
            inOwnQueue = true;
        }
        SUBCASE("in core's queue") {
            inOwnQueue = false;
        }
        CAPTURE(inOwnQueue);
        log_capture logs = {};
        logs.allow_errors();   // a module kept by its asset is logged as an error; the case checks for that line
        const run_core_queue_at_exit emptied = {};
        application app(engine_test::make_desc(config_with_info_lines()));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());

        core::result<assets::asset_handle> note = load_held_note(app.context(), moduleDesc);
        CONJURE_REQUIRE_OK(note);
        std::shared_ptr<assets::asset_handle> held = std::make_shared<assets::asset_handle>(std::move(note).value());
        if (inOwnQueue) {
            app.post_to_main_thread([held]() {});
        } else {
            core::jobs::post_to_main_thread([held]() {});
        }
        held.reset();

        // The handle goes with the task. Only a collect after that frees the asset, and only then does the
        // module's type have no user left when the modules unload.
        const expect_assert asserts;
        app.shutdown();
        CHECK(asserts.count() == 0);
        CHECK_FALSE(logs.contains(core::log_level::ERR, "is faulted"));
        CHECK(logs.contains(core::log_level::INFO, "unloaded module 'test.f582_assets'"));
    }

    TEST_CASE("regression - code sweep F582 a failed start drops a task that held the last handle of a module's "
              "asset before it collects") {
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc moduleDesc = held_note_module_desc();
        std::vector<std::string> log = {};
        log_capture logs = {};
        logs.allow_errors();   // the failed start is logged as an error
        const run_core_queue_at_exit emptied = {};
        core::result<void> loaded = core::make_error(core::error_code::INVALID_STATE, "startup did not run");
        application app(engine_test::make_desc(config_with_info_lines()));
        // A game's subsystem starts after the modules loaded: it loads an asset of a module's type and leaves the
        // handle with a task. The subsystem after it fails the start.
        app.add_subsystem(std::make_unique<startup_call_subsystem>([&moduleDesc, &loaded](engine_context &context) {
            core::result<assets::asset_handle> note = load_held_note(context, moduleDesc);
            if (!note.has_value()) {
                loaded = note.get_error();
                return;
            }
            const auto held = std::make_shared<assets::asset_handle>(std::move(note).value());
            core::jobs::post_to_main_thread([held]() {});
            loaded = core::result<void>::success();
        }));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("failing", log, true));

        const expect_assert asserts;
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::LAYER_ATTACH_FAILED);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(asserts.count() == 0);
        CHECK_FALSE(logs.contains(core::log_level::ERR, "is faulted"));
        CHECK(logs.contains(core::log_level::INFO, "unloaded module 'test.f582_assets'"));
    }

    TEST_CASE("application - the destructor shuts down a running application") {
        std::vector<std::string> log = {};
        {
            application app(engine_test::make_desc(engine_test::inline_config()));
            app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("probe", log));
            CONJURE_REQUIRE_OK(app.initialise());
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        const std::vector<std::string> expected = {
            "probe.startup", "probe.post_startup", "probe.register_systems", "probe.begin_frame", "probe.end_frame",
            "probe.shutdown", "probe.destroyed"
        };
        CHECK(log == expected);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("application - a project's rendering.defaults.anti_aliasing is the renderer's from startup") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_application_anti_aliasing");
        std::string_view rendering = {};
        u32 expectedWarnings = 0;
        SUBCASE("in rendering.defaults") {
            rendering = R"("rendering": {"defaults": {"anti_aliasing":
              {"msaa_sample_count": 4, "post": "fxaa", "fxaa_subpixel": 0.5}}})";
        }
        SUBCASE("in the legacy rendering.anti_aliasing") {
            rendering = R"("rendering": {"anti_aliasing": {"msaa": 4, "post": "fxaa", "fxaa_subpixel": 0.5}})";
            expectedWarnings = 1;   // project::parse says it read the legacy key in its new home
        }
        CAPTURE(rendering);
        project loaded = engine_test::write_project(directory.path(), "anti_aliased", {}, rendering);
        application_desc desc = project_desc(std::move(loaded), false);
        engine_test::enable_null_rendering(desc.config);
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());

        // renderer_desc::antiAliasing came from the project's defaults, so the first frame needs no set_anti_aliasing.
        const renderer::anti_aliasing_settings &settings = running_renderer(app).anti_aliasing();
        CHECK(settings.msaaSampleCount == 4);
        CHECK(settings.post == renderer::post_anti_aliasing::FXAA);
        CHECK(settings.fxaaSubpixel == 0.5f);
        REQUIRE(app.context().renderDefaults != nullptr);
        CHECK(app.context().renderDefaults->get().antiAliasing == settings);
        step_one_view(app);
        CHECK(running_renderer(app).stats().msaaSampleCount == 4);
        CHECK(logs.count(core::log_level::WARN) == expectedWarnings);
        CHECK(logs.contains(core::log_level::WARN, "rendering.anti_aliasing is read as") == (expectedWarnings == 1));
        app.shutdown();
    }

    TEST_CASE("application - read_back_offscreen is NOT_AVAILABLE without an off-screen target") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        SUBCASE("rendering off") {
        }
        SUBCASE("rendering on the null device, which validate allows no off-screen size") {
            engine_test::enable_null_rendering(config);
            config.rendering.preferSoftwareAdapter = true;
        }
        SUBCASE("the editor on the null device") {
            engine_test::enable_null_rendering(config);
            config.editor = true;
        }
        application app(engine_test::make_desc(config));
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), engine_error::NOT_AVAILABLE);
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), engine_error::NOT_AVAILABLE);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), engine_error::NOT_AVAILABLE);
        app.shutdown();
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), engine_error::NOT_AVAILABLE);
    }

    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-B a headless runtime reads its camera back off-screen [gpu]") {
        // Before W5-GOLDEN-NIGHTLY-B a headless application rendered on the null device only and its cameras drew
        // nowhere, so no test or golden image could see a frame of a running engine.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::software_offscreen_config(OFFSCREEN_SIDE, OFFSCREEN_SIDE)));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().device != nullptr);
        CHECK(app.context().device->backend() == rhi::graphics_backend::D3D12);
        CHECK(app.context().device->desc().preferSoftwareAdapter);

        // Nothing has been drawn into the target yet: before the first frame, and after a frame without a camera.
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), core::error_code::INVALID_STATE);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), core::error_code::INVALID_STATE);

        add_emissive_quad_and_camera(app, math::vec3(1.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(running_renderer(app).stats().viewsRendered == 1);
        CHECK(running_renderer(app).stats().viewsSkipped == 0);
        const core::result<core::image> readBack = app.read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        const core::image &image = readBack.value();
        REQUIRE(image.width() == OFFSCREEN_SIDE);
        REQUIRE(image.height() == OFFSCREEN_SIDE);

        // The 1 m quad 3 m away under the default 60 degree field of view covers the middle 29 % of the picture.
        // Emissive (1, 0.5, 0) at exposure 1 encodes to sRGB (255, 188, 0); the corners show the view's
        // background, opaque black.
        const core::rgba8 centre = image.pixel(OFFSCREEN_SIDE / 2, OFFSCREEN_SIDE / 2);
        const core::rgba8 corner = image.pixel(1, 1);
        CAPTURE(static_cast<u32>(centre.r));
        CAPTURE(static_cast<u32>(centre.g));
        CAPTURE(static_cast<u32>(centre.b));
        CHECK(near_colour(centre, core::rgba8{255, 188, 0, 255}, 2));
        CHECK(centre.a == 255);
        CHECK(near_colour(corner, core::rgba8{0, 0, 0, 255}, 0));
        CHECK(corner.a == 255);
        CHECK(logs.count(core::log_level::ERR) == 0);

        app.shutdown();
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), engine_error::NOT_AVAILABLE);
    }

    TEST_CASE("regression - #373 [gpu] all 20 materials reach a generated prefab and its cooked export") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        temp_directory source("model_source");
        temp_directory exported("model_export");
        const auto root = source.path();
        const auto descFor = [](project loaded) {
            auto config = engine_test::software_offscreen_config(100, 100);
            config.projectPath = loaded.root_directory();
            loaded.apply_to(config);
            auto desc = engine_test::make_desc(config);
            desc.project = std::move(loaded);
            return desc;
        };
        const auto addCamera = [](application &app) {
            auto &active = app.context().scenes->active();
            const auto entity = active.create_entity(core::string_id("camera"));
            CONJURE_REQUIRE_OK(entity);
            scene::local_transform place = {};
            place.position.z = 3.0f;
            CONJURE_REQUIRE_OK(active.set_local_transform(entity.value(), place));
            renderer::camera_component lens = {};
            lens.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
            lens.cameraData.orthographicHeight = 5.0f;
            lens.postProcess = false;
            CONJURE_REQUIRE_OK(app.context().world->add<renderer::camera_component>(entity.value(), lens));
        };
        const auto read = [](application &app) {
            app.context().assets->flush();
            CONJURE_REQUIRE_OK(app.step_frame());
            app.context().assets->flush();
            CONJURE_REQUIRE_OK(app.step_frame());
            auto image = app.read_back_offscreen();
            CONJURE_REQUIRE_OK(image);
            REQUIRE(image->width() == 100);
            REQUIRE(image->height() == 100);
            return std::move(image).value();
        };
        const auto checkSwatches = [](const core::image &image, bool legacy) {
            // sRGB encodings of linear 0, 1/4, 1/2, 3/4 and 1. Every cell has a different colour.
            constexpr std::array<u8, 5> CHANNEL = {0, 137, 188, 225, 255};
            for (u32 index = 0; index < 20; ++index) {
                CAPTURE(index);
                const u32 finish = legacy && index >= 7 ? 1u : index;
                const core::rgba8 expected = {CHANNEL[finish % 5], CHANNEL[finish / 5], 255, 255};
                const auto colour = image.pixel(10 + 20 * (index % 5), 20 + 20 * (index / 5));
                CHECK(near_colour(colour, expected, 2));
            }
        };
        const auto writeModel = [&](bool oldSlots) {
            gltf_builder::gltf_test_builder builder = {};
            for (u32 index = 0; index < 20; ++index) {
                gltf_builder::material_input finish = {};
                finish.unlit = true;
                finish.doubleSided = true;
                finish.baseColour = math::vec4(
                  static_cast<f32>(index % 5) * 0.25f, static_cast<f32>(index / 5) * 0.25f, 1.0f, 1.0f
                );
                const u32 material = builder.add_material(finish);
                auto quad = gltf_builder::gltf_test_builder::quad(0.4f, oldSlots ? std::min(material, 7u) : material);
                for (math::vec3 &position : quad.positions) {
                    position.x += static_cast<f32>(index % 5) - 2.0f;
                    position.y += 1.5f - static_cast<f32>(index / 5);
                }
                if (index == 0) {
                    gltf_builder::node_input node = {};
                    node.mesh = builder.add_mesh(std::move(quad));
                    builder.add_node(node);
                } else {
                    builder.add_primitive(0, std::move(quad));
                }
            }
            core::vfs::native_file_system files(root, false);
            CONJURE_REQUIRE_OK(files.write_text_file("assets/palette.gltf", builder.build_embedded()));
        };

        // Start with the old whole-mesh slot mapping and a scene override on the final slot.
        const project blank = engine_test::write_project(root, "palette", "");
        writeModel(true);
        core::image before = {};
        assets::asset_id whole = {};
        {
            application app(descFor(blank));
            CONJURE_REQUIRE_OK(app.initialise());
            auto &context = app.context();
            auto &database = CONJURE_REQUIRE_NOT_NULL(context.assetDatabase);
            const auto id = database.find_by_path("assets://palette.gltf#mesh/0");
            REQUIRE(id.has_value());
            whole = *id;
            auto &active = context.scenes->active();
            const auto entity = active.create_entity(core::string_id("palette"));
            CONJURE_REQUIRE_OK(entity);
            renderer::mesh_renderer_component component = {};
            std::vector<assets::asset_handle> held = {};
            held.push_back(context.assets->load(whole));
            component.mesh = context.assets->bind<renderer::mesh_asset>(whole);
            for (u32 slot = 0; slot < 8; ++slot) {
                const auto path = std::format("assets://palette.gltf#material/{}", slot == 7 ? 1u : slot);
                const auto material = database.find_by_path(path);
                REQUIRE(material.has_value());
                held.push_back(context.assets->load(*material));
                component.materials[slot] = context.assets->bind<renderer::material_asset>(*material);
            }
            CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(entity.value(), component));
            addCamera(app);
            core::vfs::native_file_system files(root / "assets", false);
            CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(active, files, "old.scene.json"));
            before = read(app);
            checkSwatches(before, true);
        }
        writeModel(false);
        {
            application app(descFor(engine_test::write_project(root, "palette", "old.scene.json")));
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(app.context().assetDatabase->find_by_path("assets://palette.gltf#mesh/0") == whole);
            const core::image after = read(app);
            checkSwatches(after, true);
            CHECK(std::ranges::equal(before.pixels(), after.pixels()));
        }

        const auto renderPrefab = [&](application &app, const assets::asset_id &id) {
            const auto held = app.context().assets->load(id);
            app.context().assets->flush();
            const auto &prefab = CONJURE_REQUIRE_NOT_NULL(held.get<scene::prefab_asset>());
            CONJURE_REQUIRE_OK(scene::prefab::instantiate(app.context().scenes->active(), prefab));
            addCamera(app);
            checkSwatches(read(app), false);
        };
        assets::asset_id prefabId = {};
        {
            application app(descFor(engine_test::write_project(root, "palette", "")));
            CONJURE_REQUIRE_OK(app.initialise());
            auto &context = app.context();
            auto &database = CONJURE_REQUIRE_NOT_NULL(context.assetDatabase);
            const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
            const auto modelId = database.find_by_path("assets://palette.gltf");
            REQUIRE(modelId.has_value());
            const auto blob = cache.read(*modelId);
            CONJURE_REQUIRE_OK(blob);
            const auto model = renderer::model_asset::parse_blob(blob->payload);
            CONJURE_REQUIRE_OK(model);
            const auto document = convert_model_to_prefab(*context.components, model.value());
            CONJURE_REQUIRE_OK(document);
            core::json::writer writer = {};
            CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(document.value(), writer));
            core::vfs::native_file_system files(root / "assets", false);
            CONJURE_REQUIRE_OK(files.write_text_file("palette.prefab.json", writer.finish()));
            const auto id = database.add_file("assets://palette.prefab.json");
            CONJURE_REQUIRE_OK(id);
            prefabId = *id;
            const auto imported = database.import(std::array{prefabId}, *context.jobs);
            CONJURE_REQUIRE_OK(imported);
            REQUIRE(imported->failures.empty());
            renderPrefab(app, prefabId);
            core::vfs::native_file_system destination(exported.path(), false);
            assets::asset_cooker cooker(database, cache, destination, *context.jobs);
            assets::cook_settings settings = {};
            settings.roots = {prefabId};
            settings.outputDirectory = "cooked";
            CONJURE_REQUIRE_OK(cooker.cook(settings));
        }
        const project game = engine_test::write_project(
          exported.path(), "exported", "", R"("cooked": true, "cooked_root": "cooked", "runtime_components": [])"
        );
        application app(descFor(game));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().assetDatabase == nullptr);
        renderPrefab(app, prefabId);
    }

    TEST_CASE("application - the off-screen ambient-occlusion debug view reads open floor as white [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        const offscreen_debug_view debugView = offscreen_debug_view::AMBIENT_OCCLUSION;
        const engine_config config = engine_test::software_offscreen_config(OFFSCREEN_SIDE, OFFSCREEN_SIDE, debugView);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());

        // The quad scaled to 20 m fills the picture: a flat open surface nothing occludes. The lit view would show
        // it orange with no blue at all (the case above); the debug view shows the SSAO term as grey instead.
        add_emissive_quad_and_camera(app, math::vec3(20.0f, 20.0f, 1.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(running_renderer(app).stats().executed("ssao_gtao"));
        const core::result<core::image> readBack = app.read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        const core::image &image = readBack.value();
        REQUIRE(image.width() == OFFSCREEN_SIDE);
        REQUIRE(image.height() == OFFSCREEN_SIDE);
        const core::rgba8 centre = image.pixel(OFFSCREEN_SIDE / 2, OFFSCREEN_SIDE / 2);
        CAPTURE(static_cast<u32>(centre.r));
        CAPTURE(static_cast<u32>(centre.g));
        CAPTURE(static_cast<u32>(centre.b));
        CHECK(centre.r == centre.g);
        CHECK(centre.g == centre.b);
        CHECK(centre.b >= 250);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }
#else
    TEST_CASE("application - read_back_offscreen is UNSUPPORTED in a build without the renderer") {
        engine_config config = engine_test::inline_config();
        SUBCASE("rendering off") {
        }
        SUBCASE("rendering on the null device") {
            engine_test::enable_null_rendering(config);
        }
        application app(engine_test::make_desc(config));
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), core::error_code::UNSUPPORTED);
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_CHECK_ERROR(app.read_back_offscreen(), core::error_code::UNSUPPORTED);
        app.shutdown();
    }
#endif

    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-B read_back_offscreen off the main thread asserts first") {
        // Main thread only, asserted on every call before anything else is looked at: before initialise, where the
        // call answers from the state alone, and while RUNNING, where it looks the renderer subsystem up. Under
        // expect_assert the call then goes on and answers as it would on the main thread: NOT_AVAILABLE on the null
        // device, UNSUPPORTED in a build without the renderer.
        REQUIRE(core::jobs::is_main_thread());
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        REQUIRE_FALSE(engine_test::shader_directory().empty());
#endif
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        bool initialise = false;
        SUBCASE("before initialise") {
            initialise = false;
        }
        SUBCASE("while RUNNING") {
            initialise = true;
        }
        CAPTURE(initialise);
        if (initialise) {
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE(app.state() == application_state::RUNNING);
        }

        std::optional<core::result<core::image>> answer = std::nullopt;
        testing::expect_assert guard = {};
        {
            // A dedicated thread is never the main thread; the join orders the call before the checks below.
            core::jobs::dedicated_thread caller("read-back-off-main", [&app, &answer](std::stop_token) {
                answer.emplace(app.read_back_offscreen());
            });
            caller.join();
        }
#if CONJURE_ASSERTS_ENABLED
        CHECK(guard.count() == 1);
        CHECK(guard.last_message().find("off the main thread") != std::string::npos);
#endif
        REQUIRE(answer.has_value());
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CONJURE_CHECK_ERROR(*answer, engine_error::NOT_AVAILABLE);
#else
        CONJURE_CHECK_ERROR(*answer, core::error_code::UNSUPPORTED);
#endif
        if (initialise) {
            app.shutdown();
        }
    }

    TEST_CASE("regression - code sweep A14-1 module requests queued between frames apply at the next sync point") {
        // The editor's module.load, module.unload and module.reload only queue a request; before the fix the
        // frame applied the queue inside itself, where the manager asserts and keeps it for good.
        modules::static_module_desc moduleDesc = {};
        moduleDesc.identifier = "test.requests";
        moduleDesc.manifestJson = REQUEST_MODULE_MANIFEST;
        moduleDesc.entry = &modules::detail::entry_thunk<&request_module_entry>;
        sRequestModuleEntries = 0;
        sRequestedLabelOps = {};

        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        const core::string_id moduleName("test.requests");
        const core::result<modules::module_id> added = manager.add_static_module(moduleDesc);
        CONJURE_REQUIRE_OK(added);

        manager.request_load(added.value());
        CHECK(manager.pending_count() == 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(manager.pending_count() == 0);
        CHECK(sRequestModuleEntries == 1);
        const modules::module_id loaded = manager.registry().find(moduleName);
        CHECK(manager.registry().state(loaded) == modules::module_state::LOADED);

        // An instance of the module's non-trivial component, made by the first binary's code.
        ecs::world &world = CONJURE_REQUIRE_NOT_NULL(app.context().world);
        const ecs::component_id label = world.registry().find(core::string_id("test.requested_label"));
        REQUIRE(label.is_valid());
        const core::result<ecs::entity> holder = world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), label));

        // A FULL reload, as module.reload asks for it: applied by the next frame, the module's entry runs again
        // and every later value of the component is made by the reloaded binary's code (code sweep A14-3).
        manager.request_reload(loaded, modules::reload_scope::FULL);
        CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
        CHECK(manager.pending_count() == 0);
        CHECK(sRequestModuleEntries == 2);
        const modules::module_id reloaded = manager.registry().find(moduleName);
        CHECK(manager.registry().state(reloaded) == modules::module_state::LOADED);
        const u32 firstBinaryCalls = sRequestedLabelOps[0];
        const requested_label copied = {.text = "copied"};
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(&copied), sizeof(copied));
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), label, bytes));
        CHECK(sRequestedLabelOps[0] == firstBinaryCalls);
        CHECK(sRequestedLabelOps[1] >= 1);

        manager.request_unload(reloaded, modules::unload_policy::REMOVE_INSTANCES);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(manager.pending_count() == 0);
        CHECK(manager.registry().state(manager.registry().find(moduleName)) == modules::module_state::UNLOADED);
        CHECK(world.instance_count(label) == 0);
        CHECK_FALSE(world.registry().is_available(label));
        app.shutdown();
    }

    TEST_CASE("regression - code sweep A14-3 a reader that starts during a module reload waits for it") {
        // review S1: can_detach found the registry quiescent, then an off-thread reader opened before the ecs
        // consumer took the module's code out of its component. detach_ops and the attach's rebind_ops were
        // refused, the consumer kept the record, and the manager asserted and faulted the module. The frame now
        // holds the registry across the requests it applies, so the reader waits for the reload.
        modules::static_module_desc moduleDesc = {};
        moduleDesc.identifier = "test.reader_requests";
        moduleDesc.manifestJson = READER_MODULE_MANIFEST;
        moduleDesc.entry = &modules::detail::entry_thunk<&reader_module_entry>;
        sRequestModuleEntries = 0;
        sRequestedLabelOps = {};
        sReaderRegistry = nullptr;
        sReaderStarted.store(false);
        sReaderEntered.store(false);
        sReaderEnteredDuringDeactivation = false;

        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        ecs::world &world = CONJURE_REQUIRE_NOT_NULL(app.context().world);
        const core::string_id moduleName("test.reader_requests");
        const core::result<modules::module_id> added = manager.add_static_module(moduleDesc);
        CONJURE_REQUIRE_OK(added);

        // While a reader is open the registry cannot be held: the request waits for a later frame.
        {
            std::atomic<bool> opened = false;
            core::jobs::dedicated_thread reader("frame reader", [&](std::stop_token stop) {
                const ecs::registry_read_scope reading(world.registry());
                opened.store(true, std::memory_order_release);
                while (!stop.stop_requested()) {
                    std::this_thread::yield();
                }
            });
            while (!opened.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            manager.request_load(added.value());
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(manager.pending_count() == 1);
            CHECK(sRequestModuleEntries == 0);
        }
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(manager.pending_count() == 0);
        const modules::module_id loaded = manager.registry().find(moduleName);
        CHECK(manager.registry().state(loaded) == modules::module_state::LOADED);
        const ecs::component_id label = world.registry().find(core::string_id("test.requested_label"));
        REQUIRE(label.is_valid());
        const core::result<ecs::entity> holder = world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), label));

        // The reader starts while the module deactivates, between the checks and the consumers' detach.
        const testing::expect_assert asserts;
        sReaderRegistry = &world.registry();
        manager.request_reload(loaded, modules::reload_scope::FULL);
        CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
        sReaderRegistry = nullptr;
        REQUIRE(sDeactivationReader.has_value());
        CHECK_FALSE(sReaderEnteredDuringDeactivation);
        sDeactivationReader->request_stop();
        sDeactivationReader.reset();
        CHECK(sReaderEntered.load(std::memory_order_acquire));
        CHECK(asserts.count() == 0);

        // The reload completed: the module is LOADED again and its component runs the reloaded binary's code.
        CHECK(sRequestModuleEntries == 2);
        CHECK(manager.registry().state(manager.registry().find(moduleName)) == modules::module_state::LOADED);
        CHECK(world.registry().is_available(label));
        const u32 firstBinaryCalls = sRequestedLabelOps[0];
        const requested_label copied = {.text = "copied"};
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(&copied), sizeof(copied));
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), label, bytes));
        CHECK(sRequestedLabelOps[0] == firstBinaryCalls);
        CHECK(sRequestedLabelOps[1] >= 1);
        app.shutdown();
    }

    TEST_CASE("application - the runtime-loading window closes after startup") {
        // Only the runtime host's application (application_desc::runtimeLoadingGate) opens the window before
        // startup step 1 and closes it after step 20, so under the gate nothing loads code after startup (#222).
        core::runtime_loading::clear_listing();
        core::runtime_loading::close_startup_window();
        bool openAtStartup = false;
        {
            application_desc desc = engine_test::make_desc(engine_test::inline_config());
            desc.runtimeLoadingGate = true;
            application app(std::move(desc));
            app.add_subsystem(std::make_unique<loading_window_probe>(openAtStartup));
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(openAtStartup);
            CHECK_FALSE(core::runtime_loading::is_startup_window_open());
            CHECK_FALSE(core::runtime_loading::has_listing());
            app.shutdown();

            // The next startup of the host opens it again.
            openAtStartup = false;
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(openAtStartup);
            CHECK_FALSE(core::runtime_loading::is_startup_window_open());
            app.shutdown();
        }

        // A startup that fails closes it too.
        {
            std::vector<std::string> calls = {};
            application_desc desc = engine_test::make_desc(engine_test::inline_config());
            desc.runtimeLoadingGate = true;
            application app(std::move(desc));
            app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("failing", calls, true));
            log_capture logs = {};
            logs.allow_errors();
            CHECK_FALSE(app.initialise().has_value());
            CHECK_FALSE(core::runtime_loading::is_startup_window_open());
        }

        // An exported (cooked) project installs the components its export lists.
        {
            temp_directory directory("engine_application_runtime_loading");
            std::filesystem::create_directories(directory.path() / "cooked");
            const project exported = engine_test::write_project(
              directory.path(),
              "exported",
              "",
              R"("cooked": true, "cooked_root": "cooked", )"
              R"("runtime_components": [{"component": "window_system", "file": "", "identity": "system"}])"
            );
            application_desc desc = project_desc(exported, false);
            desc.runtimeLoadingGate = true;
            application app(std::move(desc));
            log_capture logs = {};
            logs.allow_errors();
            CONJURE_UNUSED(app.initialise());
            CHECK(core::runtime_loading::has_listing());
            CHECK_FALSE(core::runtime_loading::is_startup_window_open());
            app.shutdown();
        }

        // Without the flag (editors, tests) the window and the listing are left as they are.
        core::runtime_loading::clear_listing();
        core::runtime_loading::open_startup_window();
        {
            openAtStartup = false;
            application app(engine_test::make_desc(engine_test::inline_config()));
            app.add_subsystem(std::make_unique<loading_window_probe>(openAtStartup));
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(openAtStartup);
            CHECK(core::runtime_loading::is_startup_window_open());
            CHECK_FALSE(core::runtime_loading::has_listing());
            app.shutdown();
        }
        CHECK(core::runtime_loading::is_startup_window_open());
    }

    TEST_CASE("regression - code sweep F336 a search path with one bad manifest counts its good modules and warns "
              "about the bad one") {
        temp_directory plugins("engine_application_mixed_plugins");
        CONJURE_REQUIRE_OK(plugins.write_text(
          "good_plugin/module.json",
          R"({"schema": 1, "name": "test.good_plugin", "version": "1.0.0", "engine": "*"})"
        ));
        CONJURE_REQUIRE_OK(plugins.write_text("bad_plugin/module.json", "{"));
        engine_config config = engine_test::inline_config();
        config.logLevel = core::log_level::INFO;   // the count is an INFO line
        config.modules.searchPaths.push_back(plugins.path());
        application app(engine_test::make_desc(config));
        log_capture logs = {};
        core::runtime_loading::set_enforced(false);
        const core::result<void> started = app.initialise();
        core::runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
        CONJURE_REQUIRE_OK(started);

        const modules::module_registry &registry = CONJURE_REQUIRE_NOT_NULL(app.context().modules).registry();
        CHECK(registry.find(core::string_id("test.good_plugin")).is_valid());
        // Every module the registry holds is counted, the good one beside the bad manifest among them.
        CHECK(logs.contains(core::log_level::INFO, std::format("modules: {} registered", registry.size())));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "bad_plugin/module.json"));
        app.shutdown();
    }

    TEST_CASE("application - under the runtime-loading gate no plugin is discovered") {
        // Distribution enforces the gate: native modules come from the export's list only, so the configured
        // search paths are not walked (#222, docs/CONVENTIONS.md section 9).
        // The folder holds a manifest-only plugin, so a walk of the search path would register it.
        temp_directory plugins("engine_application_gate_plugins");
        CONJURE_REQUIRE_OK(plugins.write_text(
          "gate_plugin/module.json",
          R"({"schema": 1, "name": "test.gate_plugin", "version": "1.0.0", "engine": "*"})"
        ));
        engine_config config = engine_test::inline_config();
        config.logLevel = core::log_level::INFO;   // the gate's note is an INFO line
        config.modules.searchPaths.push_back(plugins.path());
        const core::string_id pluginName("test.gate_plugin");

        SUBCASE("the gate skips the search paths") {
            application app(engine_test::make_desc(config));
            log_capture logs = {};
            core::runtime_loading::set_enforced(true);
            const core::result<void> started = app.initialise();
            core::runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
            CONJURE_REQUIRE_OK(started);
            const modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
            CHECK_FALSE(manager.registry().find(pluginName).is_valid());
            CHECK(logs.contains(core::log_level::INFO, "no plugin discovery under the runtime-loading gate"));
            app.shutdown();
        }

        SUBCASE("without the gate the same folder is discovered (control)") {
            application app(engine_test::make_desc(config));
            log_capture logs = {};
            core::runtime_loading::set_enforced(false);
            const core::result<void> started = app.initialise();
            core::runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
            CONJURE_REQUIRE_OK(started);
            const modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
            CHECK(manager.registry().find(pluginName).is_valid());
            CHECK_FALSE(logs.contains(core::log_level::INFO, "no plugin discovery under the runtime-loading gate"));
            app.shutdown();
        }
    }
}
