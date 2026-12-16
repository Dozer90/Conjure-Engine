#include "program.h"

#include "conjure/core/hash.h"

#include <string_view>

// The contract hash (docs/design/19_ui_system.md 7.5): FNV-1a 64 over the contract name, then every exposed member in
// member-id order. Numbers are hashed little-endian and strings as a u32 byte count and their bytes:
//
//   string contract name
//   per member: u32 id, u8 category (0 property, 1 event), string name, then
//     property: u8 kind (ui::value_kind's value), u8 direction (ui::member_direction's value)
//     event:    u32 payload field count (0 in this build), then per field string name, u8 kind
//
// Defaults and string capacities are left out, so changing them keeps the hash; a rename, a kind or direction, a
// payload or the contract's name changes it. The generated C# bakes this value, so the bytes never change for a
// contract this build accepts.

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
    }

    u16 program_contract::find(std::string_view memberName) const noexcept {
        for (usize index = 0; index < properties.size(); ++index) {
            if (properties[index].name == memberName) {
                return static_cast<u16>(index);
            }
        }
        for (usize index = 0; index < events.size(); ++index) {
            if (events[index].name == memberName) {
                return static_cast<u16>(properties.size() + index);
            }
        }
        return PROGRAM_NONE;
    }

    u64 compute_contract_hash(const program_contract &contract) noexcept {
        contract_hasher hasher = {};
        hasher.add_string(contract.name);
        // Both lists are in id order: merge them.
        usize property = 0;
        usize event = 0;
        while (property < contract.properties.size() || event < contract.events.size()) {
            const bool takeProperty = event == contract.events.size() ||
              (property < contract.properties.size() && contract.properties[property].id < contract.events[event].id);
            if (takeProperty) {
                const program_property &member = contract.properties[property++];
                hasher.add_u32(member.id);
                hasher.add_u8(0);
                hasher.add_string(member.name);
                hasher.add_u8(static_cast<u8>(member.kind));
                hasher.add_u8(static_cast<u8>(member.direction));
            } else {
                const program_event &member = contract.events[event++];
                hasher.add_u32(member.id);
                hasher.add_u8(1);
                hasher.add_string(member.name);
                hasher.add_u32(0);
            }
        }
        return hasher.value();
    }
}
