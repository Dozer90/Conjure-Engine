#include "editor/ui/panels/inspector_selection.h"

#include "editor/core/component_access.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/entity_menu.h"

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/panels/inspector_panel.h"

#include "conjure/core/log.h"
#include "conjure/ecs/world.h"

#include <array>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    bool entity_level_component(const scene::scene &scene, ecs::component_id id) noexcept {
        const scene::scene_component_ids &ids = scene.ids();
        return id == ids.name || id == ids.guid || id == ids.parent || id == ids.disabled || id == ids.layer ||
          id == ids.prefabInstance || id == ids.prefabLink;
    }

    inspector_difference &inspector_values::difference(std::string_view pointer) {
        const auto it = fields.find(pointer);
        if (it != fields.end()) {
            return it->second;
        }
        inspector_difference &result = fields[std::string(pointer)];
        const auto first = samples.front().at_pointer(pointer);
        for (const auto &sample : samples) {
            const auto part = sample.at_pointer(pointer);
            if (!part.is_valid()) {
                result.missing = true;
            }
            if (!same_json_value(first, part)) {
                result.mixed = true;
            }
        }
        return result;
    }

    inspector_memory inspector_values::memory(std::string_view pointer, usize object) const {
        const auto it = memories.find(pointer);
        return it != memories.end() && object < it->second.size() ? it->second[object] : inspector_memory{};
    }

    void inspector_values::replace(
      std::string_view path,
      std::string_view pointer,
      const core::json::document &value
    ) {
        writes.push_back({std::string(path), std::string(pointer), value});
        // A grey takes a hue without a new value, which alone would have the axes and the memories worked out again.
        difference(pointer).form.reset();
    }

    bool inspector_selection::prepare(editor_context &context, u64 &scope) {
        const bool attached = mOwner == &context && mSubscription.is_active();
        if (!attached) {
            mOwner = &context;
            mSubscription = context.selection().on_changed().subscribe([this] { mStale = true; });
            mStale = true;
        }
        const scene::scene &scene = context.scene();
        const u64 frame = context.play().simulation_frame();
        const bool sameScene = attached && mMoment == context.moment();
        if (context.play().is_editing() && sameScene && !mStale && mRevision == context.revision() &&
          mStructure == scene.structure_version()) {
            return !mTargets.empty();
        }
        // Resolve every Play frame. Spawning an unrelated object must not interrupt a gesture.
        mResolved.clear();
        mResolved.reserve(context.selection().size());
        const auto selected = context.selection().primary();
        core::uuid primary = {};
        ecs::component_mask shared = {};
        for (const auto &guid : context.selection().guids()) {
            const auto entity = scene.find_guid(guid);
            if (!entity.is_null() && scene.contains(entity)) {
                // Do not wait for the next value comparison to notice a lost shared component.
                const auto mask = scene.world().mask_of(entity);
                shared = mResolved.empty() ? mask : (shared & mask);
                mResolved.push_back({guid, entity});
                if (primary.is_null() || guid == selected) {
                    primary = guid;
                }
            }
        }
        mStale = false;
        mStructure = scene.structure_version();
        if (!sameScene || primary != mPrimary || mResolved != mTargets) {
            ++scope;
            mTargets.swap(mResolved);
            mPrimary = primary;
            mSections.clear();
        } else {
            // Commands update immediately. Bound the cost of comparing values changed by scripts.
            if (mShared == shared && mRevision == context.revision() && frame >= mSimulation &&
              frame - mSimulation < inspector_panel::OVERRIDE_RECOUNT_FRAMES) {
                return !mTargets.empty();
            }
            for (auto &[id, state] : mSections) {
                state.wasCommon = state.count == mTargets.size();
                state.count = 0;
                state.enabled = 0;
                state.values.fields.clear();
                state.values.samples.clear();
            }
        }
        mMoment = context.moment();
        mRevision = context.revision();
        mShared = shared;
        mSimulation = frame;
        mEnabled = 0;
        mMixedLayer = false;
        mPrefab = false;
        mOmitted.clear();
        mNames.clear();
        if (mTargets.empty()) {
            return false;
        }
        const u8 layer = scene.layer_of(mTargets.front().entity);
        for (const auto &item : mTargets) {
            const auto entity = item.entity;
            mMixedLayer = mMixedLayer || scene.layer_of(entity) != layer;
            mPrefab = mPrefab || scene.world().has_raw(entity, scene.ids().prefabInstance);
            if (scene.is_enabled(entity)) {
                ++mEnabled;
            }
            for (const auto id : {scene.ids().parent, scene.ids().prefabInstance, scene.ids().prefabLink}) {
                if (scene.world().has_raw(entity, id)) {
                    ++mSections[id.value].count;
                }
            }
            for (const auto id : access::components_of(scene.world(), entity)) {
                if (entity_level_component(scene, id)) {
                    continue;
                }
                auto &state = mSections[id.value];
                ++state.count;
                if (context.components().info(id).is_switchable() && scene.world().is_component_enabled(entity, id)) {
                    ++state.enabled;
                }
            }
        }
        usize omitted = 0;
        for (auto &[index, state] : mSections) {
            if (state.wasCommon && state.count != mTargets.size()) {
                // With this section absent its widgets retire. Keep other sections' active edits.
                state.values.draft = {};
            }
            if (state.count == 0 || state.count == mTargets.size()) {
                continue;
            }
            const auto name = access::component_name(context.components(), ecs::component_id{index});
            if (name != SCRIPT_SECTION && !entity_level_component(scene, ecs::component_id{index})) {
                if (++omitted > 1) {
                    mNames += "\n";
                }
                mNames += display::component_title(name);
            }
        }
        if (omitted > 0) {
            mOmitted = std::format("{} component{} not on all objects", omitted, omitted == 1 ? "" : "s");
        }
        return true;
    }

    bool inspector_selection::common(ecs::component_id id) const {
        const auto found = mSections.find(id.value);
        return found != mSections.end() && found->second.count == mTargets.size();
    }

    bool inspector_selection::partly_enabled(ecs::component_id id) const {
        const auto sectionIt = mSections.find(id.value);
        const usize enabled = sectionIt == mSections.end() ? mEnabled : sectionIt->second.enabled;
        return enabled != 0 && enabled != mTargets.size();
    }

    bool inspector_selection::ready(editor_context &context, ecs::component_id id) const {
        return !mStale && mRevision == context.revision() && mStructure == context.scene().structure_version() &&
          present(context, id);
    }

    bool inspector_selection::present(editor_context &context, ecs::component_id id) const {
        if (mMoment != context.moment()) {
            return false;
        }
        const scene::scene &scene = context.scene();
        for (const auto &item : mTargets) {
            if (scene.find_guid(item.guid) != item.entity || !scene.contains(item.entity) ||
              (id.is_valid() && !scene.world().has_raw(item.entity, id))) {
                return false;
            }
        }
        return true;
    }

    inspector_values *inspector_selection::read(editor_context &context, ecs::component_id id) {
        auto &values = mSections[id.value].values;
        if (values.samples.empty()) {
            if (!present(context, id)) {
                return nullptr;
            }
            values.samples.reserve(mTargets.size());
            values.objects.clear();
            for (const auto &item : mTargets) {
                auto sample = access::read_component(context.scene(), item.entity, id);
                if (!sample.has_value()) {
                    values.samples.clear();
                    return nullptr;
                }
                if (item.guid == mPrimary) {
                    values.primary = values.samples.size();
                }
                values.samples.push_back(std::move(sample).value());
                values.objects.push_back(item.guid);
            }
        }
        return &values;
    }

    void inspector_selection::apply(editor_context &context, ecs::component_id id) {
        auto &values = mSections[id.value].values;
        if (values.writes.empty()) {
            return;
        }
        const auto writes = std::exchange(values.writes, {});
        if (!ready(context, id)) {
            return;
        }
        auto sets = core::json::document::array();
        auto memories = values.memories;        // kept once every object has taken the edit
        for (usize i = 0; i < mTargets.size(); ++i) {
            const auto live = access::read_component(context.scene(), mTargets[i].entity, id);
            if (!live.has_value()) {
                return;
            }
            for (const auto &write : writes) {
                // The cache only describes the picture. Patch this object's current value at commit.
                const auto before = live.value().at_pointer(write.pointer);
                if (!before.is_valid()) {
                    return;
                }
                auto value = write.patch ? core::json::document::from_value(before) : write.value;
                const auto kept = memories.find(write.pointer);
                inspector_memory none = {};
                inspector_memory &memory = kept != memories.end() ? kept->second[i] : none;
                if (write.patch && !write.patch(value, memory)) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "Cannot edit this value on every selected object.");
                    return;
                }
                if (!same_json_value(before, value.root())) {
                    sets.push_back(core::json::object({
                      {"entity", mTargets[i].guid.to_string()}, {"path", write.path}, {"value", value},
                    }));
                }
            }
        }
        values.memories = std::move(memories);
        if (sets.root().size() != 0) {
            const std::array steps = {command_request{"component.set_many", core::json::object({{"sets", sets}})}};
            entity_menu::edit_selection(context, "Edit selected objects", steps);
        }
    }

    void inspector_selection::set_layer(editor_context &context, u8 layer) {
        if (!ready(context)) {
            return;
        }
        const auto &scene = context.scene();
        std::vector<command_request> steps = {};
        auto sets = core::json::document::array();
        for (const auto &item : mTargets) {
            if (scene.layer_of(item.entity) == layer) {
                continue;
            }
            if (scene.world().has_raw(item.entity, scene.ids().layer)) {
                sets.push_back(core::json::object({
                  {"entity", item.guid.to_string()}, {"path", "layer.index"}, {"value", static_cast<u32>(layer)},
                }));
            } else {
                steps.push_back({"component.add", core::json::object({
                  {"entity", item.guid.to_string()}, {"type", "layer"},
                  {"value", core::json::object({{"index", static_cast<u32>(layer)}})},
                })});
            }
        }
        if (sets.root().size() != 0) {
            steps.push_back({"component.set_many", core::json::object({{"sets", sets}})});
        }
        entity_menu::edit_selection(context, "Set Layer", steps);
    }

    void inspector_selection::set_enabled(editor_context &context, bool enabled, ecs::component_id id) {
        if (!ready(context, id)) {
            return;
        }
        const auto &scene = context.scene();
        std::vector<command_request> steps = {};
        const std::string type = id.is_valid() ? access::component_name(context.components(), id) : std::string();
        for (const auto &item : mTargets) {
            const bool current = id.is_valid() ? scene.world().is_component_enabled(item.entity, id) :
              scene.is_enabled(item.entity);
            if (current == enabled) {
                continue;
            }
            auto args = core::json::object({{"entity", item.guid.to_string()}, {"enabled", enabled}});
            if (id.is_valid()) {
                args.set("type", type);
            }
            steps.push_back({id.is_valid() ? "component.set_enabled" : "entity.set_enabled", std::move(args)});
        }
        entity_menu::edit_selection(context, enabled ? "Enable selection" : "Disable selection", steps);
    }

    void inspector_selection::remove(editor_context &context, ecs::component_id id) {
        if (!ready(context, id)) {
            return;
        }
        const std::string type = access::component_name(context.components(), id);
        std::vector<command_request> steps = {};
        for (const auto &item : mTargets) {
            steps.push_back({"component.remove", core::json::object({
              {"entity", item.guid.to_string()}, {"type", type},
            })});
        }
        entity_menu::edit_selection(context, "Remove component", steps);
    }
}
