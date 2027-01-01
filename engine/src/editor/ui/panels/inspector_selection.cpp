#include "editor/ui/panels/inspector_selection.h"

#include "editor/core/component_access.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/panels/script_rows.h"
#include "editor/ui/sprite_rows.h"

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/panels/inspector_panel.h"

#include "conjure/core/log.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/world.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/script_build.h"
    #include "editor/core/document_scripts.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_fields.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {

        // How many objects a running game's Inspector compares in one frame at its usual rhythm, about 2 ms with a
        // script of ten fields.
        constexpr usize COMPARED_AT_ONCE = 250;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        static_assert(SCRIPT_SECTION == scripting::SCRIPT_COMPONENT_NAME);

        // The script on one object, looked up there. Not valid when the object does not have it.
        [[nodiscard]] scripting::script_entry_id entry_on(
          editor_context &context,
          ecs::entity entity,
          const script_key &script
        ) {
            usize earlier = 0;
            for (const auto id : access::scripts_of(context, entity)) {
                const auto *entry = context.scripting()->entry(id);
                if (entry == nullptr || entry->classHash != script.hash) {
                    continue;
                }
                if (earlier == script.turn) {
                    return id;
                }
                ++earlier;
            }
            return {};
        }

        // What a script's section of one object alone lets a person edit. A field without a known value has a row
        // there too, but takes no edit, so it is none here.
        [[nodiscard]] core::json::document editable_rows(
          editor_context &context,
          const script_key &script,
          const scripting::script_class_info *type,
          const core::json::value &own
        ) {
            script_rows rows = script_rows_of(type, own, follows_code(context, script.hash));
            for (const std::string &name : rows.readOnly) {
                (void) rows.shown.erase(name);
            }
            return std::move(rows.shown);
        }

        [[nodiscard]] std::string hidden_script_title(
          editor_context &context,
          const script_key &script,
          std::string_view stored
        ) {
            constexpr std::array<std::string_view, scripting::MAX_SCRIPTS_PER_ENTITY> TURNS = {
              "", " (second)", " (third)", " (fourth)", " (fifth)", " (sixth)", " (seventh)", " (eighth)",
            };
            if (const auto *type = script_class_of(context, script.hash)) {
                stored = type->fullName;
            }
            auto *scripts = context.scripts();
            const auto *status = scripts != nullptr ? &scripts->section(script.hash, stored) : nullptr;
            const std::string_view turn = TURNS[std::min(script.turn, TURNS.size() - 1)];
            return std::format("{}{}", script_names_of(status, stored).title, turn);
        }
#endif
    }

    bool entity_level_component(const scene::scene &scene, ecs::component_id id) noexcept {
        const scene::scene_component_ids &ids = scene.ids();
        return id == ids.name || id == ids.guid || id == ids.parent || id == ids.disabled || id == ids.layer ||
          id == ids.prefabInstance || id == ids.prefabLink;
    }

    core::json::value inspector_values::stored(usize object, std::string_view pointer) const {
        return samples[object].at_pointer(pointer.substr(base));
    }

    inspector_difference &inspector_values::difference(std::string_view pointer) {
        const auto it = fields.find(pointer);
        if (it != fields.end()) {
            return it->second;
        }
        inspector_difference &result = fields[std::string(pointer)];
        const auto first = stored(0, pointer);
        for (usize object = 0; object < samples.size(); ++object) {
            const auto part = stored(object, pointer);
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
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const u64 classes = script_class_revision(context);
        const auto *runtime = context.scripting();
        const u64 scriptValues = runtime != nullptr ? runtime->asset_revision() : 0;
#else
        const u64 classes = 0;
        const u64 scriptValues = 0;
#endif
        const bool sameClasses = mClasses == classes;
        if (context.play().is_editing() && sameScene && !mStale && mRevision == context.revision() && sameClasses &&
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
        // Bound the cost of comparing values changed by scripts: many objects are compared less often. All of them are
        // read in one frame, or a value that counts up alike on each of them would seem to differ. A step of a paused
        // game may be its last frame, which nothing would compare later.
        const bool paused = context.play().state() == play_state::PAUSED;
        const u64 turns = 1 + mResolved.size() / COMPARED_AT_ONCE;
        const u64 allowed = paused ? 1 : inspector_panel::OVERRIDE_RECOUNT_FRAMES * turns;
        const bool recent = frame >= mSimulation && frame - mSimulation < allowed;
        bool sameScripts = false;
        if (!sameScene || primary != mPrimary || mResolved != mTargets) {
            ++scope;
            mTargets.swap(mResolved);
            mPrimary = primary;
            mSections.clear();
            mScripts.clear();
        } else {
            // Commands update immediately.
            if (mShared == shared && mRevision == context.revision() && sameClasses && recent) {
                return !mTargets.empty();
            }
            // Most of them write no script, and a drag of the gizmo sends one in every frame. What a callback of the
            // game writes has no number of its own, so in a paused game, without later frames, each of them counts.
            // Nor have the links of other scripts to an object that Undo brings back, which is a new structure.
            sameScripts = recent && !paused && sameClasses && mScriptValues == scriptValues &&
              mScriptStructure == mStructure;
            for (auto &[id, state] : mSections) {
                state.wasCommon = state.count == mTargets.size();
                state.count = 0;
                state.enabled = 0;
                state.values.fields.clear();
                state.values.samples.clear();
            }
            for (auto &group : mScripts) {
                group.wasCommon = group.count == mTargets.size();
                group.count = 0;
                group.enabled = 0;
                group.running = 0;
                if (!sameClasses && !keeps_draft(context, group)) {
                    // A held slider would go on in the new type, from the old one's value.
                    group.values.draft = {};
                    ++scope;
                }
                if (!sameScripts) {
                    group.values.fields.clear();
                    group.values.samples.clear();
                }
            }
        }
        if (!sameScripts) {
            mScriptValues = scriptValues;
            mScriptStructure = mStructure;
            mSimulation = frame;
        }
        mMoment = context.moment();
        mRevision = context.revision();
        mShared = shared;
        mClasses = classes;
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
            if (name == sprite_rows::ANIMATION && common(context.components().find(
                  core::string_id(sprite_rows::PICTURE)))) {
                continue;     // The Sprite section offers the same rows to pictures without a pose.
            }
            if (name != SCRIPT_SECTION && !entity_level_component(scene, ecs::component_id{index})) {
                if (++omitted > 1) {
                    mNames += "\n";
                }
                mNames += display::component_title(name);
            }
        }
        // An object holds all its scripts in one component. Each of them counts as one here.
        count_scripts(context, scope);
        for (const auto &group : mScripts) {
            if (group.count != mTargets.size()) {
                ++omitted;
            }
        }
        if (omitted > 0) {
            mOmitted = std::format("{} component{} not on all objects", omitted, omitted == 1 ? "" : "s");
        }
        return true;
    }

    std::string inspector_selection::omitted_names([[maybe_unused]] editor_context &context) const {
        std::string all(names());
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        for (const auto &group : mScripts) {
            if (group.count != mTargets.size()) {
                all += all.empty() ? "" : "\n";
                all += hidden_script_title(context, group.key, group.name);
            }
        }
#endif
        return all;
    }

    bool inspector_selection::common(ecs::component_id id) const {
        const auto found = mSections.find(id.value);
        return found != mSections.end() && found->second.count == mTargets.size();
    }

    bool inspector_selection::any_sprite(editor_context &context) const {
        const auto found = mSections.find(context.components().find(core::string_id(sprite_rows::PICTURE)).value);
        return found != mSections.end() && found->second.count != 0;
    }

    bool inspector_selection::any_in_prefab(const scene::scene &scene) const {
        const auto held = [this](ecs::component_id id) {
            const auto found = mSections.find(id.value);
            return found != mSections.end() && found->second.count != 0;
        };
        return held(scene.ids().prefabInstance) || held(scene.ids().prefabLink);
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

    std::vector<script_key> inspector_selection::scripts() const {
        std::vector<script_key> shared = {};
        for (const auto &group : mScripts) {
            if (group.count == mTargets.size()) {
                shared.push_back(group.key);
            }
        }
        return shared;
    }

    bool inspector_selection::partly_enabled(const script_key &script) const {
        const auto group = std::ranges::find(mScripts, script, &script_group::key);
        return group != mScripts.end() && group->enabled != 0 && group->enabled != mTargets.size();
    }

    bool inspector_selection::runs_on_all(const script_key &script) const {
        const auto group = std::ranges::find(mScripts, script, &script_group::key);
        return group != mScripts.end() && group->running == mTargets.size();
    }

    inspector_selection::script_group *inspector_selection::group_of(const script_key &script) {
        const auto group = std::ranges::find(mScripts, script, &script_group::key);
        return group != mScripts.end() ? &*group : nullptr;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    void inspector_selection::count_scripts(editor_context &context, u64 &scope) {
        const auto *runtime = context.scripting();
        if (runtime == nullptr) {
            mScripts.clear();
            return;
        }
        std::vector<u64> earlier = {};
        for (const auto &item : mTargets) {
            earlier.clear();
            for (const auto id : access::scripts_of(context, item.entity)) {
                const auto *entry = runtime->entry(id);
                if (entry == nullptr) {
                    continue;
                }
                const script_key key = {entry->classHash, static_cast<usize>(
                  std::ranges::count(earlier, entry->classHash)
                )};
                earlier.push_back(entry->classHash);
                auto *group = group_of(key);
                if (group == nullptr) {
                    group = &mScripts.emplace_back();
                    group->key = key;
                }
                // Keep the old targets until the recount reaches each of them. A new occurrence
                // at the same place also retires the kit text, drag and list grip through scope.
                if (group->count == group->identities.size()) {
                    group->identities.push_back(entry->identity);
                } else if (group->identities[group->count] != entry->identity) {
                    if (group->wasCommon) {
                        group->values = {};
                        group->wasCommon = false;
                        ++scope;
                    }
                    group->identities[group->count] = entry->identity;
                }
                ++group->count;
                if (!entry->has_flag(scripting::script_entry_flags::SWITCHED_OFF)) {
                    ++group->enabled;
                }
                if (entry->is_live()) {
                    ++group->running;
                }
                if (group->name.empty()) {
                    group->name = entry->className;
                }
                if (item.guid == mPrimary) {
                    group->place = id.entryIndex;
                }
            }
        }
        for (auto &group : mScripts) {
            group.identities.resize(group.count);
            if (group.wasCommon && group.count != mTargets.size()) {
                group.values = {};
                ++scope;
            }
        }
        std::erase_if(mScripts, [](const script_group &group) { return group.count == 0; });
        std::ranges::stable_sort(mScripts, {}, &script_group::place);
    }

    bool inspector_selection::keeps_draft(editor_context &context, const script_group &group) {
        const std::string_view path = group.values.draft.path;
        constexpr std::string_view FIELDS = ".fields.";
        const usize fields = path.find(FIELDS);
        if (fields == std::string_view::npos) {
            return true;
        }
        const std::string_view rest = path.substr(fields + FIELDS.size());
        const std::string_view name = rest.substr(0, rest.find_first_of(".["));
        const auto before = group.kinds.find(name);
        const auto *type = script_class_of(context, group.key.hash);
        return field_shape(type != nullptr ? type->find_field(name) : nullptr) ==
          (before != group.kinds.end() ? before->second : 0);
    }

    bool inspector_selection::scripts_present(editor_context &context) const {
        const auto *runtime = context.scripting();
        return runtime != nullptr && !mStale && present(context, runtime->script_component_id());
    }

    std::optional<usize> inspector_selection::script_index(
      editor_context &context,
      const core::uuid &object,
      const script_key &script
    ) const {
        const auto *runtime = context.scripting();
        if (runtime == nullptr) {
            return std::nullopt;
        }
        const auto id = entry_on(context, context.scene().find_guid(object), script);
        return id.is_valid() ? std::optional<usize>(id.entryIndex) : std::nullopt;
    }

    inspector_values *inspector_selection::read_script(
      editor_context &context,
      const script_key &script,
      usize base
    ) {
        auto *group = group_of(script);
        if (group == nullptr) {
            return nullptr;
        }
        auto &values = group->values;
        values.base = base;
        // Left over from a frame that ended before its edits were applied, as a click on Remove does.
        values.writes.clear();
        // A script goes missing with its file, while the class is still loaded.
        const bool followsCode = follows_code(context, script.hash);
        if (group->followsCode != followsCode) {
            group->followsCode = followsCode;
            values.samples.clear();
            values.fields.clear();
        }
        if (!values.samples.empty()) {
            return &values;
        }
        if (!scripts_present(context)) {
            return nullptr;
        }
        auto *runtime = context.scripting();
        const auto *type = script_class_of(context, script.hash);
        group->kinds.clear();
        if (type != nullptr) {
            for (const auto &field : type->fields) {
                group->kinds.emplace(field.name, field_shape(&field));
            }
        }
        values.samples.reserve(mTargets.size());
        values.objects.clear();
        for (const auto &item : mTargets) {
            const auto own = runtime->collect_entry_fields(entry_on(context, item.entity, script));
            if (!own.has_value()) {
                values.samples.clear();
                return nullptr;
            }
            if (item.guid == mPrimary) {
                values.primary = values.samples.size();
            }
            values.samples.push_back(editable_rows(context, script, type, own.value().root()));
            values.objects.push_back(item.guid);
        }
        return &values;
    }

    bool inspector_selection::apply_script(editor_context &context, const script_edit &edit) {
        auto *group = group_of(edit.script);
        if (group == nullptr || group->values.writes.empty()) {
            return false;
        }
        const auto writes = std::exchange(group->values.writes, {});
        const usize base = group->values.base;
        if (!scripts_present(context)) {
            return false;
        }
        const auto refused = [] {
            CONJURE_LOG_WARN(LOG_EDITOR, "Cannot edit this value on every selected object.");
            return false;
        };
        auto *runtime = context.scripting();
        const auto *type = script_class_of(context, edit.script.hash);
        const bool release = !edit.resetField.empty() && context.play().is_editing();
        const auto defaults = release ? script_defaults(type) : core::json::document();
        auto sets = core::json::document::array();
        for (usize index = 0; index < mTargets.size(); ++index) {
            // A script can disappear between comparisons, even with no edit command or simulation frame.
            const auto &item = mTargets[index];
            const auto id = entry_on(context, item.entity, edit.script);
            const auto *current = runtime->entry(id);
            if (current == nullptr || index >= group->identities.size() ||
              current->identity != group->identities[index]) {
                group->values.draft = {};
                return refused();
            }
            const auto own = runtime->collect_entry_fields(id);
            if (!own.has_value()) {
                return refused();
            }
            const auto shown = editable_rows(context, edit.script, type, own.value().root());
            auto edited = shown;
            for (const auto &write : writes) {
                const auto pointer = std::string_view(write.pointer).substr(base);
                const auto before = edited.at_pointer(pointer);
                // What stands inside a field is an item of its list, meant by its index in the list on screen. The game
                // can have changed this object's since the lists were compared.
                const auto field = pointer.substr(0, pointer.find('/', 1));
                const bool ofShownList = write.madeOfShown || field != pointer;
                if (!before.is_valid() ||
                  (ofShownList && !same_json_value(shown.at_pointer(field), edit.shown.at_pointer(field)))) {
                    return refused();
                }
                auto value = write.patch ? core::json::document::from_value(before) : write.value;
                inspector_memory none = {};     // of angles and hues, which no row of a script shows
                if (write.patch && !write.patch(value, none)) {
                    return refused();
                }
                if (!same_json_value(before, value.root()) && !edited.set_pointer(pointer, value)) {
                    return refused();
                }
            }
            for (const core::json::member field : edited.root().members()) {
                const auto *declared = type != nullptr ? type->find_field(field.key) : nullptr;
                // The command would store a value the script cannot read, and the object's own would be lost to it.
                if (declared != nullptr && field.item != shown.root()[field.key] &&
                  !scripting::is_value_compatible(declared->kind, declared->elementKind, field.item)) {
                    return refused();
                }
            }
            auto kept = own_fields_after(type, own.value().root(), shown, edited, nullptr);
            // Reset also releases an explicit default. An equal paste, another row committed in
            // this frame or a running instance must keep its own value.
            if (release && same_json_value(edited.root()[edit.resetField], defaults.root()[edit.resetField])) {
                (void) kept.erase(edit.resetField);
            }
            if (kept != own.value()) {
                sets.push_back(core::json::object({
                  {"entity", item.guid.to_string()},
                  {"path", std::format("{}.scripts[{}].fields", SCRIPT_SECTION, id.entryIndex)},
                  {"value", kept},
                }));
            }
        }
        if (sets.root().size() == 0) {
            return false;
        }
        const std::array steps = {command_request{"component.set_many", core::json::object({{"sets", sets}})}};
        if (!entity_menu::edit_selection(context, "Edit selected objects", steps)) {
            return false;
        }
        // Tab and a press on a grip commit the old item as the next control takes focus.
        // Remember exactly what came back (including any rounding) without retiring that control.
        // A refusal leaves the old picture intact. A later change by the game still ends the edit.
        for (const auto &write : writes) {
            const auto end = write.pointer.find('/', base + 1);
            if (end == std::string::npos) {
                continue;
            }
            const auto list = std::string_view(write.pointer).substr(0, end);
            auto &pictures = group->values.lists;
            const auto picture = pictures.find(list);
            if (picture != pictures.end()) {
                const auto id = entry_on(context, context.scene().find_guid(mPrimary), edit.script);
                const auto own = runtime->collect_entry_fields(id);
                if (own.has_value()) {
                    const auto fields = editable_rows(context, edit.script, type, own.value().root());
                    picture->second.items = core::json::document::from_value(fields.at_pointer(list.substr(base)));
                }
            }
        }
        return true;
    }

    void inspector_selection::set_script_enabled(editor_context &context, bool enabled, const script_key &script) {
        if (!scripts_present(context)) {
            return;
        }
        const auto *runtime = context.scripting();
        const auto *group = group_of(script);
        if (group == nullptr || group->identities.size() != mTargets.size()) {
            return;
        }
        std::vector<command_request> steps = {};
        for (usize index = 0; index < mTargets.size(); ++index) {
            const auto &item = mTargets[index];
            const auto id = entry_on(context, item.entity, script);
            const auto *entry = runtime->entry(id);
            if (entry == nullptr || entry->identity != group->identities[index]) {
                return;
            }
            if (entry->has_flag(scripting::script_entry_flags::SWITCHED_OFF) != enabled) {
                continue;
            }
            steps.push_back({"component.set_enabled", core::json::object({
              {"entity", item.guid.to_string()}, {"type", SCRIPT_SECTION},
              {"script", static_cast<u32>(id.entryIndex)}, {"enabled", enabled},
            })});
        }
        entity_menu::edit_selection(context, enabled ? "Enable selection" : "Disable selection", steps);
    }

    void remove_play_scripts(
      editor_context &context,
      const script_key &script,
      std::span<const core::uuid> objects,
      std::span<const u64> expected
    ) {
        auto *runtime = context.scripting();
        if (runtime == nullptr) {
            return;
        }
        script_removal remove = {};
        std::vector<command_request> steps = {};
        for (const auto &guid : objects) {
            const auto object = context.scene().find_guid(guid);
            const auto *entry = runtime->entry(entry_on(context, object, script));
            const usize index = remove.targets.size();
            const bool current = entry != nullptr &&
              (expected.empty() || (index < expected.size() && entry->identity == expected[index]));
            // Zero cannot name an attachment. The ordinary refusal and rollback handle a lost one.
            remove.targets.push_back({object, current ? entry->identity : 0});
            steps.push_back({"component.remove", core::json::object({
              {"entity", guid.to_string()}, {"type", SCRIPT_SECTION},
            })});
        }
        if (entity_menu::edit_selection(context, "Remove script", steps, &remove)) {
            return;
        }
        // Restore the original places on the sets just put back by the grouped inverses.
        for (const auto &before : remove.removed) {
            if (auto *set = runtime->store().find(before.handle)) {
                set->restoringEntry.reset();     // even if the inverse failed
            }
            const auto entries = runtime->scripts_of(before.object);
            if (entries.size() == before.origins.size()) {
                for (usize index = 0; index < entries.size(); ++index) {
                    if (auto *entry = runtime->store().find_entry(entries[index])) {
                        entry->playIndex = before.origins[index];
                        entry->identity = before.identities[index];
                    }
                }
            }
        }
    }

    void inspector_selection::remove_script(editor_context &context, const script_key &script) {
        if (!scripts_present(context)) {
            return;
        }
        if (!context.play().is_editing()) {
            std::vector<core::uuid> objects = {};
            for (const auto &item : mTargets) {
                objects.push_back(item.guid);
            }
            if (const auto *group = group_of(script); group != nullptr && group->count == objects.size()) {
                remove_play_scripts(context, script, objects, group->identities);
            }
            return;
        }
        const auto *runtime = context.scripting();
        const auto *group = group_of(script);
        if (group == nullptr || group->identities.size() != mTargets.size()) {
            return;
        }
        auto sets = core::json::document::array();
        std::vector<command_request> steps = {};
        for (usize member = 0; member < mTargets.size(); ++member) {
            const auto &item = mTargets[member];
            const auto id = entry_on(context, item.entity, script);
            const auto *current = runtime->entry(id);
            const auto value = access::read_component(context.scene(), item.entity, runtime->script_component_id());
            if (current == nullptr || current->identity != group->identities[member] || !value.has_value()) {
                return;
            }
            auto others = core::json::document::array();
            usize index = 0;
            for (const auto entry : value.value().root()["scripts"]) {
                if (index != id.entryIndex) {
                    others.push_back(entry);
                }
                ++index;
            }
            if (others.root().size() == 0) {
                steps.push_back({"component.remove", core::json::object({
                  {"entity", item.guid.to_string()}, {"type", SCRIPT_SECTION},
                })});
            } else {
                sets.push_back(core::json::object({
                  {"entity", item.guid.to_string()}, {"path", std::format("{}.scripts", SCRIPT_SECTION)},
                  {"value", others},
                }));
            }
        }
        if (sets.root().size() != 0) {
            steps.push_back({"component.set_many", core::json::object({{"sets", sets}})});
        }
        entity_menu::edit_selection(context, "Remove script", steps);
    }
#else
    void inspector_selection::count_scripts(editor_context &, u64 &) {}

    bool inspector_selection::keeps_draft(editor_context &, const script_group &) {
        return true;
    }

    bool inspector_selection::scripts_present(editor_context &) const {
        return false;
    }

    std::optional<usize> inspector_selection::script_index(
      editor_context &,
      const core::uuid &,
      const script_key &
    ) const {
        return std::nullopt;
    }

    inspector_values *inspector_selection::read_script(editor_context &, const script_key &, usize) {
        return nullptr;
    }

    bool inspector_selection::apply_script(editor_context &, const script_edit &) {
        return false;
    }

    void inspector_selection::set_script_enabled(editor_context &, bool, const script_key &) {}

    void inspector_selection::remove_script(editor_context &, const script_key &) {}
#endif
}
