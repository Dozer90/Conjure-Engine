#pragma once

#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"

#include "conjure/core/api.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <functional>
#include <memory>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Registration of asset types (docs/design/05_assets.md 2.4, 4.2). The assets module knows no
// concrete type: renderer, audio, scene, physics, scripting and plugins register theirs here.

namespace conjure::assets {

    /// <summary>
    /// What an export inspector says about one member an export cooks (docs/design/19_ui_system.md 12.1.10,
    /// 12.1.15): notices for the export's notes (a licence to credit), a refusal when the member must not ship, and
    /// the ids of the runtime-loaded components the member needs at run time ("freetype"). An empty result says
    /// nothing.
    /// </summary>
    struct asset_export_inspection {
        std::vector<std::string> notices = {};              // into cook_report::notices
        std::string refusal = {};                           // not empty: a cook_failure; the cook writes nothing
        std::vector<std::string> runtimeComponents = {};    // into cook_report::runtimeComponents
    };

    /// <summary>
    /// A type's export inspector: reads the cooked blob of a member (the payload as the pack will hold it) and the
    /// member's asset path, and answers on the cooking (main) thread. It reads cooked data only, so its answer is
    /// deterministic.
    /// </summary>
    using asset_export_inspector =
      std::function<asset_export_inspection(const cooked_blob &blob, std::string_view assetPath)>;

    /// <summary>
    /// One registered type: identity, version, flags, the loader that produces its payloads and, optionally, the
    /// export inspector asset_cooker calls for every member of the type before it writes a pack.
    /// </summary>
    struct asset_type_desc {
        asset_type_id id = asset_type_id::INVALID;
        std::string name = {};                              // "conjure.renderer.texture"
        u32 version = 1;                                    // bump to invalidate every cooked blob of the type
        asset_type_flags flags = asset_type_flags::NONE;
        std::unique_ptr<asset_loader> loader = nullptr;
        asset_export_inspector exportInspector = {};        // empty: the type's members ship unexamined
    };

    /// <summary>
    /// Builds a description from the loader's type and the traits name; the id comes from the name.
    /// </summary>
    template <declared_asset_type AssetType>
    [[nodiscard]] asset_type_desc make_asset_type_desc(
      std::unique_ptr<asset_loader> loader,
      u32 version = 1,
      asset_type_flags flags = asset_type_flags::NONE
    ) {
        asset_type_desc desc = {};
        desc.id = asset_type_traits<AssetType>::id();
        desc.name = std::string(asset_type_traits<AssetType>::NAME);
        desc.version = version;
        desc.flags = flags;
        desc.loader = std::move(loader);
        return desc;
    }

    /// <summary>
    /// What a load needs of its type, read under one lock: the loader and the version blobs must be
    /// cooked with. loader is null (and version 0) when the type is not registered.
    /// </summary>
    struct asset_loader_lookup {
        const asset_loader *loader = nullptr;
        u32 version = 0;
    };

    /// <summary>
    /// Callbacks the owning asset_manager installs so the registry can refuse to unregister a
    /// type that is in use, can free what the manager still holds of a type before it goes and can
    /// prepare pinned fallbacks at registration.
    /// </summary>
    struct asset_type_registry_hooks {
        std::function<bool(asset_type_id)> isInUse = {};                       // any slot loaded or in flight
        std::function<void(const asset_type_desc &)> onRegistered = {};
        std::function<void(asset_type_id)> onUnregistering = {};               // not in use; description still there
        std::function<void(asset_type_id)> onUnregistered = {};                // after the description is gone
    };

    /// <summary>
    /// The set of registered asset types. Registration and removal happen on the main thread (at
    /// startup or at module attach/detach); find(), find_loader(), find_loader_and_version() and size()
    /// are safe from any thread at any time, also while the main thread registers or removes a type
    /// (load jobs call them on workers): the tables are guarded by a shared mutex, taken shared by the
    /// lookups and exclusively by the changes (code sweep F025). Every description lives in its own heap
    /// block, so a pointer returned by find() stays valid until that type is unregistered; unregistering
    /// one type never moves another description, and a type with loads in flight cannot be unregistered.
    /// </summary>
    class CONJURE_API asset_type_registry {
        private:
            // Guards mTypes, mView and mIndexById. The hooks run outside it, so they may call find().
            mutable std::shared_mutex mMutex = {};
            std::vector<std::unique_ptr<asset_type_desc>> mTypes = {};   // registration order, never moved
            std::vector<const asset_type_desc *> mView = {};             // the same descriptions, for types()
            core::flat_hash_map<asset_type_id, usize> mIndexById = {};
            asset_type_registry_hooks mHooks = {};                       // main thread only

        public:
            asset_type_registry();
            ~asset_type_registry();

            asset_type_registry(const asset_type_registry &) = delete;
            asset_type_registry &operator=(const asset_type_registry &) = delete;

        public:
            /// <summary>
            /// Main thread, before systems run. Fails with TYPE_DUPLICATE if the id is taken, with
            /// INVALID_ARGUMENT for an INVALID id, a name whose hash is not the id, a loader whose
            /// type differs from the id, or an export inspector on an EXCLUDE_FROM_PACK type (it
            /// would never run), and with OUT_OF_RANGE past MAX_ASSET_TYPES.
            /// </summary>
            [[nodiscard]] core::result<void> register_type(asset_type_desc desc);

            /// <summary>
            /// Plugin unload. TYPE_UNKNOWN for an unregistered id; INVALID_STATE while any slot of
            /// the type is loaded or in flight. Otherwise the onUnregistering hook runs first, so the
            /// manager frees the type's retired payloads while the module that defines the type is
            /// still loaded (code sweep A9-1), and then the description goes. Only pointers to the
            /// removed description and to those payloads die.
            /// </summary>
            [[nodiscard]] core::result<void> unregister_type(asset_type_id id);

            /// <summary>
            /// Whether the owning manager reports a loaded or in-flight asset of the type (the isInUse
            /// hook), the state in which unregister_type refuses. False without a hook. Main thread only.
            /// </summary>
            [[nodiscard]] bool is_in_use(asset_type_id id) const;

            /// <summary>
            /// The description of a registered type, or nullptr. Any thread.
            /// </summary>
            [[nodiscard]] const asset_type_desc *find(asset_type_id id) const noexcept;

            /// <summary>
            /// The description of the type whose name hashes to the id, or nullptr. Any thread.
            /// </summary>
            [[nodiscard]] const asset_type_desc *find(std::string_view name) const noexcept;

            /// <summary>
            /// The loader of a registered type, or nullptr (unknown type, or one registered without a
            /// loader). Any thread.
            /// </summary>
            [[nodiscard]] const asset_loader *find_loader(asset_type_id id) const noexcept;

            /// <summary>
            /// The loader and the version of a type, read together under one lock so a load sees a
            /// consistent pair even while the main thread changes the registry. Any thread.
            /// </summary>
            [[nodiscard]] asset_loader_lookup find_loader_and_version(asset_type_id id) const noexcept;

            /// <summary>
            /// Every registered type in registration order. Main thread only: no lock can cover a span
            /// after it is returned. The span is valid until the next registration or removal; the
            /// descriptions it points at follow the find() rule.
            /// </summary>
            [[nodiscard]] std::span<const asset_type_desc *const> types() const noexcept;

            /// <summary>
            /// Number of registered types. Any thread.
            /// </summary>
            [[nodiscard]] usize size() const noexcept;

            /// <summary>
            /// Installs the manager's callbacks. Main thread only. Engine plumbing, not for general use.
            /// </summary>
            void set_hooks(asset_type_registry_hooks hooks);

        private:
            // mMutex held exclusively.
            void rebuild_index_locked();

            // mMutex held (shared or exclusive).
            [[nodiscard]] const asset_type_desc *find_locked(asset_type_id id) const noexcept;
    };
}
