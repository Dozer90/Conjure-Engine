#include "document.h"
#include "literal.h"
#include "program.h"

#include "conjure/core/hash.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

// The contract's lookups, the check of a value against its type, and the contract hash
// (docs/design/19_ui_system.md 7.5): FNV-1a 64 over the contract name, then every exposed member in member-id order.
// Numbers are hashed little-endian and strings as a u32 byte count and their bytes:
//
//   string contract name
//   per member: u32 id, u8 category (0 property, 1 event, 2 element), string name, then
//     property: kind, u8 direction (ui::member_direction's value), then
//               ENUM: u64 hash of its enum
//               RECORD, LIST: u64 hash of its record
//     event:    u32 payload field count (0 in this build), then per field string name, u8 kind
//     element:  u8 the type of its node (node_type's value), u8 1 for a container and 0 for another node, u32 member
//               count, then per member u8 its element_member value, in ascending order
//
//   kind:   u8 ui::value_kind's value; for an ASSET whose type the contract names, that value + 0x80, then u8 the type
//           (1 image, 2 document, 3 audio, 4 font). A member's asset type stands after its direction.
//   enum:   FNV-1a 64 over string name, u32 value count, then per value string name
//   record: FNV-1a 64 over string name, u32 field count, then per field u32 id, string name, kind, and for an ENUM
//           field u64 hash of its enum
//
// The generated C# depends on all of these: the enums and records become types with their own names, and an ASSET's
// type its reference's. Defaults, capacities and a record's key are left out, so changing them keeps the hash; a
// rename, a kind or direction, a payload, an enum's values or their order, a record's fields or their order, or the
// contract's name changes it. A type no member uses is no part of it. The generated C# bakes this value, so the bytes
// never change for a contract this build accepts. Each enum and record is hashed once, however many members use it.
//
// The public hash (7.7) has the PUBLIC members among the others in id order, and after each member u8 its access (2
// PUBLIC, 3 EXPOSED). The bytes of a PUBLIC one: u32 id, u8 category (3 a function), string name, string signature
// (stored_behaviour.cpp writes it), then for each enum or record that the signature names u64 its hash.

namespace conjure::ui::detail {

    namespace {

        class contract_hasher {
            private:
                u64 mHash = core::hash::FNV1A64_OFFSET_BASIS;

            public:
                void add_u8(u8 value) noexcept {
                    mHash = core::hash::fnv1a64_step(mHash, value);
                }

                void add_u32(u32 value) noexcept {
                    for (u32 shift = 0; shift < 32; shift += 8) {
                        add_u8(static_cast<u8>((value >> shift) & 0xFFu));
                    }
                }

                void add_u64(u64 value) noexcept {
                    add_u32(static_cast<u32>(value & 0xFFFFFFFFu));
                    add_u32(static_cast<u32>(value >> 32));
                }

                void add_string(std::string_view text) noexcept {
                    add_u32(static_cast<u32>(text.size()));
                    for (const char character : text) {
                        add_u8(static_cast<u8>(character));
                    }
                }

                [[nodiscard]] u64 value() const noexcept {
                    return mHash;
                }
        };

        constexpr u8 CONTRACT_TYPED_ASSET = 0x80;

        void contract_add_kind(contract_hasher &hasher, program_kind kind, program_asset_type assetType) noexcept {
            const bool typed = kind == program_kind::ASSET && assetType != program_asset_type::ANY;
            hasher.add_u8(static_cast<u8>(static_cast<u32>(kind) + (typed ? CONTRACT_TYPED_ASSET : 0u)));
        }

        void contract_add_asset(contract_hasher &hasher, program_kind kind, program_asset_type assetType) noexcept {
            if (kind == program_kind::ASSET && assetType != program_asset_type::ANY) {
                hasher.add_u8(static_cast<u8>(assetType));
            }
        }

        [[nodiscard]] u64 contract_enum_hash(const program_enum &type) noexcept {
            contract_hasher hasher = {};
            hasher.add_string(type.name);
            hasher.add_u32(static_cast<u32>(type.values.size()));
            for (const std::string &value : type.values) {
                hasher.add_string(value);
            }
            return hasher.value();
        }

        // 'enumHash' gives the hash of the contract's enum at an index.
        template <typename EnumHash>
        [[nodiscard]] u64 contract_record_hash(const program_record &record, const EnumHash &enumHash) noexcept {
            contract_hasher hasher = {};
            hasher.add_string(record.name);
            hasher.add_u32(static_cast<u32>(record.fields.size()));
            for (const program_field &field : record.fields) {
                hasher.add_u32(field.id);
                hasher.add_string(field.name);
                contract_add_kind(hasher, field.kind, field.assetType);
                contract_add_asset(hasher, field.kind, field.assetType);
                if (field.kind == program_kind::ENUM) {
                    hasher.add_u64(enumHash(field.type));
                }
            }
            return hasher.value();
        }

        void contract_add_type(contract_hasher &hasher, const std::vector<u64> &hashes, u16 type) noexcept {
            if (type < hashes.size()) {
                hasher.add_u64(hashes[type]);
            }
        }

        // The hash of each enum and record of a contract.
        struct contract_types {
            std::vector<u64> enums = {};
            std::vector<u64> records = {};
        };

        [[nodiscard]] contract_types contract_hash_types(const program_contract &contract) {
            contract_types types = {};
            types.enums.reserve(contract.enums.size());
            for (const program_enum &type : contract.enums) {
                types.enums.push_back(contract_enum_hash(type));
            }
            types.records.reserve(contract.records.size());
            for (const program_record &record : contract.records) {
                // A document that was refused is hashed too, and its types may name nothing.
                const auto enum_hash = [&types](u16 type) {
                    return type < types.enums.size() ? types.enums[type] : u64{0};
                };
                types.records.push_back(contract_record_hash(record, enum_hash));
            }
            return types;
        }

        void contract_add_member(
          contract_hasher &hasher,
          const ui_program &,
          const contract_types &types,
          const program_property &member
        ) noexcept {
            hasher.add_u32(member.id);
            hasher.add_u8(0);
            hasher.add_string(member.name);
            contract_add_kind(hasher, member.kind, member.assetType);
            hasher.add_u8(static_cast<u8>(member.direction));
            contract_add_asset(hasher, member.kind, member.assetType);
            if (member.kind == program_kind::ENUM) {
                contract_add_type(hasher, types.enums, member.type);
            } else if (member.kind == program_kind::RECORD || member.kind == program_kind::LIST) {
                contract_add_type(hasher, types.records, member.type);
            }
        }

        void contract_add_member(
          contract_hasher &hasher,
          const ui_program &,
          const contract_types &,
          const program_event &member
        ) noexcept {
            hasher.add_u32(member.id);
            hasher.add_u8(1);
            hasher.add_string(member.name);
            hasher.add_u32(0);
        }

        void contract_add_member(
          contract_hasher &hasher,
          const ui_program &program,
          const contract_types &,
          const program_element &member
        ) noexcept {
            hasher.add_u32(member.id);
            hasher.add_u8(2);
            hasher.add_string(member.name);
            // The generated type follows the node's: a container's is a plain element's.
            const program_node &node = program.nodes[member.node];
            hasher.add_u8(static_cast<u8>(node.type));
            hasher.add_u8(node.container.kind == container_kind::NONE ? 0 : 1);
            hasher.add_u32(static_cast<u32>(member.members.size()));
            for (const element_member slot : member.members) {
                hasher.add_u8(static_cast<u8>(slot));
            }
        }

        // A member below EXPOSED: its type is known by the text of its document.
        void contract_add_own(
          contract_hasher &hasher,
          const program_contract &contract,
          const contract_types &types,
          const own_member &member
        ) {
            hasher.add_u32(member.id);
            hasher.add_u8(static_cast<u8>(member.sort));
            hasher.add_string(member.name);
            hasher.add_string(member.signature);
            for (const std::string &name : member.types) {
                const auto named = [&name](const auto &type) { return type.name == name; };
                const auto type = std::find_if(contract.enums.begin(), contract.enums.end(), named);
                const auto record = std::find_if(contract.records.begin(), contract.records.end(), named);
                if (type != contract.enums.end()) {
                    hasher.add_u64(types.enums[static_cast<usize>(type - contract.enums.begin())]);
                } else if (record != contract.records.end()) {
                    hasher.add_u64(types.records[static_cast<usize>(record - contract.records.begin())]);
                }
            }
        }

        // Calls visit(member) for each property, event and element of the contract in id order.
        template <typename Visit>
        void contract_each_member(const program_contract &contract, const Visit &visit) {
            // The three lists are in id order: merge them.
            usize property = 0;
            usize event = 0;
            usize element = 0;
            const auto id_at = [](const auto &list, usize index) {
                return index < list.size() ? u64{list[index].id} : std::numeric_limits<u64>::max();
            };
            const usize count = contract.properties.size() + contract.events.size() + contract.elements.size();
            while (property + event + element < count) {
                const u64 nextProperty = id_at(contract.properties, property);
                const u64 nextEvent = id_at(contract.events, event);
                const u64 nextElement = id_at(contract.elements, element);
                if (nextElement < nextProperty && nextElement < nextEvent) {
                    visit(contract.elements[element++]);
                } else if (nextProperty < nextEvent) {
                    visit(contract.properties[property++]);
                } else {
                    visit(contract.events[event++]);
                }
            }
        }
    }

    usize program_contract::first_event() const noexcept {
        usize slots = properties.size();
        for (const program_element &element : elements) {
            slots += element.members.size();
        }
        return slots;
    }

    u16 program_contract::find(std::string_view memberName) const noexcept {
        for (usize index = 0; index < properties.size(); ++index) {
            if (properties[index].name == memberName) {
                return static_cast<u16>(index);
            }
        }
        for (usize index = 0; index < events.size(); ++index) {
            if (events[index].name == memberName) {
                return static_cast<u16>(first_event() + index);
            }
        }
        return PROGRAM_NONE;
    }

    namespace {

        // A LOCALISED_TEXT value: its key, and its arguments, each named once.
        [[nodiscard]] bool contract_text_valid(const program_contract &contract, const program_value &value) noexcept {
            if (value.text.size() > PROGRAM_TEXT_KEY_MAX_BYTES || value.names.size() != value.items.size() ||
                value.items.size() > PROGRAM_TEXT_MAX_ARGUMENTS) {
                return false;
            }
            for (usize index = 0; index < value.items.size(); ++index) {
                const program_value &argument = value.items[index];
                const bool typed = argument.kind == program_kind::INT || argument.kind == program_kind::FLOAT ||
                  argument.kind == program_kind::STRING || argument.kind == program_kind::DATETIME ||
                  argument.kind == program_kind::DURATION;
                const auto end = value.names.begin() + static_cast<std::ptrdiff_t>(index);
                const bool repeated = std::find(value.names.begin(), end, value.names[index]) != end;
                if (!typed || repeated || !is_argument_name(value.names[index]) ||
                    !value_valid(contract, argument.kind, PROGRAM_NONE, argument)) {
                    return false;
                }
            }
            return true;
        }
    }

    bool value_valid(
      const program_contract &contract,
      program_kind kind,
      u16 type,
      const program_value &value
    ) noexcept {
        if (value.kind != kind) {
            return false;
        }
        switch (kind) {
            case program_kind::ENUM:
                return type < contract.enums.size() && value.integer >= 0 &&
                  static_cast<usize>(value.integer) < contract.enums[type].values.size();
            case program_kind::LOCALISED_TEXT:
                return contract_text_valid(contract, value);
            case program_kind::RECORD: {
                if (type >= contract.records.size() || value.items.size() != contract.records[type].fields.size()) {
                    return false;
                }
                const std::vector<program_field> &fields = contract.records[type].fields;
                for (usize index = 0; index < fields.size(); ++index) {
                    const program_field &field = fields[index];
                    const bool single = field.kind != program_kind::RECORD && field.kind != program_kind::LIST;
                    if (!single || !value_valid(contract, field.kind, field.type, value.items[index])) {
                        return false;
                    }
                }
                return true;
            }
            case program_kind::LIST:
                return type < contract.records.size() && value.items.size() <= PROGRAM_LIST_MAX_ROWS &&
                  std::all_of(value.items.begin(), value.items.end(), [&contract, type](const program_value &row) {
                      return value_valid(contract, program_kind::RECORD, type, row);
                  });
            case program_kind::STRING:
                return value.text.size() <= PROGRAM_STRING_MAX_BYTES;
            case program_kind::DATETIME: {
                const i64 instant = program_milliseconds(value);
                return instant >= LITERAL_FIRST_DATETIME && instant <= LITERAL_LAST_DATETIME;
            }
            case program_kind::DURATION: {
                const i64 length = program_milliseconds(value);
                return length >= -LITERAL_MAX_DURATION && length <= LITERAL_MAX_DURATION;
            }
            case program_kind::BOOL:
            case program_kind::INT:
            case program_kind::FLOAT:
            case program_kind::COLOUR:
            case program_kind::ASSET:
            case program_kind::ID:
            case program_kind::ANCHOR:
                return true;
        }
        return false;
    }

    bool has_element_member(const program_node &node, element_member member) noexcept {
        switch (member) {
            case element_member::VISIBLE:
                return true;
            case element_member::ENABLED:
                return node.type == node_type::BUTTON;
            case element_member::LABEL_TEXT:
                return node.type == node_type::LABEL;
            case element_member::COLOUR:
                return node.container.kind == container_kind::NONE;
            case element_member::IMAGE:
                return node.type == node_type::IMAGE;
            case element_member::VALUE:
                return false;
        }
        return false;
    }

    u64 property_type_hash(const program_contract &contract, const program_property &property) noexcept {
        const auto enum_hash = [&contract](u16 type) { return contract_enum_hash(contract.enums[type]); };
        switch (property.kind) {
            case program_kind::ENUM:
                return enum_hash(property.type);
            case program_kind::RECORD:
            case program_kind::LIST:
                return contract_record_hash(contract.records[property.type], enum_hash);
            case program_kind::ASSET:
                return static_cast<u64>(property.assetType);
            case program_kind::BOOL:
            case program_kind::INT:
            case program_kind::FLOAT:
            case program_kind::COLOUR:
            case program_kind::STRING:
            case program_kind::LOCALISED_TEXT:
            case program_kind::ID:
            case program_kind::DATETIME:
            case program_kind::ANCHOR:
            case program_kind::DURATION:
                break;
        }
        return 0;
    }

    u64 compute_contract_hash(const ui_program &program) {
        const contract_types types = contract_hash_types(program.contract);
        contract_hasher hasher = {};
        hasher.add_string(program.contract.name);
        contract_each_member(program.contract, [&](const auto &member) {
            contract_add_member(hasher, program, types, member);
        });
        return hasher.value();
    }

    u64 compute_public_hash(const parsed_document &document) {
        const ui_program &program = document.program;
        const contract_types types = contract_hash_types(program.contract);
        std::vector<const own_member *> own = {};
        for (const own_member &member : document.ownMembers) {
            if (member.access == member_access::PUBLIC) {
                own.push_back(&member);
            }
        }
        std::sort(own.begin(), own.end(), [](const own_member *left, const own_member *right) {
            return left->id < right->id;
        });

        contract_hasher hasher = {};
        hasher.add_string(program.contract.name);
        auto next = own.begin();
        const auto add_own_below = [&](u64 id) {
            for (; next != own.end() && (*next)->id < id; ++next) {
                contract_add_own(hasher, program.contract, types, **next);
                hasher.add_u8(static_cast<u8>(member_access::PUBLIC));
            }
        };
        contract_each_member(program.contract, [&](const auto &member) {
            add_own_below(member.id);
            contract_add_member(hasher, program, types, member);
            hasher.add_u8(static_cast<u8>(member_access::EXPOSED));
        });
        add_own_below(std::numeric_limits<u64>::max());
        return hasher.value();
    }
}
