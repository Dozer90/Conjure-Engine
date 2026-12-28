#include "ui/runtime_parts.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"

#include <algorithm>
#include <array>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        static_assert(static_cast<u8>(element_property::VISIBLE) == static_cast<u8>(element_member::VISIBLE));
        static_assert(static_cast<u8>(element_property::ENABLED) == static_cast<u8>(element_member::ENABLED));
        static_assert(static_cast<u8>(element_property::LABEL_TEXT) == static_cast<u8>(element_member::LABEL_TEXT));
        static_assert(static_cast<u8>(element_property::COLOUR) == static_cast<u8>(element_member::COLOUR));
        static_assert(static_cast<u8>(element_property::IMAGE) == static_cast<u8>(element_member::IMAGE));
        static_assert(static_cast<u8>(element_property::VALUE) == static_cast<u8>(element_member::VALUE));

        static_assert(MAX_ELEMENT_WRITES < PROGRAM_NONE, "a write's place fits the queue's table");

        constexpr u8 exposed_bit(element_member member) noexcept {
            return static_cast<u8>(1u << static_cast<u32>(member));
        }

        // The members a binding can write.
        constexpr std::array<element_member, 5> EXPOSED_BINDABLE = {
          element_member::VISIBLE,
          element_member::ENABLED,
          element_member::LABEL_TEXT,
          element_member::COLOUR,
          element_member::IMAGE,
        };

        // What a name that is no exposed thing of the kind asked for is.
        [[nodiscard]] lookup_status exposed_status_of(const ui_program &program, std::string_view name) noexcept {
            const program_contract &contract = program.contract;
            const auto named = [name](const auto &member) { return member.name == name; };
            if (contract.find(name) != PROGRAM_NONE ||
                std::any_of(contract.elements.begin(), contract.elements.end(), named)) {
                return lookup_status::KIND_MISMATCH;
            }
            const bool node = !name.empty() && std::any_of(program.nodes.begin(), program.nodes.end(), named);
            return node ? lookup_status::NOT_EXPOSED : lookup_status::NOT_FOUND;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // exposed_elements

    exposed_elements::exposed_elements(const ui_program &program) :
        mFirstSlot(static_cast<member_index>(program.contract.properties.size())) {
        if (program.contract.elements.empty()) {
            return;
        }
        mNodes.resize(program.nodes.size());
        for (const program_element &element : program.contract.elements) {
            node_entry &entry = mNodes[element.node];
            entry.exposed = true;
            entry.firstMember = member_at(mSlots.size());
            for (const element_member member : element.members) {
                entry.listed = static_cast<u8>(entry.listed | exposed_bit(member));
                mSlots.push_back(element_slot{.node = element.node, .member = member});
            }
        }
        for (const program_binding &binding : program.bindings) {
            for (const element_member member : EXPOSED_BINDABLE) {
                if (binding.property == node_property_of(member)) {
                    node_entry &entry = mNodes[binding.node];
                    entry.bound = static_cast<u8>(entry.bound | exposed_bit(member));
                }
            }
        }
    }

    bool exposed_elements::is_bound(u16 node, element_member member) const noexcept {
        return node < mNodes.size() && (mNodes[node].bound & exposed_bit(member)) != 0;
    }

    member_index exposed_elements::member_of(u16 node, element_member member) const noexcept {
        if (!is_exposed(node) || (mNodes[node].listed & exposed_bit(member)) == 0) {
            return NO_MEMBER;
        }
        // An element's slots stand in element_member's order.
        usize place = place_of(mNodes[node].firstMember);
        while (mSlots[place].member != member) {
            ++place;
        }
        return member_at(place);
    }

    const element_slot *exposed_elements::slot_of(member_index member) const noexcept {
        const bool slot = member >= mFirstSlot && place_of(member) < mSlots.size();
        return slot ? &mSlots[place_of(member)] : nullptr;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // element_write_queue

    core::result<void> element_write_queue::put(u16 node, element_member member, const value_view &value) {
        CONJURE_ASSERT(place_index(node, member) < mPlaces.size(), "element_write_queue: no node {}", node);
        u16 &place = mPlaces[place_index(node, member)];
        if (place == PROGRAM_NONE) {
            if (mWaiting >= MAX_ELEMENT_WRITES) {
                return core::make_error(
                  ui_error::QUEUE_FULL,
                  "an instance takes at most {} writes to its elements in a frame",
                  MAX_ELEMENT_WRITES
                );
            }
            if (mWaiting == mWrites.size()) {
                mWrites.push_back(std::make_unique<element_write>());
            }
            place = static_cast<u16>(mWaiting);
            ++mWaiting;
        }
        element_write &write = *mWrites[place];
        write.node = node;
        write.member = member;
        write.kind = value.kind();
        write.inlineValue = value.inline_bytes();
        write.text.assign(value.bytes());
        return core::status::success();
    }

    std::optional<value_view> element_write_queue::find(u16 node, element_member member) const noexcept {
        const usize index = place_index(node, member);
        if (index >= mPlaces.size() || mPlaces[index] == PROGRAM_NONE) {
            return std::nullopt;
        }
        return value_of(*mWrites[mPlaces[index]]);
    }

    void element_write_queue::apply(element_tree &tree) {
        for (usize index = 0; index < mWaiting; ++index) {
            const element_write &write = *mWrites[index];
            // set_element checked the node, the property and the kind.
            CONJURE_UNUSED(tree.apply(write.node, node_property_of(write.member), value_of(write)));
            mPlaces[place_index(write.node, write.member)] = PROGRAM_NONE;
        }
        mWaiting = 0;
    }

    value_view element_write_queue::value_of(const element_write &write) noexcept {
        return write.kind == value_kind::STRING ? value_view::of_string(write.text)
                                                : value_view::of_inline(write.kind, write.inlineValue);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Members of elements

    node_property node_property_of(element_member member) noexcept {
        switch (member) {
            case element_member::VISIBLE:
                return node_property::VISIBLE;
            case element_member::ENABLED:
                return node_property::ENABLED;
            case element_member::LABEL_TEXT:
                return node_property::LABEL_TEXT;
            case element_member::COLOUR:
                return node_property::COLOUR;
            case element_member::IMAGE:
                return node_property::IMAGE;
            case element_member::VALUE:
                break;
        }
        CONJURE_ASSERT(false, "no node has a value");
        return node_property::VISIBLE;
    }

    value_kind kind_of(element_member member) noexcept {
        switch (member) {
            case element_member::VISIBLE:
            case element_member::ENABLED:
                return value_kind::BOOL;
            case element_member::LABEL_TEXT:
                return value_kind::STRING;
            case element_member::COLOUR:
                return value_kind::COLOUR;
            case element_member::IMAGE:
                return value_kind::ASSET;
            case element_member::VALUE:
                break;
        }
        CONJURE_ASSERT(false, "no node has a value");
        return value_kind::BOOL;
    }

    value_view shown_value(const element &shown, element_member member) noexcept {
        switch (member) {
            case element_member::VISIBLE:
                return value_view::of_bool(shown.visible);
            case element_member::ENABLED:
                return value_view::of_bool(shown.enabled);
            case element_member::LABEL_TEXT:
                return value_view::of_string(shown.text);
            case element_member::COLOUR:
                return value_view::of_colour(shown.colour);
            case element_member::IMAGE:
                return value_view::of_asset(shown.image);
            case element_member::VALUE:
                break;
        }
        CONJURE_ASSERT(false, "no node has a value");
        return {};
    }

    core::error binding_owned(const ui_program &program, u16 node, element_member member) {
        const auto writes = [node, member](const program_binding &binding) {
            return binding.node == node && binding.property == node_property_of(member);
        };
        const auto names = [node](const program_element &element) { return element.node == node; };
        const std::vector<program_element> &elements = program.contract.elements;
        const auto binding = std::find_if(program.bindings.begin(), program.bindings.end(), writes);
        const auto element = std::find_if(elements.begin(), elements.end(), names);
        const bool found = binding != program.bindings.end() && element != elements.end();
        CONJURE_ASSERT(found, "binding_owned: no binding writes this member of node {}", node);
        const std::string_view source =
          found ? std::string_view(program.contract.properties[binding->source].name) : std::string_view();
        return core::make_error(
          ui_error::BINDING_OWNED,
          "{}: a binding writes '{}' of '{}' from '{}', so Game code only reads it: write '{}' instead",
          program.contract.name,
          ELEMENT_MEMBER_NAMES[static_cast<usize>(member)],
          found ? std::string_view(element->name) : std::string_view(),
          source,
          source
        );
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Lookup by name

    param_lookup find_exposed_property(const ui_program &program, std::string_view name) noexcept {
        const std::vector<program_property> &properties = program.contract.properties;
        const u16 member = program.contract.find(name);
        if (member >= properties.size()) {
            return {.status = exposed_status_of(program, name)};
        }
        return {
          .status = lookup_status::OK,
          .kind = static_cast<value_kind>(properties[member].kind),
          .direction = static_cast<member_direction>(properties[member].direction),
          .member = member,
          .typeHash = property_type_hash(program.contract, properties[member]),
        };
    }

    node_lookup find_exposed_node(const ui_program &program, std::string_view path) noexcept {
        const usize end = path.find('/');
        const std::string_view name = path.substr(0, end);
        for (const program_element &element : program.contract.elements) {
            if (element.name == name) {
                // Only a nested widget or a repeat holds names of its own, and this version has neither.
                return end == std::string_view::npos ? node_lookup{lookup_status::OK, element.node} : node_lookup{};
            }
        }
        return {.status = exposed_status_of(program, name)};
    }
}
