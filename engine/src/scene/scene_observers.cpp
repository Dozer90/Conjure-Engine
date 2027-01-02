#include "conjure/scene/scene.h"

#include "conjure/scene/entity_label.h"
#include "conjure/scene/log_category.h"

#include "conjure/core/log.h"

#include <algorithm>
#include <utility>
#include <vector>

// The scene's ECS observers (docs/design/13_scene.md 3.6 - 3.8). They run synchronously inside structural
// calls on the owner thread and only enqueue into the deferred buffer or push into scene-side queues. While
// the scene itself mutates (mInOperation) they skip their bookkeeping; the guid observers always index, except
// the guids of an archive copy announced for a later adoption (expect_adoption, code sweep F164): every copy of
// one archive arrives with the same guids, and prefab::adopt_deferred replaces them with fresh, indexed ones.
// A raw ECS entity that gains a name, tag, layer, disabled or guid outside a scene operation (a raw world.add, or
// a command buffer's flush: the bindings' deferred names and the scope-reserved entities) is queued for adoption,
// and scene.apply_hierarchy_changes makes it the last authored root (code sweep F042); the scene's own mutators
// adopt at once (adopt_if_loose). A local_transform alone adopts nothing: entity_spawn's bare entities stay raw.

namespace conjure::scene {

namespace {

    /// <summary>
    /// Takes one expect_reported_parent_edit mark for 'target' out of 'marks'; true when there was one.
    /// </summary>
    [[nodiscard]] bool scene_observers_take_mark(std::vector<ecs::entity> &marks, ecs::entity target) noexcept {
        const auto found = std::find(marks.begin(), marks.end(), target);
        if (found == marks.end()) {
            return false;
        }
        *found = marks.back();
        marks.pop_back();
        return true;
    }
}

void scene::register_observers() {
    mObservers[0] = mWorld->observe_destroyed([this](ecs::world &, ecs::entity target, ecs::command_buffer &deferred) {
        on_entity_destroyed(target, deferred);
    });
    mObservers[1] = mWorld->observe(
      mIds.parent,
      ecs::component_event::ADDED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          on_parent_added(target);
      }
    );
    mObservers[2] = mWorld->observe(
      mIds.parent,
      ecs::component_event::REMOVED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          on_parent_removed(target);
      }
    );
    mObservers[3] = mWorld->observe(
      mIds.guid,
      ecs::component_event::ADDED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          on_guid_added(target);
      }
    );
    mObservers[4] = mWorld->observe(
      mIds.guid,
      ecs::component_event::REMOVED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          on_guid_removed(target);
      }
    );
    mObservers[5] = mWorld->observe(
      mIds.localTransform,
      ecs::component_event::ADDED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &deferred) {
          on_local_transform_added(target, deferred);
      }
    );
    const std::array<ecs::component_id, 4> attributes = {mIds.name, mIds.tag, mIds.layer, mIds.disabled};
    for (usize index = 0; index < attributes.size(); ++index) {
        mObservers[6 + index] = mWorld->observe(
          attributes[index],
          ecs::component_event::ADDED,
          [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
              on_attribute_added(target);
          }
        );
    }
}

void scene::on_entity_destroyed(ecs::entity target, ecs::command_buffer &deferred) {
    // The cascade: every child dies through the deferred buffer, which the world drains until empty.
    for (const ecs::entity child : mTree.children_of(target)) {
        deferred.destroy_entity(child);
    }
    // Every destroy, the scene's own included: an announced copy whose root dies is never adopted.
    if (!mAdoptionMembers.empty()) {
        forget_adoption_member(target);
    }
    if (mInOperation) {
        return;
    }
    // A raw world.destroy_entity: the parent REMOVED observer has just queued a repair for an entity
    // that will not exist; take it back so the raw-edit WARN stays honest, and forget a destroyed root.
    // An adoption entry and a reported edit counted no raw edit.
    if (!mRepairQueue.empty() && mRepairQueue.back().entity == target) {
        const bool counted = !mRepairQueue.back().adoption && !mRepairQueue.back().reported;
        mRepairQueue.pop_back();
        if (counted && mRawEdits > 0) {
            --mRawEdits;
        }
    }
    erase_root(target);
}

void scene::on_parent_added(ecs::entity target) {
    if (mInOperation) {
        return;
    }
    if (mExpectedRepairs > 0) {
        --mExpectedRepairs;
        return;
    }
    const bool reported = scene_observers_take_mark(mReportedEdits, target);
    if (!reported) {
        ++mRawEdits;
    }
    // A root that gains an unusable parent stays a root of the scene it belonged to.
    queue_repair(target, root_owner(target).value_or(scene_id{}));
    mRepairQueue.back().reported = reported;
}

void scene::on_parent_removed(ecs::entity target) {
    if (mInOperation) {
        return;
    }
    // The link is still readable here (REMOVED fires before the column goes): unlink now and remember
    // the owner of the tree the entity leaves, so a raw detach keeps it in its loaded scene.
    const parent *link = mWorld->get<const parent>(target);
    scene_id owner = {};
    if (link != nullptr && mWorld->is_alive(link->value)) {
        owner = owner_of_tree(link->value);
        unlink_child(target, link->value);
    }
    if (mExpectedRepairs > 0) {
        --mExpectedRepairs;
        return;
    }
    const bool reported = scene_observers_take_mark(mReportedEdits, target);
    if (!reported) {
        ++mRawEdits;
    }
    queue_repair(target, owner);
    mRepairQueue.back().reported = reported;
}

void scene::on_guid_added(ecs::entity target) {
    if (!mAdoptionMembers.empty() && mAdoptionMembers.contains(target.to_u64())) {
        return;
    }
    on_attribute_added(target);
    const guid *identity = mWorld->get<const guid>(target);
    if (identity == nullptr || identity->value.is_null()) {
        return;
    }
    if (mGuids.insert(identity->value, target)) {
        return;
    }
    const ecs::entity existing = mGuids.find(identity->value);
    if (!(existing == target) && !mInOperation) {
        CONJURE_LOG_WARN(LOG_SCENE, "guid {} already maps to entity {}; entity {} is not indexed", identity->value,
          label_of(*mWorld, existing), label_of(*mWorld, target));
    }
}

void scene::on_attribute_added(ecs::entity target) {
    if (mInOperation || !is_loose(target)) {
        return;
    }
    // One entry per entity and flush: a flush adding a name and a guid fires twice in a row.
    if (!mRepairQueue.empty() && mRepairQueue.back().entity == target) {
        return;
    }
    // No ++mRawEdits: a raw entity given a scene component is a supported route, not a raw parent edit, so
    // apply_hierarchy_changes lists it without the WARN.
    repair_entry entry = {};
    entry.entity = target;
    entry.owner = SCENE_ID_AUTHORED;
    entry.adoption = true;
    mRepairQueue.push_back(entry);
}

void scene::on_guid_removed(ecs::entity target) {
    const guid *identity = mWorld->get<const guid>(target);
    if (identity == nullptr) {
        return;
    }
    mGuids.erase(identity->value, target);
}

void scene::on_local_transform_added(ecs::entity target, ecs::command_buffer &deferred) {
    if (mInOperation) {
        return;
    }
    const ecs::component_mask mask = mWorld->mask_of(target);
    if (!mask.test(mIds.worldTransform)) {
        deferred.add_raw(target, mIds.worldTransform);
    }
    if (!mask.test(mIds.renderWorldTransform)) {
        deferred.add_raw(target, mIds.renderWorldTransform);
    }
    if (!mask.test(mIds.transformState)) {
        deferred.add_raw(target, mIds.transformState);
    }
    if (!mask.test(mIds.transformDirty)) {
        deferred.add_raw(target, mIds.transformDirty);
    }
}

void scene::expect_reported_parent_edit(ecs::entity target) {
    mReportedEdits.push_back(target);
}

void scene::repair_reported_parent_write(ecs::entity target, parent previous) {
    const parent *link = std::as_const(*mWorld).get<parent>(target);
    if (link == nullptr) {
        return;
    }
    // A deferred move may have reached the parent column but not yet the child lists. Take over that
    // repair (and its original owner) before overwriting its intent can make it wait forever.
    bool queued = false;
    for (repair_entry &entry : mRepairQueue) {
        if (entry.entity != target || entry.adoption) {
            continue;
        }
        if (entry.hasIntent) {
            if (entry.intendedParent != previous.value) {
                continue;
            }
            if (mWorld->is_alive(entry.previousParent)) {
                unlink_child(target, entry.previousParent);
            }
            entry.previousParent = ecs::NULL_ENTITY;
            entry.hasIntent = false;
            entry.reported = true;
        }
        queued = true;
    }
    if (*link == previous) {
        return;
    }

    if (previous.value == link->value) {
        // Reorder a listed child now. This changes no ECS rows, even in a query, and leaves no saved
        // index that could undo a later SetParent. A new link still awaiting repair has no list entry.
        if (mWorld->is_alive(previous.value) && set_sibling_index(target, link->siblingIndex).has_value()) {
            return;
        }
    } else if (mWorld->is_alive(previous.value)) {
        // Destroying the old parent before the repair must not destroy this child.
        unlink_child(target, previous.value);
    }
    if (!queued) {
        queue_repair(target, owner_of_tree(previous.value));
        mRepairQueue.back().reported = true;
    }
}

void scene::queue_repair(ecs::entity target, scene_id owner) {
    repair_entry entry = {};
    entry.entity = target;
    entry.owner = owner;
    mRepairQueue.push_back(entry);
}

void scene::forget_adoption_member(ecs::entity target) noexcept {
    const auto member = mAdoptionMembers.find(target.to_u64());
    if (member == mAdoptionMembers.end()) {
        return;
    }
    if (member->second == target) {
        release_adoption(target);
        return;
    }
    mAdoptionMembers.erase(member);
}


/*===========================================================================*/
/*===========================================================================*/
// Deferred archive copies

void scene::expect_adoption(std::span<const ecs::entity> entities) {
    if (entities.empty() || entities[0].is_null()) {
        return;
    }
    const ecs::entity root = entities[0];
    const auto [group, inserted] = mAdoptions.try_emplace(root.to_u64());
    if (!inserted) {
        return;
    }
    group->second.assign(entities.begin(), entities.end());
    for (const ecs::entity member : entities) {
        mAdoptionMembers.insert_or_assign(member.to_u64(), root);
    }
}

std::span<const ecs::entity> scene::pending_adoption(ecs::entity root) const noexcept {
    const auto group = mAdoptions.find(root.to_u64());
    if (group == mAdoptions.end()) {
        return {};
    }
    return group->second;
}

void scene::release_adoption(ecs::entity root) noexcept {
    const auto group = mAdoptions.find(root.to_u64());
    if (group == mAdoptions.end()) {
        return;
    }
    for (const ecs::entity member : group->second) {
        const auto found = mAdoptionMembers.find(member.to_u64());
        if (found != mAdoptionMembers.end() && found->second == root) {
            mAdoptionMembers.erase(found);
        }
    }
    mAdoptions.erase(group);
}
}
