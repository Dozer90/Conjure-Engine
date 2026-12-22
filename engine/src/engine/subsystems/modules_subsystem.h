#pragma once

#include "engine/engine_services.h"

#include "conjure/engine/engine_subsystem.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/modules/module_types.h"

#include <filesystem>
#include <string>
#include <vector>

// Startup step 15 (docs/design/06_engine_loop.md 3.4, R18/R19/R20/R24): the module manager with the ecs,
// assets and scripting consumers, the engine_context and application services, the manifest-only static
// modules of the built-in libraries, the project's manifests (<project>/module.json plus modules.searchPaths)
// and <engine>/plugins, then load_all(). A module named in modules.required (or the game module) that is not
// LOADED afterwards is MODULE_LOAD_FAILED; other failures warn. A module that hands the engine a subsystem
// through the application service fails to load (application::add_subsystem, issue #351). Pending load, unload
// and reload requests apply between frames: application::run_frame calls module_manager::apply_pending() before
// the frame opens, at the sync point the manager requires (code sweep A14-1; inside the frame it would assert
// and keep them), with the component registry held (A14-3; shutdown's unload_all holds it too). modules:// is
// mounted over the assets consumer's content file system. An EDITOR host with a project shadow-copies module binaries
// below <project>/.conjure/module_cache (07 D9) so module.build can relink them. That folder is the root every editor
// on the project shares: at its first shadow copy each module manager makes its own p<pid>-<8 hex>/ folder there, holds
// a core::file_lock on the folder's instance.lock while it lives (where the file system has locks; without them it uses
// the folder unlocked and logs a WARN) and numbers its copies inside it, so two editors on one project (or two module
// managers in one process) load native modules side by side. Each manager's construction removes dead instance folders
// (their lock can be taken, or they are empty and lockless) and every other root entry that is not a real folder named
// like an instance folder (what older builds left, or anything foreign), stopping after 8 such removals or 50 ms of
// deleting (the rest wait for a later start; empty lockless folders still go); it keeps the folders of this process and
// every folder it cannot prove dead. Its destruction removes its own folder; what some code still holds stays for a
// start in a later process, or on a file system without locks until it is deleted by hand (modules/shadow_copy.h).
// Across processes a live folder is told apart only where the file system enforces the lock (conjure/core/file_lock.h),
// and an editor built before per-instance folders still empties the whole root when it starts. A host that loads no
// native binary makes no folder.

namespace conjure::engine {

    class modules_subsystem final : public engine_subsystem {
        private:
            engine_services *mServices = nullptr;
            std::vector<std::string> mRequired = {};
            u32 mDiscovered = 0;
            u32 mLoaded = 0;
            bool mContentMounted = false;

        public:
            explicit modules_subsystem(engine_services &services);
            ~modules_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;
            [[nodiscard]] core::result<void> startup(engine_context &context) override;
            void shutdown(engine_context &context) override;

            /// <summary>
            /// Manifests registered at startup (static, project and plugin directories).
            /// </summary>
            [[nodiscard]] u32 discovered_count() const noexcept {
                return mDiscovered;
            }

            /// <summary>
            /// Modules LOADED after load_all().
            /// </summary>
            [[nodiscard]] u32 loaded_count() const noexcept {
                return mLoaded;
            }

            /// <summary>
            /// The host kind the manager runs as: EDITOR under config.editor, otherwise RUNTIME.
            /// </summary>
            [[nodiscard]] static modules::module_host_kind host_kind(const engine_config &config) noexcept;
    };
}
