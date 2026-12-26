#include "conjure/core/json/value.h"

#include "core/json/comparison_work.h"
#include "core/json/json_internal.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::core::json;

/*===========================================================================*/
/*===========================================================================*/
// Free functions

std::string_view conjure::core::json::to_string(json_type type) noexcept {
    switch (type) {
        case json_type::NULL_VALUE: {
            return "null";
        }
        case json_type::BOOL: {
            return "bool";
        }
        case json_type::NUMBER: {
            return "number";
        }
        case json_type::STRING: {
            return "string";
        }
        case json_type::ARRAY: {
            return "array";
        }
        case json_type::OBJECT: {
            return "object";
        }
    }
    return "unknown";
}

json_type conjure::core::json::detail::type_of(yyjson_mut_val *node) noexcept {
    switch (yyjson_mut_get_type(node)) {
        case YYJSON_TYPE_BOOL: {
            return json_type::BOOL;
        }
        case YYJSON_TYPE_NUM: {
            return json_type::NUMBER;
        }
        case YYJSON_TYPE_STR: {
            return json_type::STRING;
        }
        case YYJSON_TYPE_ARR: {
            return json_type::ARRAY;
        }
        case YYJSON_TYPE_OBJ: {
            return json_type::OBJECT;
        }
        default: {
            return json_type::NULL_VALUE;
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Conversion helpers

namespace {
    yyjson_mut_val *node_of(const value &source) noexcept {
        return json::detail::as_node(json::detail::value_access::node(source));
    }

    error missing_error() {
        return error(error_code::NOT_FOUND, "value is missing");
    }

    error type_error(std::string_view expected, json_type found) {
        return error(error_code::INVALID_ARGUMENT, std::format("expected {}, found {}", expected, to_string(found)));
    }

    error range_error(std::string_view number, std::string_view target) {
        return error(error_code::OUT_OF_RANGE, std::format("{} is out of range for {}", number, target));
    }

    // True when the double is a whole number that a 64-bit integer type could hold.
    bool is_integral_real(f64 number) noexcept {
        return std::isfinite(number) && std::trunc(number) == number;
    }

    // Every key read and index step of value equality must be counted here, or the F247 work bounds miss it.
    std::string_view read_equality_key(yyjson_mut_val *key, u64 &keyReads) noexcept {
        ++keyReads;
        return json::detail::node_string(key);
    }

    // True when both objects list the same keys in the same order; the common case, which lets
    // the members be compared pairwise.
    bool same_key_sequence(yyjson_mut_val *lhs, yyjson_mut_val *rhs, u64 &keyReads) noexcept {
        yyjson_mut_obj_iter left = yyjson_mut_obj_iter_with(lhs);
        yyjson_mut_obj_iter right = yyjson_mut_obj_iter_with(rhs);
        while (yyjson_mut_obj_iter_has_next(&left)) {
            yyjson_mut_val *leftKey = yyjson_mut_obj_iter_next(&left);
            yyjson_mut_val *rightKey = yyjson_mut_obj_iter_next(&right);
            if (read_equality_key(leftKey, keyReads) != read_equality_key(rightKey, keyReads)) {
                return false;
            }
        }
        return true;
    }

    // One pair of containers whose children are still being compared. Elements and members live
    // on circular lists (key -> value -> next key), so a cursor plus a count walks them.
    struct compare_frame {
        yyjson_mut_val *leftCursor = nullptr;       // Next left element or key.
        yyjson_mut_val *rightCursor = nullptr;      // Next right element or key in lockstep.
        std::optional<usize> index = std::nullopt;  // Null: same key sequence, compare pairwise.
        usize remaining = 0;
        bool isObject = false;
    };

    struct indexed_member {
        yyjson_mut_val *key = nullptr;
        usize position = 0;
        usize consumed = 0;     // Used only on the first entry of each equal-key range.
    };

    // Each index lies immediately below its frame. One resize provides the entire index even
    // when the standard library allocates debug iterators separately.
    using stack_entry = std::variant<indexed_member, compare_frame>;

    // Index the right-hand members by key and original position, then push their frame.
    void push_indexed_frame(std::vector<stack_entry> &stack, compare_frame frame, yyjson_mut_val *rhs, u64 &keyReads) {
        frame.index = stack.size();
        stack.resize(stack.size() + frame.remaining + 1);
        stack_entry *first = stack.data() + *frame.index;
        yyjson_mut_obj_iter iterator = yyjson_mut_obj_iter_with(rhs);
        for (usize position = 0; position < frame.remaining; ++position) {
            first[position] = indexed_member{yyjson_mut_obj_iter_next(&iterator), position, 0};
        }
        std::sort(first, first + frame.remaining, [&keyReads](const stack_entry &left, const stack_entry &right) {
            const auto &lhsMember = std::get<indexed_member>(left);
            const auto &rhsMember = std::get<indexed_member>(right);
            const std::string_view lhsKey = read_equality_key(lhsMember.key, keyReads);
            const int order = lhsKey.compare(read_equality_key(rhsMember.key, keyReads));
            return order == 0 ? lhsMember.position < rhsMember.position : order < 0;
        });
        stack.back() = frame;
    }

    // Consume the next unused right-hand occurrence of this key, or return null if none remains.
    yyjson_mut_val *take_next_occurrence(stack_entry *begin, stack_entry *end, std::string_view key, u64 &keyReads) {
        const auto beforeKey = [&keyReads](const stack_entry &entry, std::string_view name) {
            return read_equality_key(std::get<indexed_member>(entry).key, keyReads) < name;
        };
        stack_entry *first = std::lower_bound(begin, end, key, beforeKey);
        if (first == end) {
            return nullptr;
        }
        usize &consumed = std::get<indexed_member>(*first).consumed;
        if (consumed >= static_cast<usize>(end - first)) {
            return nullptr;
        }
        yyjson_mut_val *candidate = std::get<indexed_member>(first[consumed]).key;
        if (read_equality_key(candidate, keyReads) != key) {
            return nullptr;
        }
        ++consumed;
        return yyjson_mut_obj_iter_get_val(candidate);
    }

    // Checks a pair of values; containers of equal size are pushed so their children follow.
    bool enter(yyjson_mut_val *lhs, yyjson_mut_val *rhs, std::vector<stack_entry> &stack, u64 &keyReads) {
        const yyjson_type type = yyjson_mut_get_type(lhs);
        if (type != yyjson_mut_get_type(rhs)) {
            return false;
        }

        if (type == YYJSON_TYPE_ARR) {
            if (yyjson_mut_arr_size(lhs) != yyjson_mut_arr_size(rhs)) {
                return false;
            }
            compare_frame frame = {};
            frame.leftCursor = yyjson_mut_arr_get_first(lhs);
            frame.rightCursor = yyjson_mut_arr_get_first(rhs);
            frame.remaining = yyjson_mut_arr_size(lhs);
            stack.emplace_back(frame);
            return true;
        }

        if (type == YYJSON_TYPE_OBJ) {
            if (yyjson_mut_obj_size(lhs) != yyjson_mut_obj_size(rhs)) {
                return false;
            }
            yyjson_mut_obj_iter left = yyjson_mut_obj_iter_with(lhs);
            yyjson_mut_obj_iter right = yyjson_mut_obj_iter_with(rhs);
            compare_frame frame = {};
            frame.leftCursor = yyjson_mut_obj_iter_next(&left);
            frame.rightCursor = yyjson_mut_obj_iter_next(&right);
            frame.remaining = yyjson_mut_obj_size(lhs);
            frame.isObject = true;
            if (same_key_sequence(lhs, rhs, keyReads)) {
                stack.emplace_back(frame);
            } else {
                push_indexed_frame(stack, frame, rhs, keyReads);
            }
            return true;
        }

        return yyjson_mut_equals(lhs, rhs);
    }

    // yyjson's own equality looks members up by key, which misjudges objects with duplicate keys.
    // Pair duplicates in occurrence order as in the canonical text. With equal sizes, consuming
    // one right entry per left member leaves nothing unmatched. The explicit stack handles depth.
    bool structurally_equal(yyjson_mut_val *lhs, yyjson_mut_val *rhs, u64 &keyReads) {
        std::vector<stack_entry> stack = {};
        if (!enter(lhs, rhs, stack, keyReads)) {
            return false;
        }

        while (!stack.empty()) {
            compare_frame &top = std::get<compare_frame>(stack.back());
            if (top.remaining == 0) {
                stack.resize(top.index.value_or(stack.size() - 1));
                continue;
            }
            --top.remaining;

            yyjson_mut_val *leftItem = nullptr;
            yyjson_mut_val *rightItem = nullptr;
            if (!top.isObject) {
                leftItem = top.leftCursor;
                rightItem = top.rightCursor;
                top.leftCursor = leftItem->next;
                top.rightCursor = rightItem->next;
            } else {
                yyjson_mut_val *leftKey = top.leftCursor;
                leftItem = leftKey->next;
                top.leftCursor = leftItem->next;
                if (top.index) {
                    stack_entry *index = stack.data() + *top.index;
                    const std::string_view key = read_equality_key(leftKey, keyReads);
                    rightItem = take_next_occurrence(index, &stack.back(), key, keyReads);
                    if (rightItem == nullptr) {
                        return false;
                    }
                } else {
                    rightItem = top.rightCursor->next;
                    top.rightCursor = rightItem->next;
                }
            }

            // 'top' may dangle once enter() pushes; nothing below touches it.
            if (!enter(leftItem, rightItem, stack, keyReads)) {
                return false;
            }
        }
        return true;
    }

    template <typename Target>
    result<Target> convert_integer(const value &source, std::string_view targetName) {
        yyjson_mut_val *node = node_of(source);
        if (node == nullptr) {
            return missing_error();
        }
        if (!yyjson_mut_is_num(node)) {
            return type_error("integer", source.type());
        }

        if (yyjson_mut_is_uint(node)) {
            const u64 number = yyjson_mut_get_uint(node);
            if (!std::in_range<Target>(number)) {
                return range_error(std::format("{}", number), targetName);
            }
            return static_cast<Target>(number);
        }

        if (yyjson_mut_is_sint(node)) {
            const i64 number = yyjson_mut_get_sint(node);
            if (!std::in_range<Target>(number)) {
                return range_error(std::format("{}", number), targetName);
            }
            return static_cast<Target>(number);
        }

        // A real is accepted when it is a whole number inside the target range. The upper bound is
        // exclusive because casting the maximum of a 64-bit type to double rounds up to 2^63/2^64.
        const f64 number = yyjson_mut_get_real(node);
        if (!is_integral_real(number)) {
            return error(error_code::INVALID_ARGUMENT, std::format("expected integer, found real {}", number));
        }
        const f64 lowest = static_cast<f64>(std::numeric_limits<Target>::min());
        const f64 pastHighest = static_cast<f64>(std::numeric_limits<Target>::max()) + 1.0;
        if (number < lowest || number >= pastHighest) {
            return range_error(std::format("{}", number), targetName);
        }
        return static_cast<Target>(number);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// value

json_type value::type() const noexcept {
    return detail::type_of(detail::as_node(mNode));
}

bool value::is_null() const noexcept {
    return mNode == nullptr || yyjson_mut_is_null(detail::as_node(mNode));
}

bool value::is_bool() const noexcept {
    return yyjson_mut_is_bool(detail::as_node(mNode));
}

bool value::is_number() const noexcept {
    return yyjson_mut_is_num(detail::as_node(mNode));
}

bool value::is_string() const noexcept {
    return yyjson_mut_is_str(detail::as_node(mNode));
}

bool value::is_array() const noexcept {
    return yyjson_mut_is_arr(detail::as_node(mNode));
}

bool value::is_object() const noexcept {
    return yyjson_mut_is_obj(detail::as_node(mNode));
}

bool value::is_integer() const noexcept {
    return yyjson_mut_is_int(detail::as_node(mNode));
}

bool value::as_bool(bool fallback) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (!yyjson_mut_is_bool(node)) {
        return fallback;
    }
    return yyjson_mut_get_bool(node);
}

i64 value::as_i64(i64 fallback) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (yyjson_mut_is_sint(node)) {
        return yyjson_mut_get_sint(node);
    }
    if (yyjson_mut_is_uint(node)) {
        const u64 number = yyjson_mut_get_uint(node);
        if (!std::in_range<i64>(number)) {
            return fallback;
        }
        return static_cast<i64>(number);
    }
    if (yyjson_mut_is_real(node)) {
        const f64 number = yyjson_mut_get_real(node);
        if (!is_integral_real(number) || number < -9223372036854775808.0 || number >= 9223372036854775808.0) {
            return fallback;
        }
        return static_cast<i64>(number);
    }
    return fallback;
}

u64 value::as_u64(u64 fallback) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (yyjson_mut_is_uint(node)) {
        return yyjson_mut_get_uint(node);
    }
    if (yyjson_mut_is_sint(node)) {
        const i64 number = yyjson_mut_get_sint(node);
        if (number < 0) {
            return fallback;
        }
        return static_cast<u64>(number);
    }
    if (yyjson_mut_is_real(node)) {
        const f64 number = yyjson_mut_get_real(node);
        if (!is_integral_real(number) || number < 0.0 || number >= 18446744073709551616.0) {
            return fallback;
        }
        return static_cast<u64>(number);
    }
    return fallback;
}

f64 value::as_f64(f64 fallback) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (!yyjson_mut_is_num(node)) {
        return fallback;
    }
    return yyjson_mut_get_num(node);
}

f32 value::as_f32(f32 fallback) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (!yyjson_mut_is_num(node)) {
        return fallback;
    }
    // Narrowing a double outside the float range is undefined behaviour, not a saturation.
    const f64 number = yyjson_mut_get_num(node);
    if (std::fabs(number) > static_cast<f64>(std::numeric_limits<f32>::max())) {
        return fallback;
    }
    return static_cast<f32>(number);
}

std::string_view value::as_string(std::string_view fallback) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (!yyjson_mut_is_str(node)) {
        return fallback;
    }
    return detail::node_string(node);
}

usize value::size() const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (yyjson_mut_is_arr(node)) {
        return yyjson_mut_arr_size(node);
    }
    if (yyjson_mut_is_obj(node)) {
        return yyjson_mut_obj_size(node);
    }
    return 0;
}

value value::operator[](usize index) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (!yyjson_mut_is_arr(node)) {
        return value();
    }
    return value(yyjson_mut_arr_get(node, index), mOwner);
}

value value::operator[](std::string_view key) const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    if (!yyjson_mut_is_obj(node)) {
        return value();
    }
    return value(yyjson_mut_obj_getn(node, detail::key_data(key), key.size()), mOwner);
}

value value::at_pointer(std::string_view pointer) const noexcept {
    if (pointer.empty()) {
        return *this;
    }
    return value(yyjson_mut_ptr_getn(detail::as_node(mNode), pointer.data(), pointer.size()), mOwner);
}

bool value::contains(std::string_view key) const noexcept {
    return (*this)[key].is_valid();
}

std::optional<value> value::get(std::string_view key) const noexcept {
    const value found = (*this)[key];
    if (!found.is_valid()) {
        return std::nullopt;
    }
    return found;
}

value::array_iterator value::begin() const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    const usize count = yyjson_mut_arr_size(node);
    if (count == 0) {
        return array_iterator();
    }
    return array_iterator(yyjson_mut_arr_get_first(node), count, mOwner);
}

value::array_iterator value::end() const noexcept {
    return array_iterator();
}

value::object_range value::members() const noexcept {
    yyjson_mut_val *node = detail::as_node(mNode);
    const usize count = yyjson_mut_obj_size(node);
    if (count == 0) {
        return object_range();
    }
    yyjson_mut_obj_iter iterator = yyjson_mut_obj_iter_with(node);
    return object_range(object_iterator(yyjson_mut_obj_iter_next(&iterator), count, mOwner));
}

bool value::operator==(const value &other) const {
    if (mNode == nullptr || other.mNode == nullptr) {
        return mNode == other.mNode;
    }
    u64 keyReads = 0;
    const bool equal = structurally_equal(detail::as_node(mNode), detail::as_node(other.mNode), keyReads);
    detail::sEqualityKeyReads += keyReads;
    return equal;
}


/*===========================================================================*/
/*===========================================================================*/
// Iterators

value value::array_iterator::operator*() const noexcept {
    return value(mNode, mOwner);
}

value::array_iterator &value::array_iterator::operator++() noexcept {
    if (mRemaining == 0) {
        return *this;
    }
    --mRemaining;
    // Elements form a circular singly linked list; the count stops us before wrapping around.
    mNode = mRemaining == 0 ? nullptr : detail::as_node(mNode)->next;
    return *this;
}

value::array_iterator value::array_iterator::operator++(int) noexcept {
    const array_iterator previous = *this;
    ++(*this);
    return previous;
}

member value::object_iterator::operator*() const noexcept {
    yyjson_mut_val *key = detail::as_node(mKey);
    return member{detail::node_string(key), value(key->next, mOwner)};
}

value::object_iterator &value::object_iterator::operator++() noexcept {
    if (mRemaining == 0) {
        return *this;
    }
    --mRemaining;
    // Keys and values alternate on one circular list: key -> value -> next key.
    mKey = mRemaining == 0 ? nullptr : detail::as_node(mKey)->next->next;
    return *this;
}

value::object_iterator value::object_iterator::operator++(int) noexcept {
    const object_iterator previous = *this;
    ++(*this);
    return previous;
}


/*===========================================================================*/
/*===========================================================================*/
// Built-in converters

result<bool> json_converter<bool>::from_json(const value &source) {
    yyjson_mut_val *node = node_of(source);
    if (node == nullptr) {
        return missing_error();
    }
    if (!yyjson_mut_is_bool(node)) {
        return type_error("bool", source.type());
    }
    return yyjson_mut_get_bool(node);
}

result<i8> json_converter<i8>::from_json(const value &source) {
    return convert_integer<i8>(source, "i8");
}

result<i16> json_converter<i16>::from_json(const value &source) {
    return convert_integer<i16>(source, "i16");
}

result<i32> json_converter<i32>::from_json(const value &source) {
    return convert_integer<i32>(source, "i32");
}

result<i64> json_converter<i64>::from_json(const value &source) {
    return convert_integer<i64>(source, "i64");
}

result<u8> json_converter<u8>::from_json(const value &source) {
    return convert_integer<u8>(source, "u8");
}

result<u16> json_converter<u16>::from_json(const value &source) {
    return convert_integer<u16>(source, "u16");
}

result<u32> json_converter<u32>::from_json(const value &source) {
    return convert_integer<u32>(source, "u32");
}

result<u64> json_converter<u64>::from_json(const value &source) {
    return convert_integer<u64>(source, "u64");
}

result<f32> json_converter<f32>::from_json(const value &source) {
    yyjson_mut_val *node = node_of(source);
    if (node == nullptr) {
        return missing_error();
    }
    if (!yyjson_mut_is_num(node)) {
        return type_error("number", source.type());
    }
    const f64 number = yyjson_mut_get_num(node);
    if (std::fabs(number) > static_cast<f64>(std::numeric_limits<f32>::max())) {
        return range_error(std::format("{}", number), "f32");
    }
    return static_cast<f32>(number);
}

result<f64> json_converter<f64>::from_json(const value &source) {
    yyjson_mut_val *node = node_of(source);
    if (node == nullptr) {
        return missing_error();
    }
    if (!yyjson_mut_is_num(node)) {
        return type_error("number", source.type());
    }
    return yyjson_mut_get_num(node);
}

result<std::string> json_converter<std::string>::from_json(const value &source) {
    yyjson_mut_val *node = node_of(source);
    if (node == nullptr) {
        return missing_error();
    }
    if (!yyjson_mut_is_str(node)) {
        return type_error("string", source.type());
    }
    return std::string(detail::node_string(node));
}

result<uuid> json_converter<uuid>::from_json(const value &source) {
    yyjson_mut_val *node = node_of(source);
    if (node == nullptr) {
        return missing_error();
    }
    if (!yyjson_mut_is_str(node)) {
        return type_error("uuid string", source.type());
    }
    const std::string_view text = detail::node_string(node);
    const std::optional<uuid> parsed = uuid::parse(text);
    if (!parsed.has_value()) {
        return error(error_code::PARSE_FAILURE, std::format("'{}' is not a uuid", text));
    }
    return *parsed;
}
