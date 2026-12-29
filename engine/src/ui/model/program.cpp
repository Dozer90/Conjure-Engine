#include "program.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <utility>

// The cooked program's bytes, little-endian throughout:
//
//   u32 magic "CUIP", u32 PROGRAM_VERSION
//   contract: string name, list of enums, list of records, u64 hash, list of properties, list of events
//   presentation and focus, f32 aspect bounds, nodes, bindings, routes, text nodes and
//   dependencies
//
// A string is a u32 byte count and its bytes; a list is a u32 count and its items; a uuid is u64 high, u64 low; an
// f32 its bit pattern as a u32. The reverse index is rebuilt on decode rather than stored. The decoder checks every
// index against its table, each value against its type (value_valid) and each binding's kinds (binding_valid), so the
// runtime can index without checks.

namespace conjure::ui::detail {

    namespace {

        constexpr u32 PROGRAM_MAGIC = 0x50495543u;     // "CUIP"
        constexpr u32 PROGRAM_MAX_STRING_BYTES = 1u << 20;

        // A LIST holds rows, a row fields, a text field arguments: no value the reader makes nests deeper.
        constexpr u32 PROGRAM_VALUE_MAX_DEPTH = 4;
        constexpr usize PROGRAM_VALUE_MIN_BYTES = 57;

        // 15 for ids and links, 196 for layout, 64 for flags, focus, colour, looks and text, and two values.
        constexpr usize PROGRAM_NODE_MIN_BYTES = 15 + 196 + 64 + 2 * PROGRAM_VALUE_MIN_BYTES;

        // Keep the original 0 and 1 tags. Only a coloured track adds four channels after the dimensions.
        enum class slider_encoding : u8 {
            NONE,
            STANDARD,
            TRACK_COLOUR
        };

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
                    write_u64(value.wide);
                    write_list(value.names, [this](const std::string &name) { write_string(name); });
                    write_list(value.items, [this](const program_value &item) { write_value(item); });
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

                [[nodiscard]] program_kind read_kind() noexcept {
                    return read_enum<program_kind>(PROGRAM_KIND_COUNT);
                }

                [[nodiscard]] program_value read_value(u32 depth = 1) {
                    program_value value = {};
                    if (depth > PROGRAM_VALUE_MAX_DEPTH) {
                        mFailed = true;
                        return value;
                    }
                    value.kind = read_kind();
                    value.integer = read_i32();
                    for (f32 &number : value.numbers) {
                        number = read_f32();
                    }
                    value.text = read_string();
                    value.asset = read_uuid();
                    value.wide = read_u64();
                    value.names = read_list<std::string>(4, [this] { return read_string(); });
                    value.items = read_list<program_value>(PROGRAM_VALUE_MIN_BYTES, [this, depth] {
                        return read_value(depth + 1);
                    });
                    return value;
                }

                // A list's items; each takes at least 'minimumItemBytes', which bounds the count before allocating, as
                // does 'most'.
                template <typename Item, typename Read>
                [[nodiscard]] std::vector<Item> read_list(
                  usize minimumItemBytes,
                  Read read,
                  u32 most = std::numeric_limits<u32>::max()
                ) {
                    const u32 count = read_u32();
                    std::vector<Item> items = {};
                    if (mFailed || count > most ||
                        static_cast<usize>(count) * minimumItemBytes > mBytes.size() - mOffset) {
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
            writer.write_u8(static_cast<u8>(axis.align));
            for (const f32 value : {axis.anchor, axis.anchorEnd, axis.position, axis.insetStart, axis.insetEnd,
                                    axis.sizeValue, axis.weight, axis.sizeMin, axis.sizeMax}) {
                writer.write_f32(value);
            }
        }

        void program_write_layout(program_writer &writer, const program_node &node) {
            program_write_axis(writer, node.x);
            program_write_axis(writer, node.y);
            const container_layout &container = node.container;
            writer.write_u8(static_cast<u8>(container.kind));
            writer.write_u8(static_cast<u8>(container.axis));
            writer.write_u8(static_cast<u8>(container.alignItems));
            writer.write_u8(static_cast<u8>(container.justify));
            writer.write_u32(container.columns);
            const render_transform &transform = node.transform;
            for (const f32 value : {
                   node.pivot[0], node.pivot[1], container.gap, container.cellSize[0], container.cellSize[1],
                   container.ratio, container.minFirst, container.minSecond, container.divider, transform.translate[0],
                   transform.translate[1], transform.scale[0], transform.scale[1], transform.skew[0],
                   transform.skew[1], transform.rotate, node.opacity
                 }) {
                writer.write_f32(value);
            }
            for (usize side = 0; side < 4; ++side) {
                writer.write_f32(node.padding[side]);
                writer.write_f32(node.margin[side]);
                writer.write_u16(node.slice[side]);
            }
            writer.write_u8(node.clip ? 1 : 0);
            writer.write_u8(node.fullBleed ? 1 : 0);
        }

        [[nodiscard]] axis_placement program_read_axis(program_reader &reader) {
            axis_placement axis = {};
            axis.placement = reader.read_enum<axis_placement::mode>(2);
            axis.size = reader.read_enum<axis_placement::size_mode>(3);
            axis.align = reader.read_enum<child_align>(5);
            for (f32 *value : {&axis.anchor, &axis.anchorEnd, &axis.position, &axis.insetStart, &axis.insetEnd,
                               &axis.sizeValue, &axis.weight, &axis.sizeMin, &axis.sizeMax}) {
                *value = reader.read_f32();
            }
            return axis;
        }

        void program_read_layout(program_reader &reader, program_node &node) {
            node.x = program_read_axis(reader);
            node.y = program_read_axis(reader);
            container_layout &container = node.container;
            container.kind = reader.read_enum<container_kind>(8);
            container.axis = reader.read_enum<container_axis>(2);
            container.alignItems = reader.read_enum<child_align>(5);
            container.justify = reader.read_enum<container_justify>(4);
            container.columns = reader.read_u32();
            render_transform &transform = node.transform;
            for (f32 *value : {
                   &node.pivot[0], &node.pivot[1], &container.gap, &container.cellSize[0], &container.cellSize[1],
                   &container.ratio, &container.minFirst, &container.minSecond, &container.divider,
                   &transform.translate[0], &transform.translate[1], &transform.scale[0], &transform.scale[1],
                   &transform.skew[0], &transform.skew[1], &transform.rotate, &node.opacity
                 }) {
                *value = reader.read_f32();
            }
            for (usize side = 0; side < 4; ++side) {
                node.padding[side] = reader.read_f32();
                node.margin[side] = reader.read_f32();
                node.slice[side] = reader.read_u16();
            }
            node.clip = reader.read_bool();
            node.fullBleed = reader.read_bool();
        }

        [[nodiscard]] bool program_within(f32 value, f32 low, f32 high) noexcept {
            return value >= low && value <= high;       // false for a NaN
        }

        [[nodiscard]] bool program_all_within(std::initializer_list<f32> values, f32 low, f32 high) noexcept {
            return std::all_of(values.begin(), values.end(), [low, high](f32 value) {
                return program_within(value, low, high);
            });
        }

        // One axis of a node; 'arranged' when its parent places it, 'along' when the parent runs along this axis.
        [[nodiscard]] bool program_axis_valid(const axis_placement &axis, bool arranged, bool along) noexcept {
            constexpr f32 MOST = std::numeric_limits<f32>::max();
            const bool stretch = axis.placement == axis_placement::mode::STRETCH;
            const bool sized = axis.size != axis_placement::size_mode::FIT;
            if (!arranged && (axis.align != child_align::INHERIT || axis.size == axis_placement::size_mode::FILL ||
                              (stretch && sized))) {
                return false;
            }
            return !(along && axis.align != child_align::INHERIT) &&
              program_all_within({axis.anchor, axis.anchorEnd}, 0.0f, 1.0f) &&
              (!stretch || axis.anchor < axis.anchorEnd) &&
              program_all_within({axis.position, axis.insetStart, axis.insetEnd}, -MOST, MOST) &&
              program_all_within({axis.sizeValue, axis.sizeMin, axis.sizeMax}, 0.0f, MOST) &&
              axis.sizeMin <= axis.sizeMax && program_within(axis.weight, PROGRAM_MIN_WEIGHT, PROGRAM_MAX_WEIGHT);
        }

        // What layout and paint rely on in a node, to the reader's rules. 'panes' is how many children it has.
        [[nodiscard]] bool program_layout_valid(const ui_program &program, usize index, usize panes) noexcept {
            constexpr f32 MOST = std::numeric_limits<f32>::max();
            const program_node &node = program.nodes[index];
            const container_layout around = node.parent != PROGRAM_NONE ? program.nodes[node.parent].container
                                                                        : container_layout{};
            const bool arranged = arranges_children(around.kind);
            const container_axis along = running_axis(around);
            const bool runs = runs_along_an_axis(around.kind);
            if (!program_axis_valid(node.x, arranged, runs && along == container_axis::ROW) ||
                !program_axis_valid(node.y, arranged, runs && along == container_axis::COLUMN)) {
                return false;
            }

            const container_layout &container = node.container;
            const bool contained = container.kind != container_kind::NONE;
            if (contained && node.type != node_type::PANEL) {
                return false;
            }
            const bool grid = container.kind == container_kind::GRID;
            const std::array<f32, 2> &cell = container.cellSize;
            const bool cells = cell[0] > 0.0f && cell[1] > 0.0f;
            const bool counted = container.columns > 0;
            if (grid ? cells == counted : counted || cell != std::array<f32, 2>{}) {
                return false;
            }
            if ((container.kind == container_kind::SPLIT && panes != 2) ||
                container.columns > PROGRAM_MAX_GRID_COLUMNS || container.alignItems == child_align::INHERIT) {
                return false;
            }

            const render_transform &transform = node.transform;
            if (node.slider) {
                const auto &spec = *node.slider;
                if (node.type != node_type::BUTTON || node.firstChild != PROGRAM_NONE ||
                    !program_all_within({spec.minimum, spec.maximum, spec.step, spec.keyStep,
                      spec.value}, -MOST, MOST) ||
                    spec.maximum <= spec.minimum || spec.step < 0.0f || spec.keyStep <= 0.0f ||
                    spec.value < spec.minimum || spec.value > spec.maximum) {
                    return false;
                }
                for (const auto size : {spec.knobWidth, spec.trackHeight}) {
                    if (size && !(*size > 0.0f && *size <= MOST)) {
                        return false;
                    }
                }
                if (spec.trackColour) {
                    const auto &rgba = *spec.trackColour;
                    if (!program_all_within({rgba[0], rgba[1], rgba[2], rgba[3]}, -MOST, MOST)) {
                        return false;
                    }
                }
            }
            u32 seen = 0;
            for (const auto &look : node.looks) {
                const auto bit = 1u << static_cast<u8>(look.state);
                if ((seen & bit) != 0 || !node.supports_state(look.state) ||
                    (look.opacity && !program_all_within({*look.opacity}, 0.0f, 1.0f)) ||
                    (look.fill && !node.supports_fill()) ||
                    (look.outline && node.type != node_type::BUTTON)) {
                    return false;
                }
                seen |= bit;
                for (const auto *value : {&look.fill, &look.outline}) {
                    if (*value) {
                        const auto &rgba = **value;
                        if (!program_all_within({rgba[0], rgba[1], rgba[2], rgba[3]}, -MOST, MOST)) {
                            return false;
                        }
                    }
                }
            }
            const std::array<f32, 4> &padding = node.padding;
            const std::array<f32, 4> &margin = node.margin;
            const std::array<f32, 4> &colour = node.colour;
            return program_all_within(
                     {container.gap, cell[0], cell[1], container.minFirst, container.minSecond, container.divider,
                      padding[0], padding[1], padding[2], padding[3], margin[0], margin[1], margin[2], margin[3],
                      node.size},
                     0.0f,
                     MOST
                   ) &&
              program_all_within({container.ratio, node.opacity, node.pivot[0], node.pivot[1]}, 0.0f, 1.0f) &&
              node.minScale > 0.0f && node.minScale <= 1.0f &&
              program_all_within({transform.skew[0], transform.skew[1]}, -PROGRAM_MAX_SKEW, PROGRAM_MAX_SKEW) &&
              program_all_within(
                {transform.translate[0], transform.translate[1], transform.scale[0], transform.scale[1],
                 transform.rotate, colour[0], colour[1], colour[2], colour[3]},
                -MOST,
                MOST
              );
        }

        // The tree: pre-order, one root, no deeper than the reader nests, with the child links that 'parent' gives, and
        // each node's layout.
        [[nodiscard]] bool program_tree_valid(const ui_program &program) {
            const std::vector<program_node> &nodes = program.nodes;
            struct links {
                u16 firstChild = PROGRAM_NONE;
                u16 nextSibling = PROGRAM_NONE;
                u16 lastChild = PROGRAM_NONE;
                u16 children = 0;
                u16 depth = 0;
            };
            std::vector<links> built(nodes.size());
            for (usize index = 0; index < nodes.size(); ++index) {
                const u16 parent = nodes[index].parent;
                if (index == 0 ? parent != PROGRAM_NONE : parent >= index) {
                    return false;
                }
                if (index == 0) {
                    continue;
                }
                links &above = built[parent];
                built[index].depth = static_cast<u16>(above.depth + 1);
                if (built[index].depth >= PROGRAM_MAX_DEPTH) {
                    return false;
                }
                u16 &link = above.lastChild == PROGRAM_NONE ? above.firstChild : built[above.lastChild].nextSibling;
                link = static_cast<u16>(index);
                above.lastChild = static_cast<u16>(index);
                ++above.children;
            }
            for (usize index = 0; index < nodes.size(); ++index) {
                if (nodes[index].firstChild != built[index].firstChild ||
                    nodes[index].nextSibling != built[index].nextSibling ||
                    !program_layout_valid(program, index, built[index].children)) {
                    return false;
                }
            }
            return true;
        }

        // The root's aspect frame: two bounds, each 0 for none.
        [[nodiscard]] bool program_aspect_valid(f32 low, f32 high) noexcept {
            return program_all_within({low, high}, 0.0f, std::numeric_limits<f32>::max()) &&
              (high == 0.0f || low <= high);
        }

        // A record's key, where it has one, is a field that tells rows apart.
        [[nodiscard]] bool program_key_valid(const program_record &record) noexcept {
            if (record.key == PROGRAM_NONE) {
                return true;
            }
            if (record.key >= record.fields.size()) {
                return false;
            }
            const program_kind kind = record.fields[record.key].kind;
            return kind == program_kind::ID || kind == program_kind::INT || kind == program_kind::STRING;
        }

        // The rules of a contract's types and of its defaults.
        [[nodiscard]] bool program_types_valid(const program_contract &contract) noexcept {
            if (contract.enums.size() > PROGRAM_MAX_ENUMS || contract.records.size() > PROGRAM_MAX_RECORDS) {
                return false;
            }
            const auto sized = [](const program_enum &type) {
                return !type.values.empty() && type.values.size() <= PROGRAM_MAX_ENUM_VALUES;
            };
            if (!std::all_of(contract.enums.begin(), contract.enums.end(), sized)) {
                return false;
            }
            for (const program_record &record : contract.records) {
                if (record.fields.empty() || record.fields.size() > PROGRAM_MAX_RECORD_FIELDS ||
                    !program_key_valid(record)) {
                    return false;
                }
                for (const program_field &field : record.fields) {
                    const bool single = field.kind != program_kind::ANCHOR && field.kind != program_kind::RECORD &&
                      field.kind != program_kind::LIST;
                    if (!single || !value_valid(contract, field.kind, field.type, field.defaultValue)) {
                        return false;
                    }
                }
            }
            for (const program_property &property : contract.properties) {
                if (!value_valid(contract, property.kind, property.type, property.defaultValue)) {
                    return false;
                }
                if (property.kind != program_kind::LIST) {
                    continue;
                }
                const bool keyed = contract.records[property.type].key != PROGRAM_NONE;
                if (!keyed || property.maxRows == 0 || property.maxRows > PROGRAM_LIST_MAX_ROWS) {
                    return false;
                }
            }
            return true;
        }

        // The index and binding rules the runtime relies on.
        [[nodiscard]] bool program_elements_valid(const ui_program &program) {
            const std::vector<program_element> &elements = program.contract.elements;
            std::vector<bool> exposed(program.nodes.size(), false);
            for (usize index = 0; index < elements.size(); ++index) {
                const program_element &element = elements[index];
                if (element.node >= program.nodes.size() || exposed[element.node] ||
                    (index > 0 && elements[index - 1].id >= element.id)) {
                    return false;
                }
                exposed[element.node] = true;
                for (usize member = 0; member < element.members.size(); ++member) {
                    if ((member > 0 && element.members[member - 1] >= element.members[member]) ||
                        !has_element_member(program.nodes[element.node], element.members[member])) {
                        return false;
                    }
                }
            }
            return true;
        }

        [[nodiscard]] bool program_indices_valid(const ui_program &program) {
            const usize nodeCount = program.nodes.size();
            const usize firstEvent = program.contract.first_event();
            const usize memberCount = firstEvent + program.contract.events.size();
            if (nodeCount == 0 || nodeCount >= PROGRAM_NONE || memberCount >= PROGRAM_NONE ||
                program.bindings.size() >= PROGRAM_NONE) {
                return false;
            }
            if (!program_tree_valid(program) || !program_aspect_valid(program.aspectMin, program.aspectMax)) {
                return false;
            }
            for (const program_binding &binding : program.bindings) {
                if (!binding_valid(program, binding)) {
                    return false;
                }
            }
            if ((program.modal && (program.widget || !program.capture)) || (!program.modal && program.closeOnBack) ||
                (program.backEvent != PROGRAM_NONE &&
                  (!program.capture || program.backEvent < firstEvent || program.backEvent >= memberCount))) {
                return false;
            }
            for (const program_route &route : program.routes) {
                if (route.node != PROGRAM_NONE &&
                    (route.node >= nodeCount || program.nodes[route.node].type != node_type::BUTTON)) {
                    return false;
                }
                const bool slider = route.node != PROGRAM_NONE && program.nodes[route.node].slider.has_value();
                if (slider != (route.trigger != route_trigger::CLICK)) {
                    return false;
                }
                for (const program_action &action : route.actions) {
                    using op = program_action::op;
                    const bool named = action.operation == op::PUSH || action.operation == op::SHOW ||
                      action.operation == op::HIDE;
                    const bool selects = action.operation == op::SELECT || action.operation == op::CLEAR_SELECTION;
                    if (named == action.target.empty() || (selects && action.node >= nodeCount) ||
                        (action.operation == op::EMIT &&
                          (action.event < firstEvent || action.event >= memberCount))) {
                        return false;
                    }
                }
            }
            if (!program_types_valid(program.contract) || !program_elements_valid(program)) {
                return false;
            }
            // Each ancestor has no more members of a sort than the one below it, and only a widget has one.
            program_ancestor most = {
              .properties = static_cast<u16>(program.contract.properties.size()),
              .elementMembers = static_cast<u16>(firstEvent - program.contract.properties.size()),
              .events = static_cast<u16>(program.contract.events.size()),
            };
            for (const program_ancestor &ancestor : program.ancestors) {
                if (!program.widget || ancestor.properties > most.properties ||
                    ancestor.elementMembers > most.elementMembers || ancestor.events > most.events) {
                    return false;
                }
                most = ancestor;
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
        writer.write_list(contract.enums, [&writer](const program_enum &type) {
            writer.write_string(type.name);
            writer.write_list(type.values, [&writer](const std::string &value) { writer.write_string(value); });
        });
        writer.write_list(contract.records, [&writer](const program_record &record) {
            writer.write_string(record.name);
            writer.write_u16(record.key);
            writer.write_list(record.fields, [&writer](const program_field &field) {
                writer.write_u32(field.id);
                writer.write_string(field.name);
                writer.write_u8(static_cast<u8>(field.kind));
                writer.write_u16(field.type);
                writer.write_u8(static_cast<u8>(field.assetType));
                writer.write_value(field.defaultValue);
            });
        });
        writer.write_u64(contract.hash);
        writer.write_list(contract.properties, [&writer](const program_property &property) {
            writer.write_u32(property.id);
            writer.write_string(property.name);
            writer.write_u8(static_cast<u8>(property.kind));
            writer.write_u8(static_cast<u8>(property.direction));
            writer.write_u16(property.type);
            writer.write_u8(static_cast<u8>(property.assetType));
            writer.write_u32(property.maxBytes);
            writer.write_u32(property.maxRows);
            writer.write_value(property.defaultValue);
        });
        writer.write_list(contract.events, [&writer](const program_event &event) {
            writer.write_u32(event.id);
            writer.write_string(event.name);
        });
        writer.write_list(contract.elements, [&writer](const program_element &element) {
            writer.write_u32(element.id);
            writer.write_string(element.name);
            writer.write_u16(element.node);
            writer.write_list(element.members, [&writer](element_member member) {
                writer.write_u8(static_cast<u8>(member));
            });
        });

        writer.write_u64(program.publicHash);
        writer.write_list(program.ancestors, [&writer](const program_ancestor &ancestor) {
            writer.write_string(ancestor.name);
            writer.write_u64(ancestor.hash);
            writer.write_u64(ancestor.publicHash);
            writer.write_u16(ancestor.properties);
            writer.write_u16(ancestor.elementMembers);
            writer.write_u16(ancestor.events);
        });
        writer.write_u8(program.widget ? 1 : 0);
        writer.write_u8(program.modal ? 1 : 0);
        writer.write_u8(program.blocksInput ? 1 : 0);
        writer.write_u8(program.closeOnBack ? 1 : 0);
        writer.write_u8(program.backendExit ? 1 : 0);
        writer.write_u16(program.backEvent);
        writer.write_u8(program.capture ? 1 : 0);
        writer.write_u32(program.defaultFocus);
        writer.write_f32(program.aspectMin);
        writer.write_f32(program.aspectMax);
        writer.write_list(program.nodes, [&writer](const program_node &node) {
            writer.write_u32(node.id);
            writer.write_string(node.name);
            writer.write_u8(static_cast<u8>(node.type));
            writer.write_u16(node.parent);
            writer.write_u16(node.firstChild);
            writer.write_u16(node.nextSibling);
            program_write_layout(writer, node);
            writer.write_u8(node.visible ? 1 : 0);
            writer.write_u8(node.enabled ? 1 : 0);
            writer.write_u8(node.focusable ? 1 : 0);
            writer.write_u8(node.focusScope ? 1 : 0);
            writer.write_u8(node.trapFocus ? 1 : 0);
            writer.write_u8(node.lastFocus ? 1 : 0);
            writer.write_u8(node.wrapFocus ? 1 : 0);
            writer.write_u32(node.focusDefault);
            for (const u32 target : node.nav) {
                writer.write_u32(target);
            }
            for (const f32 channel : node.colour) {
                writer.write_f32(channel);
            }
            if (node.slider) {
                const auto tag = node.slider->trackColour ? slider_encoding::TRACK_COLOUR : slider_encoding::STANDARD;
                writer.write_u8(static_cast<u8>(tag));
                writer.write_f32(node.slider->minimum);
                writer.write_f32(node.slider->maximum);
                writer.write_f32(node.slider->step);
                writer.write_f32(node.slider->keyStep);
                writer.write_f32(node.slider->value);
                for (const auto size : {node.slider->knobWidth, node.slider->trackHeight}) {
                    writer.write_u8(size ? 1 : 0);
                    if (size) {
                        writer.write_f32(*size);
                    }
                }
                if (node.slider->trackColour) {
                    for (const f32 channel : *node.slider->trackColour) {
                        writer.write_f32(channel);
                    }
                }
            } else {
                writer.write_u8(static_cast<u8>(slider_encoding::NONE));
            }
            writer.write_list(node.looks, [&writer](const program_look &look) {
                writer.write_u8(static_cast<u8>(look.state));
                writer.write_u8(look.opacity ? 1 : 0);
                if (look.opacity) {
                    writer.write_f32(*look.opacity);
                }
                for (const auto *value : {&look.fill, &look.outline}) {
                    writer.write_u8(*value ? 1 : 0);
                    if (*value) {
                        for (const f32 channel : **value) {
                            writer.write_f32(channel);
                        }
                    }
                }
            });
            writer.write_string(node.text);
            writer.write_f32(node.size);
            writer.write_u8(static_cast<u8>(node.overflow));
            writer.write_u8(node.wrap ? 1 : 0);
            writer.write_u16(node.maxLines);
            writer.write_f32(node.minScale);
            writer.write_value(node.image);
            writer.write_value(node.font);
        });

        writer.write_list(program.bindings, [&writer](const program_binding &binding) {
            writer.write_u16(binding.node);
            writer.write_u8(static_cast<u8>(binding.property));
            writer.write_u16(binding.source);
            writer.write_u8(binding.twoWay ? 1 : 0);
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
                writer.write_list(converter.cases, [&writer](const program_value &each) { writer.write_value(each); });
            });
        });

        writer.write_list(program.routes, [&writer](const program_route &route) {
            writer.write_u16(route.node);
            writer.write_u8(static_cast<u8>(route.trigger));
            writer.write_list(route.actions, [&writer](const program_action &action) {
                writer.write_u8(static_cast<u8>(action.operation));
                writer.write_u16(action.event);
                writer.write_string(action.target);
                writer.write_u16(action.node);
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
        contract.enums = reader.read_list<program_enum>(8, [&reader] {
            program_enum type = {};
            type.name = reader.read_string();
            type.values = reader.read_list<std::string>(4, [&reader] { return reader.read_string(); });
            return type;
        });
        contract.records = reader.read_list<program_record>(10, [&reader] {
            program_record record = {};
            record.name = reader.read_string();
            record.key = reader.read_u16();
            record.fields = reader.read_list<program_field>(12 + PROGRAM_VALUE_MIN_BYTES, [&reader] {
                program_field field = {};
                field.id = reader.read_u32();
                field.name = reader.read_string();
                field.kind = reader.read_kind();
                field.type = reader.read_u16();
                field.assetType = reader.read_enum<program_asset_type>(5);
                field.defaultValue = reader.read_value();
                return field;
            });
            return record;
        });
        contract.hash = reader.read_u64();
        contract.properties = reader.read_list<program_property>(21 + PROGRAM_VALUE_MIN_BYTES, [&reader] {
            program_property property = {};
            property.id = reader.read_u32();
            property.name = reader.read_string();
            property.kind = reader.read_kind();
            property.direction = reader.read_enum<program_direction>(3);
            property.type = reader.read_u16();
            property.assetType = reader.read_enum<program_asset_type>(5);
            property.maxBytes = reader.read_u32();
            property.maxRows = reader.read_u32();
            property.defaultValue = reader.read_value();
            return property;
        });
        contract.events = reader.read_list<program_event>(8, [&reader] {
            program_event event = {};
            event.id = reader.read_u32();
            event.name = reader.read_string();
            return event;
        });
        contract.elements = reader.read_list<program_element>(14, [&reader] {
            program_element element = {};
            element.id = reader.read_u32();
            element.name = reader.read_string();
            element.node = reader.read_u16();
            element.members = reader.read_list<element_member>(1, [&reader] {
                return reader.read_enum<element_member>(ELEMENT_MEMBER_COUNT);
            });
            return element;
        });

        const auto read_ancestor = [&reader] {
            program_ancestor ancestor = {};
            ancestor.name = reader.read_string();
            ancestor.hash = reader.read_u64();
            ancestor.publicHash = reader.read_u64();
            ancestor.properties = reader.read_u16();
            ancestor.elementMembers = reader.read_u16();
            ancestor.events = reader.read_u16();
            return ancestor;
        };
        program.publicHash = reader.read_u64();
        program.ancestors = reader.read_list<program_ancestor>(26, read_ancestor, PROGRAM_MAX_ANCESTORS);
        program.widget = reader.read_bool();
        program.modal = reader.read_bool();
        program.blocksInput = reader.read_bool();
        program.closeOnBack = reader.read_bool();
        program.backendExit = reader.read_bool();
        program.backEvent = reader.read_u16();
        program.capture = reader.read_bool();
        program.defaultFocus = reader.read_u32();
        program.aspectMin = reader.read_f32();
        program.aspectMax = reader.read_f32();
        const auto read_node = [&reader] {
            program_node node = {};
            node.id = reader.read_u32();
            node.name = reader.read_string();
            node.type = reader.read_enum<node_type>(4);
            node.parent = reader.read_u16();
            node.firstChild = reader.read_u16();
            node.nextSibling = reader.read_u16();
            program_read_layout(reader, node);
            node.visible = reader.read_bool();
            node.enabled = reader.read_bool();
            node.focusable = reader.read_bool();
            node.focusScope = reader.read_bool();
            node.trapFocus = reader.read_bool();
            node.lastFocus = reader.read_bool();
            node.wrapFocus = reader.read_bool();
            node.focusDefault = reader.read_u32();
            for (u32 &target : node.nav) {
                target = reader.read_u32();
            }
            for (f32 &channel : node.colour) {
                channel = reader.read_f32();
            }
            const auto tag = reader.read_enum<slider_encoding>(3);
            if (tag != slider_encoding::NONE) {
                auto &slider = node.slider.emplace();
                slider.minimum = reader.read_f32();
                slider.maximum = reader.read_f32();
                slider.step = reader.read_f32();
                slider.keyStep = reader.read_f32();
                slider.value = reader.read_f32();
                for (auto *size : {&slider.knobWidth, &slider.trackHeight}) {
                    if (reader.read_bool()) {
                        *size = reader.read_f32();
                    }
                }
                if (tag == slider_encoding::TRACK_COLOUR) {
                    for (f32 &channel : slider.trackColour.emplace()) {
                        channel = reader.read_f32();
                    }
                }
            }
            node.looks = reader.read_list<program_look>(4, [&reader] {
                program_look look = {};
                look.state = reader.read_enum<control_state>(static_cast<u8>(control_state::COUNT));
                if (reader.read_bool()) {
                    look.opacity = reader.read_f32();
                }
                for (auto *value : {&look.fill, &look.outline}) {
                    if (reader.read_bool()) {
                        for (f32 &channel : value->emplace()) {
                            channel = reader.read_f32();
                        }
                    }
                }
                return look;
            }, static_cast<u32>(control_state::COUNT));
            node.text = reader.read_string();
            node.size = reader.read_f32();
            node.overflow = reader.read_enum<text_overflow>(3);
            node.wrap = reader.read_bool();
            node.maxLines = reader.read_u16();
            node.minScale = reader.read_f32();
            node.image = reader.read_value();
            node.font = reader.read_value();
            return node;
        };
        program.nodes = reader.read_list<program_node>(PROGRAM_NODE_MIN_BYTES, read_node, PROGRAM_NONE - 1u);

        program.bindings = reader.read_list<program_binding>(10, [&reader] {
            program_binding binding = {};
            binding.node = reader.read_u16();
            binding.property = reader.read_enum<node_property>(NODE_PROPERTY_COUNT);
            binding.source = reader.read_u16();
            binding.twoWay = reader.read_bool();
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
                converter.cases = reader.read_list<program_value>(PROGRAM_VALUE_MIN_BYTES, [&reader] {
                    return reader.read_value();
                });
                return converter;
            });
            return binding;
        });

        program.routes = reader.read_list<program_route>(7, [&reader] {
            program_route route = {};
            route.node = reader.read_u16();
            route.trigger = reader.read_enum<route_trigger>(static_cast<u8>(route_trigger::COUNT));
            route.actions = reader.read_list<program_action>(9, [&reader] {
                program_action action = {};
                action.operation = reader.read_enum<program_action::op>(static_cast<u8>(program_action::op::COUNT));
                action.event = reader.read_u16();
                action.target = reader.read_string();
                action.node = reader.read_u16();
                return action;
            });
            return route;
        });

        program.textNodes = reader.read_list<program_text_node>(21, [&reader] {
            program_text_node textNode = {};
            textNode.nodeId = reader.read_u32();
            textNode.source = reader.read_enum<program_family_source>(3);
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
