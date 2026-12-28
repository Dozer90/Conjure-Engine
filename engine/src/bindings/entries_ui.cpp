#include "bindings/entry_support.h"

#include "conjure/bindings/marshal.h"

#include "conjure/core/result.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string_view>

// ui_* (docs/design/19_ui_system.md 8.2, 8.4, 8.6, 8.8): Game C#'s access to the game UI runtime of the active
// context. Values go through ui_runtime::set_value and get_value, which compare the facade's contract hash with the
// instance's before the member index is read; a get also checks the stored kind against the entry's, so a get of the
// wrong kind writes nothing to its output. Writes are staged with origin BACKEND and publish at the next step 3;
// reads see this frame's earlier writes.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

    /// <summary>
    /// The UI runtime of the active context; records NOT_SUPPORTED naming the entry when there is none.
    /// </summary>
    [[nodiscard]] ui::ui_runtime *ui_runtime_of(native_function_id id, int32_t &status) noexcept {
        ui::ui_runtime *runtime = active_context().ui;
        if (runtime == nullptr) {
            status = unavailable(id, "UI runtime");
        }
        return runtime;
    }

    /// <summary>
    /// The member index of an int32_t argument; records INVALID_ARGUMENT for one no store can hold.
    /// </summary>
    [[nodiscard]] bool member_of(native_function_id id, int32_t member, ui::member_index &out, int32_t &status) {
        if (member < 0 || member >= static_cast<int32_t>(ui::NO_MEMBER)) {
            std::array<char, 64> text = {};
            const std::format_to_n_result<char *> written =
              std::format_to_n(text.data(), static_cast<isize>(text.size()), "member {} is out of range", member);
            const usize length = std::min(static_cast<usize>(written.size), text.size());
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, std::string_view(text.data(), length));
            return false;
        }
        out = static_cast<ui::member_index>(member);
        return true;
    }

    /// <summary>
    /// Stages a backend value; 0 or the failure status.
    /// </summary>
    [[nodiscard]] int32_t set_ui_value(
      native_function_id id,
      uint64_t instance,
      uint64_t contractHash,
      int32_t member,
      const ui::value_view &value
    ) {
        int32_t status = 0;
        ui::ui_runtime *runtime = ui_runtime_of(id, status);
        ui::member_index index = ui::NO_MEMBER;
        if (runtime == nullptr || !member_of(id, member, index, status)) {
            return status;
        }
        const core::result<void> staged =
          runtime->set_value(ui::instance_handle::from_u64(instance), contractHash, index, value);
        if (!staged.has_value()) {
            return fail_entry(id, staged.get_error());
        }
        return 0;
    }

    /// <summary>
    /// The value Game code reads into 'out'; 0 or the failure status. A value of another kind than 'kind' is
    /// KIND_MISMATCH, and 'out' is left as it was.
    /// </summary>
    [[nodiscard]] int32_t get_ui_value(
      native_function_id id,
      uint64_t instance,
      uint64_t contractHash,
      int32_t member,
      ui::value_kind kind,
      ui::value_view &out
    ) {
        int32_t status = 0;
        ui::ui_runtime *runtime = ui_runtime_of(id, status);
        ui::member_index index = ui::NO_MEMBER;
        if (runtime == nullptr || !member_of(id, member, index, status)) {
            return status;
        }
        const core::result<ui::value_view> read =
          runtime->get_value(ui::instance_handle::from_u64(instance), contractHash, index);
        if (!read.has_value()) {
            return fail_entry(id, read.get_error());
        }
        if (read.value().kind() != kind) {
            std::array<char, 96> text = {};
            const std::format_to_n_result<char *> written = std::format_to_n(
              text.data(),
              static_cast<isize>(text.size()),
              "member {} is {}, not {}",
              member,
              ui::value_kind_name(read.value().kind()),
              ui::value_kind_name(kind)
            );
            const usize length = std::min(static_cast<usize>(written.size), text.size());
            return fail_entry(id, bindings_error::KIND_MISMATCH, std::string_view(text.data(), length));
        }
        out = read.value();
        return 0;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Instances

int32_t conjure::bindings::entries::ui_is_alive(uint64_t instance) {
    constexpr native_function_id ID = native_function_id::ui_is_alive;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    const ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    if (runtime == nullptr) {
        return status;
    }
    return runtime->is_alive(ui::instance_handle::from_u64(instance)) ? 1 : 0;
}

int32_t conjure::bindings::entries::ui_matches(uint64_t instance, uint64_t contractHash) {
    constexpr native_function_id ID = native_function_id::ui_matches;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    const ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    if (runtime == nullptr) {
        return status;
    }
    // A facade's IsValid: a dead instance is an answer, not a failure, so nothing is recorded for it.
    const core::result<bool> matched = runtime->matches(ui::instance_handle::from_u64(instance), contractHash);
    return matched.has_value() && matched.value() ? 1 : 0;
}

uint64_t conjure::bindings::entries::ui_find_registered(const char *utf8Name, int32_t length) {
    constexpr native_function_id ID = native_function_id::ui_find_registered;
    CONJURE_BINDINGS_GUARD_ENTITY(ID);
    int32_t status = 0;
    const ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    if (runtime == nullptr) {
        return 0;
    }
    const core::result<std::string_view> name = marshal::read_utf8(utf8Name, length);
    if (!name.has_value()) {
        CONJURE_UNUSED(fail_entry(ID, name.get_error()));
        return 0;
    }
    return runtime->find_registered(ui::GAME_CONTEXT, name.value()).to_u64();
}

/*===========================================================================*/
/*===========================================================================*/
// Values

int32_t conjure::bindings::entries::ui_get_bool(uint64_t instance, uint64_t contractHash, int32_t member) {
    constexpr native_function_id ID = native_function_id::ui_get_bool;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    ui::value_view value = {};
    const int32_t status = get_ui_value(ID, instance, contractHash, member, ui::value_kind::BOOL, value);
    if (status < 0) {
        return status;
    }
    return value.as_bool() ? 1 : 0;
}

int32_t conjure::bindings::entries::ui_set_bool(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  int32_t value
) {
    constexpr native_function_id ID = native_function_id::ui_set_bool;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return set_ui_value(ID, instance, contractHash, member, ui::value_view::of_bool(value != 0));
}

int32_t conjure::bindings::entries::ui_get_i32(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  int32_t *out
) {
    constexpr native_function_id ID = native_function_id::ui_get_i32;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    ui::value_view value = {};
    const int32_t status = get_ui_value(ID, instance, contractHash, member, ui::value_kind::INT, value);
    if (status < 0) {
        return status;
    }
    *out = value.as_int();
    return 0;
}

int32_t conjure::bindings::entries::ui_set_i32(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  int32_t value
) {
    constexpr native_function_id ID = native_function_id::ui_set_i32;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return set_ui_value(ID, instance, contractHash, member, ui::value_view::of_int(value));
}

int32_t conjure::bindings::entries::ui_get_f32(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  float *out
) {
    constexpr native_function_id ID = native_function_id::ui_get_f32;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    ui::value_view value = {};
    const int32_t status = get_ui_value(ID, instance, contractHash, member, ui::value_kind::FLOAT, value);
    if (status < 0) {
        return status;
    }
    *out = value.as_float();
    return 0;
}

int32_t conjure::bindings::entries::ui_set_f32(uint64_t instance, uint64_t contractHash, int32_t member, float value) {
    constexpr native_function_id ID = native_function_id::ui_set_f32;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return set_ui_value(ID, instance, contractHash, member, ui::value_view::of_float(value));
}

int32_t conjure::bindings::entries::ui_get_colour(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  conjure_vec4 *out
) {
    constexpr native_function_id ID = native_function_id::ui_get_colour;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    ui::value_view value = {};
    const int32_t status = get_ui_value(ID, instance, contractHash, member, ui::value_kind::COLOUR, value);
    if (status < 0) {
        return status;
    }
    *out = marshal::from_vec4(value.as_colour());
    return 0;
}

int32_t conjure::bindings::entries::ui_set_colour(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  const conjure_vec4 *value
) {
    constexpr native_function_id ID = native_function_id::ui_set_colour;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    return set_ui_value(ID, instance, contractHash, member, ui::value_view::of_colour(marshal::to_vec4(*value)));
}

int32_t conjure::bindings::entries::ui_get_string(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  char *utf8,
  int32_t capacity
) {
    constexpr native_function_id ID = native_function_id::ui_get_string;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    ui::value_view value = {};
    const int32_t status = get_ui_value(ID, instance, contractHash, member, ui::value_kind::STRING, value);
    if (status < 0) {
        return status;
    }
    return marshal::write_utf8(value.as_string(), utf8, capacity);
}

int32_t conjure::bindings::entries::ui_set_string(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  const char *utf8,
  int32_t length
) {
    constexpr native_function_id ID = native_function_id::ui_set_string;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const core::result<std::string_view> text = marshal::read_utf8(utf8, length);
    if (!text.has_value()) {
        return fail_entry(ID, text.get_error());
    }
    // The store refuses a value over ui::MAX_STRING_BYTES with INVALID_ARGUMENT naming the member and the cap.
    return set_ui_value(ID, instance, contractHash, member, ui::value_view::of_string(text.value()));
}

int32_t conjure::bindings::entries::ui_get_asset(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  conjure_uuid *out
) {
    constexpr native_function_id ID = native_function_id::ui_get_asset;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    ui::value_view value = {};
    const int32_t status = get_ui_value(ID, instance, contractHash, member, ui::value_kind::ASSET, value);
    if (status < 0) {
        return status;
    }
    *out = marshal::from_uuid(value.as_asset());
    return 0;
}

int32_t conjure::bindings::entries::ui_set_asset(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  const conjure_uuid *value
) {
    constexpr native_function_id ID = native_function_id::ui_set_asset;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    return set_ui_value(ID, instance, contractHash, member, ui::value_view::of_asset(marshal::to_uuid(*value)));
}

/*===========================================================================*/
/*===========================================================================*/
// Subscriptions and the screen

int32_t conjure::bindings::entries::ui_subscribe(
  uint64_t instance,
  uint64_t contractHash,
  int32_t member,
  uint32_t managedSlot,
  uint32_t managedGeneration,
  uint64_t *outSubscription
) {
    constexpr native_function_id ID = native_function_id::ui_subscribe;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (outSubscription == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "outSubscription");
    }
    int32_t status = 0;
    ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    ui::member_index index = ui::NO_MEMBER;
    if (runtime == nullptr || !member_of(ID, member, index, status)) {
        return status;
    }
    // The event's index is valid only under the facade's contract (8.8), as a value's is.
    const ui::instance_handle handle = ui::instance_handle::from_u64(instance);
    const core::result<bool> matched = runtime->matches(handle, contractHash);
    if (!matched.has_value()) {
        return fail_entry(ID, matched.get_error());
    }
    if (!matched.value()) {
        return fail_entry(ID, bindings_error::CONTRACT_MISMATCH, "the instance's contract is not the facade's");
    }
    ui::subscription_desc desc = {};
    desc.instance = handle;
    desc.event = index;
    desc.contractHash = contractHash;
    desc.managedSlot = managedSlot;
    desc.managedGeneration = managedGeneration;
    const core::result<ui::subscription_handle> subscribed = runtime->subscribe(desc);
    if (!subscribed.has_value()) {
        return fail_entry(ID, subscribed.get_error());
    }
    *outSubscription = subscribed.value().to_u64();
    return 0;
}

int32_t conjure::bindings::entries::ui_unsubscribe(uint64_t subscription) {
    constexpr native_function_id ID = native_function_id::ui_unsubscribe;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    if (runtime == nullptr) {
        return status;
    }
    const core::result<void> ended = runtime->unsubscribe(ui::subscription_handle::from_u64(subscription));
    if (!ended.has_value()) {
        return fail_entry(ID, ended.get_error());
    }
    return 0;
}

int32_t conjure::bindings::entries::ui_show_screen(uint64_t instance) {
    constexpr native_function_id ID = native_function_id::ui_show_screen;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    if (runtime == nullptr) {
        return status;
    }
    const core::result<void> queued = runtime->show_screen(ui::instance_handle::from_u64(instance));
    if (!queued.has_value()) {
        return fail_entry(ID, queued.get_error());
    }
    return 0;
}

int32_t conjure::bindings::entries::ui_present(uint64_t instance, int32_t operation) {
    constexpr native_function_id ID = native_function_id::ui_present;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    int32_t status = 0;
    ui::ui_runtime *runtime = ui_runtime_of(ID, status);
    if (runtime == nullptr) {
        return status;
    }
    const auto handle = ui::instance_handle::from_u64(instance);
    if (operation == 1 || operation == 2) {
        if (operation == 2 && !handle.is_valid()) {
            return 0;       // an invalid expected handle is never an unconditional pop
        }
        const auto popped = runtime->pop_modal(operation == 1 ? ui::instance_handle{} : handle);
        if (!popped.has_value()) {
            return fail_entry(ID, popped.get_error());
        }
        return popped.value() ? 1 : 0;
    }
    if (operation != 0 && operation != 3) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "unknown menu operation");
    }
    const auto queued = operation == 0 ? runtime->push_modal(handle) : runtime->hide(handle);
    return queued.has_value() ? 1 : fail_entry(ID, queued.get_error());
}
