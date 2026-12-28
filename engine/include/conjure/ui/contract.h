#pragma once

#include "conjure/ui/handles.h"
#include "conjure/ui/value.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>
#include <vector>

// A UI document's contract (docs/design/19_ui_system.md 7.1, 7.5, 8.2): the members Game code reads and writes, with
// the member index each one takes in the presentation store and in the generated C# facade.
//
//   const ui::contract &hud = document.contract();
//   const ui::contract_property *health = hud.find_property("Health");   // its index is its store slot
//
// Member indices are dense: the properties take 0..P-1 in member-id order, the members the exposed elements list the
// next ones, element by element in member-id order (all of these are store slots), and the events the last ones in
// member-id order. A subscription to a property's index is its Changed event. The hash covers the contract's name and
// every member's id, name, category, kind and direction; defaults and maxBytes are left out, so editing a default keeps
// the generated code valid.

namespace conjure::ui {

    /// <summary>
    /// One exposed property: its stable id, its name, the kind it stores and who may write it.
    /// </summary>
    struct contract_property {
        u32 id = 0;
        std::string name = {};
        value_kind kind = value_kind::BOOL;
        member_direction direction = member_direction::SHARED;
        member_index index = NO_MEMBER;
        u32 maxBytes = 0;               // STRING: the bytes the store reserves; 0 for other kinds

        [[nodiscard]] bool operator==(const contract_property &) const = default;
    };

    /// <summary>
    /// One exposed event the document emits (it carries no payload in this version of the engine).
    /// </summary>
    struct contract_event {
        u32 id = 0;
        std::string name = {};
        member_index index = NO_MEMBER;

        [[nodiscard]] bool operator==(const contract_event &) const = default;
    };

    /// <summary>
    /// One exposed element: a node of the document Game code reaches under this name (ui_runtime::find_element).
    /// </summary>
    struct contract_element {
        u32 id = 0;
        std::string name = {};

        [[nodiscard]] bool operator==(const contract_element &) const = default;
    };

    /// <summary>
    /// A contract a widget's extends (19 18.9): its hash and how many members of each sort it has. In the derived
    /// contract they come first among the members of their sort.
    /// </summary>
    struct contract_ancestor {
        u64 hash = 0;
        u16 properties = 0;
        u16 elementMembers = 0;
        u16 events = 0;

        [[nodiscard]] bool operator==(const contract_ancestor &) const = default;
    };

    /// <summary>
    /// A document's contract: its name (the generated C# class), its members by member index, and its hash.
    /// </summary>
    struct CONJURE_API contract {
        std::string name = {};
        std::vector<contract_property> properties = {};     // properties[i].index == i
        std::vector<contract_event> events = {};            // events[i].index == events[0].index + i
        std::vector<contract_element> elements = {};        // in member-id order
        std::vector<contract_ancestor> ancestors = {};      // the contracts it extends, the nearest first
        u64 hash = 0;

        [[nodiscard]] bool operator==(const contract &) const = default;

        /// <summary>
        /// The property of that name, or nullptr.
        /// </summary>
        [[nodiscard]] const contract_property *find_property(std::string_view memberName) const noexcept;

        /// <summary>
        /// The event of that name, or nullptr.
        /// </summary>
        [[nodiscard]] const contract_event *find_event(std::string_view memberName) const noexcept;

        /// <summary>
        /// This contract's index of a member that a facade of the contract with 'contractHash' calls 'member': the same
        /// for its own hash, and the inherited member's for an ancestor's. NO_MEMBER for another hash and for an index
        /// the ancestor does not have.
        /// </summary>
        [[nodiscard]] member_index own_index(u64 contractHash, member_index member) const noexcept;
    };
}
