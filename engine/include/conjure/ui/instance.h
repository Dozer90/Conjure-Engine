#pragma once

#include "conjure/ui/handles.h"
#include "conjure/ui/store.h"
#include "conjure/ui/value.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <span>

// One instance of a UI document (docs/design/19_ui_system.md 6.1): its document, its contract hash and its
// presentation store. A context creates and owns its instances; Game code names one by its instance_handle, never by
// pointer, and every call revalidates the handle.
//
//   const ui::instance_desc desc = {.document = hudAsset, .contractHash = hash, .members = layout};
//   CONJURE_TRY_ASSIGN(const ui::instance_handle hud, context.create_instance(desc));
//   const ui::ui_instance &instance = CONJURE_REQUIRE_NOT_NULL(context.find(hud));
//   CHECK(instance.contract_hash() == hash);

namespace conjure::ui {

    /// <summary>
    /// What a context needs to create an instance: the document it shows, the hash of its contract (7.5) and the
    /// store layout of its members in member-index order. The store is built from the layout during the call and the
    /// layout is not kept, so its STRING defaults need live only for the call.
    /// </summary>
    struct instance_desc {
        assets::asset_id document = {};
        u64 contractHash = 0;
        std::span<const member_layout> members = {};
    };

    /// <summary>
    /// A live instance. Its address is stable while it lives only until the next create or destroy in its context,
    /// so callers keep the handle, not the pointer.
    /// </summary>
    class CONJURE_API ui_instance {
        private:
            friend class ui_context;        // keeps the dirty-instance flag

            presentation_store mStore;      // no default: a store is sized from its layout
            assets::asset_id mDocument = {};
            u64 mContractHash = 0;
            context_id mContext = context_id::NONE;
            bool mOnDirtyList = false;      // on its context's dirty-instance list; only the context sets it

        public:
            /// <summary>
            /// An instance of 'desc' in 'context', every member at its default.
            /// </summary>
            ui_instance(context_id context, const instance_desc &desc);
            ~ui_instance();

            ui_instance(const ui_instance &) = delete;
            ui_instance &operator=(const ui_instance &) = delete;
            ui_instance(ui_instance &&) noexcept = default;
            ui_instance &operator=(ui_instance &&) noexcept = default;

        public:
            /// <summary>
            /// The document the instance shows.
            /// </summary>
            [[nodiscard]] assets::asset_id document() const noexcept {
                return mDocument;
            }

            /// <summary>
            /// The hash of the contract the instance was created with (19 7.5).
            /// </summary>
            [[nodiscard]] u64 contract_hash() const noexcept {
                return mContractHash;
            }

            /// <summary>
            /// True when 'contractHash' is the instance's contract (19 8.8: a facade compiled against another
            /// contract fails with CONTRACT_MISMATCH).
            /// </summary>
            [[nodiscard]] bool matches(u64 contractHash) const noexcept {
                return mContractHash == contractHash;
            }

            /// <summary>
            /// The context that owns the instance.
            /// </summary>
            [[nodiscard]] context_id context() const noexcept {
                return mContext;
            }

            /// <summary>
            /// The instance's members. A value staged here directly, not through ui_context::stage, publishes at a
            /// step 3 only if the context's stage() also listed the instance that frame; Game, tool and protocol
            /// writes go through the context. Frontend writes (presentation_store::write_frontend) need no list.
            /// </summary>
            [[nodiscard]] presentation_store &store() noexcept {
                return mStore;
            }

            /// <summary>
            /// The instance's members, read-only.
            /// </summary>
            [[nodiscard]] const presentation_store &store() const noexcept {
                return mStore;
            }
    };
}
