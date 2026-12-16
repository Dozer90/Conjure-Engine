#include "program.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

// The cooked program's bytes, little-endian throughout:
//
//   u32 magic "CUIP", u32 PROGRAM_VERSION
//   contract: string name, u64 hash, list of properties, list of events
//   list of nodes, list of bindings, list of routes, list of text nodes, list of dependencies
//
// A string is a u32 byte count and its bytes; a list is a u32 count and its items; a uuid is u64 high, u64 low; an
// f32 its bit pattern as a u32. The reverse index is rebuilt on decode rather than stored. The decoder checks every
// index against its table and each binding's kinds (binding_valid), so the runtime can index without checks.

namespace conjure::ui::detail {

    namespace {

        constexpr u32 PROGRAM_MAGIC = 0x50495543u;     // "CUIP"
        constexpr u32 PROGRAM_MAX_STRING_BYTES = 1u << 20;

        class program_writer {
            private:
                std::vector<std::byte> mBytes = {};

            public:
                void write_u8(u8 value) {
                    mBytes.push_back(static_cast<std::byte>(value));
                }

                void write_u16(u16 value) {
                    write_u8(static_cast<u8>(value & 0xFFu));
                    write_u8(static_cast<u8>(value >> 8));
                }

                void write_u32(u32 value) {
                    for (u32 shift = 0; shift < 32; shift += 8) {
                        write_u8(static_cast<u8>((value >> shift) & 0xFFu));
                    }
                }

                void write_u64(u64 value) {
                    write_u32(static_cast<u32>(value & 0xFFFFFFFFull));
                    write_u32(static_cast<u32>(value >> 32));
                }

                void write_i32(i32 value) {
                    write_u32(std::bit_cast<u32>(value));
                }

                void write_f32(f32 value) {
                    write_u32(std::bit_cast<u32>(value));
                }

                void write_string(std::string_view text) {
                    write_u32(static_cast<u32>(text.size()));
                    for (const char character : text) {
                        write_u8(static_cast<u8>(character));
                    }
                }

                void write_uuid(const core::uuid &value) {
                    write_u64(value.high());
                    write_u64(value.low());
                }

                void write_value(const program_value &value) {
                    write_u8(static_cast<u8>(value.kind));
                    write_i32(value.integer);
                    for (const f32 number : value.numbers) {
                        write_f32(number);
                    }
                    write_string(value.text);
                    write_uuid(value.asset);
                }

                template <typename Item, typename Write>
                void write_list(const std::vector<Item> &items, Write write) {
                    write_u32(static_cast<u32>(items.size()));
                    for (const Item &item : items) {
                        write(item);
                    }
                }

                [[nodiscard]] std::vector<std::byte> take() noexcept {
                    return std::move(mBytes);
                }
        };

        class program_reader {
            private:
                std::span<const std::byte> mBytes = {};
                usize mOffset = 0;
                bool mFailed = false;

            public:
                explicit program_reader(std::span<const std::byte> bytes) noexcept :
                    mBytes(bytes) {}

            public:
                [[nodiscard]] bool failed() const noexcept {
                    return mFailed;
                }

                [[nodiscard]] bool at_end() const noexcept {
                    return mOffset == mBytes.size();
                }

                void fail() noexcept {
                    mFailed = true;
                }

                [[nodiscard]] u8 read_u8() noexcept {
                    if (mFailed || mOffset >= mBytes.size()) {
                        mFailed = true;
                        return 0;
                    }
                    return static_cast<u8>(mBytes[mOffset++]);
                }

                [[nodiscard]] u16 read_u16() noexcept {
                    const u16 low = read_u8();
                    const u16 high = read_u8();
                    return static_cast<u16>(low | (high << 8));
                }

                [[nodiscard]] u32 read_u32() noexcept {
                    u32 value = 0;
                    for (u32 shift = 0; shift < 32; shift += 8) {
                        value |= static_cast<u32>(read_u8()) << shift;
                    }
                    return value;
                }

                [[nodiscard]] u64 read_u64() noexcept {
                    const u64 low = read_u32();
                    const u64 high = read_u32();
                    return low | (high << 32);
                }

                [[nodiscard]] i32 read_i32() noexcept {
                    return std::bit_cast<i32>(read_u32());
                }

                [[nodiscard]] f32 read_f32() noexcept {
                    return std::bit_cast<f32>(read_u32());
                }

                [[nodiscard]] bool read_bool() noexcept {
                    const u8 value = read_u8();
                    if (value > 1) {
                        mFailed = true;
                    }
                    return value == 1;
                }

                [[nodiscard]] std::string read_string() {
                    const u32 size = read_u32();
                    if (mFailed || size > PROGRAM_MAX_STRING_BYTES || size > mBytes.size() - mOffset) {
                        mFailed = true;
                        return {};
                    }
                    std::string text(size, '\0');
                    std::memcpy(text.data(), mBytes.data() + mOffset, size);
                    mOffset += size;
                    return text;
                }

                [[nodiscard]] core::uuid read_uuid() noexcept {
                    const u64 high = read_u64();
                    const u64 low = read_u64();
                    return core::uuid(high, low);
                }

                [[nodiscard]] program_kind read_kind() noexcept {
                    const u8 value = read_u8();
                    switch (value) {
                        case static_cast<u8>(program_kind::BOOL):
                        case static_cast<u8>(program_kind::INT):
                        case static_cast<u8>(program_kind::FLOAT):
                        case static_cast<u8>(program_kind::COLOUR):
                        case static_cast<u8>(program_kind::STRING):
                        case static_cast<u8>(program_kind::ASSET):
                            return static_cast<program_kind>(value);
                        default:
                            mFailed = true;
                            return program_kind::BOOL;
                    }
                }

                // An enumeration stored as a u8 below 'count'.
                template <typename Enum>
                [[nodiscard]] Enum read_enum(u8 count) noexcept {
                    const u8 value = read_u8();
                    if (value >= count) {
                        mFailed = true;
                        return Enum{};
                    }
                    return static_cast<Enum>(value);
                }

                [[nodiscard]] program_value read_value() {
                    program_value value = {};
                    value.kind = read_kind();
                    value.integer = read_i32();
                    for (f32 &number : value.numbers) {
                        number = read_f32();
                    }
                    value.text = read_string();
                    value.asset = read_uuid();
                    return value;
                }

                // A list's items; each takes at least 'minimumItemBytes', which bounds the count before allocating.
                template <typename Item, typename Read>
                [[nodiscard]] std::vector<Item> read_list(usize minimumItemBytes, Read read) {
                    const u32 count = read_u32();
                    std::vector<Item> items = {};
                    if (mFailed || static_cast<usize>(count) * minimumItemBytes > mBytes.size() - mOffset) {
                        mFailed = true;
                        return items;
                    }
                    items.reserve(count);
                    for (u32 index = 0; index < count && !mFailed; ++index) {
                        items.push_back(read());
                    }
                    return items;
                }
        };

        void program_write_axis(program_writer &writer, const axis_placement &axis) {
            writer.write_u8(static_cast<u8>(axis.placement));
            writer.write_u8(static_cast<u8>(axis.size));
            for (const f32 value : {axis.anchor, axis.anchorEnd, axis.position, axis.insetStart, axis.insetEnd,
                                    axis.sizeValue, axis.sizeMin, axis.sizeMax}) {
                writer.write_f32(value);
            }
        }

        [[nodiscard]] axis_placement program_read_axis(program_reader &reader) {
            axis_placement axis = {};
            axis.placement = reader.read_enum<axis_placement::mode>(2);
            axis.size = reader.read_enum<axis_placement::size_mode>(2);
            for (f32 *value : {&axis.anchor, &axis.anchorEnd, &axis.position, &axis.insetStart, &axis.insetEnd,
                               &axis.sizeValue, &axis.sizeMin, &axis.sizeMax}) {
                *value = reader.read_f32();
            }
            return axis;
        }

        // The index and binding rules the runtime relies on.
        [[nodiscard]] bool program_indices_valid(const ui_program &program) noexcept {
            const usize nodeCount = program.nodes.size();
            const usize propertyCount = program.contract.properties.size();
            const usize memberCount = propertyCount + program.contract.events.size();
            if (nodeCount == 0 || nodeCount >= PROGRAM_NONE || memberCount >= PROGRAM_NONE ||
                program.bindings.size() >= PROGRAM_NONE) {
                return false;
            }
            const auto node_or_none = [nodeCount](u16 index) { return index == PROGRAM_NONE || index < nodeCount; };
            for (usize index = 0; index < nodeCount; ++index) {
                const program_node &node = program.nodes[index];
                // Pre-order: a parent comes before its children; only the root has none.
                const bool parentValid = index == 0 ? node.parent == PROGRAM_NONE : node.parent < index;
                if (!parentValid || !node_or_none(node.firstChild) || !node_or_none(node.nextSibling) ||
                    (node.firstChild != PROGRAM_NONE && node.firstChild <= index) ||
                    (node.nextSibling != PROGRAM_NONE && node.nextSibling <= index)) {
                    return false;
                }
            }
            for (const program_binding &binding : program.bindings) {
                if (!binding_valid(program, binding)) {
                    return false;
                }
            }
            for (const program_route &route : program.routes) {
                if (route.node >= nodeCount || program.nodes[route.node].type != node_type::BUTTON) {
                    return false;
                }
                for (const program_action &action : route.actions) {
                    if (action.event < propertyCount || action.event >= memberCount) {
                        return false;
                    }
                }
            }
            for (const program_property &property : program.contract.properties) {
                if (property.defaultValue.kind != property.kind) {
                    return false;
                }
            }
            for (const program_text_node &textNode : program.textNodes) {
                const auto names_label = [&textNode](const program_node &node) {
                    return node.id == textNode.nodeId && node.type == node_type::LABEL;
                };
                if (std::none_of(program.nodes.begin(), program.nodes.end(), names_label)) {
                    return false;
                }
            }
            const std::vector<core::uuid> &dependencies = program.dependencies;
            return std::is_sorted(dependencies.begin(), dependencies.end()) &&
              std::adjacent_find(dependencies.begin(), dependencies.end()) == dependencies.end();
        }
    }

    std::vector<std::byte> encode_program(const ui_program &program) {
        program_writer writer = {};
        writer.write_u32(PROGRAM_MAGIC);
        writer.write_u32(PROGRAM_VERSION);

        const program_contract &contract = program.contract;
        writer.write_string(contract.name);
        writer.write_u64(contract.hash);
        writer.write_list(contract.properties, [&writer](const program_property &property) {
            writer.write_u32(property.id);
            writer.write_string(property.name);
            writer.write_u8(static_cast<u8>(property.kind));
            writer.write_u8(static_cast<u8>(property.direction));
            writer.write_u32(property.maxBytes);
            writer.write_value(property.defaultValue);
        });
        writer.write_list(contract.events, [&writer](const program_event &event) {
            writer.write_u32(event.id);
            writer.write_string(event.name);
        });

        writer.write_list(program.nodes, [&writer](const program_node &node) {
            writer.write_u32(node.id);
            writer.write_string(node.name);
            writer.write_u8(static_cast<u8>(node.type));
            writer.write_u16(node.parent);
            writer.write_u16(node.firstChild);
            writer.write_u16(node.nextSibling);
            program_write_axis(writer, node.x);
            program_write_axis(writer, node.y);
            writer.write_f32(node.pivot[0]);
            writer.write_f32(node.pivot[1]);
            writer.write_u8(node.visible ? 1 : 0);
            writer.write_u8(node.enabled ? 1 : 0);
            for (const f32 channel : node.colour) {
                writer.write_f32(channel);
            }
            writer.write_string(node.text);
            writer.write_f32(node.size);
            writer.write_value(node.image);
            writer.write_value(node.font);
        });

        writer.write_list(program.bindings, [&writer](const program_binding &binding) {
            writer.write_u16(binding.node);
            writer.write_u8(static_cast<u8>(binding.property));
            writer.write_u16(binding.source);
            writer.write_list(binding.converters, [&writer](const program_converter &converter) {
                writer.write_u8(static_cast<u8>(converter.operation));
                writer.write_list(converter.format, [&writer](const format_segment &segment) {
                    writer.write_string(segment.literal);
                    writer.write_u8(segment.placeholder ? 1 : 0);
                    writer.write_u8(segment.number ? 1 : 0);
                });
                writer.write_u16(converter.ratioMember);
                writer.write_f32(converter.ratioValue);
                writer.write_value(converter.whenTrue);
                writer.write_value(converter.whenFalse);
            });
        });

        writer.write_list(program.routes, [&writer](const program_route &route) {
            writer.write_u16(route.node);
            writer.write_list(route.actions, [&writer](const program_action &action) {
                writer.write_u8(static_cast<u8>(action.operation));
                writer.write_u16(action.event);
            });
        });

        writer.write_list(program.textNodes, [&writer](const program_text_node &textNode) {
            writer.write_u32(textNode.nodeId);
            writer.write_u8(static_cast<u8>(textNode.source));
            writer.write_uuid(textNode.family);
        });

        writer.write_list(program.dependencies, [&writer](const core::uuid &dependency) {
            writer.write_uuid(dependency);
        });
        return writer.take();
    }

    core::result<ui_program> decode_program(std::span<const std::byte> payload) {
        program_reader reader(payload);
        if (reader.read_u32() != PROGRAM_MAGIC) {
            return core::make_error(ui_error::DOCUMENT_INVALID, "the payload is not a cooked UI document");
        }
        if (const u32 version = reader.read_u32(); version != PROGRAM_VERSION) {
            return core::make_error(
              ui_error::DOCUMENT_INVALID,
              "the cooked UI document is version {}, this build reads {}: cook it again",
              version,
              PROGRAM_VERSION
            );
        }

        ui_program program = {};
        program_contract &contract = program.contract;
        contract.name = reader.read_string();
        contract.hash = reader.read_u64();
        contract.properties = reader.read_list<program_property>(14, [&reader] {
            program_property property = {};
            property.id = reader.read_u32();
            property.name = reader.read_string();
            property.kind = reader.read_kind();
            property.direction = reader.read_enum<program_direction>(3);
            property.maxBytes = reader.read_u32();
            property.defaultValue = reader.read_value();
            return property;
        });
        contract.events = reader.read_list<program_event>(8, [&reader] {
            program_event event = {};
            event.id = reader.read_u32();
            event.name = reader.read_string();
            return event;
        });

        program.nodes = reader.read_list<program_node>(16, [&reader] {
            program_node node = {};
            node.id = reader.read_u32();
            node.name = reader.read_string();
            node.type = reader.read_enum<node_type>(4);
            node.parent = reader.read_u16();
            node.firstChild = reader.read_u16();
            node.nextSibling = reader.read_u16();
            node.x = program_read_axis(reader);
            node.y = program_read_axis(reader);
            node.pivot[0] = reader.read_f32();
            node.pivot[1] = reader.read_f32();
            node.visible = reader.read_bool();
            node.enabled = reader.read_bool();
            for (f32 &channel : node.colour) {
                channel = reader.read_f32();
            }
            node.text = reader.read_string();
            node.size = reader.read_f32();
            node.image = reader.read_value();
            node.font = reader.read_value();
            return node;
        });

        program.bindings = reader.read_list<program_binding>(9, [&reader] {
            program_binding binding = {};
            binding.node = reader.read_u16();
            binding.property = reader.read_enum<node_property>(7);
            binding.source = reader.read_u16();
            binding.converters = reader.read_list<program_converter>(11, [&reader] {
                program_converter converter = {};
                converter.operation = reader.read_enum<program_converter::op>(3);
                converter.format = reader.read_list<format_segment>(6, [&reader] {
                    format_segment segment = {};
                    segment.literal = reader.read_string();
                    segment.placeholder = reader.read_bool();
                    segment.number = reader.read_bool();
                    return segment;
                });
                converter.ratioMember = reader.read_u16();
                converter.ratioValue = reader.read_f32();
                converter.whenTrue = reader.read_value();
                converter.whenFalse = reader.read_value();
                return converter;
            });
            return binding;
        });

        program.routes = reader.read_list<program_route>(6, [&reader] {
            program_route route = {};
            route.node = reader.read_u16();
            route.actions = reader.read_list<program_action>(3, [&reader] {
                program_action action = {};
                action.operation = reader.read_enum<program_action::op>(1);
                action.event = reader.read_u16();
                return action;
            });
            return route;
        });

        program.textNodes = reader.read_list<program_text_node>(21, [&reader] {
            program_text_node textNode = {};
            textNode.nodeId = reader.read_u32();
            textNode.source = reader.read_enum<program_family_source>(2);
            textNode.family = reader.read_uuid();
            return textNode;
        });

        program.dependencies = reader.read_list<core::uuid>(16, [&reader] { return reader.read_uuid(); });

        if (reader.failed() || !reader.at_end() || !program_indices_valid(program)) {
            return core::make_error(ui_error::DOCUMENT_INVALID, "the cooked UI document is damaged: cook it again");
        }
        build_reverse_index(program);
        return program;
    }
}
