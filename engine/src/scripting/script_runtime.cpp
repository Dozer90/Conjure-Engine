#include "conjure/scripting/script_runtime.h"

#include "scripting/script_archive.h"
#include "scripting/scripting_internal.h"

#include "conjure/scripting/log_category.h"
#include "conjure/scripting/script_fields.h"
#include "conjure/scripting/scripting_error.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/ecs/chunk_view.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/query.h"
#include "conjure/ecs/serialization.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

using namespace conjure;
using namespace conjure::scripting;

namespace {
    template <class Visitor>
    void visit_stored_assets(const script_entry &script, const script_class_info &info, const Visitor &visit) {
        using kind = script_field_kind;
        for (const script_field_info &field : info.fields) {
            const bool list = field.kind == kind::LIST;
            if ((list ? field.elementKind : field.kind) != kind::ASSET) {
                continue;
            }
            const auto collect = [&](const core::json::value &item) {
                const auto id = core::uuid::parse(item.as_string());
                if (id.has_value() && !id->is_null()) {
                    visit(info, field, *id);
                }
            };
            const auto value = field_value(field, script.fields.root()[field.name]);
            if (list) {
                for (const auto item : value) {
                    collect(item);
                }
            } else {
                collect(value);
            }
        }
    }

    /// <summary>
    /// Marks what runs in its scope as the game's doing (script_runtime::runs_game_code).
    /// </summary>
    class game_code_scope {
        private:
            u32 *mDepth = nullptr;

        public:
            explicit game_code_scope(u32 &depth) noexcept :
                mDepth(&depth) {
                ++*mDepth;
            }

            ~game_code_scope() {
                --*mDepth;
            }

            game_code_scope(const game_code_scope &) = delete;
            game_code_scope &operator=(const game_code_scope &) = delete;
    };


    // A loader can outlive scripting on a failed startup. During parsing this pointer only answers
    // whether a runtime is installed. In contrast, import joins its writers before the registry can change.
    std::atomic<script_runtime *> sActiveRuntime = nullptr;

    constexpr usize SCRATCH_ARENA_BYTES = 512 * KIB;
    constexpr usize SCRATCH_BLOCK_BYTES = 64 * KIB;
    constexpr usize INITIAL_BLOB_BUFFER_BYTES = 1024;

    [[nodiscard]] constexpr script_callback callback_of(collision_kind kind) noexcept {
        switch (kind) {
            case collision_kind::COLLISION_ENTER:
                return script_callback::COLLISION_ENTER;
            case collision_kind::COLLISION_EXIT:
                return script_callback::COLLISION_EXIT;
            case collision_kind::TRIGGER_ENTER:
                return script_callback::TRIGGER_ENTER;
            case collision_kind::TRIGGER_EXIT:
                return script_callback::TRIGGER_EXIT;
            case collision_kind::COLLISION_STAY:
                return script_callback::COLLISION_STAY;
            case collision_kind::TRIGGER_STAY:
                return script_callback::TRIGGER_STAY;
            case collision_kind::COUNT:
                break;
        }
        return script_callback::COUNT;
    }

    [[nodiscard]] conjure_vec3 to_abi(const math::vec3 &value) noexcept {
        conjure_vec3 result = {};
        result.x = value.x;
        result.y = value.y;
        result.z = value.z;
        return result;
    }

    /// <summary>
    /// The marked entity fields as script_entry::entityFields holds them: sorted, each name once, no empty name.
    /// </summary>
    [[nodiscard]] std::vector<std::string> normalised_entity_fields(std::span<const std::string> names) {
        std::vector<std::string> sorted = {};
        sorted.reserve(names.size());
        for (const std::string &name : names) {
            if (!name.empty()) {
                sorted.push_back(name);
            }
        }
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        return sorted;
    }

    /// <summary>
    /// Adds 'names' to the marked entity fields of an entry, which stay sorted and unique.
    /// </summary>
    void mark_entity_fields(script_entry &entryValue, const std::vector<std::string> &names) {
        if (names.empty()) {
            return;
        }
        entryValue.entityFields.insert(entryValue.entityFields.end(), names.begin(), names.end());
        entryValue.entityFields = normalised_entity_fields(entryValue.entityFields);
    }

    [[nodiscard]] script_entry make_entry(
      u64 classHash,
      std::string_view className,
      const core::json::value &fields,
      std::span<const std::string> entityFields
    ) {
        script_entry entryValue = {};
        entryValue.classHash = classHash;
        entryValue.className = std::string(className);
        entryValue.fields =
          fields.is_object() ? core::json::document::from_value(fields) : core::json::document::object();
        entryValue.entityFields = normalised_entity_fields(entityFields);
        return entryValue;
    }

    [[nodiscard]] bool is_entity_field(const script_field_info &field) noexcept {
        return field.kind == script_field_kind::ENTITY
          || (field.kind == script_field_kind::LIST && field.elementKind == script_field_kind::ENTITY);
    }

    // Local ids and marked fields have already gone through the archive table. Only an unmarked
    // number can still be an old session id. Keep those values until the first successful class load.
    void remember_untyped_file_fields(script_entry &entryValue) {
        const auto possibleId = [](const core::json::value &value) {
            return value.is_integer() && value.as_u64() != 0;
        };
        const auto &names = entryValue.entityFields;
        for (const auto [key, value] : entryValue.fields.root().members()) {
            if (std::binary_search(names.begin(), names.end(), key)) {
                continue;
            }
            if (!possibleId(value) && !(value.is_array() && std::any_of(value.begin(), value.end(), possibleId))) {
                continue;
            }
            if (!entryValue.pendingFileFields.has_value()) {
                entryValue.pendingFileFields.emplace(core::json::document::object());
            }
            entryValue.pendingFileFields->set(key, entryValue.fields.root()[key]);
        }
    }

    void resolve_untyped_file_fields(script_entry &entryValue, const script_class_info &info) {
        const auto &names = entryValue.entityFields;
        for (const auto [key, original] : entryValue.pendingFileFields->root().members()) {
            const auto *field = info.find_field(key);
            if (field == nullptr || !is_entity_field(*field) || std::binary_search(names.begin(), names.end(), key)) {
                continue;
            }
            const auto current = entryValue.fields.root()[key];
            if (field->kind == script_field_kind::ENTITY) {
                if (current.is_integer() && current == original) {
                    entryValue.fields.set(key, ecs::NULL_ENTITY.to_u64());
                }
                continue;
            }
            if (!current.is_array() || !original.is_array()) {
                continue;
            }
            auto result = core::json::document::array();
            auto before = original.begin();
            for (const auto item : current) {
                if (before != original.end() && item.is_integer() && item == *before) {
                    result.push_back(ecs::NULL_ENTITY.to_u64());
                } else {
                    result.push_back(item);
                }
                if (before != original.end()) {
                    ++before;
                }
            }
            entryValue.fields.set(key, result);
        }
        entryValue.pendingFileFields.reset();
    }

    /// <summary>
    /// True when 'value', which an entity field holds, has an entity id that 'wanted' accepts: itself or an element.
    /// </summary>
    [[nodiscard]] bool holds_entity(const core::json::value &value, bool (*wanted)(ecs::entity)) {
        const auto accepted = [wanted](const core::json::value &item) {
            return wanted(entity_from_json(item));
        };
        return value.is_array() ? std::any_of(value.begin(), value.end(), accepted) : accepted(value);
    }

    /// <summary>
    /// The names "entityFields" lists for an entry: every reference that nothing else in the text tells from a number
    /// once the class is not loaded. Those are the ones no loaded class describes, and of the described ones those
    /// that hold a real id: undo, a copy or a restore may read the text back after a reload took the class away. A
    /// file's archive-local ids need no name while the class is loaded. A set still in archive form lists its
    /// undescribed ones as the live set made from it does, so prefab::diff, which compares the two texts, sees no
    /// change where nobody made one.
    /// </summary>
    [[nodiscard]] std::vector<std::string> listed_entity_fields(
      const script_class_info *info,
      const script_entry &entryValue
    ) {
        const core::json::value fields = entryValue.fields.root();
        std::vector<std::string> names = find_archive_references(info, fields);
        for (const std::string &name : entryValue.entityFields) {
            if (info == nullptr || info->find_field(std::string_view(name)) == nullptr) {
                names.push_back(name);
            }
        }
        if (info != nullptr) {
            const auto isReal = [](ecs::entity value) {
                return !value.is_null() && !value.is_archive_local();
            };
            for (const script_field_info &field : info->fields) {
                if (is_entity_field(field) && holds_entity(fields[field.name], isReal)) {
                    names.push_back(field.name);
                }
            }
        }
        return normalised_entity_fields(names);
    }

    // An archive owns its handle until destruction, even on a failed startup where assets can outlive
    // the runtime. A reader takes a stable, immutable snapshot under the lock. Neither JSON parsing nor
    // a spawn's deep copy nor destruction of the last snapshot needs the lock.
    class parsed_set_table {
        private:
            struct parsed_slot {
                std::shared_ptr<const script_set> value = {};
                u32 generation = 1;
            };

            std::mutex mMutex = {};
            std::vector<parsed_slot> mSlots = {};
            std::vector<u32> mFreeList = {};

            [[nodiscard]] parsed_slot *live_slot(u32 handle) {
                const u32 index = script_store::handle_index(handle) & ~detail::PARSED_SET_BIT;
                if (!detail::is_parsed_set(handle) || index >= mSlots.size()) {
                    return nullptr;
                }
                parsed_slot &slot = mSlots[index];
                return slot.generation == script_store::handle_generation(handle) && slot.value ? &slot : nullptr;
            }

        public:
            [[nodiscard]] core::result<u32> publish(u32 handle, std::shared_ptr<const script_set> value) {
                const std::lock_guard lock(mMutex);
                if (handle != INVALID_SET_HANDLE) {
                    parsed_slot *slot = live_slot(handle);
                    if (slot == nullptr) {
                        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "unknown parsed script set");
                    }
                    slot->value.swap(value);
                    return handle;
                }

                u32 index = 0;
                if (!mFreeList.empty()) {
                    index = mFreeList.back();
                    mFreeList.pop_back();
                } else {
                    if (mSlots.size() == script_store::MAX_SETS) {
                        return core::error(core::error_code::OUT_OF_RANGE, "too many archived script sets");
                    }
                    index = static_cast<u32>(mSlots.size());
                    mSlots.emplace_back();
                }
                parsed_slot &slot = mSlots[index];
                slot.value = std::move(value);
                return script_store::make_handle(index, slot.generation) | detail::PARSED_SET_BIT;
            }

            [[nodiscard]] std::shared_ptr<const script_set> find(u32 handle) {
                const std::lock_guard lock(mMutex);
                const parsed_slot *slot = live_slot(handle);
                return slot == nullptr ? nullptr : slot->value;
            }

            void release(u32 handle) {
                std::shared_ptr<const script_set> retired = {};
                const std::lock_guard lock(mMutex);
                parsed_slot *slot = live_slot(handle);
                if (slot == nullptr) {
                    return;
                }
                retired.swap(slot->value);
                slot->generation = slot->generation == script_store::GENERATION_MASK ? 1u : slot->generation + 1;
                mFreeList.push_back(script_store::handle_index(handle) & ~detail::PARSED_SET_BIT);
            }
    };

    [[nodiscard]] parsed_set_table &parsed_sets() {
        static parsed_set_table sParsedSets = {};
        return sParsedSets;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

entity_name_source::entity_name_source() {}

entity_name_source::~entity_name_source() {}

ui_event_source::ui_event_source() {}

ui_event_source::~ui_event_source() {}

script_runtime::script_runtime(std::unique_ptr<script_host> host) :
    mHost(std::move(host)),
    mFrameBlock(std::make_unique<conjure_frame_block>()),
    mScratch(SCRATCH_ARENA_BYTES, SCRATCH_BLOCK_BYTES) {
    CONJURE_ASSERT(mHost != nullptr, "script_runtime needs a host");
    CONJURE_ASSERT(sActiveRuntime == nullptr, "one script_runtime per process (03_scripting.md 5)");
    *mFrameBlock = {};
    mNativeApi = make_native_api(mFrameBlock.get());
    mFrameBlock->time_scale = 1.0f;
    mFrameBlock->pending_time_scale = 1.0f;
    mFrameBlock->current_phase = static_cast<uint8_t>(script_phase::COUNT);
    mBlobBuffer.resize(INITIAL_BLOB_BUFFER_BYTES);
    // Reserved once: a scope open or close must not grow either list in steady state (08_testing.md 7.1).
    mQueryScopes.reserve(QUERY_SCOPE_RESERVE);
    mFreeQueryScopes.reserve(QUERY_SCOPE_RESERVE);
    sActiveRuntime.store(this, std::memory_order_release);
}

script_runtime::~script_runtime() {
    if (mStore.mapped_slot_count() > 0) {
        CONJURE_LOG_WARN(
          LOG_SCRIPTING,
          "script_runtime destroyed with {} live instances; destroying them without OnDestroy",
          mStore.mapped_slot_count()
        );
        destroy_all(false);
    }
    if (mStatus == script_host_status::READY) {
        mHost->shutdown();
    }
    attach_world(nullptr);
    if (sActiveRuntime == this) {
        sActiveRuntime.store(nullptr, std::memory_order_release);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Lifetime

core::result<void> script_runtime::initialise(const script_runtime_config &config) {
    if (mStatus == script_host_status::READY) {
        return core::error(core::error_code::INVALID_STATE, "script_runtime is already initialised");
    }
    if (!core::jobs::is_main_thread()) {
        return core::make_error(scripting_error::WRONG_THREAD, "script_runtime::initialise off the main thread");
    }

    fill_core_native_entries(mNativeApi);
    mNativeApi.size = static_cast<uint32_t>(sizeof(conjure_native_api));
    mNativeApi.version = CONJURE_NATIVE_API_VERSION;
    mNativeApi.layout_hash = CONJURE_NATIVE_API_HASH;
    mNativeApi.frame = mFrameBlock.get();
    // The table is complete only now: a wrap over every slot (the bindings' counters, code sweep W5-FEATURE-TEST-H)
    // goes in here, so the handshake and the game assembly load below already call through it.
    if (on_core_entries_filled.is_bound()) {
        on_core_entries_filled(mNativeApi);
    }
    mMode = config.initialMode;
    clear_fixed_input();
    mStopRequested = false;
    mFrameBlock->in_play_mode = mMode == script_mode::PLAY ? 1 : 0;

    const core::result<void> validated = validate_native_api(mNativeApi);
    if (!validated.has_value()) {
        mStatus = script_host_status::DISABLED;
        return validated;
    }

    const core::result<void> hosted = mHost->initialise(config.host, mNativeApi);
    if (!hosted.has_value()) {
        mStatus = script_host_status::DISABLED;
        CONJURE_LOG_WARN(LOG_SCRIPTING, "scripting disabled: {}", hosted.get_error());
        return hosted;
    }
    const core::result<void> managedValid = validate_managed_api(mHost->managed_api());
    if (!managedValid.has_value()) {
        mHost->shutdown();
        mStatus = script_host_status::DISABLED;
        CONJURE_LOG_WARN(LOG_SCRIPTING, "scripting disabled: {}", managedValid.get_error());
        return managedValid;
    }
    mStatus = script_host_status::READY;
    mHasManagedMemoryBaseline = false;
    if (mMode == script_mode::PLAY) {
        notify_game_event(script_game_event::BEGIN_PLAY);
    }

    if (!config.gameAssemblyPath.empty()) {
        CONJURE_TRY(load_game_assembly(config.gameAssemblyPath));
    }
    return core::result<void>::success();
}

void script_runtime::shutdown() {
    if (mStatus == script_host_status::READY) {
        destroy_all(true);
        mHost->shutdown();
    }
    mStatus = script_host_status::UNINITIALISED;
    mDispatchedStart = false;
    mHasManagedMemoryBaseline = false;
    mAssemblyLoaded = false;
    mAssemblyPath.clear();
    mClasses.clear();
    mClassCallbacks = 0;
    mPendingCreates.clear();
    mLiveAssets.clear();
    mPendingDestroySlots.clear();
    mPendingEntityDestroys.clear();
    mActivityChanges.clear();
    mQueryScopes.clear();
    mWarnedMissingClasses.clear();
    mWarnedMirrorNames.clear();
}

void script_runtime::attach_world(ecs::world *world) {
    ++mAssetRevision;
    if (mWorld != nullptr && world != nullptr && world != mWorld) {
        // Instances are bound to the ids of the world they were created on (03_scripting.md 11): none may
        // survive a swap. The owner destroys them with OnDestroy (destroy_all / set_mode(EDIT)) first.
        if (mStore.mapped_slot_count() > 0) {
            CONJURE_LOG_WARN(
              LOG_SCRIPTING,
              "attach_world swapped worlds with {} live instances; destroying them without OnDestroy",
              mStore.mapped_slot_count()
            );
        }
        destroy_all(false);
    }
    if (mWorld != nullptr) {
        mWorld->unobserve(mAddedObserver);
        mWorld->unobserve(mRemovedObserver);
        mWorld->unobserve(mDestroyedObserver);
        unregister_activity_observers();
        mAddedObserver = {};
        mRemovedObserver = {};
        mDestroyedObserver = {};
        mQueryScopes.clear();
        mQueryCache.clear();        // the cached queries point into the old world's archetypes
        drop_deferred_reservations();
        mLockedAdds.clear();
        mPendingLockedSets.clear();     // the buffer's destruct ops free the waiting sets
        mDeferredCommands.reset();
        mEntityNames.clear();
        mWarnedMirrorNames.clear();
    }
    mWorld = world;
    mScriptComponentId = {};
    // What was recorded names entities of the previous world; a PLAY session derives the state from the tags.
    mActivityChanges.clear();
    if (mWorld == nullptr) {
        return;
    }

    mDeferredCommands = std::make_unique<ecs::command_buffer>(*mWorld);
    // Every destroy path (native, Entity.Destroy, command buffers, scene unload) fires this observer, so a name
    // lives exactly as long as its entity; worlds without script_component are covered too. A reserved id that
    // dies before it was placed fires none: settle_deferred_reservations forgets its name.
    mDestroyedObserver = mWorld->observe_destroyed([this](ecs::world &, ecs::entity target, ecs::command_buffer &) {
        mEntityNames.erase(target);
    });
    mScriptComponentId = mWorld->registry().id_of<script_component>();
    if (!mScriptComponentId.is_valid()) {
        CONJURE_LOG_WARN(
          LOG_SCRIPTING,
          "world '{}' was created on a registry without script_component; call register_script_component first",
          mWorld->name()
        );
        return;
    }
    mAddedObserver = mWorld->observe(
      mScriptComponentId,
      ecs::component_event::ADDED,
      [this](ecs::world &owner, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          script_component *component = owner.get<script_component>(target);
          if (component != nullptr) {
              on_component_added(target, *component);
          }
      }
    );
    mRemovedObserver = mWorld->observe(
      mScriptComponentId,
      ecs::component_event::REMOVED,
      [this](ecs::world &owner, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          const script_component *component = std::as_const(owner).get<script_component>(target);
          if (component != nullptr) {
              on_component_removed(target, *component);
          }
      }
    );
    register_activity_observers();

    // Components that arrived without this runtime observing (a world copied while detached, R29) are
    // adopted now, exactly as the ADDED observer would have done.
    adopt_world_sets(mMode == script_mode::PLAY);
    // Instances that outlived a detach (attached again to the same world) missed the tag changes meanwhile.
    recheck_live_entities();
}

void script_runtime::attach_registry(ecs::component_registry *registry) {
    mRegistry = registry;
}

void script_runtime::set_collision_source(std::function<std::span<const collision_event>()> source) {
    mCollisionSource = std::move(source);
}

void script_runtime::set_ui_event_source(ui_event_source *source) noexcept {
    mUiEventSource = source;
}

void script_runtime::set_time_scale_source(std::function<f32()> source) {
    mTimeScaleSource = std::move(source);
    refresh_pending_time_scale();
}

void script_runtime::set_activity_tags(std::span<const ecs::component_id> tags) {
    unregister_activity_observers();
    mActivityTags.clear();
    for (const ecs::component_id tag : tags) {
        const bool known = std::find(mActivityTags.begin(), mActivityTags.end(), tag) != mActivityTags.end();
        if (tag.is_valid() && !known) {
            mActivityTags.push_back(tag);
        }
    }
    register_activity_observers();
    // The live instances were created against the previous tags.
    recheck_live_entities();
}

bool script_runtime::is_entity_active(ecs::entity entity) const noexcept {
    if (mWorld == nullptr || !mWorld->is_alive(entity)) {
        return false;
    }
    for (const ecs::component_id tag : mActivityTags) {
        if (mWorld->has_raw(entity, tag)) {
            return false;
        }
    }
    return true;
}

bool script_runtime::any_class_has(script_callback callback) const noexcept {
    if (callback >= script_callback::COUNT) {
        return false;
    }
    return (mClassCallbacks & callback_bit(callback)) != 0;
}


/*===========================================================================*/
/*===========================================================================*/
// Assemblies

core::result<void> script_runtime::load_game_assembly(const std::filesystem::path &assemblyPath) {
    return reload_internal(assemblyPath);
}

core::result<void> script_runtime::reload_game_assembly(const std::filesystem::path &assemblyPath) {
    return reload_internal(assemblyPath);
}


/*===========================================================================*/
/*===========================================================================*/
// Frame flow

void script_runtime::notify_game_event(script_game_event event) {
    if (is_ready() && mHost->managed_api().game_event(static_cast<u8>(event)) != 0) {
        CONJURE_LOG_WARN(LOG_SCRIPTING, "Managed game event {} failed", static_cast<u8>(event));
    }
}

void script_runtime::flush_saved_data(bool force) {
    if (force || mMode == script_mode::PLAY) {
        notify_game_event(force ? script_game_event::FORCE_SAVE : script_game_event::END_FRAME);
    }
}

void script_runtime::set_mode(script_mode mode) {
    if (mode == mMode) {
        return;
    }
    mMode = mode;
    clear_fixed_input();
    mStopRequested = false;
    mFrameBlock->in_play_mode = mode == script_mode::PLAY ? 1 : 0;
    ++mAssetRevision;
    // Nothing is recorded in EDIT mode, and PLAY creates every instance from its entity's current tags.
    mActivityChanges.clear();
    if (mode == script_mode::EDIT) {
        destroy_all(true);
        flush_saved_data(true);
        notify_game_event(script_game_event::END_PLAY);
        return;
    }
    adopt_world_sets(true, true);
    notify_game_event(script_game_event::BEGIN_PLAY);
    flush_pending();
}

void script_runtime::collect_fixed_input() noexcept {
    if (mMode != script_mode::PLAY) {
        return;
    }
    const conjure_input_block &input = mFrameBlock->input;
    for (usize i = 0; i < fixed_input_edges::KEY_WORDS; ++i) {
        mFixedInput.keysPressed[i] |= input.keys_pressed[i];
        mFixedInput.keysReleased[i] |= input.keys_released[i];
    }
    mFixedInput.mousePressed |= input.mouse_buttons_pressed;
    mFixedInput.mouseReleased |= input.mouse_buttons_released;
    for (usize i = 0; i < fixed_input_edges::PADS; ++i) {
        mFixedInput.padPressed[i] |= input.gamepads[i].buttons_pressed;
        mFixedInput.padReleased[i] |= input.gamepads[i].buttons_released;
    }
}

void script_runtime::fixed_input_edges::swap_with(conjure_input_block &input) noexcept {
    for (usize i = 0; i < KEY_WORDS; ++i) {
        std::swap(keysPressed[i], input.keys_pressed[i]);
        std::swap(keysReleased[i], input.keys_released[i]);
    }
    std::swap(mousePressed, input.mouse_buttons_pressed);
    std::swap(mouseReleased, input.mouse_buttons_released);
    for (usize i = 0; i < PADS; ++i) {
        std::swap(padPressed[i], input.gamepads[i].buttons_pressed);
        std::swap(padReleased[i], input.gamepads[i].buttons_released);
    }
}

void script_runtime::run_phase(script_phase phase, f32 deltaTime) {
    if (!is_ready() || phase >= script_phase::COUNT) {
        return;
    }
    const game_code_scope game(mGameCodeDepth);
    enter_phase(phase);
    refresh_pending_time_scale();
    // A change made since the last processing point (a native system, the editor) takes effect before the phase:
    // an instance disabled meanwhile gets no callback of it, one enabled meanwhile gets OnEnable and joins it.
    process_activity_changes();
    if (phase == script_phase::FIXED_UPDATE || phase == script_phase::UPDATE) {
        // OnStart is attempted exactly once, whatever happens inside it (03_scripting.md 3.2); an inactive
        // instance attempts it after its first activation.
        mark_started_entries();
    }

    // One managed call covers every script. Only that call sees the accumulated edges. Later steps in
    // this frame see none, and the frame's Update gets its own edges back even if a script failed.
    const auto dispatch = [&]() { return mHost->managed_api().run_phase(static_cast<uint8_t>(phase), deltaTime); };
    i32 result = 0;
    if (phase == script_phase::FIXED_UPDATE) {
        fixed_input_edges edges = std::exchange(mFixedInput, fixed_input_edges{});
        edges.swap_with(mFrameBlock->input);
        result = dispatch();
        edges.swap_with(mFrameBlock->input);
    } else {
        result = dispatch();
    }
    if (result < 0) {
        CONJURE_LOG_WARN(LOG_SCRIPTING, "run_phase({}) returned {}", to_string(phase), result);
    }

    // The flush still counts as the phase: OnCreate/OnDestroy of the instances it creates and destroys
    // may open query scopes like any other callback of this phase.
    force_close_query_scopes();
    flush_deferred_commands();
    flush_pending();
    leave_phase();
}

void script_runtime::flush_pending() {
    if (mInFlush) {
        return;
    }
    mInFlush = true;
    const game_code_scope game(mGameCodeDepth);
    refresh_pending_time_scale();
    u32 iterations = 0;
    bool firstBatch = true;
    while (!mPendingDestroySlots.empty() || !mPendingEntityDestroys.empty() || !mPendingCreates.empty()
           || !mActivityChanges.empty()) {
        if (iterations == MAX_FLUSH_ITERATIONS) {
            CONJURE_LOG_WARN(
              LOG_SCRIPTING,
              "flush_pending stopped after {} iterations with {} creates, {} destroys and {} activity changes still "
              "queued",
              MAX_FLUSH_ITERATIONS,
              mPendingCreates.size(),
              mPendingDestroySlots.size() + mPendingEntityDestroys.size(),
              mActivityChanges.size()
            );
            break;
        }
        // Destroys first: an instance disabled and destroyed in the same phase still counts as active there, so it
        // gets OnDisable and OnDestroy from destroy_instances; creates read the tags their entity has now.
        process_pending_destroys();
        process_pending_creates(firstBatch);
        process_activity_changes();
        ++iterations;
    }
    mInFlush = false;
}

void script_runtime::dispatch_collision_events(std::span<const collision_event> events) {
    if (!is_ready() || mWorld == nullptr) {
        return;
    }
    if (events.empty() && mActivityChanges.empty()) {
        return;
    }
    const game_code_scope game(mGameCodeDepth);

    // The collision callbacks run inside the FIXED_UPDATE phase (03_scripting.md 3.2): a query scope
    // opened by OnCollisionEnter (or by the OnDisable and OnEnable below) is legal and closed at the end of the
    // dispatch like at a phase end.
    const bool enteredPhase = mCurrentPhase == script_phase::COUNT;
    if (enteredPhase) {
        enter_phase(script_phase::FIXED_UPDATE);
    }
    refresh_pending_time_scale();
    // A native system may have disabled an entity since the last phase: its OnDisable runs first and no record is
    // built for it (the INACTIVE flag below).
    process_activity_changes();

    // The member keeps its capacity, so a warm dispatch allocates nothing. Not re-entrant: only
    // scripting.collision_dispatch drives it, and no native entry leads back here from a callback.
    std::vector<conjure_collision_record> &records = mCollisionRecords;
    records.clear();
    records.reserve(events.size() * 2);
    const auto appendFor = [&](ecs::entity participant, ecs::entity other, const collision_event &event, f32 sign) {
        const script_component *component = std::as_const(*mWorld).get<script_component>(participant);
        if (component == nullptr) {
            return;
        }
        const script_set *set = mStore.find(component->setHandle);
        if (set == nullptr) {
            return;
        }
        const script_callback callback = callback_of(event.kind);
        for (const script_entry &entryValue : set->entries) {
            if (!entryValue.is_live() || entryValue.has_flag(script_entry_flags::INACTIVE)) {
                continue;
            }
            const script_class_info *info = mClasses.find(entryValue.classHash);
            if (info == nullptr || !info->has_callback(callback)) {
                continue;
            }
            conjure_collision_record record = {};
            record.slot = entryValue.managedSlot;
            record.other = other.to_u64();
            record.point = to_abi(event.point);
            record.normal = to_abi(event.normal * sign);
            record.impulse = event.impulse;
            record.kind = static_cast<uint8_t>(event.kind);
            record.step_end = event.stepEnd;
            records.push_back(record);
        }
    };
    for (const collision_event &event : events) {
        appendFor(event.a, event.b, event, 1.0f);
        appendFor(event.b, event.a, event, -1.0f);
    }
    if (!records.empty()) {
        const i32 result = mHost->managed_api().dispatch_collisions(records.data(), static_cast<i32>(records.size()));
        if (result < 0) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "dispatch_collisions returned {}", result);
        }
    }
    force_close_query_scopes();
    flush_deferred_commands();
    if (enteredPhase) {
        leave_phase();
    }
}

void script_runtime::dispatch_ui_events() {
    // Read once: the source stays installed for the whole dispatch (set_ui_event_source).
    ui_event_source *const source = mUiEventSource;
    if (source == nullptr) {
        return;
    }
    const ui_event_batch batch = source->take_ui_events();
    if (batch.records.empty()) {
        return;
    }
    // The source's contract: every payload range lies inside the blob, or managed would read past it.
    for (const conjure_ui_event_record &record : batch.records) {
        CONJURE_ASSERT(
          static_cast<u64>(record.payload_offset) + record.payload_size <= batch.payload.size(),
          "a UI event record's payload lies outside the batch's payload"
        );
    }
    if (!is_ready()) {
        source->ui_events_dispatched(batch.records, status_of(scripting_error::NOT_INITIALISED));
        return;
    }

    const game_code_scope game(mGameCodeDepth);
    // The handlers run inside the UPDATE phase (19_ui_system.md 4.3): a query scope they open is legal and closed at
    // the end of the dispatch, as at a phase end; scripting.update follows and flushes what they queued.
    const bool enteredPhase = mCurrentPhase == script_phase::COUNT;
    if (enteredPhase) {
        enter_phase(script_phase::UPDATE);
    }
    refresh_pending_time_scale();
    // A native system may have disabled an entity since the last phase: its OnDisable runs before any handler.
    process_activity_changes();
    const i32 result = mHost->managed_api().dispatch_ui_events(
      batch.records.data(),
      static_cast<i32>(batch.records.size()),
      batch.payload.empty() ? nullptr : batch.payload.data(),
      static_cast<i32>(batch.payload.size())
    );
    if (result < 0) {
        CONJURE_LOG_WARN(LOG_SCRIPTING, "dispatch_ui_events returned {}", result);
    }
    force_close_query_scopes();
    flush_deferred_commands();
    if (enteredPhase) {
        leave_phase();
    }
    source->ui_events_dispatched(batch.records, result);
}

void script_runtime::destroy_all(bool callOnDestroy) {
    std::vector<i32> slots = {};
    mStore.for_each_set([&slots](u32, script_set &set) {
        for (const script_entry &entryValue : set.entries) {
            if (entryValue.is_live()) {
                slots.push_back(entryValue.managedSlot);
            }
        }
    });
    slots.insert(slots.end(), mPendingDestroySlots.begin(), mPendingDestroySlots.end());
    mPendingDestroySlots.clear();
    mPendingCreates.clear();
    mActivityChanges.clear();
    destroy_slots(slots, callOnDestroy);

    std::vector<ecs::entity> entities = std::exchange(mPendingEntityDestroys, {});
    if (mWorld != nullptr) {
        for (const ecs::entity target : entities) {
            if (mWorld->is_alive(target)) {
                static_cast<void>(mWorld->destroy_entity(target));
            }
        }
    }

    // The session is over: the next PLAY creates every instance afresh and runs OnCreate and OnStart again
    // (the created and started flags are for hot reload only), and a fault badge does not outlive its instance.
    mStore.for_each_set([](u32, script_set &set) {
        for (script_entry &entryValue : set.entries) {
            entryValue.flags &= ~(script_entry_flags::CREATED | script_entry_flags::STARTED
                                  | script_entry_flags::FAULTED | script_entry_flags::INACTIVE);
        }
    });
}

void script_runtime::destroy_entities(std::span<const ecs::entity> entities, bool callOnDestroy) {
    if (entities.empty() || mWorld == nullptr) {
        return;
    }
    // The set handles and entity keys of the listed scripted entities, sorted so a scene's worth of entities is
    // matched against the queues in n log n, and repeats collapse.
    std::vector<u32> handles = {};
    std::vector<u64> owners = {};
    for (const ecs::entity target : entities) {
        if (!mWorld->is_alive(target)) {
            continue;
        }
        const script_component *component = std::as_const(*mWorld).get<script_component>(target);
        if (component == nullptr || mStore.find(component->setHandle) == nullptr) {
            continue;
        }
        handles.push_back(component->setHandle);
        owners.push_back(target.to_u64());
    }
    if (handles.empty()) {
        return;
    }
    std::sort(handles.begin(), handles.end());
    handles.erase(std::unique(handles.begin(), handles.end()), handles.end());
    std::sort(owners.begin(), owners.end());

    std::vector<i32> slots = {};
    for (const u32 handle : handles) {
        const script_set *set = mStore.find(handle);
        if (set == nullptr) {
            continue;
        }
        for (const script_entry &entryValue : set->entries) {
            if (entryValue.is_live()) {
                slots.push_back(entryValue.managedSlot);
            }
        }
    }
    std::erase_if(mPendingCreates, [&handles](const pending_create &pending) {
        return std::binary_search(handles.begin(), handles.end(), pending.id.setHandle);
    });
    std::erase_if(mActivityChanges, [&owners](ecs::entity recorded) {
        return std::binary_search(owners.begin(), owners.end(), recorded.to_u64());
    });
    destroy_slots(slots, callOnDestroy);

    // As destroy_all: these instances are over, so a later create runs OnCreate and OnStart again. OnDestroy may
    // have removed scripts or whole sets meanwhile, so each set is looked up again.
    for (const u32 handle : handles) {
        script_set *set = mStore.find(handle);
        if (set == nullptr) {
            continue;
        }
        for (script_entry &entryValue : set->entries) {
            if (entryValue.is_live()) {
                continue;
            }
            entryValue.flags &= ~(script_entry_flags::CREATED | script_entry_flags::STARTED
                                  | script_entry_flags::FAULTED | script_entry_flags::INACTIVE);
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Scripts of an entity

script_entry_id script_runtime::add_script(
  ecs::entity entity,
  u64 classHash,
  const core::json::value &fields,
  std::span<const std::string> entityFields
) {
    return add_entry(entity, make_entry(classHash, {}, fields, entityFields));
}

script_entry_id script_runtime::add_script(
  ecs::entity entity,
  std::string_view className,
  const core::json::value &fields,
  std::span<const std::string> entityFields
) {
    return add_entry(entity, make_entry(script_name_hash(className), className, fields, entityFields));
}

bool script_runtime::has_script(ecs::entity entity, u64 classHash) const noexcept {
    if (mWorld == nullptr) {
        return false;
    }
    u32 handle = INVALID_SET_HANDLE;
    if (const auto reserved = mDeferredReserved.find(entity); reserved != mDeferredReserved.end()) {
        handle = reserved->second.scriptSet;
    } else if (const auto waiting = mPendingLockedSets.find(entity); waiting != mPendingLockedSets.end()) {
        handle = waiting->second;
    } else if (const auto *component = std::as_const(*mWorld).get<script_component>(entity)) {
        handle = component->setHandle;
    }
    const script_set *set = mStore.find(handle);
    return set != nullptr && script_set::contains_class(set->entries, classHash);
}

script_entry_id script_runtime::add_entry(ecs::entity entity, script_entry entryValue) {
    if (mWorld == nullptr) {
        return {};
    }
    deferred_reservation *reservation = find_reservation(entity);
    if (reservation != nullptr) {
        return stage_reserved_script(entity, *reservation, std::move(entryValue));
    }
    if (!mWorld->is_alive(entity)) {
        return {};
    }
    const bool waitingForFlush = mWorld->is_locked() && mPendingLockedSets.contains(entity);
    script_component *component = waitingForFlush ? nullptr : mWorld->get<script_component>(entity);
    if (component == nullptr) {
        if (mWorld->is_locked()) {
            // A first script needs the script_component, a structural change the iteration lock (a managed
            // ComponentQuery scope) refuses (code sweep F069). The set is made now and the component, holding
            // its handle, is recorded in deferred_commands(): the flush adds it and the ADDED observer adopts
            // the set and queues its creates, so the returned id stays valid. A destroy of the entity recorded
            // in the same buffer, or a buffer cleared unflushed, destroys the recorded component, and its
            // destruct op frees the set with it. A later first script in the same scope joins the same set,
            // found in mPendingLockedSets (cleared when the flush consumes the recorded adds).
            const auto waiting = mPendingLockedSets.find(entity);
            u32 pending = waiting == mPendingLockedSets.end() ? INVALID_SET_HANDLE : waiting->second;
            if (pending == INVALID_SET_HANDLE) {
                pending = mStore.create_set(entity);
                if (pending == INVALID_SET_HANDLE) {
                    return {};
                }
                deferred_commands().add<script_component>(entity, script_component{pending});
                mPendingLockedSets.insert_or_assign(entity, pending);
            }
            return mStore.add_entry(pending, std::move(entryValue), mWorld);
        }
        core::result<script_component *> added = mWorld->add<script_component>(entity);
        if (!added.has_value()) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "add_script: no script_component on {}: {}",
              ecs::message_label(*mWorld, entity), added.get_error());
            return {};
        }
        component = added.value();
    }
    if (component->setHandle == INVALID_SET_HANDLE) {
        component->setHandle = mStore.create_set(entity);
    }

    const script_entry_id id = mStore.add_entry(component->setHandle, std::move(entryValue), mWorld);
    if (!id.is_valid()) {
        return {};
    }
    ++mAssetRevision;
    if (mMode == script_mode::PLAY) {
        queue_create(id);
    }
    return id;
}

void script_runtime::remove_script(ecs::entity entity, script_entry_id id) {
    const script_component *component =
      mWorld == nullptr ? nullptr : std::as_const(*mWorld).get<script_component>(entity);
    if (component == nullptr || component->setHandle != id.setHandle) {
        CONJURE_LOG_DEBUG(LOG_SCRIPTING, "remove_script: the entry does not belong to {}", entity);
        return;
    }
    const script_entry *entryValue = mStore.find_entry(id);
    if (entryValue == nullptr) {
        return;
    }
    if (entryValue->is_live()) {
        const std::array<i32, 1> slots = {entryValue->managedSlot};
        // OnDestroy can remove an earlier neighbour. Follow the dying instance until it is unmapped.
        destroy_slots(slots, true, &id);
        if (!id.is_valid()) {
            return;
        }
    }
    std::erase_if(mPendingCreates, [id](const pending_create &pending) {
        return pending.id == id;
    });
    // Later entries of the set shift down: pending creates pointing past the removed index follow them.
    for (pending_create &pending : mPendingCreates) {
        if (pending.id.setHandle == id.setHandle && pending.id.entryIndex > id.entryIndex) {
            --pending.id.entryIndex;
        }
    }
    mStore.remove_entry(id);
    ++mAssetRevision;
}

core::result<void> script_runtime::set_field(script_entry_id id, u64 fieldHash, const core::json::value &value) {
    script_entry *entryValue = mStore.find_entry(id);
    if (entryValue == nullptr) {
        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "no script entry for the id");
    }
    const script_class_info *info = mClasses.find(entryValue->classHash);
    if (info == nullptr) {
        return core::make_error(
          scripting_error::CLASS_NOT_FOUND,
          "class {:#018x} is not loaded",
          entryValue->classHash
        );
    }
    const script_field_info *field = info->find_field(fieldHash);
    if (field == nullptr) {
        return core::make_error(
          scripting_error::FIELD_NOT_FOUND,
          "'{}' has no field {:#018x}",
          info->fullName,
          fieldHash
        );
    }
    if (!is_value_compatible(field->kind, field->elementKind, value)) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "field '" + field->name + "' of '" + info->fullName + "' expects " + std::string(to_string(field->kind))
        );
    }
    entryValue->fields.set(field->name, value);
    ++mAssetRevision;
    if (!entryValue->is_live()) {
        return core::result<void>::success();
    }

    core::json::document single = core::json::document::object();
    single.set(field->name, value);
    script_class_info oneField = {};
    oneField.hash = info->hash;
    oneField.fullName = info->fullName;
    oneField.fields.push_back(*field);
    return apply_entry_fields_with(*entryValue, oneField, single.root());
}

core::result<core::json::document> script_runtime::collect_entry_fields(script_entry_id id) {
    script_entry *entryValue = mStore.find_entry(id);
    if (entryValue == nullptr) {
        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "no script entry for the id");
    }
    refresh_live_fields(*entryValue);
    return core::json::document(entryValue->fields);
}

core::result<core::json::document> script_runtime::serialize_entity_scripts(ecs::entity entity) {
    if (mWorld == nullptr || !mWorld->is_alive(entity)) {
        return core::make_error(ecs::ecs_error::ENTITY_NOT_ALIVE, "serialize_entity_scripts on a dead entity");
    }
    core::json::writer out = {};
    const script_component *component = std::as_const(*mWorld).get<script_component>(entity);
    write_set_json(component == nullptr ? INVALID_SET_HANDLE : component->setHandle, out);
    return core::json::document::parse(out.finish());
}

core::result<void> script_runtime::deserialize_entity_scripts(ecs::entity entity, const core::json::value &scripts) {
    if (mWorld == nullptr || !mWorld->is_alive(entity)) {
        return core::make_error(ecs::ecs_error::ENTITY_NOT_ALIVE, "deserialize_entity_scripts on a dead entity");
    }
    if (!scripts.is_object() || !scripts["scripts"].is_array()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "expected {\"scripts\":[...]}");
    }
    script_component *component = mWorld->get<script_component>(entity);
    if (component == nullptr) {
        CONJURE_TRY_ASSIGN(script_component *added, mWorld->add<script_component>(entity));
        component = added;
    }
    if (component->setHandle == INVALID_SET_HANDLE) {
        component->setHandle = mStore.create_set(entity);
    }
    return replace_set_entries(component->setHandle, scripts);
}

void script_runtime::remap_entity_fields(ecs::entity entity, const std::function<ecs::entity(ecs::entity)> &remap) {
    if (mWorld == nullptr) {
        return;
    }
    const script_component *component = std::as_const(*mWorld).get<script_component>(entity);
    if (component == nullptr) {
        return;
    }
    script_set *set = mStore.find(component->setHandle);
    if (set == nullptr) {
        return;
    }
    if (!set->owner.is_null()) {
        ++mAssetRevision;
    }
    for (script_entry &entryValue : set->entries) {
        if (!remap_entry_entities(entryValue, remap) || !entryValue.is_live()) {
            continue;
        }
        const core::result<void> applied = apply_entry_fields(entryValue, entryValue.fields.root());
        if (!applied.has_value()) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "remap_entity_fields: {}", applied.get_error());
        }
    }
}

std::vector<script_entry_id> script_runtime::scripts_of(ecs::entity entity) const {
    std::vector<script_entry_id> ids = {};
    if (mWorld == nullptr) {
        return ids;
    }
    const script_component *component = std::as_const(*mWorld).get<script_component>(entity);
    if (component == nullptr) {
        return ids;
    }
    const script_set *set = mStore.find(component->setHandle);
    if (set == nullptr) {
        return ids;
    }
    for (usize index = 0; index < set->entries.size(); ++index) {
        script_entry_id id = {};
        id.setHandle = component->setHandle;
        id.entryIndex = static_cast<u8>(index);
        ids.push_back(id);
    }
    return ids;
}

const script_entry *script_runtime::entry(script_entry_id id) const noexcept {
    return mStore.find_entry(id);
}

script_entry_id script_runtime::entry_of_slot(i32 slot) const noexcept {
    return mStore.resolve_slot(slot).value_or(script_entry_id{});
}

void script_runtime::on_component_removed(ecs::entity entity, const script_component &component) {
    CONJURE_UNUSED(entity);
    ++mAssetRevision;
    script_set *set = mStore.find(component.setHandle);
    if (set == nullptr) {
        return;
    }
    for (script_entry &entryValue : set->entries) {
        if (entryValue.is_live()) {
            mPendingDestroySlots.push_back(entryValue.managedSlot);
            mStore.unmap_slot(entryValue.managedSlot);
        }
    }
    std::erase_if(mPendingCreates, [&component](const pending_create &pending) {
        return pending.id.setHandle == component.setHandle;
    });
}

void script_runtime::on_component_added(ecs::entity entity, script_component &component) {
    ++mAssetRevision;
    deferred_reservation *reservation = nullptr;
    if (component.setHandle == INVALID_SET_HANDLE) {
        reservation = find_reservation(entity);
    }
    if (reservation != nullptr && reservation->scriptSet != INVALID_SET_HANDLE) {
        // The flush placed a reserved id with the script_component add_script recorded: the staged set is its set.
        component.setHandle = std::exchange(reservation->scriptSet, INVALID_SET_HANDLE);
    } else if (component.setHandle == INVALID_SET_HANDLE) {
        component.setHandle = mStore.create_set(entity);
    } else {
        script_set *set = mStore.find(component.setHandle);
        if (set == nullptr) {
            // A stale handle (data copied from another process or a reset store) becomes a fresh set.
            component.setHandle = mStore.create_set(entity);
        } else {
            set->owner = entity;
        }
    }
    if (mMode == script_mode::PLAY) {
        queue_creates_of_set(component.setHandle);
    }
}

core::result<void> script_runtime::set_entry_enabled(ecs::entity entity, u32 index, bool enabled) {
    if (mWorld == nullptr || !mWorld->is_alive(entity)) {
        return core::make_error(ecs::ecs_error::ENTITY_NOT_ALIVE, "set_entry_enabled on a dead entity");
    }
    const script_component *component = std::as_const(*mWorld).get<script_component>(entity);
    script_set *set = component == nullptr ? nullptr : mStore.find(component->setHandle);
    if (set == nullptr || index >= set->entries.size()) {
        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "no script at the requested index");
    }
    script_entry &item = set->entries[index];
    if (item.has_flag(script_entry_flags::SWITCHED_OFF) == enabled) {
        if (enabled) {
            item.flags &= ~script_entry_flags::SWITCHED_OFF;
        } else {
            item.flags |= script_entry_flags::SWITCHED_OFF;
        }
        note_activity_change(*mWorld, entity);
    }
    return core::result<void>::success();
}

script_entry_id script_runtime::switch_target(i32 slot) const noexcept {
    const script_entry_id mapped = entry_of_slot(slot);
    if (mapped.is_valid() || slot < 0) {
        return mapped;
    }
    // Both hosts publish out_slot before calling game code. Read and write the same entry an indexed
    // change would reach, even if the callback switches itself and then reads its switch again.
    for (usize index = 0; index < mCreatingRequests.size(); ++index) {
        const auto &request = mCreatingRequests[index];
        if (request.out_slot == slot) {
            const script_entry_id id = mCreatingEntries[index];
            const script_entry *item = entry(id);
            if (item != nullptr && !item->is_live() && item->classHash == request.class_hash) {
                return id;
            }
        }
    }
    return {};
}

bool script_runtime::is_slot_enabled(i32 slot) const noexcept {
    const script_entry *item = entry(switch_target(slot));
    return item != nullptr && !item->has_flag(script_entry_flags::SWITCHED_OFF);
}

core::result<void> script_runtime::set_slot_enabled(i32 slot, bool enabled) {
    const script_entry_id id = switch_target(slot);
    const script_set *set = mStore.find(id.setHandle);
    if (set == nullptr) {
        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "no script for this slot");
    }
    return set_entry_enabled(set->owner, id.entryIndex, enabled);
}

void script_runtime::request_entity_destroy(ecs::entity entity) {
    if (mWorld == nullptr) {
        return;
    }
    if (find_reservation(entity) != nullptr) {
        // No instance exists before the flush, so nothing has to see the entity alive: the buffer's destroy wins
        // over every command on the id and hands the id back. On an instantiation root it cancels the copy
        // (world::flush): the archive's inner entities are never placed, so none outlives its root.
        deferred_commands().destroy_entity(entity);
        return;
    }
    if (!mWorld->is_alive(entity)) {
        return;
    }
    const script_component *component = std::as_const(*mWorld).get<script_component>(entity);
    const script_set *set = component == nullptr ? nullptr : mStore.find(component->setHandle);
    bool hasLive = false;
    if (set != nullptr) {
        for (const script_entry &entryValue : set->entries) {
            hasLive = hasLive || entryValue.is_live();
        }
    }
    if (hasLive) {
        // Always through the pending list, locked world or not: OnDestroy must see the entity alive
        // (03_scripting.md 3.4), which the REMOVED observer path of a command buffer cannot provide.
        const auto queued = std::find(mPendingEntityDestroys.begin(), mPendingEntityDestroys.end(), entity);
        if (queued == mPendingEntityDestroys.end()) {
            mPendingEntityDestroys.push_back(entity);
        }
        return;
    }
    if (mWorld->is_locked()) {
        deferred_commands().destroy_entity(entity);
        return;
    }
    static_cast<void>(mWorld->destroy_entity(entity));
}

void script_runtime::mark_faulted(i32 slot, script_callback callback) {
    const std::optional<script_entry_id> id = mStore.resolve_slot(slot);
    script_entry *entryValue = id.has_value() ? mStore.find_entry(*id) : nullptr;
    if (entryValue == nullptr) {
        // OnCreate and OnReload run inside create_instances, before the slot is mapped: remembered until it is.
        if (!mCreatingRequests.empty() && slot >= 0) {
            faulted_slot faulted = {};
            faulted.slot = slot;
            faulted.callback = callback;
            mFaultedBeforeMapped.push_back(faulted);
        }
        return;
    }
    entryValue->flags |= script_entry_flags::FAULTED;
    log_faulted(slot, callback, *entryValue);
}

void script_runtime::set_entity_name_source(entity_name_source *source) noexcept {
    mNameSource = source;
}

void script_runtime::set_entity_name(ecs::entity entity, std::string_view name) {
    if (mWorld == nullptr) {
        return;
    }
    if (mNameSource != nullptr && mNameSource->keeps_names_of(*mWorld)) {
        mNameSource->assign(entity, name);
        return;
    }
    if (name.empty()) {
        mEntityNames.erase(entity);
        return;
    }
    mEntityNames[entity] = std::string(name);
}

std::string_view script_runtime::entity_name(ecs::entity entity) const noexcept {
    if (mWorld == nullptr || !mWorld->is_alive(entity)) {
        return {};
    }
    if (mNameSource != nullptr && mNameSource->keeps_names_of(*mWorld)) {
        return mNameSource->name_of(entity);
    }
    const auto found = mEntityNames.find(entity);
    if (found == mEntityNames.end()) {
        return {};
    }
    return found->second;
}

ecs::entity script_runtime::find_entity_by_name(std::string_view name) const {
    if (mWorld == nullptr || name.empty()) {
        return ecs::NULL_ENTITY;
    }
    if (mNameSource != nullptr && mNameSource->keeps_names_of(*mWorld)) {
        return mNameSource->find(name);
    }
    for (const auto &[entity, known] : mEntityNames) {
        if (known == name && mWorld->is_alive(entity)) {
            return entity;
        }
    }
    return ecs::NULL_ENTITY;
}

bool script_runtime::note_mirror_mismatch(u64 nameHash) {
    if (std::find(mWarnedMirrorNames.begin(), mWarnedMirrorNames.end(), nameHash) != mWarnedMirrorNames.end()) {
        return false;
    }
    mWarnedMirrorNames.push_back(nameHash);
    return true;
}


/*===========================================================================*/
/*===========================================================================*/
// DOD query scopes

core::result<u32> script_runtime::begin_query_scope(std::span<const u32> typeIds, conjure_query_scope &out) {
    return begin_query_scope(typeIds, std::span<const u32>(), out);
}

core::result<u32> script_runtime::begin_query_scope(
  std::span<const u32> typeIds,
  std::span<const u32> withoutIds,
  conjure_query_scope &out
) {
    // Every column written; a request longer than 8 ids is refused below before the mask matters.
    const usize columns = std::min(typeIds.size(), static_cast<usize>(QUERY_MAX_COMPONENTS));
    const u32 writeMask = (1u << static_cast<u32>(columns)) - 1u;
    return begin_query_scope(typeIds, withoutIds, writeMask, out);
}

core::result<u32> script_runtime::begin_query_scope(
  std::span<const u32> typeIds,
  std::span<const u32> withoutIds,
  u32 writeMask,
  conjure_query_scope &out,
  bool includeSwitchedOff
) {
    out = {};
    if (!core::jobs::is_main_thread()) {
        return core::make_error(scripting_error::WRONG_THREAD, "query_begin off the main thread");
    }
    if (!is_ready()) {
        return core::make_error(scripting_error::NOT_INITIALISED, "query_begin without a ready runtime");
    }
    if (mCurrentPhase == script_phase::COUNT) {
        return core::make_error(scripting_error::NOT_IN_PHASE, "query_begin outside a script phase");
    }
    if (mWorld == nullptr) {
        return core::error(core::error_code::INVALID_ARGUMENT, "query_begin without an attached world");
    }
    if (typeIds.empty() || typeIds.size() > static_cast<usize>(QUERY_MAX_COMPONENTS)) {
        return core::error(core::error_code::INVALID_ARGUMENT, "query_begin needs 1..8 component types");
    }
    if (withoutIds.size() > static_cast<usize>(QUERY_MAX_COMPONENTS)) {
        return core::error(core::error_code::INVALID_ARGUMENT, "query_begin excludes at most 8 component types");
    }
    if ((writeMask >> static_cast<u32>(typeIds.size())) != 0) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "query_begin: the write mask has a bit past the requested component types"
        );
    }

    ecs::query_desc desc = {};
    query_cache_key key = {};
    desc.includeSwitchedOff = includeSwitchedOff;
    key.includeSwitchedOff = includeSwitchedOff;
    key.with.fill(ecs::component_id::INVALID);
    key.without.fill(ecs::component_id::INVALID);
    key.writes.fill(ecs::component_id::INVALID);
    for (usize index = 0; index < typeIds.size(); ++index) {
        const u32 typeId = typeIds[index];
        // 0 is unresolved_components: never handed out, so it means "lookup failed" (R4).
        if (typeId == 0 || typeId >= ecs::MAX_COMPONENTS) {
            return core::error(core::error_code::INVALID_ARGUMENT, "query_begin: component id out of range");
        }
        const ecs::component_id id{static_cast<u16>(typeId)};
        if (!mWorld->registry().is_registered(id)) {
            return core::error(core::error_code::INVALID_ARGUMENT, "query_begin: component id is not registered");
        }
        desc.with.set(id);
        key.with[index] = id.value;
        // Only a written column is stamped as changed (sweep F610): a scope that reads LocalTransform must not
        // send transform propagation down its dense path every frame.
        if ((writeMask & (1u << static_cast<u32>(index))) != 0) {
            desc.writes.set(id);
            key.writes[index] = id.value;
        }
    }
    // Checked after the whole with-list is known, so the order of the two lists does not matter.
    for (usize index = 0; index < withoutIds.size(); ++index) {
        const u32 typeId = withoutIds[index];
        if (typeId == 0 || typeId >= ecs::MAX_COMPONENTS) {
            return core::error(core::error_code::INVALID_ARGUMENT, "query_begin: excluded component id out of range");
        }
        const ecs::component_id id{static_cast<u16>(typeId)};
        if (!mWorld->registry().is_registered(id)) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              "query_begin: excluded component id is not registered"
            );
        }
        if (desc.with.test(id)) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              "query_begin: a component cannot be both required and excluded"
            );
        }
        desc.without.set(id);
        key.without[index] = id.value;
    }
    // INVALID sorts behind every valid id, so the padding stays at the tail whatever the request order; a
    // repeated id ({a, a}) is the set {a}, so it collapses onto that set's key (the columns keep the request).
    std::sort(key.with.begin(), key.with.end());
    std::fill(std::unique(key.with.begin(), key.with.end()), key.with.end(), ecs::component_id::INVALID);
    std::sort(key.without.begin(), key.without.end());
    std::fill(std::unique(key.without.begin(), key.without.end()), key.without.end(), ecs::component_id::INVALID);
    std::sort(key.writes.begin(), key.writes.end());
    std::fill(std::unique(key.writes.begin(), key.writes.end()), key.writes.end(), ecs::component_id::INVALID);

    // Like scheduler::run_system: a fresh version so the columns the scope stamps read as changed to the
    // systems that run after this phase.
    static_cast<void>(mWorld->bump_version());
    ecs::query &query = cached_query(key, desc);
    const u32 chunkCount = query.chunk_count();
    std::unique_ptr<query_scope_state> state = take_scope_state(chunkCount);
    state->id = mNextScopeId++;
    for (const u32 typeId : typeIds) {
        const ecs::component_id id = {static_cast<u16>(typeId)};
        state->types.push_back(id);
        if (desc.writes.test(id) && !mWorld->registry().info(id).assetRefFieldOffsets.empty()) {
            state->writtenAssets.set(id);
        }
    }
    state->lock = mWorld->lock_iteration();
    state->chunks.reserve(chunkCount);              // no-op once the state has seen this many chunks
    const ecs::component_mask &written = desc.writes;
    query.for_each_chunk([&state, &written](ecs::chunk_view &view) {
        conjure_chunk_view chunk = {};
        chunk.entities = reinterpret_cast<const uint64_t *>(view.entities().data());
        chunk.count = static_cast<int32_t>(view.count());
        for (usize column = 0; column < state->types.size(); ++column) {
            // A written column is stamped as changed when it is handed out (the span may be written through);
            // a read-only one keeps its version. An id requested twice is written if either request writes it.
            const ecs::component_id id = state->types[column];
            chunk.columns[column] = view.column_data(id, written.test(id));
        }
        state->chunks.push_back(chunk);
    });

    // The views stay where they are until end_query_scope: the state is heap-owned and only its pointer moves.
    out.scope_id = state->id;
    out.chunk_count = static_cast<int32_t>(state->chunks.size());
    out.chunks = state->chunks.data();
    mQueryScopes.push_back(std::move(state));
    return out.scope_id;
}

void script_runtime::end_query_scope(u32 scopeId) {
    const auto found = std::find_if(
      mQueryScopes.begin(),
      mQueryScopes.end(),
      [scopeId](const std::unique_ptr<query_scope_state> &scope) {
          return scope->id == scopeId;
      }
    );
    if (found == mQueryScopes.end()) {
        CONJURE_LOG_DEBUG(LOG_SCRIPTING, "query_end for unknown scope {}", scopeId);
        return;
    }
    query_scope_state &finished = **found;
    // An open query has stable rows. Only remember the owners here. The final values belong
    // to the world after all nested scopes and their deferred structural changes have ended.
    for (const auto id : finished.types) {
        if (finished.writtenAssets.test(id) && on_asset_write.is_bound()) {
            for (const auto &chunk : finished.chunks) {
                // Undo the ABI cast in begin_query_scope. The world stores entities at 4-byte alignment.
                const auto *entities = reinterpret_cast<const ecs::entity *>(chunk.entities);
                for (i32 row = 0; row < chunk.count; ++row) {
                    on_asset_write(entities[row], id, true);
                }
            }
        }
    }
    finished.writtenAssets = {};
#if !CONJURE_DISTRIBUTION
    // Poison the view array: a conjure_chunk_view pointer that escaped the scope reads 0xDD until a later
    // begin_query_scope reuses this state (the reuse is the point of the free list, so the state is kept).
    if (!finished.chunks.empty()) {
        std::memset(finished.chunks.data(), 0xDD, finished.chunks.size() * sizeof(conjure_chunk_view));
    }
#endif
    // The state keeps its capacity on the free list: the next scope over as many chunks allocates nothing.
    finished.lock.release();
    finished.chunks.clear();
    finished.types.clear();
    finished.id = 0;
    mFreeQueryScopes.push_back(std::move(*found));
    mQueryScopes.erase(found);
    if (mQueryScopes.empty()) {
        flush_deferred_commands();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Ids reserved in deferred_commands()

void script_runtime::note_deferred_reserved(ecs::entity entity, std::span<const ecs::component_id> recorded) {
    if (entity.is_null()) {
        return;
    }
    deferred_reservation &reservation = mDeferredReserved[entity];
    for (const ecs::component_id id : recorded) {
        reservation.held.set(id);
    }
}

void script_runtime::note_deferred_instance(ecs::entity root) {
    if (root.is_null()) {
        return;
    }
    mDeferredReserved[root].heldKnown = false;
}

bool script_runtime::is_deferred_reserved(ecs::entity entity) const noexcept {
    return mDeferredReserved.contains(entity);
}

bool script_runtime::is_deferred_instance(ecs::entity entity) const noexcept {
    const auto found = mDeferredReserved.find(entity);
    return found != mDeferredReserved.end() && !found->second.heldKnown;
}

void script_runtime::note_component_write(ecs::entity owner, ecs::component_id id) {
    if (on_asset_write.is_bound() && !mWorld->registry().info(id).assetRefFieldOffsets.empty()) {
        on_asset_write(owner, id, false);
    }
}

bool script_runtime::record_reserved_add(ecs::entity entity, ecs::component_id id, std::span<const std::byte> payload) {
    deferred_reservation *reservation = find_reservation(entity);
    if (reservation == nullptr || !mWorld->registry().is_registered(id)) {
        return false;
    }
    deferred_commands().add_raw(entity, id, payload);
    reservation->held.set(id);
    note_component_write(entity, id);
    return true;
}

void script_runtime::record_locked_add(ecs::entity entity, ecs::component_id id, std::span<const std::byte> payload) {
    deferred_commands().add_raw(entity, id, payload);
    note_component_write(entity, id);
    if (mWorld->registry().info(id).is_switchable() && !mWorld->has_raw(entity, id)) {
        mLockedAdds[entity].set(id);
    }
}

bool script_runtime::record_locked_script_remove(ecs::entity entity) {
    const auto waiting = mPendingLockedSets.find(entity);
    const bool held = waiting != mPendingLockedSets.end() ? waiting->second != INVALID_SET_HANDLE :
        mWorld->has_raw(entity, mScriptComponentId);
    if (!held) {
        return false;
    }
    // The command buffer owns any earlier add's payload until the flush.
    deferred_commands().remove_raw(entity, mScriptComponentId);
    mPendingLockedSets.insert_or_assign(entity, INVALID_SET_HANDLE);
    return true;
}

bool script_runtime::set_component_enabled(ecs::entity entity, ecs::component_id id, bool enabled) {
    if (mWorld == nullptr || !mWorld->registry().is_registered(id) || !mWorld->registry().info(id).is_switchable()) {
        return false;
    }
    if (const auto *reservation = find_reservation(entity)) {
        if (reservation->heldKnown && !reservation->held.test(id)) {
            return false;
        }
    } else if (mWorld->has_raw(entity, id)) {
        if (!mWorld->is_locked()) {
            return mWorld->set_component_enabled(entity, id, enabled).has_value();
        }
    } else {
        const auto added = mLockedAdds.find(entity);
        if (added == mLockedAdds.end() || !added->second.test(id)) {
            return false;
        }
    }
    // A repeat of the current value can cancel a pending change. Keep the order, even for that repeat.
    deferred_commands().set_component_enabled(entity, id, enabled);
    return true;
}

bool script_runtime::record_reserved_set(ecs::entity entity, ecs::component_id id, std::span<const std::byte> payload) {
    deferred_reservation *reservation = find_reservation(entity);
    if (reservation == nullptr || !mWorld->registry().is_registered(id)) {
        return false;
    }
    // command_buffer::set_raw records nothing for a tag (there is no value to replace); the call still succeeds,
    // as a set of a held tag does on a live entity.
    deferred_commands().set_raw(entity, id, payload);
    note_component_write(entity, id);
    return true;
}

bool script_runtime::record_reserved_remove(ecs::entity entity, ecs::component_id id) {
    deferred_reservation *reservation = find_reservation(entity);
    if (reservation == nullptr || !mWorld->registry().is_registered(id)) {
        return false;
    }
    if (reservation->heldKnown && !reservation->held.test(id)) {
        return false;
    }
    deferred_commands().remove_raw(entity, id);
    reservation->held.clear(id);
    if (id == mScriptComponentId && reservation->scriptSet != INVALID_SET_HANDLE) {
        // In order: the scripts staged before this removal leave with the component.
        mStore.free_set(std::exchange(reservation->scriptSet, INVALID_SET_HANDLE));
    }
    return true;
}


/*===========================================================================*/
/*===========================================================================*/
// Accessors

ecs::command_buffer &script_runtime::deferred_commands() noexcept {
    CONJURE_ASSERT(mDeferredCommands != nullptr, "deferred_commands() needs an attached world");
    return *mDeferredCommands;
}

script_runtime_stats script_runtime::stats() const noexcept {
    script_runtime_stats result = {};
    result.liveInstances = static_cast<u32>(mStore.mapped_slot_count());
    result.pendingCreates = static_cast<u32>(mPendingCreates.size());
    result.pendingDestroys = static_cast<u32>(mPendingDestroySlots.size());
    result.pendingEntityDestroys = static_cast<u32>(mPendingEntityDestroys.size());
    result.openQueryScopes = static_cast<u32>(mQueryScopes.size());
    result.reloadCount = mReloadCount;
    result.zombieAssemblies = mZombieAssemblies;
    result.cachedQueries = static_cast<u32>(mQueryCache.size());
    result.pendingActivityChanges = static_cast<u32>(mActivityChanges.size());
    result.dispatchedStart = mDispatchedStart;
    return result;
}

managed_memory_delta script_runtime::sample_managed_memory() {
    managed_memory_delta delta = {};
    if (!is_ready()) {
        mHasManagedMemoryBaseline = false;
        return delta;
    }
    conjure_managed_memory current = {};
    const i32 sampled = mHost->managed_api().sample_memory(&current);
    if (sampled < 0) {
        mHasManagedMemoryBaseline = false;
        return delta;
    }

    const conjure_managed_memory &previous = mManagedMemoryBaseline;
    // The cumulative counters only grow while one managed runtime lives: a smaller one means it restarted, and
    // that frame's growth cannot be told apart from the new runtime's start-up, so it reports none.
    const bool restarted = current.thread_allocated_bytes < previous.thread_allocated_bytes
      || current.gen0_collections < previous.gen0_collections || current.gen2_collections < previous.gen2_collections;
    delta.heapBytes = current.heap_bytes;
    if (mHasManagedMemoryBaseline && !restarted) {
        delta.allocatedBytes = current.thread_allocated_bytes - previous.thread_allocated_bytes;
        delta.collections = current.gen0_collections - previous.gen0_collections;
        delta.fullCollections = current.gen2_collections - previous.gen2_collections;
    }
    mManagedMemoryBaseline = current;
    mHasManagedMemoryBaseline = true;
    return delta;
}

script_runtime *script_runtime::active() noexcept {
    return sActiveRuntime.load(std::memory_order_acquire);
}


/*===========================================================================*/
/*===========================================================================*/
// Component hooks

u32 script_runtime::clone_set_for_copy(u32 handle) {
    return mStore.clone_set(handle, ecs::NULL_ENTITY);
}

void script_runtime::free_set_from_destruct(u32 handle) {
    if (detail::is_parsed_set(handle)) {
        detail::release_parsed_set(handle);
        return;
    }
    script_set *set = mStore.find(handle);
    if (set == nullptr) {
        return;
    }
    for (script_entry &entryValue : set->entries) {
        if (entryValue.is_live()) {
            mPendingDestroySlots.push_back(entryValue.managedSlot);
            mStore.unmap_slot(entryValue.managedSlot);
        }
    }
    std::erase_if(mPendingCreates, [handle](const pending_create &pending) {
        return pending.id.setHandle == handle;
    });
    mStore.free_set(handle);
}

bool script_runtime::update_asset_fields(
  i32 slot, std::span<const u64> fields, std::span<const conjure_uuid> ids
) {
    const script_entry *script = mStore.find_entry(entry_of_slot(slot));
    if (script == nullptr || !script->is_live() || script->managedSlot != slot || fields.size() != ids.size()) {
        return false;
    }
    const auto *info = mClasses.find(script->classHash);
    if (info == nullptr) {
        return false;
    }
    using kind = script_field_kind;
    for (const u64 hash : fields) {
        const auto *field = info->find_field(hash);
        if (field == nullptr || (field->kind == kind::LIST ? field->elementKind : field->kind) != kind::ASSET) {
            return false;
        }
    }
    auto [found, first] = mLiveAssets.try_emplace(slot);
    auto &live = found->second;
    live.reserve(ids.size());
    if (first) {
        // The creation pass already requested these. Retain the live snapshot even on a match:
        // subsequent writes to the saved fields must not replace the instance's current values.
        visit_stored_assets(*script, *info, [&](const auto &, const auto &field, core::uuid id) {
            live.push_back({field.hash, id});
        });
    }
    bool same = live.size() == ids.size();
    for (usize i = 0; same && i < ids.size(); ++i) {
        same = live[i].hash == fields[i] && live[i].id == core::uuid(ids[i].high, ids[i].low);
    }
    if (same) {
        return true;
    }
    live.clear();
    for (usize i = 0; i < ids.size(); ++i) {
        live.push_back({fields[i], core::uuid(ids[i].high, ids[i].low)});
    }
    ++mAssetRevision;
    return true;
}

void script_runtime::visit_asset_fields(
  u32 handle,
  const std::function<void(const script_class_info &, const script_field_info &, core::uuid)> &visit,
  bool creatingOnly
) const {
    std::shared_ptr<const script_set> parsed = {};
    if (detail::is_parsed_set(handle)) {
        parsed = detail::find_parsed_set(handle);
    }
    const script_set *set = parsed != nullptr ? parsed.get() : mStore.find(handle);
    if (set == nullptr) {
        return;
    }
    for (const script_entry &script : set->entries) {
        if (creatingOnly && script.is_live()) {
            continue;
        }
        const script_class_info *info = mClasses.find(script.classHash);
        if (info == nullptr) {
            continue;
        }
        if (script.is_live() && !set->owner.is_null()) {
            const auto live = mLiveAssets.find(script.managedSlot);
            if (live != mLiveAssets.end()) {
                for (const auto &value : live->second) {
                    if (const auto *field = info->find_field(value.hash); field != nullptr) {
                        visit(*info, *field, value.id);
                    }
                }
                continue;    // even an empty set overrides the saved defaults
            }
        }
        visit_stored_assets(script, *info, visit);
    }
}

void script_runtime::write_set_json(u32 handle, core::json::writer &out) {
    out.begin_object();
    out.key("scripts");
    out.begin_array();
    if (detail::is_parsed_set(handle)) {
        // An importer can also write here. The main thread joins the import, so its workers can
        // read the active class names. No store, managed fields or host calls on that path.
        if (const auto parsed = detail::find_parsed_set(handle)) {
            write_set_entries_json(*parsed, out);
        }
    } else if (script_set *set = mStore.find(handle)) {
        for (script_entry &entryValue : set->entries) {
            refresh_live_fields(entryValue);
        }
        write_set_entries_json(*set, out);
    }
    out.end_array();
    out.end_object();
}

core::result<u32> script_runtime::read_set_json(u32 handle, const core::json::value &in) {
    if (detail::is_parsed_set(handle) || !core::jobs::is_main_thread()) {
        return detail::read_parsed_set(handle, in);
    }
    if (!in.is_object() || !in["scripts"].is_array()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "script_component JSON must be {\"scripts\":[...]}");
    }
    u32 target = handle;
    const bool created = mStore.find(target) == nullptr;
    if (created) {
        target = mStore.create_set(ecs::NULL_ENTITY);
    }
    const core::result<void> replaced = replace_set_entries(target, in);
    if (!replaced.has_value()) {
        if (created) {
            static_cast<void>(mStore.free_set(target));
        }
        return replaced.get_error();
    }
    return target;
}

void script_runtime::remap_set_entities(u32 handle, const ecs::entity_remap &map) {
    script_set *set = mStore.find(handle);
    if (set == nullptr) {
        return;
    }
    const auto remap = [&map](ecs::entity value) -> ecs::entity {
        return map.remap_reference(value);
    };
    for (script_entry &entryValue : set->entries) {
        if (!remap_entry_entities(entryValue, remap, map.loads_file_references())) {
            continue;
        }
        if (map.comparing()) {
            // Losing a class marks its live links. Once the target dies, the copy holds zero just
            // like a prefab that never needed a mark. Keep all marks in the actual script and file.
            const auto zero = [](const core::json::value &item) {
                return item.is_integer() && item.as_u64(1) == ecs::NULL_ENTITY.to_u64();
            };
            std::erase_if(entryValue.entityFields, [&](const std::string &name) {
                const auto value = entryValue.fields.root()[name];
                return zero(value) || (value.is_array() && value.size() != 0 &&
                  std::all_of(value.begin(), value.end(), zero));
            });
        }
        if (!entryValue.is_live()) {
            continue;
        }
        const core::result<void> applied = apply_entry_fields(entryValue, entryValue.fields.root());
        if (!applied.has_value()) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "remap_set_entities: {}", applied.get_error());
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Internals

bool script_runtime::is_ready() const noexcept {
    return mStatus == script_host_status::READY && mHost->status() == script_host_status::READY;
}

core::result<void> script_runtime::reload_internal(const std::filesystem::path &assemblyPath) {
    if (!is_ready()) {
        return core::make_error(scripting_error::NOT_INITIALISED, "load_game_assembly without a ready runtime");
    }
    // A gated run loads no code after startup (docs/CONVENTIONS.md section 9), and this load goes through the hostfxr
    // that startup already admitted, where runtime_loading::admit() never sees it: the gate is asked here, so a
    // Distribution game has no managed hot reload once it is running (#222). Development and
    // Debug builds do not enforce the gate and reload as before.
    if (core::runtime_loading::is_enforced() && !core::runtime_loading::is_startup_window_open()) {
        return core::make_error(
          scripting_error::NOT_SUPPORTED,
          "'{}' was not loaded: a Distribution game loads no managed code after startup, so hot reload is off",
          detail::path_to_utf8(assemblyPath)
        );
    }
    if (mLoadCheck) {
        CONJURE_TRY(mLoadCheck(assemblyPath));
    }
    const conjure_managed_api &managed = mHost->managed_api();
    finish_pending_script_work();

    // 1. New load context; classes go to the staging registry. Failure changes nothing.
    mClasses.begin_staging();
    const std::string utf8Path = detail::path_to_utf8(assemblyPath);
    i32 loaded = 0;
    {
        const game_code_scope game(mGameCodeDepth);   // an assembly may run code as it is loaded
        loaded = managed.load_game_assembly(utf8Path.c_str(), static_cast<i32>(utf8Path.size()));
    }
    if (loaded != 0) {
        mClasses.discard_staging();
        return core::make_error(
          scripting_error::ASSEMBLY_LOAD_FAILED,
          "'{}' did not load (managed status {})",
          utf8Path,
          loaded
        );
    }

    swap_to_staged_classes();
    mAssemblyLoaded = true;
    mAssemblyPath = assemblyPath;
    if (mMode == script_mode::PLAY) {
        adopt_world_sets(true);
        flush_pending();
    }
    // A schema swap can remove fields even when it creates no instances. Drop the old holds
    // before reload observers can collect assets.
    if (on_late_writes.is_bound()) {
        on_late_writes();
    }

    // 6. Observers (editor inspectors).
    CONJURE_LOG_INFO(LOG_SCRIPTING, "game assembly '{}' loaded: {} class(es)", utf8Path, mClasses.size());
    if (on_reloaded.is_bound()) {
        on_reloaded();
    }
    return core::result<void>::success();
}

void script_runtime::set_load_check(std::function<core::result<void>(const std::filesystem::path &)> check) {
    mLoadCheck = std::move(check);
}

void script_runtime::unload_game_assembly() {
    if (!is_ready() || !mAssemblyLoaded) {
        return;
    }
    finish_pending_script_work();
    mClasses.begin_staging();   // and nothing is staged
    swap_to_staged_classes();
    mAssemblyLoaded = false;
    mAssemblyPath.clear();
    CONJURE_LOG_INFO(LOG_SCRIPTING, "the game assembly was unloaded");
    if (on_reloaded.is_bound()) {
        on_reloaded();
    }
}

void script_runtime::finish_pending_script_work() {
    // Destroys requested earlier in the frame (native entity destroys, Entity.Destroy) run now, with
    // OnDestroy and on the assembly that created the instances: a slot detached from its entry would
    // otherwise survive step 3 and keep the retired load context alive.
    process_pending_destroys();
    // Activity changes recorded earlier in the frame take effect the same way, on the instances that saw them: the
    // recreated instances read their entity's tags, so a change still pending here would never reach a script
    // (no OnDisable before it stops updating, or no OnEnable before it updates again).
    process_activity_changes();
}

void script_runtime::swap_to_staged_classes() {
    // 2. Live fields into the JSON with the active schema; 3. destroy without OnDestroy.
    std::vector<i32> slots = {};
    mStore.for_each_set([&](u32, script_set &set) {
        for (script_entry &entryValue : set.entries) {
            if (entryValue.is_live()) {
                refresh_live_fields(entryValue);
                slots.push_back(entryValue.managedSlot);
            }
            keep_what_the_reload_drops(entryValue);
        }
    });
    mPendingCreates.clear();
    destroy_slots(slots, false);

    // 4. Unload the previous context (bounded on the managed side); a leak is a WARN.
    if (mAssemblyLoaded) {
        const i32 unloaded = mHost->managed_api().unload_game_assembly();
        if (unloaded != 0) {
            ++mZombieAssemblies;
            CONJURE_LOG_WARN(
              LOG_SCRIPTING,
              "the previous game assembly load context did not unload ({} zombie(s)); usual culprits: statics, "
              "timers, running threads",
              mZombieAssemblies
            );
        }
        ++mReloadCount;
    }

    // 5. Swap registries and recreate with the new schema. OnCreate runs once per entity lifetime: an entry
    // whose OnCreate returned is recreated with OnReload instead, and OnStart does not run again either; an entry
    // whose create was still queued, or whose OnCreate threw, runs OnCreate. The fault badges belong to the
    // destroyed instances: the managed DisabledMask starts clean, so does the flag.
    mClasses.commit_staging();
    ++mAssetRevision;
    mClassCallbacks = 0;
    for (const script_class_info &info : mClasses.classes()) {
        mClassCallbacks = static_cast<u16>(mClassCallbacks | info.callbackMask);
    }
    mWarnedMissingClasses.clear();
    mWarnedMirrorNames.clear();         // a still-wrong mirror of the new assembly is reported again
    mStore.for_each_set([this](u32, script_set &set) {
        for (script_entry &entryValue : set.entries) {
            entryValue.flags &= ~script_entry_flags::FAULTED;
            if (entryValue.pendingFileFields.has_value()) {
                const auto *info = mClasses.find(entryValue.classHash);
                if (info != nullptr) {
                    resolve_untyped_file_fields(entryValue, *info);
                }
            }
        }
    });
}

void script_runtime::queue_create(script_entry_id id) {
    const auto duplicate = std::find_if(mPendingCreates.begin(), mPendingCreates.end(), [id](const pending_create &p) {
        return p.id == id;
    });
    if (duplicate != mPendingCreates.end()) {
        return;
    }
    pending_create pending = {};
    pending.id = id;
    mPendingCreates.push_back(pending);
}

void script_runtime::queue_creates_of_set(u32 handle) {
    const script_set *set = mStore.find(handle);
    if (set == nullptr || set->owner.is_null()) {
        return;
    }
    for (usize index = 0; index < set->entries.size(); ++index) {
        if (set->entries[index].is_live()) {
            continue;
        }
        script_entry_id id = {};
        id.setHandle = handle;
        id.entryIndex = static_cast<u8>(index);
        queue_create(id);
    }
}

void script_runtime::adopt_world_sets(bool queueCreates, bool beginningPlay) {
    ++mAssetRevision;
    if (mWorld == nullptr || !mScriptComponentId.is_valid()) {
        return;
    }
    // Only the attached world's components take part: sets of a detached world (an editor's edit copy
    // while its play copy runs, 03_scripting.md 11) keep their JSON and get no instances.
    ecs::query_desc desc = {};
    desc.with.set(mScriptComponentId);
    std::vector<u32> handles = {};
    mWorld->create_query(desc).for_each_chunk([&](ecs::chunk_view &view) {
        const std::span<const ecs::entity> entities = view.entities();
        auto *components = static_cast<script_component *>(view.column_data(mScriptComponentId, true));
        if (components == nullptr) {
            return;
        }
        for (u32 row = 0; row < view.count(); ++row) {
            script_set *set = mStore.find(components[row].setHandle);
            if (set == nullptr) {
                // A component that arrived while this runtime was not observing (copied world): a fresh set,
                // exactly as the ADDED observer would have made.
                components[row].setHandle = mStore.create_set(entities[row]);
            } else {
                set->owner = entities[row];
                if (beginningPlay) {
                    for (usize index = 0; index < set->entries.size(); ++index) {
                        set->entries[index].playIndex = static_cast<u8>(index);
                    }
                }
            }
            handles.push_back(components[row].setHandle);
        }
    });
    if (!queueCreates) {
        return;
    }
    for (const u32 handle : handles) {
        queue_creates_of_set(handle);
    }
}

void script_runtime::enter_phase(script_phase phase) noexcept {
    mCurrentPhase = phase;
    mFrameBlock->current_phase = static_cast<uint8_t>(phase);
}

void script_runtime::leave_phase() noexcept {
    mCurrentPhase = script_phase::COUNT;
    mFrameBlock->current_phase = static_cast<uint8_t>(script_phase::COUNT);
}

void script_runtime::refresh_pending_time_scale() {
    if (mTimeScaleSource) {
        mFrameBlock->pending_time_scale = mTimeScaleSource();
    }
}

void script_runtime::process_pending_destroys() {
    const std::vector<i32> detached = std::exchange(mPendingDestroySlots, {});
    if (!detached.empty()) {
        destroy_slots(detached, true);
    }

    const std::vector<ecs::entity> entities = std::exchange(mPendingEntityDestroys, {});
    for (const ecs::entity target : entities) {
        if (mWorld == nullptr || !mWorld->is_alive(target)) {
            continue;
        }
        std::vector<i32> slots = {};
        const script_component *component = std::as_const(*mWorld).get<script_component>(target);
        const script_set *set = component == nullptr ? nullptr : mStore.find(component->setHandle);
        if (set != nullptr) {
            for (const script_entry &entryValue : set->entries) {
                if (entryValue.is_live()) {
                    slots.push_back(entryValue.managedSlot);
                }
            }
        }
        // OnDestroy with the entity alive (03_scripting.md 3.4); the slots are unmapped before the entity
        // goes so the REMOVED observer finds nothing left to defer.
        destroy_slots(slots, true);
        static_cast<void>(mWorld->destroy_entity(target));
    }
}

void script_runtime::process_pending_creates(bool &firstBatch) {
    if (mPendingCreates.empty()) {
        return;
    }
    const std::vector<pending_create> pending = std::exchange(mPendingCreates, {});
    if (!is_ready()) {
        return;
    }
    std::vector<script_entry_id> ids = {};
    std::vector<conjure_create_request> requests = {};
    ids.reserve(pending.size());
    requests.reserve(pending.size());
    for (const pending_create &item : pending) {
        script_entry *entryValue = mStore.find_entry(item.id);
        const script_set *set = mStore.find(item.id.setHandle);
        if (entryValue == nullptr || set == nullptr || entryValue->is_live()) {
            continue;
        }
        const script_class_info *info = mClasses.find(entryValue->classHash);
        if (info == nullptr) {
            entryValue->flags |= script_entry_flags::CLASS_MISSING;
            // A null host without an assembly stands in for a missing .NET, which start-up warned about once: no
            // assembly can bring the class here.
            if (mAssemblyLoaded || mHost->backend() != script_backend::NULL_HOST) {
                warn_missing_class_once(*entryValue, set->owner);
            }
            continue;
        }
        entryValue->flags &= ~script_entry_flags::CLASS_MISSING;

        const core::result<usize> measured = json_to_blob(*info, entryValue->fields.root(), {});
        if (!measured.has_value()) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "fields of '{}' not encodable: {}", info->fullName, measured.get_error());
            continue;
        }
        const std::span<u8> blob = mScratch.allocate_span<u8>(measured.value());
        if (blob.size() != measured.value()) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "out of scratch memory while creating '{}'", info->fullName);
            continue;
        }
        static_cast<void>(json_to_blob(*info, entryValue->fields.root(), blob));

        conjure_create_request request = {};
        request.entity = set->owner.to_u64();
        request.class_hash = entryValue->classHash;
        request.fields = blob.data();
        request.fields_size = static_cast<int32_t>(blob.size());
        request.flags = 0;
        if (entryValue->has_flag(script_entry_flags::STARTED)) {
            request.flags |= CREATE_FLAG_ALREADY_STARTED;
        }
        if (entryValue->has_flag(script_entry_flags::CREATED)) {
            request.flags |= CREATE_FLAG_ALREADY_CREATED;
        }
        // The instance starts in its entity's current state; a change OnCreate makes is recorded and processed
        // after this batch, against the INACTIVE flag the request sets below.
        if (!is_entity_active(set->owner) || entryValue->has_flag(script_entry_flags::SWITCHED_OFF)) {
            request.flags |= CREATE_FLAG_INACTIVE;
        }
        request.out_slot = INVALID_SLOT;
        requests.push_back(request);
        ids.push_back(item.id);
    }

    if (!requests.empty()) {
        if (before_create_instances.is_bound()) {
            before_create_instances(ids, firstBatch);
            firstBatch = false;
        }
        const auto outerRequests = std::exchange(mCreatingRequests, std::span<const conjure_create_request>(requests));
        const auto outerEntries = std::exchange(mCreatingEntries, std::span<const script_entry_id>(ids));
        const i32 created = mHost->managed_api().create_instances(requests.data(), static_cast<i32>(requests.size()));
        mCreatingRequests = outerRequests;
        mCreatingEntries = outerEntries;
        if (created < 0) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "create_instances returned {}", created);
        }
        for (usize index = 0; index < requests.size(); ++index) {
            const i32 slot = requests[index].out_slot;
            if (slot < 0) {
                CONJURE_LOG_WARN(LOG_SCRIPTING, "no instance created for class {:#018x}", requests[index].class_hash);
                continue;
            }
            // OnCreate may have destroyed the entity (its own or another of the batch) or replaced the
            // set's entries: an instance whose entry is gone is destroyed by the next flush iteration
            // instead of living on, unreachable from native, on a dead entity.
            script_entry *entryValue = mStore.find_entry(ids[index]);
            if (entryValue == nullptr || entryValue->is_live() || entryValue->classHash != requests[index].class_hash) {
                mPendingDestroySlots.push_back(slot);
                continue;
            }
            mStore.map_slot(slot, ids[index]);
            // OnCreate completed (or OnReload ran on an entry whose OnCreate had): a hot reload recreates this entry
            // with OnReload instead. An OnCreate that threw takes the flag back below.
            entryValue->flags |= script_entry_flags::CREATED;
            if ((requests[index].flags & CREATE_FLAG_INACTIVE) != 0) {
                entryValue->flags |= script_entry_flags::INACTIVE;
            } else {
                entryValue->flags &= ~script_entry_flags::INACTIVE;
            }
        }
        for (const faulted_slot &faulted : mFaultedBeforeMapped) {
            const std::optional<script_entry_id> faultedId = mStore.resolve_slot(faulted.slot);
            script_entry *entryValue = faultedId.has_value() ? mStore.find_entry(*faultedId) : nullptr;
            if (entryValue != nullptr) {
                entryValue->flags |= script_entry_flags::FAULTED;
                if (faulted.callback == script_callback::CREATE) {
                    // An OnCreate that threw did not complete (owner ruling, OWN-RELOAD): once the author fixed it,
                    // the reload runs OnCreate once more, and OnReload only follows an OnCreate that returned.
                    entryValue->flags &= ~script_entry_flags::CREATED;
                }
                log_faulted(faulted.slot, faulted.callback, *entryValue);
            }
        }
        mFaultedBeforeMapped.clear();
        // A scope OnCreate left open would lock the world against the destroys of the next iteration.
        force_close_query_scopes();
    }
    mScratch.reset();
}

void script_runtime::destroy_slots(std::span<const i32> slots, bool callOnDestroy, script_entry_id *lastPlace) {
    if (slots.empty()) {
        return;
    }
    if (is_ready()) {
        const game_code_scope game(mGameCodeDepth);
        const i32 result = mHost->managed_api().destroy_instances(
          slots.data(),
          static_cast<i32>(slots.size()),
          callOnDestroy ? 1 : 0
        );
        if (result < 0) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "destroy_instances returned {}", result);
        }
        force_close_query_scopes();
    }
    for (const i32 slot : slots) {
        if (lastPlace != nullptr) {
            *lastPlace = mStore.resolve_slot(slot).value_or(script_entry_id{});
        }
        if (mLiveAssets.erase(slot) != 0) {
            ++mAssetRevision;
        }
        mStore.unmap_slot(slot);
    }
}

void script_runtime::refresh_live_fields(script_entry &entryValue) {
    if (!entryValue.is_live() || !is_ready()) {
        return;
    }
    const script_class_info *info = mClasses.find(entryValue.classHash);
    if (info == nullptr) {
        return;
    }
    const conjure_managed_api &managed = mHost->managed_api();
    const i32 slot = entryValue.managedSlot;
    i32 needed = managed.collect_fields(slot, mBlobBuffer.data(), static_cast<i32>(mBlobBuffer.size()));
    if (needed < 0) {
        CONJURE_LOG_WARN(LOG_SCRIPTING, "collect_fields(slot {}) returned {}", entryValue.managedSlot, needed);
        return;
    }
    if (static_cast<usize>(needed) > mBlobBuffer.size()) {
        mBlobBuffer.resize(static_cast<usize>(needed));
        needed = managed.collect_fields(slot, mBlobBuffer.data(), static_cast<i32>(mBlobBuffer.size()));
        if (needed < 0 || static_cast<usize>(needed) > mBlobBuffer.size()) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "collect_fields(slot {}) retry returned {}", slot, needed);
            return;
        }
    }
    const std::span<const u8> blob(mBlobBuffer.data(), static_cast<usize>(needed));
    core::result<core::json::document> decoded = blob_to_json(*info, blob);
    if (!decoded.has_value()) {
        CONJURE_LOG_WARN(LOG_SCRIPTING, "fields of '{}' not decodable: {}", info->fullName, decoded.get_error());
        return;
    }
    // Before the first asset report, the stored fields still serve as its comparison list. An
    // Inspector read can replace them first, so record any asset change while the old values exist.
    bool checkAssets = !mLiveAssets.contains(slot);
    for (const core::json::member member : decoded.value().root().members()) {
        if (checkAssets) {
            using kind = script_field_kind;
            const auto *field = info->find_field(member.key);
            if (field != nullptr && (field->kind == kind::LIST ? field->elementKind : field->kind) == kind::ASSET &&
                field_value(*field, entryValue.fields.root()[member.key]) != member.item) {
                ++mAssetRevision;
                checkAssets = false;
            }
        }
        entryValue.fields.set(member.key, member.item);
    }
}

core::result<void> script_runtime::apply_entry_fields(script_entry &entryValue, const core::json::value &fields) {
    const script_class_info *info = mClasses.find(entryValue.classHash);
    if (info == nullptr) {
        return core::make_error(scripting_error::CLASS_NOT_FOUND, "class {:#018x} is not loaded", entryValue.classHash);
    }
    return apply_entry_fields_with(entryValue, *info, fields);
}

core::result<void> script_runtime::apply_entry_fields_with(
  script_entry &entryValue,
  const script_class_info &info,
  const core::json::value &fields
) {
    if (!entryValue.is_live() || !is_ready()) {
        return core::result<void>::success();
    }
    CONJURE_TRY_ASSIGN(const usize needed, json_to_blob(info, fields, {}));
    if (needed > mBlobBuffer.size()) {
        mBlobBuffer.resize(needed);
    }
    const std::span<u8> blob(mBlobBuffer.data(), needed);
    CONJURE_TRY(json_to_blob(info, fields, blob));
    const i32 result = mHost->managed_api().apply_fields(entryValue.managedSlot, blob.data(), static_cast<i32>(needed));
    if (result < 0) {
        return core::make_error(
          scripting_error::INSTANCE_NOT_FOUND,
          "apply_fields(slot {}) returned {}",
          entryValue.managedSlot,
          result
        );
    }
    return core::result<void>::success();
}

void script_runtime::mark_started_entries() {
    mStore.for_each_set([this](u32, script_set &set) {
        for (script_entry &entryValue : set.entries) {
            // A live entry without CREATED is one whose OnCreate threw: the managed guard disabled every callback,
            // so its OnStart is never attempted, and the OnCreate a reload runs again is followed by OnStart. An
            // inactive instance attempts OnStart after its first activation (managed keeps it out of the pending
            // starts until then), so it is not marked either.
            // Test all three bits together. An already started instance needs no more writes.
            using flags = script_entry_flags;
            const auto state = entryValue.flags & (flags::CREATED | flags::INACTIVE | flags::STARTED);
            if (entryValue.is_live() && state == flags::CREATED) {
                entryValue.flags |= script_entry_flags::STARTED;
                mDispatchedStart = true;
            }
        }
    });
}

void script_runtime::register_activity_observers() {
    if (mWorld == nullptr || !mActivityObservers.empty()) {
        return;
    }
    const auto record = [this](ecs::world &owner, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
        note_activity_change(owner, target);
    };
    for (const ecs::component_id tag : mActivityTags) {
        mActivityObservers.push_back(mWorld->observe(tag, ecs::component_event::ADDED, record));
        mActivityObservers.push_back(mWorld->observe(tag, ecs::component_event::REMOVED, record));
    }
}

void script_runtime::recheck_live_entities() {
    if (mMode != script_mode::PLAY || !is_ready() || mWorld == nullptr) {
        return;
    }
    // Every entity with a live instance is checked at the next processing point, which calls set_active only for
    // the instances whose state differs from their entity's tags.
    mStore.for_each_set([this](u32, script_set &set) {
        for (const script_entry &entryValue : set.entries) {
            if (entryValue.is_live()) {
                mActivityChanges.push_back(set.owner);
                return;
            }
        }
    });
}

void script_runtime::unregister_activity_observers() {
    if (mWorld != nullptr) {
        for (const ecs::observer_id observer : mActivityObservers) {
            mWorld->unobserve(observer);
        }
    }
    mActivityObservers.clear();
}

void script_runtime::note_activity_change(const ecs::world &owner, ecs::entity entity) {
    // Only recorded: the managed calls happen at the processing points, never inside a world flush. Outside PLAY
    // nothing is recorded, so EDIT mode and scene loads before Play cost nothing and the list cannot grow.
    if (mMode != script_mode::PLAY || !is_ready() || !mScriptComponentId.is_valid()) {
        return;
    }
    if (!owner.has_raw(entity, mScriptComponentId)) {
        return;
    }
    mActivityChanges.push_back(entity);
}

void script_runtime::process_activity_changes() {
    // Not re-entrant: managed set_active below reads the slot batches, so a call from inside its OnDisable or OnEnable
    // (through a set replace) leaves what it would process to the next processing point.
    if (mActivityChanges.empty() || mProcessingActivity) {
        return;
    }
    if (!is_ready() || mWorld == nullptr || mMode != script_mode::PLAY) {
        mActivityChanges.clear();
        return;
    }
    // Swapped out: OnDisable and OnEnable may change activity again, which records into the emptied list and is
    // processed by the next call.
    std::swap(mActivityChanges, mActivityProcessing);
    mActivitySlotsOff.clear();
    mActivitySlotsOn.clear();
    for (const ecs::entity target : mActivityProcessing) {
        const script_component *component =
          mWorld->is_alive(target) ? std::as_const(*mWorld).get<script_component>(target) : nullptr;
        script_set *set = component == nullptr ? nullptr : mStore.find(component->setHandle);
        if (set == nullptr) {
            continue;
        }
        const bool entityOff = !is_entity_active(target);
        for (script_entry &entryValue : set->entries) {
            const bool inactive = entityOff || entryValue.has_flag(script_entry_flags::SWITCHED_OFF);
            // An entry without an instance takes its state when it is created; a repeated record of the same
            // entity finds the flag already matching.
            if (!entryValue.is_live() || entryValue.has_flag(script_entry_flags::INACTIVE) == inactive) {
                continue;
            }
            if (inactive) {
                entryValue.flags |= script_entry_flags::INACTIVE;
                mActivitySlotsOff.push_back(entryValue.managedSlot);
            } else {
                entryValue.flags &= ~script_entry_flags::INACTIVE;
                mActivitySlotsOn.push_back(entryValue.managedSlot);
            }
        }
    }
    mActivityProcessing.clear();

    // The flags were updated before managed code runs: OnDisable and OnEnable may add, remove or destroy scripts.
    const conjure_managed_api &managed = mHost->managed_api();
    const game_code_scope game(mGameCodeDepth);
    mProcessingActivity = true;
    if (!mActivitySlotsOff.empty()) {
        const i32 result = managed.set_active(mActivitySlotsOff.data(), static_cast<i32>(mActivitySlotsOff.size()), 0);
        if (result < 0) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "set_active(inactive) returned {}", result);
        }
    }
    if (!mActivitySlotsOn.empty()) {
        const i32 result = managed.set_active(mActivitySlotsOn.data(), static_cast<i32>(mActivitySlotsOn.size()), 1);
        if (result < 0) {
            CONJURE_LOG_WARN(LOG_SCRIPTING, "set_active(active) returned {}", result);
        }
    }
    mProcessingActivity = false;
    if (!mActivitySlotsOff.empty() || !mActivitySlotsOn.empty()) {
        // A scope OnDisable or OnEnable left open would lock the world against what follows.
        force_close_query_scopes();
    }
}

ecs::query &script_runtime::cached_query(const query_cache_key &key, const ecs::query_desc &desc) {
    const auto found = mQueryCache.find(key);
    if (found != mQueryCache.end()) {
        return found->second;
    }
    // First scope over this set: the query's matches fill on its first refresh and grow only with new
    // archetypes afterwards, so this is the one allocation the set ever costs.
    return mQueryCache.try_emplace(key, *mWorld, desc).first->second;
}

std::unique_ptr<script_runtime::query_scope_state> script_runtime::take_scope_state(usize chunkCount) {
    if (mFreeQueryScopes.empty()) {
        return std::make_unique<query_scope_state>();
    }

    // Best fit, not last-in first-out: the free state with the smallest capacity that still holds every chunk
    // view, so a spilled buffer keeps serving the large scope while the small scopes take the inline-only ones
    // whatever order the scopes were closed in. When none fits, the largest spills (once per size step).
    auto chosen = mFreeQueryScopes.begin();
    for (auto candidate = mFreeQueryScopes.begin() + 1; candidate != mFreeQueryScopes.end(); ++candidate) {
        const usize chosenCapacity = (*chosen)->chunks.capacity();
        const usize candidateCapacity = (*candidate)->chunks.capacity();
        const bool chosenFits = chosenCapacity >= chunkCount;
        const bool candidateFits = candidateCapacity >= chunkCount;
        if (candidateFits != chosenFits) {
            if (candidateFits) {
                chosen = candidate;
            }
            continue;
        }
        // Both fit: the tighter one. Neither fits: the one that needs the smaller spill.
        const bool tighterFit = candidateFits && candidateCapacity < chosenCapacity;
        const bool smallerSpill = !candidateFits && candidateCapacity > chosenCapacity;
        if (tighterFit || smallerSpill) {
            chosen = candidate;
        }
    }
    std::unique_ptr<query_scope_state> state = std::move(*chosen);
    mFreeQueryScopes.erase(chosen);                     // erase keeps the capacity: no allocation on the path
    return state;
}

void script_runtime::force_close_query_scopes() {
    while (!mQueryScopes.empty()) {
        CONJURE_LOG_WARN(
          LOG_SCRIPTING,
          "query scope {} was left open at the end of {}; force-closed (dispose ComponentQuery with 'using')",
          mQueryScopes.back()->id,
          mCurrentPhase == script_phase::COUNT ? std::string_view("the managed call") : to_string(mCurrentPhase)
        );
        end_query_scope(mQueryScopes.back()->id);
    }
}

void script_runtime::flush_deferred_commands() {
    if (mDeferredCommands == nullptr || mWorld == nullptr || mWorld->is_locked()) {
        return;
    }
    // The flush consumes every recorded script_component add: a waiting set is adopted, or freed by its destruct op.
    mPendingLockedSets.clear();
    mLockedAdds.clear();
    if (!mDeferredCommands->empty()) {
        const ecs::flush_report report = mWorld->flush(*mDeferredCommands);
        if (report.skipped > 0) {
            CONJURE_LOG_DEBUG(
              LOG_SCRIPTING,
              "deferred requests: {} applied, {} skipped",
              report.applied,
              report.skipped
            );
        }
    }
    settle_deferred_reservations();
}

void script_runtime::settle_deferred_reservations() {
    if (mDeferredReserved.empty()) {
        return;
    }
    for (auto &[entity, reservation] : mDeferredReserved) {
        const bool alive = mWorld->is_alive(entity);
        if (!alive) {
            // A destroy won and the flush handed the id back through world::release_reserved, which fires no
            // destroyed observer: the name entity_create gave the id goes here, or it would stay for good.
            mEntityNames.erase(entity);
        }
        if (reservation.scriptSet == INVALID_SET_HANDLE) {
            continue;
        }
        // Not adopted by on_component_added: the id is dead (a destroy won), or it already held a script_component
        // when the flush reached the recorded one (an instantiation root whose archive carries scripts), whose
        // set then takes the staged entries after its own.
        const u32 staged = std::exchange(reservation.scriptSet, INVALID_SET_HANDLE);
        const script_component *component = alive ? std::as_const(*mWorld).get<script_component>(entity) : nullptr;
        script_set *stagedSet = mStore.find(staged);
        if (component != nullptr && stagedSet != nullptr && mStore.contains(component->setHandle)) {
            core::small_vector<script_entry, 2> entries = std::move(stagedSet->entries);
            for (script_entry &entryValue : entries) {
                const auto *existing = mStore.find(component->setHandle);
                if (script_set::contains_class(existing->entries, entryValue.classHash)) {
                    const auto *type = mClasses.find(entryValue.classHash);
                    const auto name = entity_name(entity);
                    core::log_label object = ecs::message_label(*mWorld, entity);
                    if (!name.empty()) {
                        object.text = name;
                    }
                    const auto script = type != nullptr ? type->fullName : entryValue.className;
                    CONJURE_LOG_ERROR(
                      LOG_SCRIPTING,
                      "'{}' already has the script '{}'. The staged script was dropped.",
                      object,
                      script.empty() ? std::format("{:#018x}", entryValue.classHash) : script
                    );
                    continue;
                }
                const script_entry_id id = mStore.add_entry(component->setHandle, std::move(entryValue), mWorld);
                if (!id.is_valid()) {
                    CONJURE_LOG_WARN(
                      LOG_SCRIPTING,
                      "add_script on {}: its set reached {} scripts at the flush; a staged script was dropped",
                      ecs::message_label(*mWorld, entity),
                      MAX_SCRIPTS_PER_ENTITY
                    );
                    continue;
                }
                ++mAssetRevision;
                if (mMode == script_mode::PLAY) {
                    queue_create(id);
                }
            }
        }
        mStore.free_set(staged);
    }
    mDeferredReserved.clear();
}

void script_runtime::drop_deferred_reservations() {
    for (auto &[entity, reservation] : mDeferredReserved) {
        if (reservation.scriptSet != INVALID_SET_HANDLE) {
            mStore.free_set(reservation.scriptSet);
        }
    }
    mDeferredReserved.clear();
}

script_runtime::deferred_reservation *script_runtime::find_reservation(ecs::entity entity) noexcept {
    const auto found = mDeferredReserved.find(entity);
    return found == mDeferredReserved.end() ? nullptr : &found->second;
}

script_entry_id script_runtime::stage_reserved_script(
  ecs::entity entity,
  deferred_reservation &reservation,
  script_entry entryValue
) {
    if (!mScriptComponentId.is_valid()) {
        return {};
    }
    if (reservation.scriptSet == INVALID_SET_HANDLE) {
        reservation.scriptSet = mStore.create_set(entity);
        if (reservation.scriptSet == INVALID_SET_HANDLE) {
            return {};
        }
    }
    const script_entry_id id = mStore.add_entry(reservation.scriptSet, std::move(entryValue), mWorld);
    if (!id.is_valid()) {
        return {};
    }
    if (!reservation.held.test(mScriptComponentId)) {
        // An empty payload: the flush places the id with a zero handle and the ADDED observer adopts the staged
        // set. On an id that already holds the component then, the add keeps that value and fires nothing, and
        // settle_deferred_reservations appends the staged entries instead.
        deferred_commands().add_raw(entity, mScriptComponentId);
        reservation.held.set(mScriptComponentId);
    }
    return id;
}

void script_runtime::keep_what_the_reload_drops(script_entry &entryValue) const {
    const script_class_info *before = mClasses.find(entryValue.classHash);
    if (before == nullptr) {
        return;
    }
    const script_class_info *after = mClasses.find_staged(entryValue.classHash);
    if (after == nullptr) {
        entryValue.className = before->fullName;
    }
    // The staged fields are sorted by commit_staging alone, so find_field cannot search them yet.
    const auto staysDescribed = [after](const script_field_info &field) {
        return after != nullptr
          && std::any_of(after->fields.begin(), after->fields.end(), [&field](const script_field_info &candidate) {
                 return candidate.hash == field.hash;
             });
    };
    // A null reference needs no mark: it is 0 in every form. Marked, it would tell a prefab instance from its asset.
    // So the marks of the fields the class describes, which may be older than their values, are made anew.
    const auto refers = [](ecs::entity value) {
        return !value.is_null();
    };
    std::erase_if(entryValue.entityFields, [before](const std::string &name) {
        const script_field_info *field = before->find_field(std::string_view(name));
        return field != nullptr && is_entity_field(*field);
    });
    std::vector<std::string> references = {};
    for (const script_field_info &field : before->fields) {
        if (is_entity_field(field) && !staysDescribed(field)
            && holds_entity(entryValue.fields.root()[field.name], refers)) {
            references.push_back(field.name);
        }
    }
    mark_entity_fields(entryValue, references);
}

void script_runtime::warn_missing_class_once(const script_entry &entryValue, ecs::entity owner) {
    const auto warned =
      std::find(mWarnedMissingClasses.begin(), mWarnedMissingClasses.end(), entryValue.classHash);
    if (warned != mWarnedMissingClasses.end()) {
        return;
    }
    mWarnedMissingClasses.push_back(entryValue.classHash);
    const std::string_view name = entity_name(owner);
    core::log_label object = mWorld != nullptr ? ecs::message_label(*mWorld, owner) : core::log_label{};
    object.text = name.empty() ? "unnamed object" : name;
    CONJURE_LOG_WARN(
      LOG_SCRIPTING,
      "On '{}', script class {} is not in the loaded assembly. Its saved values are kept until it returns.",
      object,
      entryValue.className.empty() ? std::format("{:#018x}", entryValue.classHash)
                                   : std::format("'{}'", entryValue.className)
    );
}

void script_runtime::log_faulted(i32 slot, script_callback callback, const script_entry &entryValue) const {
    const script_class_info *info = mClasses.find(entryValue.classHash);
    const std::string_view className = info == nullptr ? std::string_view("?") : std::string_view(info->fullName);
    const std::optional<script_entry_id> id = mStore.resolve_slot(slot);
    const script_set *set = id.has_value() ? mStore.find(id->setHandle) : nullptr;
    const core::log_label owner = set != nullptr && mWorld != nullptr ? ecs::message_label(*mWorld, set->owner) :
      core::log_label{.text = "?"};
    if (callback == script_callback::CREATE || callback == script_callback::RELOAD) {
        // The managed guard disables every callback of an instance whose OnCreate or OnReload threw, on the
        // first fault.
        CONJURE_LOG_WARN(
          LOG_SCRIPTING,
          "{} of '{}' on entity {} threw: every callback of the instance is disabled",
          callback == script_callback::CREATE ? std::string_view("OnCreate") : std::string_view("OnReload"),
          className,
          owner
        );
        return;
    }
    CONJURE_LOG_WARN(
      LOG_SCRIPTING,
      "{} of '{}' on entity {} disabled after three consecutive faults",
      to_string(callback),
      className,
      owner
    );
}

bool script_runtime::remap_entry_entities(
  script_entry &entryValue,
  const std::function<ecs::entity(ecs::entity)> &remap,
  bool fromFile
) {
    const script_class_info *info = mClasses.find(entryValue.classHash);
    // Only an archive marks its references. Once they are real ids nothing tells them from other numbers, so the
    // fields are remembered here, before the first rewrite.
    mark_entity_fields(entryValue, find_archive_references(info, entryValue.fields.root()));
    if (fromFile && info == nullptr) {
        remember_untyped_file_fields(entryValue);
    }
    if (info == nullptr && entryValue.entityFields.empty()) {
        return false;
    }
    if (info != nullptr) {
        entryValue.fields = remap_entity_fields_json(*info, entryValue.fields.root(), remap);
    }
    if (!entryValue.entityFields.empty()) {
        entryValue.fields =
          remap_marked_entity_fields_json(info, entryValue.entityFields, entryValue.fields.root(), remap);
    }
    return true;
}

void script_runtime::write_set_entries_json(const script_set &set, core::json::writer &out) {
    for (const script_entry &entryValue : set.entries) {
        const script_class_info *info = mClasses.find(entryValue.classHash);
        out.begin_object();
        out.key("class");
        out.value(std::string_view(info == nullptr ? entryValue.className : info->fullName));
        out.key("hash");
        out.value(entryValue.classHash);
        if (entryValue.has_flag(script_entry_flags::SWITCHED_OFF)) {
            out.key("enabled");
            out.value(false);
        }
        if (entryValue.has_flag(script_entry_flags::STARTED)) {
            out.key("started");
            out.value(true);
        }
        // OnCreate runs once per entity lifetime: a snapshot restore or a set made anew from this JSON must
        // give a new instance OnReload, not replay OnCreate (the blue coin's chime, OWN-RELOAD).
        if (entryValue.has_flag(script_entry_flags::CREATED)) {
            out.key("created");
            out.value(true);
        }
        const std::vector<std::string> entityFields = listed_entity_fields(info, entryValue);
        if (!entityFields.empty()) {
            out.key("entityFields");
            out.begin_array();
            for (const std::string &name : entityFields) {
                out.value(std::string_view(name));
            }
            out.end_array();
        }
        out.key("fields");
        // An edit-time snapshot can still contain the previous writer's widened JSON numbers.
        // Live fields already passed through the typed blob reader. Do not rewrite the source archive.
        std::optional<core::json::document> adjusted = {};
        if (info != nullptr && !entryValue.is_live()) {
            // Match json_to_blob and document::set. Both use the first member with this name.
            // A later duplicate must never replace the value the game reads.
            for (const script_field_info &field : info->fields) {
                const auto current = entryValue.fields.root()[field.name];
                if (!current.is_valid()) {
                    continue;
                }
                const auto number = detail::single_field_json(field, current);
                if (number.has_value()) {
                    if (!adjusted.has_value()) {
                        adjusted.emplace(entryValue.fields);
                    }
                    adjusted->set(field.name, *number);
                }
            }
        }
        const auto &fields = adjusted.has_value() ? *adjusted : entryValue.fields;
        const std::string fieldsText = fields.to_canonical_string();
        out.write_raw_json(fieldsText.empty() ? std::string_view("{}") : std::string_view(fieldsText));
        out.end_object();
    }
}

namespace {

    // The shared decoder has no live state. Only a replacement on the main thread can run callbacks.
    [[nodiscard]] core::result<void> parse_script_entries(
      const core::json::value &in,
      core::small_vector<script_entry, 2> &parsed
    ) {
        if (!in.is_object() || !in["scripts"].is_array()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "expected {\"scripts\":[...]}");
        }

        const core::json::value scripts = in["scripts"];
        std::array<u64, MAX_SCRIPTS_PER_ENTITY> warned = {};
        usize warningCount = 0;
        for (const core::json::value item : scripts) {
            if (!item.is_object()) {
                return core::error(core::error_code::INVALID_ARGUMENT, "every script entry must be an object");
            }
            const std::string_view className = item["class"].as_string();
            const u64 nameHash = className.empty() ? 0 : script_name_hash(className);
            const u64 classHash = stored_script_hash(item);
            if (classHash == 0) {
                return core::error(
                  core::error_code::INVALID_ARGUMENT,
                  "a script entry needs a \"class\" or a \"hash\""
                );
            }
            if (script_set::contains_class(parsed, classHash)) {
                if (std::ranges::find(warned, classHash) == warned.end()) {
                    warned[warningCount++] = classHash;
                    const core::json::value &components = ecs::reading_archive_components();
                    const auto owner = components["conjure.scene.name"]["value"].as_string();
                    const auto id = core::uuid::parse(components["conjure.scene.guid"]["value"].as_string());
                    const auto &first = *std::ranges::find(parsed, classHash, &script_entry::classHash);
                    const auto name = nameHash == classHash ? className : std::string_view(first.className);
                    CONJURE_LOG_WARN(
                      LOG_SCRIPTING,
                      "'{}' has the script '{}' more than once. Only the first copy was loaded.",
                      core::log_label{
                        .text = std::string(owner.empty() ? "<unnamed>" : owner),
                        .subject = {id.value_or(core::uuid{})},
                      },
                      name.empty() ? std::format("{:#018x}", classHash) : std::string(name)
                    );
                }
                continue;
            }
            if (parsed.size() >= MAX_SCRIPTS_PER_ENTITY) {
                CONJURE_LOG_WARN(
                  LOG_SCRIPTING, "more than {} scripts on an entity; extra dropped", MAX_SCRIPTS_PER_ENTITY
                );
                break;
            }
            script_entry entryValue = {};
            entryValue.classHash = classHash;
            if (nameHash == classHash) {
                entryValue.className = std::string(className);
            }
            const core::json::value fieldsValue = item["fields"];
            entryValue.fields =
              fieldsValue.is_object() ? core::json::document::from_value(fieldsValue) : core::json::document::object();
            if (item.contains("enabled") && !item["enabled"].is_bool()) {
                return core::error(core::error_code::INVALID_ARGUMENT, "a script's enabled value must be a boolean");
            }
            if (!item["enabled"].as_bool(true)) {
                entryValue.flags |= script_entry_flags::SWITCHED_OFF;
            }
            if (item["started"].as_bool(false)) {
                entryValue.flags |= script_entry_flags::STARTED;
            }
            // JSON written before "created" existed reads as not created: its OnCreate runs.
            if (item["created"].as_bool(false)) {
                entryValue.flags |= script_entry_flags::CREATED;
            }
            const core::json::value marked = item["entityFields"];
            if (marked.is_valid()) {
                if (!marked.is_array()) {
                    return core::error(
                      core::error_code::INVALID_ARGUMENT,
                      "a script entry's \"entityFields\" must be an array of field names"
                    );
                }
                std::vector<std::string> names = {};
                for (const core::json::value name : marked) {
                    if (!name.is_string() || name.as_string().empty()) {
                        return core::error(
                          core::error_code::INVALID_ARGUMENT,
                          "every name in a script entry's \"entityFields\" must be a non-empty string"
                        );
                    }
                    names.emplace_back(name.as_string());
                }
                entryValue.entityFields = normalised_entity_fields(names);
            }
            parsed.push_back(std::move(entryValue));
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// A live instance that stays when its set is replaced, and the entry of the new list it belongs to.
    /// </summary>
    struct kept_instance {
        i32 slot = INVALID_SLOT;
        usize parsedIndex = 0;
    };

    /// <summary>
    /// The fields a replacement changes on a kept instance: a schema with those fields alone, and their values.
    /// </summary>
    struct live_field_change {
        i32 slot = INVALID_SLOT;
        script_class_info fields = {};
        core::json::document values = core::json::document::object();
    };

    /// <summary>
    /// True when the parsed entry continues the live one. JSON without "created" for a script whose OnCreate ran asks
    /// for a new script: it was written before that key existed, or by hand. An instance whose OnCreate threw has no
    /// such key either and stays as it is.
    /// </summary>
    [[nodiscard]] bool continues_live_entry(const script_entry &live, const script_entry &parsed) noexcept {
        return live.is_live() && live.classHash == parsed.classHash
          && (parsed.has_flag(script_entry_flags::CREATED) || !live.has_flag(script_entry_flags::CREATED));
    }

    /// <summary>
    /// The live instances of 'current' that go on in 'parsed'. The same classes in the same places, as after a changed
    /// value: each stays in its place. Otherwise scripts were added, removed or moved: of several scripts of one class
    /// the one with the same values is the one meant, and what is left goes by order.
    /// </summary>
    [[nodiscard]] std::vector<kept_instance> kept_instances(
      std::span<const script_entry> current,
      std::span<const script_entry> parsed,
      std::optional<u8> restoring
    ) {
        std::vector<kept_instance> kept = {};
        // Equal values cannot tell twins apart. An inverse of a single removal knows
        // which place is coming back, so leave that place free for the new instance.
        if (restoring && *restoring < parsed.size() && current.size() + 1 == parsed.size()) {
            for (usize index = 0; index < current.size(); ++index) {
                const usize place = index < *restoring ? index : index + 1;
                if (continues_live_entry(current[index], parsed[place])) {
                    kept.push_back({.slot = current[index].managedSlot, .parsedIndex = place});
                }
            }
            return kept;
        }
        const bool samePlaces = std::ranges::equal(
          current,
          parsed,
          {},
          &script_entry::classHash,
          &script_entry::classHash
        );
        if (samePlaces) {
            for (usize index = 0; index < parsed.size(); ++index) {
                if (continues_live_entry(current[index], parsed[index])) {
                    kept.push_back({.slot = current[index].managedSlot, .parsedIndex = index});
                }
            }
            return kept;
        }

        std::vector<bool> matched(current.size(), false);
        std::vector<bool> taken(parsed.size(), false);
        for (const bool sameValues : {true, false}) {
            for (usize liveIndex = 0; liveIndex < current.size(); ++liveIndex) {
                const script_entry &live = current[liveIndex];
                for (usize index = 0; index < parsed.size() && !matched[liveIndex]; ++index) {
                    if (taken[index] || !continues_live_entry(live, parsed[index])) {
                        continue;
                    }
                    if (sameValues && !(live.fields == parsed[index].fields)) {
                        continue;
                    }
                    matched[liveIndex] = true;
                    taken[index] = true;
                    kept.push_back({.slot = live.managedSlot, .parsedIndex = index});
                }
            }
        }
        return kept;
    }

    /// <summary>
    /// What 'parsed' changes on the live entry: each field of the class whose value, as a script would read it, is
    /// another one. A field the JSON leaves out has the class default, and so has one with a value of a wrong type,
    /// which is always written so that the warning about it is logged.
    /// </summary>
    [[nodiscard]] live_field_change changed_fields(
      const script_class_info &info,
      const script_entry &live,
      const script_entry &parsed
    ) {
        live_field_change change = {};
        change.slot = live.managedSlot;
        change.fields.hash = info.hash;
        change.fields.fullName = info.fullName;
        for (const script_field_info &field : info.fields) {
            const core::json::value given = parsed.fields.root()[field.name];
            const core::json::value before = field_value(field, live.fields.root()[field.name]);
            const core::json::value after = field_value(field, given);
            const bool fits = !given.is_valid() || is_value_compatible(field.kind, field.elementKind, given);
            if (fits && field_numbers(field, before) == field_numbers(field, after)) {
                continue;
            }
            change.fields.fields.push_back(field);
            if (given.is_valid()) {
                change.values.set(field.name, given);
            }
        }
        return change;
    }
}

std::shared_ptr<const script_set> conjure::scripting::detail::find_parsed_set(u32 handle) {
    return parsed_sets().find(handle);
}

core::result<u32> conjure::scripting::detail::read_parsed_set(u32 handle, const core::json::value &in) {
    auto parsed = std::make_shared<script_set>();
    CONJURE_TRY(parse_script_entries(in, parsed->entries));
    return parsed_sets().publish(handle, std::move(parsed));
}

void conjure::scripting::detail::release_parsed_set(u32 handle) {
    parsed_sets().release(handle);
}

core::result<void> script_runtime::replace_set_entries(u32 handle, const core::json::value &in) {
    if (mStore.find(handle) == nullptr) {
        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "replace_set_entries on an unknown set");
    }
    core::small_vector<script_entry, 2> parsed = {};
    CONJURE_TRY(parse_script_entries(in, parsed));

    // A live entry the JSON brings back keeps its instance: only the fields whose values differ are written to it, so
    // changing one value of a running script runs no callback and keeps its private state (#473). Every other live
    // entry is really removed (OnDisable when active, then OnDestroy). What differs is settled here, before any
    // callback: a value OnDisable, OnEnable or OnDestroy changes below is the game's own and stays.
    auto &entries = mStore.find(handle)->entries;
    for (script_entry &entryValue : entries) {
        refresh_live_fields(entryValue);
    }
    const auto restoring = std::exchange(mStore.find(handle)->restoringEntry, std::nullopt);
    const std::vector<kept_instance> kept = kept_instances(entries, parsed, restoring);
    std::vector<live_field_change> changes = {};
    for (const kept_instance &instance : kept) {
        const script_entry &live = *std::ranges::find(entries, instance.slot, &script_entry::managedSlot);
        const script_class_info *info = mClasses.find(live.classHash);
        if (info != nullptr) {
            changes.push_back(changed_fields(*info, live, parsed[instance.parsedIndex]));
        }
    }

    // A replacement must deliver pending activity before instances are made from the current tags.
    // A new archive has no instances. The main thread may parse it while helping in a parallel pass, where
    // running an unrelated OnDisable or OnEnable could edit the very components workers are reading.
    if (std::ranges::any_of(entries, &script_entry::is_live)) {
        process_activity_changes();
        if (mStore.find(handle) == nullptr) {
            return core::make_error(
              scripting_error::INSTANCE_NOT_FOUND,
              "the script set was freed by OnDisable or OnEnable"
            );
        }
    }

    std::vector<i32> removedSlots = {};
    for (const script_entry &entryValue : mStore.find(handle)->entries) {
        const bool stays = std::ranges::any_of(kept, [&entryValue](const kept_instance &instance) {
            return instance.slot == entryValue.managedSlot;
        });
        if (entryValue.is_live() && !stays) {
            removedSlots.push_back(entryValue.managedSlot);
        }
    }
    destroy_slots(removedSlots, true);
    std::erase_if(mPendingCreates, [handle](const pending_create &pending) {
        return pending.id.setHandle == handle;
    });

    // The callbacks may have added scripts (the store reallocated), removed a script of this set or freed the set
    // itself, so everything is resolved again rather than held across the calls.
    script_set *set = mStore.find(handle);
    if (set == nullptr) {
        return core::make_error(scripting_error::INSTANCE_NOT_FOUND, "the script set was freed by OnDestroy");
    }
    bool switchChanged = false;
    for (const kept_instance &instance : kept) {
        const std::optional<script_entry_id> id = mStore.resolve_slot(instance.slot);
        if (!id.has_value() || id->setHandle != handle) {
            continue;
        }
        const script_entry &live = set->entries[id->entryIndex];
        script_entry &target = parsed[instance.parsedIndex];
        if (live.classHash != target.classHash) {
            continue;       // the slot was given to another script meanwhile
        }
        target.managedSlot = live.managedSlot;
        target.playIndex = live.playIndex;
        target.identity = live.identity;
        constexpr auto off = script_entry_flags::SWITCHED_OFF;
        switchChanged = switchChanged || target.has_flag(off) != live.has_flag(off);
        target.flags = (live.flags & ~off) | (target.flags & off);
        if (target.className.empty()) {
            target.className = live.className;
        }
    }
    // Editing one field replaces the whole JSON set. Carry the pending check with the same
    // occurrence of its class, including when other scripts were added or removed.
    for (usize index = 0; index < set->entries.size(); ++index) {
        auto &previous = set->entries[index];
        // Missing classes and instances still waiting for creation have no managed slot.
        // After adding or removing a twin the same slot can name a different attachment.
        // Compare the count of this class, even when the total number of scripts is unchanged.
        if (!previous.is_live() && index < parsed.size() && !parsed[index].is_live() &&
          previous.classHash == parsed[index].classHash &&
          std::ranges::count(set->entries, previous.classHash, &script_entry::classHash) ==
            std::ranges::count(parsed, previous.classHash, &script_entry::classHash)) {
            parsed[index].playIndex = previous.playIndex;
            parsed[index].identity = previous.identity;
        }
        if (!previous.pendingFileFields.has_value()) {
            continue;
        }
        // Locate writes the new class hash in place. Keep each entry's own numbers even
        // when the new name is already used by a neighbour. No assembly swap follows
        // when the replacement class is loaded, so check against that schema now.
        if (set->entries.size() == parsed.size()) {
            auto &atIndex = parsed[index];
            atIndex.pendingFileFields = std::move(previous.pendingFileFields);
            const auto *info = mClasses.find(atIndex.classHash);
            if (info != nullptr) {
                resolve_untyped_file_fields(atIndex, *info);
            }
            continue;
        }
        usize earlier = 0;
        for (usize prior = 0; prior < index; ++prior) {
            if (set->entries[prior].classHash == previous.classHash) {
                ++earlier;
            }
        }
        for (auto &replacement : parsed) {
            if (replacement.classHash != previous.classHash) {
                continue;
            }
            if (earlier == 0) {
                replacement.pendingFileFields = std::move(previous.pendingFileFields);
                break;
            }
            --earlier;
        }
    }
    set->entries = std::move(parsed);
    if (!set->owner.is_null()) {
        ++mAssetRevision;
    }
    if (switchChanged && mWorld != nullptr) {
        note_activity_change(*mWorld, set->owner);
    }
    for (usize index = 0; index < set->entries.size(); ++index) {
        if (set->entries[index].is_live()) {
            script_entry_id id = {};
            id.setHandle = handle;
            id.entryIndex = static_cast<u8>(index);
            mStore.map_slot(set->entries[index].managedSlot, id);
        }
    }
    if (mMode == script_mode::PLAY) {
        queue_creates_of_set(handle);
    }
    for (const live_field_change &change : changes) {
        const std::optional<script_entry_id> id = mStore.resolve_slot(change.slot);
        const bool stillHere = id.has_value() && id->setHandle == handle;
        if (!stillHere || change.fields.fields.empty()) {
            continue;
        }
        CONJURE_TRY(apply_entry_fields_with(*mStore.find_entry(*id), change.fields, change.values.root()));
    }
    return core::result<void>::success();
}
