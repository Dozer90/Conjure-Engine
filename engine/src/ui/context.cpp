#include "conjure/ui/context.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"

#include <algorithm>
#include <cmath>

namespace conjure::ui {

    namespace {

        core::error context_wrong_thread(context_id id) {
            return core::make_error(
              ui_error::WRONG_THREAD,
              "UI context {} is used from a thread that does not own it",
              static_cast<u32>(id)
            );
        }

        core::error context_not_alive(instance_handle instance) {
            return core::make_error(ui_error::INSTANCE_NOT_ALIVE, "instance {:#x} is not alive", instance.to_u64());
        }

        core::error context_publishing(context_id id, std::string_view call) {
            CONJURE_ASSERT(
              false,
              "ui_context::{} is called by a change_sink while context {} publishes",
              call,
              static_cast<u32>(id)
            );
            return core::make_error(
              core::error_code::INVALID_STATE,
              "UI context {}: {} is refused while the context publishes",
              static_cast<u32>(id),
              call
            );
        }

        constexpr u32 CONTEXT_SLOT_MASK = (1u << INSTANCE_SLOT_BITS) - 1u;

        bool context_positive(f32 value) noexcept {
            return std::isfinite(value) && value > 0.0f;
        }

        // An inset that keeps something clear: 0 for a negative one or a NaN.
        f32 context_inset(f32 value) noexcept {
            return value > 0.0f ? value : 0.0f;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    ui_context::ui_context(context_id id, const context_desc &desc) :
        mDesc(desc),
        mOwnerThread(std::this_thread::get_id()),
        mId(id) {
        CONJURE_ASSERT(id != context_id::NONE, "ui_context: context id 0 names no context");
        apply_desc(desc);
    }

    ui_context::~ui_context() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    void ui_context::reset(const context_desc &desc) {
        CONJURE_ASSERT(is_owner_thread(), "ui_context::reset is owner-thread only");
        if (mPublishing) {
            (void)context_publishing(mId, "reset");
            return;
        }
        destroy_all_instances();
        apply_desc(desc);
    }

    bool ui_context::is_owner_thread() const noexcept {
        return std::this_thread::get_id() == mOwnerThread;
    }

    core::result<instance_handle> ui_context::create_instance(const instance_desc &desc) {
        if (!is_owner_thread()) {
            return context_wrong_thread(mId);
        }
        if (mPublishing) {
            return context_publishing(mId, "create_instance");
        }
        if (mInstances.size() >= MAX_INSTANCES_PER_CONTEXT) {
            return core::make_error(
              ui_error::LIMIT_REACHED,
              "UI context {} already holds {} instances",
              static_cast<u32>(mId),
              MAX_INSTANCES_PER_CONTEXT
            );
        }
        const core::slot_key key = mInstances.emplace(mId, desc);
        if (key.index > CONTEXT_SLOT_MASK) {
            // Unreachable while the cap holds (free slots are reused first); refused rather than aliasing a context.
            mInstances.erase(key);
            return core::make_error(
              ui_error::LIMIT_REACHED,
              "UI context {}: instance slot {} does not fit a handle",
              static_cast<u32>(mId),
              key.index
            );
        }
        return instance_handle{key.index | (static_cast<u32>(mId) << INSTANCE_SLOT_BITS), key.generation};
    }

    core::result<void> ui_context::destroy_instance(instance_handle instance) {
        if (!is_owner_thread()) {
            return context_wrong_thread(mId);
        }
        if (mPublishing) {
            return context_publishing(mId, "destroy_instance");
        }
        if (instance.context() != mId || !mInstances.erase(core::slot_key{instance.slot(), instance.generation})) {
            return context_not_alive(instance);
        }
        std::erase_if(mRegistrations, [instance](const registration &entry) { return entry.instance == instance; });
        return core::result<void>::success();
    }

    void ui_context::destroy_all_instances() {
        CONJURE_ASSERT(is_owner_thread(), "ui_context::destroy_all_instances is owner-thread only");
        if (mPublishing) {
            (void)context_publishing(mId, "destroy_all_instances");
            return;
        }
        mInstances.clear();
        mRegistrations.clear();
        mDirtyInstances.clear();
    }

    bool ui_context::is_alive(instance_handle instance) const noexcept {
        return find(instance) != nullptr;
    }

    ui_instance *ui_context::find(instance_handle instance) noexcept {
        if (instance.context() != mId) {
            return nullptr;
        }
        return mInstances.find(core::slot_key{instance.slot(), instance.generation});
    }

    const ui_instance *ui_context::find(instance_handle instance) const noexcept {
        if (instance.context() != mId) {
            return nullptr;
        }
        return mInstances.find(core::slot_key{instance.slot(), instance.generation});
    }

    core::result<void> ui_context::register_instance(std::string_view name, instance_handle instance) {
        if (!is_owner_thread()) {
            return context_wrong_thread(mId);
        }
        if (mPublishing) {
            return context_publishing(mId, "register_instance");
        }
        if (name.empty()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "a registration needs a name");
        }
        if (!is_alive(instance)) {
            return context_not_alive(instance);
        }
        const auto taken = std::find_if(
          mRegistrations.begin(),
          mRegistrations.end(),
          [name](const registration &entry) { return entry.name == name; }
        );
        if (taken != mRegistrations.end()) {
            return core::make_error(
              ui_error::ALREADY_REGISTERED,
              "UI context {} already registers '{}'",
              static_cast<u32>(mId),
              name
            );
        }
        mRegistrations.push_back(registration{.name = std::string(name), .instance = instance});
        return core::result<void>::success();
    }

    instance_handle ui_context::find_registered(std::string_view name) const noexcept {
        for (const registration &entry : mRegistrations) {
            if (entry.name == name) {
                return entry.instance;
            }
        }
        return {};
    }

    core::result<void> ui_context::stage(
      instance_handle instance,
      member_index member,
      const value_view &value,
      change_origin origin,
      const change_cause &cause,
      u32 writerTag
    ) {
        if (!is_owner_thread()) {
            return context_wrong_thread(mId);
        }
        if (mPublishing) {
            return context_publishing(mId, "stage");
        }
        ui_instance *target = find(instance);
        if (target == nullptr) {
            return context_not_alive(instance);
        }
        CONJURE_TRY(target->store().stage(member, value, origin, cause, writerTag));
        if (!target->mOnDirtyList) {
            target->mOnDirtyList = true;
            mDirtyInstances.push_back(instance);
        }
        return core::result<void>::success();
    }

    core::result<value_view> ui_context::read(instance_handle instance, member_index member) const {
        if (!is_owner_thread()) {
            return context_wrong_thread(mId);
        }
        const ui_instance *target = find(instance);
        if (target == nullptr) {
            return context_not_alive(instance);
        }
        if (member >= target->store().member_count()) {
            return core::make_error(
              ui_error::UNKNOWN_MEMBER,
              "instance {:#x} has no member {}",
              instance.to_u64(),
              member
            );
        }
        return target->store().read_backend(member);
    }

    u32 ui_context::publish(u64 frameIndex, change_sink &changes) {
        CONJURE_ASSERT(is_owner_thread(), "ui_context::publish is owner-thread only");
        if (mPublishing) {
            (void)context_publishing(mId, "publish");
            return 0;
        }
        mPublishing = true;
        u32 changed = 0;
        for (const instance_handle instance : mDirtyInstances) {
            ui_instance *target = find(instance);
            if (target == nullptr) {
                continue;   // destroyed after its write: nothing to publish
            }
            target->mOnDirtyList = false;
            changed += target->store().publish(frameIndex, instance, changes);
        }
        mDirtyInstances.clear();
        mPublishing = false;
        return changed;
    }

    void ui_context::set_surface(const math::rect &surface) noexcept {
        mDesc.surface = surface;
        if (!surface.is_empty()) {
            mLayoutSurface = surface;
            mHasLayoutSurface = true;
        }
    }

    void ui_context::set_safe_area(const insets &safeArea) noexcept {
        mDesc.safeArea = {
          .left = context_inset(safeArea.left),
          .top = context_inset(safeArea.top),
          .right = context_inset(safeArea.right),
          .bottom = context_inset(safeArea.bottom),
        };
    }

    void ui_context::set_scaling(scale_policy policy, math::vec2 referenceSize) noexcept {
        if (context_positive(referenceSize.x) && context_positive(referenceSize.y)) {
            mDesc.scalePolicy = policy;
            mDesc.referenceSize = referenceSize;
        }
    }

    void ui_context::set_content_scale(f32 contentScale) noexcept {
        if (context_positive(contentScale)) {
            mDesc.contentScale = contentScale;
        }
    }

    f32 ui_context::scale() const noexcept {
        return scale_in(mLayoutSurface);
    }

    f32 ui_context::scale_in(const math::rect &frame) const noexcept {
        if (!mHasLayoutSurface || !(mDesc.referenceSize.x > 0.0f) || !(mDesc.referenceSize.y > 0.0f)) {
            return 0.0f;
        }
        const f32 horizontal = frame.width() / mDesc.referenceSize.x;
        const f32 vertical = frame.height() / mDesc.referenceSize.y;
        switch (mDesc.scalePolicy) {
            case scale_policy::MATCH_MIN:
                return std::min(horizontal, vertical);
            case scale_policy::MATCH_HEIGHT:
                return vertical;
            case scale_policy::PHYSICAL:
                return mDesc.contentScale;
        }
        return 0.0f;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void ui_context::apply_desc(const context_desc &desc) noexcept {
        mDesc = desc;
        mDesc.contentScale = context_positive(desc.contentScale) ? desc.contentScale : 1.0f;
        set_safe_area(desc.safeArea);
        mLayoutSurface = {};
        mHasLayoutSurface = false;
        set_surface(desc.surface);
    }
}
