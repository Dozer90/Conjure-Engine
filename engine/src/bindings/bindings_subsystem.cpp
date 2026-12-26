#include "conjure/bindings/bindings_subsystem.h"

#include "bindings/entry_support.h"
#include "bindings/mesh_assignments.h"

#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/log_category.h"
#include "conjure/bindings/marshal.h"

#include "conjure/core/delegate.h"
#include "conjure/core/log.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_runtime.h"

#include <memory>
#include <span>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::bindings;

namespace {

    script_residency *sActiveResidency = nullptr;
}

/*===========================================================================*/
/*===========================================================================*/
// script_residency

script_residency::script_residency() {}

script_residency::~script_residency() {}

bool script_residency::hold(const core::uuid &id, assets::asset_handle handle) {
    if (id.is_null() || !handle.is_bound()) {
        return false;
    }
    if (mHandles.contains(id)) {
        return true;
    }
    mHandles.emplace(id, std::move(handle));
    return true;
}

bool script_residency::release(const core::uuid &id) noexcept {
    return mHandles.erase(id);
}

bool script_residency::holds(const core::uuid &id) const noexcept {
    return mHandles.contains(id);
}

void script_residency::clear() noexcept {
    mHandles.clear();
}

usize script_residency::size() const noexcept {
    return mHandles.size();
}


/*===========================================================================*/
/*===========================================================================*/
// scripting_bindings_subsystem

scripting_bindings_subsystem::scripting_bindings_subsystem() {}

scripting_bindings_subsystem::~scripting_bindings_subsystem() {
    if (sActiveResidency == &mResidency) {
        sActiveResidency = nullptr;
    }
}

std::string_view scripting_bindings_subsystem::name() const noexcept {
    return "bindings";
}

core::result<void> scripting_bindings_subsystem::startup(engine::engine_context &context) {
    mFilled = false;
    if (context.scripting == nullptr) {
        CONJURE_LOG_INFO(LOG_BINDINGS, "scripting disabled: no native table to fill");
        return core::result<void>::success();
    }
    if (!marshal::quat_storage_is_xyzw()) {
        return core::make_error(
          bindings_error::INTERNAL,
          "math::quat is not stored x, y, z, w; transforms cannot be marshalled by memcpy (R58)"
        );
    }

    mContext = binding_context::from(context);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mContext.world != nullptr && mContext.assets != nullptr) {
        mMeshAssignments = std::make_unique<detail::mesh_assignments>(mContext);
        mContext.meshAssignments = mMeshAssignments.get();
    }
#endif
    conjure_native_api &api = context.scripting->native_api();
    CONJURE_TRY(fill_native_table(api, mContext));
    wrap_with_counters(api);

    // Step 5: no slot the bindings own may be null now; the core ones are scripting's business at step 17.
    std::span<void *const> slots = scripting::native_api_slots(api);
    std::string missing = {};
    for (u32 index = static_cast<u32>(CONJURE_NATIVE_API_CORE_ENTRY_COUNT); index < NATIVE_FUNCTION_COUNT; ++index) {
        if (slots[index] == nullptr) {
            if (!missing.empty()) {
                missing += ", ";
            }
            missing += function_name(static_cast<native_function_id>(index));
        }
    }
    if (!missing.empty()) {
        return core::make_error(bindings_error::TABLE_INCOMPLETE, "null bindings slots after startup: {}", missing);
    }

    // Residency scripts hold (B9) ends when scene_manager::unload_leaves_nothing_alive says the unload leaves no
    // entity alive: unload_all's final pass, or a scene whose subtrees are the whole world. A hold records no scene
    // (asset_load names no entity), so an unload that leaves other entities alive keeps every hold: the scripts on
    // those entities may still use it (code sweep W5-FEATURE-TEST-G). The entities that belong to no record (an
    // unsaved editor scene's authored entities, the roots scripts spawned at run time) keep the holds through the
    // last record's unload. The scripting subsystem destroys the script instances on the same query.
    script_residency *residency = &mResidency;
    if (context.scenes != nullptr) {
        const scene::scene_manager *scenes = context.scenes;
        mUnloadSubscription = context.scenes->on_before_unload().subscribe(
          [residency, scenes](scene::scene_id id, std::span<const ecs::entity> roots) {
              std::vector<ecs::entity> unloading = {};
              if (scenes->unload_leaves_nothing_alive(id, roots, unloading)) {
                  residency->clear();
              }
          }
        );
    }
    // Order invariant (code sweep W5-FEATURE-TEST-H): this step (16) runs before scripting's post_startup (17),
    // whose script_runtime::initialise fills the core slots and then loads the game assembly, which already calls
    // script_register_class, script_register_field and component_register_managed. The core slots are still null
    // here, so the wrap above cannot reach them; the runtime's hook wraps them between the fill and the load
    // instead, and again on every later initialise (a hot reload refills nothing, so it is never wrapped twice).
    context.scripting->on_core_entries_filled =
      core::delegate<void(conjure_native_api &)>::bind<&wrap_with_counters>();
    sActiveResidency = &mResidency;
    mFilled = true;
    CONJURE_LOG_INFO(
      LOG_BINDINGS, "{} native entries filled ({} bindings-owned)", NATIVE_FUNCTION_COUNT, BINDINGS_ENTRY_COUNT
    );
    return core::result<void>::success();
}

void scripting_bindings_subsystem::begin_frame(engine::engine_context &context) {
    if (!mFilled) {
        return;
    }
    if (context.scripting != nullptr && !is_scope_hook_installed(context.scripting->native_api())) {
        // A core refill that bypassed on_core_entries_filled (fill_core_native_entries called on the live table
        // by a tool or a test) dropped the query_end hook and the core counting thunks: they go back here.
        wrap_with_counters(context.scripting->native_api());
    }
    clear_last_error();
    detail::clear_frame_failure_log();
    static_cast<void>(detail::apply_pending_fixups());
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mMeshAssignments != nullptr && mMeshAssignments->queued_count() != 0) {
        mMeshAssignments->update();
    }
#endif
}

void scripting_bindings_subsystem::shutdown(engine::engine_context &context) {
    if (mFilled && context.scripting != nullptr) {
        context.scripting->on_core_entries_filled = {};
    }
    mUnloadSubscription = {};
    mMeshAssignments.reset();
    mResidency.clear();
    if (sActiveResidency == &mResidency) {
        sActiveResidency = nullptr;
    }
    if (mFilled) {
        clear_active_context();
    }
    mContext = {};
    mFilled = false;
}

script_residency *scripting_bindings_subsystem::active_residency() noexcept {
    return sActiveResidency;
}

void scripting_bindings_subsystem::set_active_residency(script_residency *residency) noexcept {
    sActiveResidency = residency;
}
