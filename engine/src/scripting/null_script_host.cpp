#include "conjure/scripting/null_script_host.h"

#include "scripting/scripting_internal.h"

#include "conjure/scripting/log_category.h"
#include "conjure/scripting/scripting_error.h"

#include "conjure/core/assert.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

using namespace conjure;
using namespace conjure::scripting;

namespace {

    null_script_host *sActiveHost = nullptr;

    const std::vector<u8> EMPTY_BLOB = {};

    [[nodiscard]] std::string json_text(const core::json::value &value) {
        if (!value.is_valid()) {
            return {};
        }
        return core::json::document::from_value(value).to_canonical_string();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// null_host_recorder

null_host_recorder::null_host_recorder() {}

null_host_recorder::~null_host_recorder() {}

u32 null_host_recorder::count(std::string_view call) const noexcept {
    return static_cast<u32>(std::count(mCalls.begin(), mCalls.end(), call));
}

void null_host_recorder::clear() {
    // Whether to record is the owner's setting, not something recorded.
    const bool enabled = mEnabled;
    *this = null_host_recorder();
    mEnabled = enabled;
}

void null_host_recorder::set_enabled(bool enabled) noexcept {
    mEnabled = enabled;
}

void null_host_recorder::record_call(std::string_view call) {
    if (!admits(mCalls.size())) {
        return;
    }
    mCalls.emplace_back(call);
}

void null_host_recorder::record_create(const create_record &record) {
    if (!admits(mCreates.size())) {
        return;
    }
    mCreates.push_back(record);
}

void null_host_recorder::record_destroy(const destroy_record &record) {
    if (!admits(mDestroys.size())) {
        return;
    }
    mDestroys.push_back(record);
}

void null_host_recorder::record_phase(const phase_record &record) {
    if (!admits(mPhases.size())) {
        return;
    }
    mPhases.push_back(record);
}

void null_host_recorder::record_collision(const collision_record &record) {
    if (!admits(mCollisions.size())) {
        return;
    }
    mCollisions.push_back(record);
}

void null_host_recorder::record_apply(const apply_record &record) {
    if (!admits(mApplies.size())) {
        return;
    }
    mApplies.push_back(record);
}

void null_host_recorder::record_activity(const activity_record &record) {
    if (!admits(mActivities.size())) {
        return;
    }
    mActivities.push_back(record);
}

void null_host_recorder::record_ui_event(ui_event_record record) {
    if (!admits(mUiEvents.size())) {
        return;
    }
    mUiEvents.push_back(std::move(record));
}

void null_host_recorder::record_load(std::string path) {
    if (!admits(mLoadedAssemblies.size())) {
        return;
    }
    mLoadedAssemblies.push_back(std::move(path));
}

void null_host_recorder::record_unload() {
    ++mUnloadCount;
}

void null_host_recorder::record_collect_garbage() {
    ++mCollectGarbageCount;
}

void null_host_recorder::record_shutdown() {
    ++mShutdownCount;
}

void null_host_recorder::record_collect_fields() {
    ++mCollectFieldsCount;
}

void null_host_recorder::record_sample_memory() {
    ++mSampleMemoryCount;
}

bool null_host_recorder::admits(usize listSize) noexcept {
    if (!mEnabled) {
        return false;
    }
    if (listSize >= MAX_RECORDS) {
        ++mDroppedCount;
        return false;
    }
    return true;
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

null_script_host::null_script_host() {}

null_script_host::~null_script_host() {
    if (sActiveHost == this) {
        sActiveHost = nullptr;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// script_host

core::result<void> null_script_host::initialise(const script_host_config &config, conjure_native_api &nativeApi) {
    CONJURE_UNUSED(config);
    CONJURE_ASSERT(sActiveHost == nullptr || sActiveHost == this, "a second null_script_host is being initialised");
    sActiveHost = this;
    mNativeApi = &nativeApi;

    mManagedApi = {};
    mManagedApi.size = static_cast<uint32_t>(sizeof(conjure_managed_api));
    mManagedApi.version = CONJURE_NATIVE_API_VERSION;
    mManagedApi.layout_hash = CONJURE_NATIVE_API_HASH;
    mManagedApi.load_game_assembly = &trampoline_load_game_assembly;
    mManagedApi.unload_game_assembly = &trampoline_unload_game_assembly;
    mManagedApi.create_instances = &trampoline_create_instances;
    mManagedApi.destroy_instances = &trampoline_destroy_instances;
    mManagedApi.run_phase = &trampoline_run_phase;
    mManagedApi.dispatch_collisions = &trampoline_dispatch_collisions;
    mManagedApi.apply_fields = &trampoline_apply_fields;
    mManagedApi.collect_fields = &trampoline_collect_fields;
    mManagedApi.collect_garbage = &trampoline_collect_garbage;
    mManagedApi.shutdown = &trampoline_shutdown;
    mManagedApi.sample_memory = &trampoline_sample_memory;
    mManagedApi.set_active = &trampoline_set_active;
    mManagedApi.dispatch_ui_events = &trampoline_dispatch_ui_events;
    mManagedApi.game_event = [](uint8_t event) -> i32 {
        return event <= static_cast<uint8_t>(script_game_event::END_PLAY) ? 0 : -1;
    };
    mStatus = script_host_status::READY;
    mRecorder.record_call("initialise");
    return core::result<void>::success();
}

void null_script_host::shutdown() {
    if (mStatus == script_host_status::READY) {
        static_cast<void>(shutdown_managed());
    }
    mStatus = script_host_status::UNINITIALISED;
    if (sActiveHost == this) {
        sActiveHost = nullptr;
    }
}

const conjure_managed_api &null_script_host::managed_api() const noexcept {
    return mManagedApi;
}

script_host_status null_script_host::status() const noexcept {
    return mStatus;
}

script_backend null_script_host::backend() const noexcept {
    return script_backend::NULL_HOST;
}


/*===========================================================================*/
/*===========================================================================*/
// Test controls

void null_script_host::add_fake_class(script_class_info info) {
    for (usize place = 0; place < info.fields.size(); ++place) {
        info.fields[place].order = static_cast<u32>(place);
    }
    info.sort_fields();
    for (script_class_info &existing : mFakeClasses) {
        if (existing.hash == info.hash) {
            existing = std::move(info);
            return;
        }
    }
    mFakeClasses.push_back(std::move(info));
}

bool null_script_host::remove_fake_class(u64 classHash) {
    const auto sameHash = [classHash](const script_class_info &info) {
        return info.hash == classHash;
    };
    const auto found = std::find_if(mFakeClasses.begin(), mFakeClasses.end(), sameHash);
    if (found == mFakeClasses.end()) {
        return false;
    }
    mFakeClasses.erase(found);
    return true;
}

void null_script_host::clear_fake_classes() {
    mFakeClasses.clear();
}

void null_script_host::set_load_result(i32 result) noexcept {
    mLoadResult = result;
}

void null_script_host::set_unload_result(i32 result) noexcept {
    mUnloadResult = result;
}

void null_script_host::set_collect_override(i32 slot, std::vector<u8> blob) {
    if (slot < 0 || static_cast<usize>(slot) >= mSlots.size()) {
        return;
    }
    mSlots[static_cast<usize>(slot)].collectOverride = std::move(blob);
}

void null_script_host::set_managed_memory(const conjure_managed_memory &memory) noexcept {
    mManagedMemory = memory;
}

void null_script_host::set_sample_memory_result(i32 result) noexcept {
    mSampleMemoryResult = result;
}

void null_script_host::set_create_hook(create_hook hook) {
    mCreateHook = std::move(hook);
}

void null_script_host::set_reload_hook(create_hook hook) {
    mReloadHook = std::move(hook);
}

void null_script_host::set_destroy_hook(destroy_hook hook) {
    mDestroyHook = std::move(hook);
}

void null_script_host::set_phase_hook(phase_hook hook) {
    mPhaseHook = std::move(hook);
}

void null_script_host::set_collision_hook(collision_hook hook) {
    mCollisionHook = std::move(hook);
}

void null_script_host::set_activity_hook(activity_hook hook) {
    mActivityHook = std::move(hook);
}

void null_script_host::set_ui_event_hook(ui_event_hook hook) {
    mUiEventHook = std::move(hook);
}

bool null_script_host::is_slot_started(i32 slot) const noexcept {
    return is_slot_live(slot) && mSlots[static_cast<usize>(slot)].started;
}

bool null_script_host::is_slot_live(i32 slot) const noexcept {
    return slot >= 0 && static_cast<usize>(slot) < mSlots.size() && mSlots[static_cast<usize>(slot)].live;
}

bool null_script_host::is_slot_active(i32 slot) const noexcept {
    return is_slot_live(slot) && mSlots[static_cast<usize>(slot)].active;
}

u64 null_script_host::slot_entity(i32 slot) const noexcept {
    return is_slot_live(slot) ? mSlots[static_cast<usize>(slot)].entity : 0;
}

u64 null_script_host::slot_class(i32 slot) const noexcept {
    return is_slot_live(slot) ? mSlots[static_cast<usize>(slot)].classHash : 0;
}

const std::vector<u8> &null_script_host::slot_fields(i32 slot) const noexcept {
    return is_slot_live(slot) ? mSlots[static_cast<usize>(slot)].fields : EMPTY_BLOB;
}

u32 null_script_host::slot_phase_count(i32 slot, script_phase phase) const noexcept {
    if (!is_slot_live(slot) || phase >= script_phase::COUNT) {
        return 0;
    }
    return mSlots[static_cast<usize>(slot)].phaseCounts[static_cast<usize>(phase)];
}

u32 null_script_host::live_slot_count() const noexcept {
    u32 count = 0;
    for (const slot_state &slot : mSlots) {
        if (slot.live) {
            ++count;
        }
    }
    return count;
}

void null_script_host::reset_recorder() {
    mRecorder.clear();
}

void null_script_host::set_recording(bool enabled) noexcept {
    mRecorder.set_enabled(enabled);
}

null_script_host *null_script_host::active() noexcept {
    return sActiveHost;
}

core::result<std::vector<script_class_info>> null_script_host::parse_classes_fixture(std::string_view jsonText) {
    CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse(jsonText));
    const core::json::value classes = document.root()["classes"];
    if (!classes.is_array()) {
        return core::error(core::error_code::PARSE_FAILURE, "classes fixture needs a \"classes\" array");
    }

    std::vector<script_class_info> result = {};
    for (const core::json::value classValue : classes) {
        const std::string_view name = classValue["name"].as_string();
        if (name.empty()) {
            return core::error(core::error_code::PARSE_FAILURE, "classes fixture: a class has no \"name\"");
        }
        script_class_info info = {};
        info.fullName = std::string(name);
        info.hash = script_name_hash(name);
        for (const core::json::value callbackValue : classValue["callbacks"]) {
            const script_callback callback = parse_script_callback(callbackValue.as_string());
            if (callback == script_callback::COUNT) {
                return core::error(
                  core::error_code::PARSE_FAILURE,
                  "classes fixture: unknown callback '" + std::string(callbackValue.as_string()) + "'"
                );
            }
            info.callbackMask |= callback_bit(callback);
        }
        for (const core::json::value fieldValue : classValue["fields"]) {
            const std::string_view fieldName = fieldValue["name"].as_string();
            const script_field_kind kind = parse_script_field_kind(fieldValue["kind"].as_string("INT32"));
            if (fieldName.empty() || kind == script_field_kind::COUNT) {
                return core::error(
                  core::error_code::PARSE_FAILURE,
                  "classes fixture: field of '" + info.fullName + "' needs \"name\" and a known \"kind\""
                );
            }
            script_field_info field = {};
            field.name = std::string(fieldName);
            field.hash = script_name_hash(fieldName);
            field.kind = kind;
            field.elementKind = parse_script_field_kind(fieldValue["elementKind"].as_string("INT32"));
            if (field.elementKind == script_field_kind::COUNT) {
                field.elementKind = script_field_kind::INT32;
            }
            if (fieldValue["default"].is_valid()) {
                field.defaultValue = core::json::document::from_value(fieldValue["default"]);
            }
            if (fieldValue["meta"].is_valid()) {
                field.meta = core::json::document::from_value(fieldValue["meta"]);
            }
            field.order = static_cast<u32>(info.fields.size());
            info.fields.push_back(std::move(field));
        }
        info.sort_fields();
        result.push_back(std::move(info));
    }
    return result;
}


/*===========================================================================*/
/*===========================================================================*/
// The managed_api implementation

i32 null_script_host::load_game_assembly(std::string_view path) {
    mRecorder.record_call("load_game_assembly");
    if (mRecorder.is_enabled()) {
        mRecorder.record_load(std::string(path));
    }
    if (mLoadResult != 0) {
        return mLoadResult;
    }

    std::vector<script_class_info> classes = mFakeClasses;
    if (!path.empty()) {
        // The ABI path is UTF-8 (the runtime sends path_to_utf8), never the ANSI code page.
        const std::filesystem::path assemblyPath = detail::utf8_to_path(path);
        std::error_code probe = {};
        const bool exists = std::filesystem::exists(core::native_path(assemblyPath), probe);
        std::filesystem::path fixtureName = assemblyPath.stem();
        fixtureName += ".classes.json";
        const std::filesystem::path fixture = assemblyPath.parent_path() / fixtureName;
        const bool fixtureExists = std::filesystem::exists(core::native_path(fixture), probe);
        if (!exists && !fixtureExists) {
            return status_of(scripting_error::ASSEMBLY_LOAD_FAILED);
        }
        if (fixtureExists) {
            core::vfs::native_file_system files(fixture.parent_path(), true);
            const core::result<std::vector<std::byte>> bytes = files.read_file(detail::path_to_utf8(fixtureName));
            if (!bytes.has_value()) {
                return status_of(scripting_error::ASSEMBLY_LOAD_FAILED);
            }
            const std::string_view text(reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size());
            core::result<std::vector<script_class_info>> parsed = parse_classes_fixture(text);
            if (!parsed.has_value()) {
                CONJURE_LOG_ERROR(
                  LOG_SCRIPTING,
                  "classes fixture {}: {}",
                  detail::path_to_utf8(fixture),
                  parsed.get_error()
                );
                return status_of(scripting_error::ASSEMBLY_LOAD_FAILED);
            }
            for (script_class_info &info : parsed.value()) {
                const auto sameClass = [&](const script_class_info &known) {
                    return known.hash == info.hash;
                };
                const auto duplicate = std::find_if(classes.begin(), classes.end(), sameClass);
                if (duplicate != classes.end()) {
                    *duplicate = std::move(info);
                } else {
                    classes.push_back(std::move(info));
                }
            }
        }
    }

    register_classes_with_native(classes);
    mLoadedAssembly = std::string(path);
    mAssemblyLoaded = true;
    return 0;
}

i32 null_script_host::unload_game_assembly() {
    mRecorder.record_call("unload_game_assembly");
    mRecorder.record_unload();
    mAssemblyLoaded = false;
    mLoadedAssembly.clear();
    return mUnloadResult;
}

i32 null_script_host::create_instances(conjure_create_request *requests, i32 count) {
    mRecorder.record_call("create_instances");
    for (i32 index = 0; index < count; ++index) {
        conjure_create_request &request = requests[index];
        const i32 slot = allocate_slot();
        slot_state &state = mSlots[static_cast<usize>(slot)];
        state.entity = request.entity;
        state.classHash = request.class_hash;
        state.started = (request.flags & CREATE_FLAG_ALREADY_STARTED) != 0;
        state.active = (request.flags & CREATE_FLAG_INACTIVE) == 0;
        state.fields.assign(request.fields, request.fields + request.fields_size);
        request.out_slot = slot;

        if (mRecorder.is_enabled()) {
            // The record copies the fields: built only when the recorder keeps records.
            null_host_recorder::create_record record = {};
            record.entity = request.entity;
            record.classHash = request.class_hash;
            record.slot = slot;
            record.flags = request.flags;
            record.fields = state.fields;
            mRecorder.record_create(record);
        }
        // The managed side runs OnReload instead of OnCreate on an instance a hot reload recreated. Either hook
        // may create or destroy slots (as OnCreate may): no reference into mSlots survives it.
        const create_hook &hook = (request.flags & CREATE_FLAG_ALREADY_CREATED) != 0 ? mReloadHook : mCreateHook;
        if (hook) {
            hook(request, slot);
        }
    }
    return count;
}

i32 null_script_host::destroy_instances(const i32 *slots, i32 count, i32 callOnDestroy) {
    mRecorder.record_call("destroy_instances");
    i32 destroyed = 0;
    for (i32 index = 0; index < count; ++index) {
        null_host_recorder::destroy_record record = {};
        record.slot = slots[index];
        record.callOnDestroy = callOnDestroy != 0;
        mRecorder.record_destroy(record);
        if (!is_slot_live(slots[index])) {
            continue;
        }
        if (callOnDestroy != 0 && mDestroyHook) {
            mDestroyHook(slots[index]);
        }
        if (is_slot_live(slots[index])) {
            free_slot(slots[index]);
            ++destroyed;
        }
    }
    return destroyed;
}

i32 null_script_host::run_phase(u8 phase, f32 deltaTime) {
    mRecorder.record_call("run_phase");
    null_host_recorder::phase_record record = {};
    const bool knownPhase = phase < static_cast<u8>(script_phase::COUNT);
    record.phase = knownPhase ? static_cast<script_phase>(phase) : script_phase::COUNT;
    record.deltaTime = deltaTime;
    if (record.phase == script_phase::COUNT) {
        mRecorder.record_phase(record);
        return status_of(scripting_error::NOT_SUPPORTED);
    }
    for (slot_state &state : mSlots) {
        if (!state.live) {
            continue;
        }
        if (record.phase != script_phase::LATE_UPDATE) {
            state.started = true;
        }
        ++state.phaseCounts[phase];
        ++record.liveSlots;
    }
    mRecorder.record_phase(record);
    if (mPhaseHook) {
        mPhaseHook(record.phase, deltaTime);
    }
    return static_cast<i32>(record.liveSlots);
}

i32 null_script_host::dispatch_collisions(const conjure_collision_record *records, i32 count) {
    mRecorder.record_call("dispatch_collisions");
    for (i32 index = 0; index < count; ++index) {
        null_host_recorder::collision_record record = {};
        record.slot = records[index].slot;
        record.other = records[index].other;
        record.impulse = records[index].impulse;
        record.stepEnd = records[index].step_end;
        record.kind = records[index].kind < static_cast<u8>(collision_kind::COUNT)
          ? static_cast<collision_kind>(records[index].kind)
          : collision_kind::COUNT;
        mRecorder.record_collision(record);
        if (mCollisionHook) {
            mCollisionHook(records[index]);
        }
    }
    return count;
}

i32 null_script_host::apply_fields(i32 slot, const u8 *blob, i32 size) {
    mRecorder.record_call("apply_fields");
    if (mRecorder.is_enabled()) {
        // The record copies the blob: built only when the recorder keeps records.
        null_host_recorder::apply_record record = {};
        record.slot = slot;
        record.blob.assign(blob, blob + size);
        mRecorder.record_apply(record);
    }
    if (!is_slot_live(slot)) {
        return status_of(scripting_error::INSTANCE_NOT_FOUND);
    }
    mSlots[static_cast<usize>(slot)].fields.assign(blob, blob + size);
    return 0;
}

i32 null_script_host::collect_fields(i32 slot, u8 *buffer, i32 capacity) {
    mRecorder.record_call("collect_fields");
    mRecorder.record_collect_fields();
    if (!is_slot_live(slot)) {
        return status_of(scripting_error::INSTANCE_NOT_FOUND);
    }
    const slot_state &state = mSlots[static_cast<usize>(slot)];
    const std::vector<u8> &source = state.collectOverride.has_value() ? *state.collectOverride : state.fields;
    const i32 needed = static_cast<i32>(source.size());
    if (needed <= capacity && buffer != nullptr) {
        std::memcpy(buffer, source.data(), source.size());
    }
    return needed;
}

i32 null_script_host::collect_garbage() {
    mRecorder.record_call("collect_garbage");
    mRecorder.record_collect_garbage();
    return 0;
}

i32 null_script_host::sample_memory(conjure_managed_memory *out) {
    // Not in calls(): the engine samples every frame, which would bury the calls a test looks for.
    mRecorder.record_sample_memory();
    if (mSampleMemoryResult != 0) {
        return mSampleMemoryResult;
    }
    if (out == nullptr) {
        return status_of(scripting_error::NOT_SUPPORTED);
    }
    *out = mManagedMemory;
    return 0;
}

i32 null_script_host::set_active(const i32 *slots, i32 count, i32 active) {
    mRecorder.record_call("set_active");
    if (slots == nullptr || count <= 0) {
        return 0;
    }
    const bool wantActive = active != 0;
    i32 changed = 0;
    for (i32 index = 0; index < count; ++index) {
        const i32 slot = slots[index];
        null_host_recorder::activity_record record = {};
        record.slot = slot;
        record.active = wantActive;
        record.changed = is_slot_live(slot) && mSlots[static_cast<usize>(slot)].active != wantActive;
        mRecorder.record_activity(record);
        if (!record.changed) {
            continue;
        }
        mSlots[static_cast<usize>(slot)].active = wantActive;
        ++changed;
        // The hook may create or destroy slots (as OnEnable may): no reference into mSlots survives it.
        if (mActivityHook) {
            mActivityHook(slot, wantActive);
        }
    }
    return changed;
}

i32 null_script_host::dispatch_ui_events(
  conjure_ui_event_record *records,
  i32 count,
  const u8 *payload,
  i32 payloadSize
) {
    mRecorder.record_call("dispatch_ui_events");
    if (records == nullptr || count <= 0) {
        return 0;
    }
    const usize payloadBytes = payload != nullptr && payloadSize > 0 ? static_cast<usize>(payloadSize) : 0;
    i32 delivered = 0;
    for (i32 index = 0; index < count; ++index) {
        conjure_ui_event_record &record = records[index];
        std::span<const u8> bytes = {};
        if (static_cast<u64>(record.payload_offset) + record.payload_size <= payloadBytes) {
            bytes = std::span<const u8>(payload + record.payload_offset, record.payload_size);
        }
        const u8 given = record.status;
        if (given == static_cast<u8>(conjure_ui_event_status::PENDING)) {
            const conjure_ui_event_status answer =
              mUiEventHook ? mUiEventHook(record, bytes) : conjure_ui_event_status::DELIVERED;
            record.status = static_cast<u8>(answer);
            if (answer == conjure_ui_event_status::DELIVERED) {
                ++delivered;
            }
        }
        if (mRecorder.is_enabled()) {
            // The record copies the payload: built only when the recorder keeps records.
            null_host_recorder::ui_event_record recorded = {};
            recorded.instance = record.instance;
            recorded.context = record.context;
            recorded.member = record.member;
            recorded.subscription = record.subscription;
            recorded.subscriptionGeneration = record.subscription_generation;
            recorded.callId = record.call_id;
            recorded.player = record.player;
            recorded.method = record.method;
            recorded.status = given;
            recorded.answered = record.status;
            recorded.payload.assign(bytes.begin(), bytes.end());
            mRecorder.record_ui_event(std::move(recorded));
        }
    }
    return delivered;
}

i32 null_script_host::shutdown_managed() {
    mRecorder.record_call("shutdown");
    mRecorder.record_shutdown();
    mSlots.clear();
    mFreeList.clear();
    mAssemblyLoaded = false;
    mLoadedAssembly.clear();
    return 0;
}


/*===========================================================================*/
/*===========================================================================*/
// Private helpers

void null_script_host::register_classes_with_native(const std::vector<script_class_info> &classes) {
    if (mNativeApi == nullptr || mNativeApi->script_register_class == nullptr) {
        return;
    }
    for (const script_class_info &info : classes) {
        conjure_script_class_desc desc = {};
        desc.hash = info.hash;
        desc.full_name = info.fullName.c_str();
        desc.name_length = static_cast<int32_t>(info.fullName.size());
        desc.callback_mask = info.callbackMask;
        desc.field_count = static_cast<uint16_t>(info.fields.size());
        mNativeApi->script_register_class(&desc);

        if (mNativeApi->script_register_field == nullptr) {
            continue;
        }
        // As the managed side does: in the order of the C# code.
        for (const script_field_info *declared : info.fields_in_order()) {
            const script_field_info &field = *declared;
            const std::string defaultText = json_text(field.defaultValue.root());
            const std::string metaText = json_text(field.meta.root());
            conjure_script_field_desc fieldDesc = {};
            fieldDesc.hash = field.hash;
            fieldDesc.name = field.name.c_str();
            fieldDesc.name_length = static_cast<int32_t>(field.name.size());
            fieldDesc.kind = static_cast<uint8_t>(field.kind);
            fieldDesc.element_kind = static_cast<uint8_t>(field.elementKind);
            fieldDesc.default_json = defaultText.c_str();
            fieldDesc.default_length = static_cast<int32_t>(defaultText.size());
            fieldDesc.meta_json = metaText.c_str();
            fieldDesc.meta_length = static_cast<int32_t>(metaText.size());
            mNativeApi->script_register_field(info.hash, &fieldDesc);
        }
    }
}

i32 null_script_host::allocate_slot() {
    i32 slot = 0;
    if (!mFreeList.empty()) {
        slot = mFreeList.back();
        mFreeList.pop_back();
    } else {
        slot = static_cast<i32>(mSlots.size());
        mSlots.emplace_back();
    }
    slot_state &state = mSlots[static_cast<usize>(slot)];
    state = {};
    state.live = true;
    return slot;
}

void null_script_host::free_slot(i32 slot) {
    slot_state &state = mSlots[static_cast<usize>(slot)];
    state = {};
    mFreeList.push_back(slot);
}


/*===========================================================================*/
/*===========================================================================*/
// Trampolines

i32 null_script_host::trampoline_load_game_assembly(const char *utf8Path, i32 length) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    const std::string_view path =
      utf8Path == nullptr ? std::string_view() : std::string_view(utf8Path, static_cast<usize>(length));
    return sActiveHost->load_game_assembly(path);
}

i32 null_script_host::trampoline_unload_game_assembly() {
    return sActiveHost == nullptr ? status_of(scripting_error::NOT_INITIALISED) : sActiveHost->unload_game_assembly();
}

i32 null_script_host::trampoline_create_instances(conjure_create_request *requests, i32 count) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->create_instances(requests, count);
}

i32 null_script_host::trampoline_destroy_instances(const i32 *slots, i32 count, i32 callOnDestroy) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->destroy_instances(slots, count, callOnDestroy);
}

i32 null_script_host::trampoline_run_phase(u8 phase, f32 deltaTime) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->run_phase(phase, deltaTime);
}

i32 null_script_host::trampoline_dispatch_collisions(const conjure_collision_record *records, i32 count) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->dispatch_collisions(records, count);
}

i32 null_script_host::trampoline_apply_fields(i32 slot, const u8 *blob, i32 size) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->apply_fields(slot, blob, size);
}

i32 null_script_host::trampoline_collect_fields(i32 slot, u8 *buffer, i32 capacity) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->collect_fields(slot, buffer, capacity);
}

i32 null_script_host::trampoline_collect_garbage() {
    return sActiveHost == nullptr ? status_of(scripting_error::NOT_INITIALISED) : sActiveHost->collect_garbage();
}

i32 null_script_host::trampoline_shutdown() {
    return sActiveHost == nullptr ? status_of(scripting_error::NOT_INITIALISED) : sActiveHost->shutdown_managed();
}

i32 null_script_host::trampoline_sample_memory(conjure_managed_memory *out) {
    return sActiveHost == nullptr ? status_of(scripting_error::NOT_INITIALISED) : sActiveHost->sample_memory(out);
}

i32 null_script_host::trampoline_set_active(const i32 *slots, i32 count, i32 active) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->set_active(slots, count, active);
}

i32 null_script_host::trampoline_dispatch_ui_events(
  conjure_ui_event_record *records,
  i32 count,
  const u8 *payload,
  i32 payloadSize
) {
    if (sActiveHost == nullptr) {
        return status_of(scripting_error::NOT_INITIALISED);
    }
    return sActiveHost->dispatch_ui_events(records, count, payload, payloadSize);
}
