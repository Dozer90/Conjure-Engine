#include "document.h"

#include "binding_compiler.h"
#include "inheritance.h"
#include "stored_forms.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// The document reader (document.h). The rule for every form of schema 1 this build does not run yet (18.8): it is
// refused with UI_NOT_YET_SUPPORTED naming its member, never ignored; a name no schema-1 form uses is UI_SCHEMA.

namespace conjure::ui::detail {

    namespace {

        constexpr usize DOCUMENT_MAX_ENTRIES = PROGRAM_NONE;      // nodes, and members: indices stay below PROGRAM_NONE
        constexpr f32 DOCUMENT_LABEL_SIZE = 16.0f;

        constexpr std::array<std::string_view, 11> DOCUMENT_ROOT_MEMBERS = {
          "format", "version", "kind", "nextNodeId", "nextMemberId", "aspect", "maxAspect", "contract", "root",
          "bindings", "routes"
        };
        constexpr std::array<std::string_view, 3> DOCUMENT_ROOT_LATER = {"style", "transitions", "libraryPath"};
        constexpr std::array<std::string_view, 6> DOCUMENT_CONTRACT_MEMBERS = {
          "name", "enums", "records", "properties", "events", "elements"
        };
        constexpr std::array<std::string_view, 1> DOCUMENT_CONTRACT_LATER = {"functions"};
        constexpr std::array<std::string_view, 5> DOCUMENT_ELEMENT_FORM = {"id", "name", "node", "members", "notes"};
        constexpr std::array<std::string_view, 3> DOCUMENT_ENUM_MEMBERS = {"name", "values", "notes"};
        constexpr std::array<std::string_view, 4> DOCUMENT_RECORD_MEMBERS = {"name", "key", "fields", "notes"};
        constexpr std::array<std::string_view, 7> DOCUMENT_FIELD_MEMBERS = {
          "id", "name", "kind", "enum", "assetType", "default", "notes"
        };
        constexpr std::array<std::string_view, 13> DOCUMENT_PROPERTY_MEMBERS = {
          "id", "name", "kind", "enum", "record", "row", "assetType", "direction", "default", "maxBytes", "maxRows",
          "access", "notes"
        };
        constexpr std::array<std::string_view, 5> DOCUMENT_EVENT_MEMBERS = {
          "id", "name", "payload", "access", "notes"
        };
        // Names whose C# form is what a UI script calls its base by, and that one's type (18.9).
        constexpr std::array<std::string_view, 4> DOCUMENT_BASE_NAMES = {"Base", "base", "BaseView", "baseView"};
        constexpr std::array<std::string_view, 18> DOCUMENT_NODE_LATER = {
          "transitions", "style", "styleOverrides", "reveal", "mask", "shadow", "outline", "hold", "arc", "select",
          "primitives", "frames", "emitter", "retain", "backdrop", "parts", "camera", "lighting"
        };
        constexpr std::array<std::string_view, 6> DOCUMENT_TYPES_LATER = {
          "ring", "shape", "toggle", "particles", "skeleton", "model"
        };
        constexpr std::array<std::string_view, 4> DOCUMENT_LABEL_MEMBERS = {"overflow", "wrap", "maxLines", "minScale"};
        constexpr std::array<std::string_view, 4> DOCUMENT_OVERFLOWS = {"CLIP", "ELLIPSIS", "SHRINK", "MARQUEE"};
        constexpr u8 DOCUMENT_MARQUEE = 3;                  // in DOCUMENT_OVERFLOWS
        constexpr std::array<std::string_view, 6> DOCUMENT_LAYOUT_MEMBERS = {
          "x", "y", "pivot", "padding", "margin", "aspect"
        };
        constexpr std::array<std::string_view, 2> DOCUMENT_NODE_ASPECT_MEMBERS = {"ratio", "follow"};
        constexpr std::array<std::string_view, 2> DOCUMENT_ASPECT_FOLLOWS = {"WIDTH", "HEIGHT"};
        constexpr std::array<std::string_view, 5> DOCUMENT_AXIS_MEMBERS = {
          "anchor", "position", "insets", "size", "align"
        };
        constexpr std::array<std::string_view, 5> DOCUMENT_SIZE_MEMBERS = {"mode", "value", "weight", "min", "max"};
        constexpr std::array<std::string_view, 4> DOCUMENT_TRANSFORM_MEMBERS = {"translate", "rotate", "scale", "skew"};

        // The names of the layout's enumerations, in their order.
        constexpr std::array<std::string_view, 3> DOCUMENT_SIZE_MODES = {"FIT", "FIXED", "FILL"};
        constexpr std::array<std::string_view, 4> DOCUMENT_ALIGNMENTS = {"START", "CENTRE", "END", "STRETCH"};
        constexpr std::array<std::string_view, 4> DOCUMENT_JUSTIFICATIONS = {"START", "CENTRE", "END", "SPACE_BETWEEN"};
        constexpr std::array<std::string_view, 2> DOCUMENT_CONTAINER_AXES = {"ROW", "COLUMN"};

        constexpr std::string_view DOCUMENT_TOKEN_REFUSED =
          "a spacing token is not supported in this version of the engine";
        constexpr std::array<std::string_view, 7> DOCUMENT_ROUTE_MEMBERS = {
          "node", "on", "action", "do", "notes", "prompt", "focused"
        };
        constexpr std::array<std::string_view, 1> DOCUMENT_ROUTE_LATER = {"phase"};
        constexpr std::array<std::string_view, 2> DOCUMENT_EMIT_MEMBERS = {"do", "event"};
        constexpr std::array<std::string_view, 1> DOCUMENT_EMIT_LATER = {"args"};
        // What "assetType" may say, in program_asset_type's order after ANY.
        constexpr std::array<std::string_view, 4> DOCUMENT_ASSET_TYPES = {"image", "document", "audio", "font"};

        // The members every node type has; each type adds its own.
        constexpr std::array<std::string_view, 10> DOCUMENT_NODE_MEMBERS = {
          "id", "type", "name", "notes", "layout", "visible", "opacity", "clip", "renderTransform", "fullBleed"
        };

        // A container type: its parameters, and the ones a later version of the engine reads.
        struct document_container {
            std::string_view name = {};
            container_kind kind = container_kind::NONE;
            std::array<std::string_view, 5> members = {};
            std::array<std::string_view, 1> later = {};
        };

        // A switcher and a scale_box lay their children out in one box, as an overlay does. What they choose or scale
        // comes with the runtime.
        constexpr std::array<document_container, 9> DOCUMENT_CONTAINERS = {{
          {"stack", container_kind::STACK, {"axis", "gap", "alignItems", "justify"}, {}},
          {"grid", container_kind::GRID, {"columns", "cellSize", "spacing"}, {}},
          {"wrap", container_kind::WRAP, {"gap"}, {}},
          {"overlay", container_kind::OVERLAY, {}, {}},
          {"scroll_view", container_kind::SCROLL_VIEW, {"axis", "paging", "fling"}, {"overscroll"}},
          {"safe_area", container_kind::SAFE_AREA, {}, {}},
          {"split", container_kind::SPLIT, {"axis", "ratio", "minFirst", "minSecond", "divider"}, {}},
          {"switcher", container_kind::OVERLAY, {"index"}, {}},
          {"scale_box", container_kind::OVERLAY, {"fit", "shrinkOnly"}, {}},
        }};

        [[nodiscard]] std::string_view document_container_name(container_kind kind) noexcept {
            for (const document_container &container : DOCUMENT_CONTAINERS) {
                if (container.kind == kind) {
                    return container.name;
                }
            }
            return "";
        }

        [[nodiscard]] std::string_view document_string(yyjson_val *value) noexcept {
            return {yyjson_get_str(value), yyjson_get_len(value)};
        }

        template <typename Range>
        [[nodiscard]] bool document_contains(const Range &range, std::string_view name) noexcept {
            return std::find(std::begin(range), std::end(range), name) != std::end(range);
        }

        // What a node type may hold.
        struct document_type_shape {
            node_type type = node_type::PANEL;
            bool children = false;
            bool text = false;
            bool image = false;
            bool enabled = false;
            bool textInput = false;
            bool nested = false;
            std::array<f32, 4> colour = {};
            const document_container *container = nullptr;
        };

        [[nodiscard]] std::optional<document_type_shape> document_shape_of(std::string_view name) noexcept {
            if (name == "panel") {
                return document_type_shape{.type = node_type::PANEL, .children = true};
            }
            if (name == "image") {
                return document_type_shape{.type = node_type::IMAGE, .image = true, .colour = {1.0f, 1.0f, 1.0f, 1.0f}};
            }
            if (name == "label") {
                return document_type_shape{.type = node_type::LABEL, .text = true, .colour = {1.0f, 1.0f, 1.0f, 1.0f}};
            }
            if (name == "slider") {
                return document_type_shape{.type = node_type::BUTTON, .enabled = true,
                  .colour = {0.12f, 0.45f, 0.9f, 1.0f}};
            }
            if (name == "button") {
                return document_type_shape{.type = node_type::BUTTON, .children = true, .enabled = true};
            }
            if (name == "text_input") {
                return document_type_shape{.type = node_type::PANEL, .enabled = true, .textInput = true};
            }
            for (const document_container &container : DOCUMENT_CONTAINERS) {
                if (container.name == name) {
                    return document_type_shape{.type = node_type::PANEL, .children = true, .container = &container};
                }
            }
            return std::nullopt;
        }

        // The type of a property or of a record's field: its kind and what that kind takes with it.
        struct document_value_type {
            program_kind kind = program_kind::BOOL;
            u16 type = PROGRAM_NONE;
            program_asset_type assetType = program_asset_type::ANY;
        };

        // The member that gives a kind its type, and that kind.
        struct document_type_member {
            std::string_view name = {};
            program_kind kind = program_kind::BOOL;
        };

        constexpr std::array<document_type_member, 4> DOCUMENT_TYPE_MEMBERS = {{
          {"enum", program_kind::ENUM},
          {"record", program_kind::RECORD},
          {"row", program_kind::LIST},
          {"assetType", program_kind::ASSET},
        }};

        /// <summary>
        /// Reads one document into a parsed_document; every problem goes to the json_reader.
        /// </summary>
        class document_reader {
            private:
                json_reader &mReader;
                parsed_document &mOut;
                stored_form_reader mForms;
                u16 mTemplateOf = PROGRAM_NONE;         // the repeat whose inline template is being read
                u32 mNextNodeId = DOCUMENT_ID_LIMIT;
                u32 mNextMemberId = DOCUMENT_ID_LIMIT;
                std::unordered_set<u32> mMemberIds = {};
                std::optional<json_member> mElements = std::nullopt;        // the contract's "elements"
                std::unordered_set<u32> mNodeIds = {};
                std::vector<u16> mLastChildren = {};            // by node index
                std::vector<bool> mExposed = {};                // by node index: an element names it
                // Where a name was used first; a clash with a base's is this document's to solve.
                struct name_use {
                    std::string pointer = {};
                    u32 line = 0;
                    usize source = 0;                   // json_reader::source_of
                };
                std::unordered_map<std::string, name_use> mNames = {};
                name_use mContractName = {};
                std::vector<std::string> mRefusedTypes = {};    // enums and records that were reported
                bool mTypesRefused = false;                     // a whole list of them was
                u64 mExpanded = 0;                              // what the defaults filled in (read_literal)

            public:
                document_reader(json_reader &reader, parsed_document &out) :
                    mReader(reader),
                    mOut(out),
                    mForms(reader, out) {}

            public:
                void read(yyjson_val *root);

            private:
                void read_next_ids(std::span<const json_member> members);
                void read_contract(const json_member &member);
                void read_enum(yyjson_val *item, const std::string &pointer, u32 line);

                // Keeps the name of an enum or a record that was reported, so its members are not reported for it too.
                void note_refused_type(std::span<const json_member> members);
                void read_record(yyjson_val *item, const std::string &pointer, u32 line);
                [[nodiscard]] bool read_field(
                  yyjson_val *item,
                  const std::string &pointer,
                  u32 line,
                  program_record &record,
                  std::unordered_set<u32> &ids
                );
                [[nodiscard]] std::optional<document_value_type> read_value_type(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  bool field
                );
                [[nodiscard]] bool find_type(
                  std::string_view name,
                  const std::string &pointer,
                  u32 line,
                  document_value_type &type
                );
                [[nodiscard]] std::optional<u32> read_capacity(
                  const json_member &member,
                  const std::string &pointer,
                  u32 limit
                );
                void read_property(yyjson_val *item, const std::string &pointer, u32 line);
                void read_event(yyjson_val *item, const std::string &pointer, u32 line);
                void read_elements();
                void read_element(yyjson_val *item, const std::string &pointer, u32 line);
                void read_element_members(
                  const json_member &member,
                  const std::string &pointer,
                  program_element &element
                );
                void read_node(yyjson_val *item, const std::string &pointer, u32 line, u16 parent, u32 depth);
                void read_text_layout(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  program_node &node
                );
                void read_layout(
                  const json_member &member,
                  const std::string &pointer,
                  const container_layout &parent,
                  bool popup,
                  program_node &node
                );
                void read_node_aspect(
                  const json_member &member,
                  const std::string &pointer,
                  const json_member *x,
                  const json_member *y
                );
                void read_axis(
                  const json_member &member,
                  const std::string &pointer,
                  const container_layout &parent,
                  container_axis which,
                  bool popup,
                  axis_placement &axis
                );
                void read_unused_placement(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  std::string_view reason
                );
                [[nodiscard]] bool read_anchor(
                  std::span<const json_member> members,
                  const json_member &anchor,
                  const std::string &pointer,
                  u32 line,
                  axis_placement &axis
                );
                void read_size(
                  const json_member &member,
                  const std::string &pointer,
                  bool arranged,
                  bool popup,
                  axis_placement &axis
                );
                void read_container(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  program_node &node
                );
                void read_grid(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  container_layout &grid
                );
                void read_transform(
                  const json_member &member,
                  const std::string &pointer,
                  render_transform &transform
                );
                void read_slice(const json_member &member, const std::string &pointer, std::array<u16, 4> &out);
                void read_routes(const json_member &member);

                // Reads a route's `do` into 'route'; false when an action in it is wrong or does not run yet.
                [[nodiscard]] bool read_actions(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  program_route &route
                );

                [[nodiscard]] std::optional<u32> read_id(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  u32 limit,
                  std::unordered_set<u32> &seen
                );
                // The contract's members have no level of their own (7.7).
                void refuse_access(std::span<const json_member> members, const std::string &pointer, u32 line);

                [[nodiscard]] std::optional<std::string> read_name(
                  const json_member &member,
                  const std::string &pointer,
                  bool contractMember
                );
                [[nodiscard]] std::optional<std::string> read_type_name(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  std::string_view where
                );
                [[nodiscard]] bool check_name(std::string_view name, const std::string &pointer, u32 line);
                [[nodiscard]] bool read_vector(
                  const json_member &member,
                  const std::string &pointer,
                  std::string_view form,
                  std::span<f32> out
                );
                void read_sides(const json_member &member, const std::string &pointer, std::array<f32, 4> &out);
                void read_length(
                  std::span<const json_member> members,
                  std::string_view name,
                  const std::string &pointer,
                  f32 &out
                );
                void read_unit(const json_member &member, const std::string &pointer, f32 &out);

                // A problem that lets the document load.
                void warn(std::string_view code, std::string pointer, u32 line, std::string message);
        };

        /*---------------------------------------------------------------------------*/
        // The root and the header

        void document_reader::read(yyjson_val *root) {
            if (!yyjson_is_obj(root)) {
                mReader.fail("UI_SCHEMA", "", 1, "a UI document must be a JSON object");
                return;
            }
            std::vector<std::string_view> known(DOCUMENT_ROOT_MEMBERS.begin(), DOCUMENT_ROOT_MEMBERS.end());
            known.insert(known.end(), STORED_ROOT_MEMBERS.begin(), STORED_ROOT_MEMBERS.end());
            const std::vector<json_member> members = mReader.members(
              root,
              "",
              known,
              DOCUMENT_ROOT_LATER,
              "a UI document"
            );
            if (!check_header(mReader, members)) {
                return;
            }
            if (const json_member *kind = find_member(members, "kind")) {
                if (const std::optional<std::string_view> text = mReader.read_string(*kind, "/kind")) {
                    const u32 line = mReader.line_of(kind->key, 1);
                    mForms.begin(root, *text);
                    mOut.program.widget = *text == "WIDGET";
                    if (*text == "MODAL") {
                        mOut.program.modal = true;
                        mOut.program.blocksInput = true;
                    } else if (*text == "OVERLAY") {
                        mReader.fail(
                          "UI_NOT_YET_SUPPORTED",
                          "/kind",
                          line,
                          std::format("\"kind\": \"{}\" is not supported in this version of the engine", *text)
                        );
                    } else if (*text != "SCREEN" && *text != "WIDGET") {
                        mReader.fail(
                          "UI_SCHEMA",
                          "/kind",
                          line,
                          std::format("\"kind\" must be SCREEN, MODAL, OVERLAY or WIDGET, not '{}'", *text)
                        );
                    }
                }
            } else {
                mReader.fail("UI_SCHEMA", "/kind", 1, "a UI document needs a \"kind\"");
            }
            read_next_ids(members);
            read_aspect_frame(mReader, members, "", mOut.program.aspectMin, mOut.program.aspectMax);
            if (const json_member *world = find_member(members, "world")) {
                mForms.read_world(*world);
            }
            if (const json_member *contract = find_member(members, "contract")) {
                read_contract(*contract);
            } else {
                mReader.fail("UI_SCHEMA", "/contract", 1, "a UI document needs a \"contract\"");
            }
            mOut.index_members();
            if (const json_member *own = find_member(members, "members")) {
                // Before the nodes, which name them. Their ids and names are the contract's and the nodes' together.
                mForms.declare_members(
                  *own,
                  [this](std::span<const json_member> item, const std::string &pointer, u32 line) {
                      declared_member declared = {};
                      declared.id = read_id(item, pointer, line, mNextMemberId, mMemberIds).value_or(0);
                      if (const json_member *name = find_member(item, "name")) {
                          declared.name = read_name(*name, pointer + "/name", true).value_or(std::string());
                      }
                      return declared;
                  }
                );
            }
            if (const json_member *nodes = find_member(members, "root")) {
                read_node(nodes->value, "/root", mReader.line_of(nodes->key, 1), PROGRAM_NONE, 0);
            } else {
                mReader.fail("UI_SCHEMA", "/root", 1, "a UI document needs a \"root\" node");
            }
            if (!mOut.program.nodes.empty()) {
                read_elements();
                mForms.read_root(members);
            }
            mForms.resolve();
            if (const json_member *bindings = find_member(members, "bindings")) {
                compile_bindings(mReader, *bindings, mOut);
            } else {
                build_reverse_index(mOut.program);
            }
            if (const json_member *routes = find_member(members, "routes")) {
                read_routes(*routes);
                mForms.resolve();
            }
            const auto &program = mOut.program;
            if (program.modal && !program.backendExit && !program.closeOnBack && program.backEvent == PROGRAM_NONE) {
                const bool exit = std::any_of(program.routes.begin(), program.routes.end(), [&](const auto &route) {
                    if (route.node == PROGRAM_NONE || route.trigger != route_trigger::CLICK ||
                        !program.nodes[route.node].focusable) {
                        return false;
                    }
                    return std::any_of(route.actions.begin(), route.actions.end(), [](const program_action &action) {
                        using op = program_action::op;
                        return action.operation == op::EMIT || action.operation == op::POP ||
                          action.operation == op::HIDE;
                    });
                });
                if (!exit) {
                    mReader.fail("UI_MODAL_NO_EXIT", "/kind", 1, "Give this menu a Back action or an exit button");
                }
            }
            mOut.program.contract.hash = compute_contract_hash(mOut.program);
            mOut.program.publicHash = compute_public_hash(mOut);
        }

        void document_reader::read_next_ids(std::span<const json_member> members) {
            const auto read_next = [this, members](std::string_view name, u32 &out) {
                const std::string pointer = std::format("/{}", name);
                const json_member *member = find_member(members, name);
                if (member == nullptr) {
                    mReader.fail("UI_SCHEMA", pointer, 1, std::format("a UI document needs \"{}\"", name));
                    return;
                }
                if (!yyjson_is_uint(member->value) || yyjson_get_uint(member->value) == 0 ||
                    yyjson_get_uint(member->value) > DOCUMENT_ID_LIMIT) {
                    mReader.fail(
                      yyjson_get_uint(member->value) > DOCUMENT_ID_LIMIT ? "UI_ID_RANGE" : "UI_SCHEMA",
                      pointer,
                      mReader.line_of(member->key, 1),
                      std::format("\"{}\" must be a whole number from 1 to {}", name, DOCUMENT_ID_LIMIT)
                    );
                    return;
                }
                out = static_cast<u32>(yyjson_get_uint(member->value));
            };
            read_next("nextNodeId", mNextNodeId);
            read_next("nextMemberId", mNextMemberId);
        }

        std::optional<u32> document_reader::read_id(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          u32 limit,
          std::unordered_set<u32> &seen
        ) {
            const json_member *id = find_member(members, "id");
            if (id == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/id", line, "an \"id\" is required");
                return std::nullopt;
            }
            const u32 idLine = mReader.line_of(id->key, line);
            // The next id is this document's; a base's ids were read with its own.
            const std::optional<u32> number =
              yyjson_is_uint(id->value) ? mReader.read_id_value(id->value) : std::nullopt;
            const u32 written = number.value_or(0) % DOCUMENT_ID_LIMIT;
            if (written == 0 || (mReader.is_own_id(*number) && written >= limit)) {
                mReader.fail(
                  "UI_ID_INVALID",
                  pointer + "/id",
                  idLine,
                  limit > 1 ? std::format("an id must be a whole number from 1 to {} (below its next id)", limit - 1)
                            : std::string("no id is free: the next id is 1")
                );
                return std::nullopt;
            }
            const u32 value = *number;
            if (!seen.insert(value).second) {
                mReader.fail("UI_DUPLICATE_ID", pointer + "/id", idLine, std::format("id {} is used twice", written));
                return std::nullopt;
            }
            return value;
        }

        std::optional<std::string> document_reader::read_name(
          const json_member &member,
          const std::string &pointer,
          bool contractMember
        ) {
            const std::optional<std::string_view> text = mReader.read_string(member, pointer);
            if (!text) {
                return std::nullopt;
            }
            const u32 line = mReader.line_of(member.key, 1);
            // Before check_name, for which "base" is a keyword.
            const auto reserved = std::find(DOCUMENT_BASE_NAMES.begin(), DOCUMENT_BASE_NAMES.end(), *text);
            if (reserved != DOCUMENT_BASE_NAMES.end()) {
                const std::string message = std::format("'{}' is what a UI script calls the widget it extends", *text);
                mReader.fail("UI_MEMBER_RESERVED_NAME", pointer, line, message);
                return std::nullopt;
            }
            if (!check_name(*text, pointer, line)) {
                return std::nullopt;
            }
            const name_use use = {.pointer = pointer, .line = line, .source = mReader.source_of(member.value)};
            // The document's own text is source 0. In one text the second use is the wrong one.
            const auto nearer = [&use](const name_use &first) { return first.source < use.source ? first : use; };
            if (contractMember && *text == mOut.program.contract.name) {
                const name_use at = nearer(mContractName);
                const std::string message = std::format("a member cannot take its contract's name '{}'", *text);
                mReader.fail("UI_MEMBER_RESERVED_NAME", at.pointer, at.line, message);
                return std::nullopt;
            }
            const auto [first, added] = mNames.try_emplace(std::string(*text), use);
            if (!added) {
                const name_use at = nearer(first->second);
                mReader.fail("UI_DUPLICATE_NAME", at.pointer, at.line, std::format("'{}' names two things", *text));
                return std::nullopt;
            }
            return std::string(*text);
        }

        bool document_reader::check_name(std::string_view name, const std::string &pointer, u32 line) {
            if (is_registration_name(name)) {
                return true;
            }
            mReader.fail(
              "UI_NAME_INVALID",
              pointer,
              line,
              std::format(
                "'{}' is not a name Game code can use: start with a letter or '_', then use letters, digits and '_', "
                "at most 64 characters, and not a C# keyword",
                name
              )
            );
            return false;
        }

        /*---------------------------------------------------------------------------*/
        // The contract

        void document_reader::read_contract(const json_member &member) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", "/contract", line, "\"contract\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              "/contract",
              DOCUMENT_CONTRACT_MEMBERS,
              DOCUMENT_CONTRACT_LATER,
              "a contract"
            );
            program_contract &contract = mOut.program.contract;
            if (const json_member *name = find_member(members, "name")) {
                if (const std::optional<std::string> text = read_name(*name, "/contract/name", false)) {
                    contract.name = *text;
                    mContractName = mNames.at(*text);
                }
            } else {
                mReader.fail("UI_SCHEMA", "/contract/name", line, "a contract needs a \"name\"");
            }
            const auto read_list = [this, &members, line](std::string_view listName, usize limit, auto readItem) {
                const json_member *list = find_member(members, listName);
                if (list == nullptr) {
                    return;
                }
                const std::string pointer = std::format("/contract/{}", listName);
                const u32 listLine = mReader.line_of(list->key, line);
                if (!yyjson_is_arr(list->value)) {
                    mReader.fail("UI_SCHEMA", pointer, listLine, std::format("\"{}\" must be an array", listName));
                    return;
                }
                if (yyjson_arr_size(list->value) > limit) {
                    const std::string message = std::format("a contract holds at most {} {}", limit, listName);
                    mReader.fail("UI_SCHEMA", pointer, listLine, message);
                    mTypesRefused = true;
                    return;
                }
                usize index = 0;
                yyjson_arr_iter iterator = yyjson_arr_iter_with(list->value);
                yyjson_val *item = nullptr;
                while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                    readItem(item, std::format("{}/{}", pointer, index), listLine);
                    ++index;
                }
            };
            // The types first: properties name them, and records name enums.
            read_list("enums", PROGRAM_MAX_ENUMS, [this](yyjson_val *item, const std::string &pointer, u32 itemLine) {
                read_enum(item, pointer, itemLine);
            });
            read_list(
              "records",
              PROGRAM_MAX_RECORDS,
              [this](yyjson_val *item, const std::string &pointer, u32 itemLine) {
                  read_record(item, pointer, itemLine);
              }
            );
            constexpr usize ANY_COUNT = std::numeric_limits<usize>::max();      // members are counted together below
            read_list("properties", ANY_COUNT, [this](yyjson_val *item, const std::string &pointer, u32 itemLine) {
                read_property(item, pointer, itemLine);
            });
            read_list("events", ANY_COUNT, [this](yyjson_val *item, const std::string &pointer, u32 itemLine) {
                read_event(item, pointer, itemLine);
            });
            if (const json_member *elements = find_member(members, "elements")) {
                mElements = *elements;      // read once the nodes they name are
            }
            if (contract.properties.size() + contract.events.size() > DOCUMENT_MAX_ENTRIES - 1) {
                mReader.fail(
                  "UI_SCHEMA",
                  "/contract",
                  line,
                  std::format("a contract holds at most {} members", DOCUMENT_MAX_ENTRIES - 1)
                );
            }
            const auto by_id = [](const auto &left, const auto &right) { return left.id < right.id; };
            std::stable_sort(contract.properties.begin(), contract.properties.end(), by_id);
            std::stable_sort(contract.events.begin(), contract.events.end(), by_id);
        }

        void document_reader::refuse_access(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line
        ) {
            if (const json_member *access = find_member(members, "access")) {
                const u32 at = mReader.line_of(access->key, line);
                const std::string message = "a member of the \"contract\" is EXPOSED; any other stands in \"members\"";
                mReader.fail("UI_ACCESS_NOT_APPLICABLE", pointer + "/access", at, message);
            }
        }

        void document_reader::read_property(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a property must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_PROPERTY_MEMBERS,
              {},
              "a property"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            refuse_access(members, pointer, line);
            program_property property = {};
            bool valid = true;
            if (const std::optional<u32> id = read_id(members, pointer, line, mNextMemberId, mMemberIds)) {
                property.id = *id;
            } else {
                valid = false;
            }
            if (const json_member *name = find_member(members, "name")) {
                if (std::optional<std::string> text = read_name(*name, pointer + "/name", true)) {
                    property.name = std::move(*text);
                } else {
                    valid = false;
                }
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, "a property needs a \"name\"");
                valid = false;
            }

            const std::optional<document_value_type> type = read_value_type(members, pointer, line, false);
            if (!type) {
                return;
            }
            property.kind = type->kind;
            property.type = type->type;
            property.assetType = type->assetType;
            if (property.kind == program_kind::LIST) {
                const program_record &record = mOut.program.contract.records[property.type];
                if (record.key == PROGRAM_NONE) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/row",
                      mReader.line_of(find_member(members, "row")->key, line),
                      std::format("the rows of a LIST need a key: give '{}' a \"key\"", record.name)
                    );
                    valid = false;
                }
            }

            if (const json_member *direction = find_member(members, "direction")) {
                const std::optional<std::string_view> text = mReader.read_string(*direction, pointer + "/direction");
                if (text) {
                    if (*text == "in") {
                        property.direction = program_direction::INPUT;
                    } else if (*text == "out") {
                        property.direction = program_direction::OUTPUT;
                    } else if (*text != "shared") {
                        mReader.fail(
                          "UI_SCHEMA",
                          pointer + "/direction",
                          mReader.line_of(direction->key, line),
                          std::format("\"direction\" must be \"in\", \"out\" or \"shared\", not '{}'", *text)
                        );
                        valid = false;
                    }
                } else {
                    valid = false;
                }
            }

            if (property.kind == program_kind::STRING) {
                property.maxBytes = PROGRAM_STRING_CAPACITY;
            }
            if (property.kind == program_kind::LIST) {
                property.maxRows = PROGRAM_LIST_CAPACITY;
            }
            const auto read_limit = [&](std::string_view name, program_kind kind, u32 limit, u32 &out) {
                const json_member *member = find_member(members, name);
                if (member == nullptr) {
                    return;
                }
                const std::string limitPointer = std::format("{}/{}", pointer, name);
                if (property.kind != kind) {
                    mReader.fail(
                      "UI_SCHEMA",
                      limitPointer,
                      mReader.line_of(member->key, line),
                      std::format("\"{}\" belongs to a {}", name, program_kind_name(kind))
                    );
                    valid = false;
                } else if (const std::optional<u32> read = read_capacity(*member, limitPointer, limit)) {
                    out = *read;
                } else {
                    valid = false;
                }
            };
            read_limit("maxBytes", program_kind::STRING, PROGRAM_STRING_MAX_BYTES, property.maxBytes);
            read_limit("maxRows", program_kind::LIST, PROGRAM_LIST_MAX_ROWS, property.maxRows);

            if (const json_member *defaultValue = find_member(members, "default")) {
                std::optional<program_value> value = read_literal(
                  mReader,
                  mOut.program.contract,
                  defaultValue->value,
                  literal_type{
                    .kind = property.kind,
                    .type = property.type,
                    .maxBytes = property.maxBytes,
                  },
                  pointer + "/default",
                  mReader.line_of(defaultValue->key, line),
                  mOut.assets,
                  mExpanded
                );
                if (value) {
                    property.defaultValue = std::move(*value);
                } else {
                    valid = false;
                }
            } else if (property.kind == program_kind::ANCHOR) {
                property.defaultValue.kind = program_kind::ANCHOR;      // an ANCHOR has no default (7.2)
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/default", line, "every property needs a \"default\"");
                valid = false;
            }
            if (const json_member *assetType = find_member(members, "assetType"); valid && assetType != nullptr) {
                // Nothing checks that an asset is of the type yet.
                mForms.refuse(pointer + "/assetType", mReader.line_of(assetType->key, line), "\"assetType\"");
            }
            if (valid) {
                mOut.program.contract.properties.push_back(std::move(property));
            }
        }

        std::optional<u32> document_reader::read_capacity(
          const json_member &member,
          const std::string &pointer,
          u32 limit
        ) {
            if (!yyjson_is_uint(member.value) || yyjson_get_uint(member.value) == 0 ||
                yyjson_get_uint(member.value) > limit) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  mReader.line_of(member.key, 1),
                  std::format("\"{}\" must be a whole number from 1 to {}", member.name, limit)
                );
                return std::nullopt;
            }
            return static_cast<u32>(yyjson_get_uint(member.value));
        }

        /*---------------------------------------------------------------------------*/
        // The contract's types

        std::optional<std::string> document_reader::read_type_name(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          std::string_view where
        ) {
            const json_member *name = find_member(members, "name");
            if (name == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, std::format("{} needs a \"name\"", where));
                return std::nullopt;
            }
            // The generated C# nests the type in the contract's, beside its members, so the names are one set.
            return read_name(*name, pointer + "/name", true);
        }

        void document_reader::read_enum(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "an enum must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_ENUM_MEMBERS,
              {},
              "an enum"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            program_enum type = {};
            type.name = read_type_name(members, pointer, line, "an enum").value_or(std::string());
            const json_member *values = find_member(members, "values");
            const usize count = values != nullptr && yyjson_is_arr(values->value) ? yyjson_arr_size(values->value) : 0;
            if (count == 0 || count > PROGRAM_MAX_ENUM_VALUES) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/values",
                  values != nullptr ? mReader.line_of(values->key, line) : line,
                  std::format("an enum needs \"values\", an array of 1 to {} names", PROGRAM_MAX_ENUM_VALUES)
                );
                note_refused_type(members);
                return;
            }
            const u32 valuesLine = mReader.line_of(values->key, line);
            bool valid = !type.name.empty();
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(values->value);
            yyjson_val *value = nullptr;
            while ((value = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string valuePointer = std::format("{}/values/{}", pointer, index++);
                const u32 valueLine = mReader.line_of(value, valuesLine);
                if (!yyjson_is_str(value)) {
                    mReader.fail("UI_SCHEMA", valuePointer, valueLine, "a value of an enum is a name");
                    valid = false;
                    continue;
                }
                const std::string_view name = document_string(value);
                if (!check_name(name, valuePointer, valueLine)) {
                    valid = false;
                } else if (document_contains(type.values, name)) {
                    mReader.fail(
                      "UI_DUPLICATE_NAME",
                      valuePointer,
                      valueLine,
                      std::format("'{}' names two values", name)
                    );
                    valid = false;
                } else {
                    type.values.emplace_back(name);
                }
            }
            if (valid) {
                mOut.program.contract.enums.push_back(std::move(type));
            } else {
                note_refused_type(members);
            }
        }

        void document_reader::note_refused_type(std::span<const json_member> members) {
            const json_member *name = find_member(members, "name");
            if (name != nullptr && yyjson_is_str(name->value)) {
                mRefusedTypes.emplace_back(document_string(name->value));
            }
        }

        void document_reader::read_record(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a record must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_RECORD_MEMBERS,
              {},
              "a record"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            program_record record = {};
            record.name = read_type_name(members, pointer, line, "a record").value_or(std::string());
            const json_member *fields = find_member(members, "fields");
            const usize count = fields != nullptr && yyjson_is_arr(fields->value) ? yyjson_arr_size(fields->value) : 0;
            if (count == 0 || count > PROGRAM_MAX_RECORD_FIELDS) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/fields",
                  fields != nullptr ? mReader.line_of(fields->key, line) : line,
                  std::format("a record needs \"fields\", an array of 1 to {} fields", PROGRAM_MAX_RECORD_FIELDS)
                );
                note_refused_type(members);
                return;
            }
            const u32 fieldsLine = mReader.line_of(fields->key, line);
            bool valid = !record.name.empty();
            std::unordered_set<u32> ids = {};
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(fields->value);
            yyjson_val *field = nullptr;
            while ((field = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string fieldPointer = std::format("{}/fields/{}", pointer, index++);
                if (!read_field(field, fieldPointer, fieldsLine, record, ids)) {
                    valid = false;
                }
            }
            if (!valid) {
                note_refused_type(members);
                return;     // "key" may name a field that was refused
            }
            if (const json_member *key = find_member(members, "key")) {
                const std::optional<std::string_view> name = mReader.read_string(*key, pointer + "/key");
                if (!name) {
                    note_refused_type(members);
                    return;
                }
                const auto named = [&name](const program_field &entry) { return entry.name == *name; };
                const auto found = std::find_if(record.fields.begin(), record.fields.end(), named);
                const bool suits = found != record.fields.end() &&
                  (found->kind == program_kind::ID || found->kind == program_kind::INT ||
                   found->kind == program_kind::STRING);
                if (!suits) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/key",
                      mReader.line_of(key->key, line),
                      std::format("a record's \"key\" names one of its ID, INT or STRING fields, not '{}'", *name)
                    );
                    note_refused_type(members);
                    return;
                }
                record.key = static_cast<u16>(found - record.fields.begin());
            }
            mOut.program.contract.records.push_back(std::move(record));
        }

        bool document_reader::read_field(
          yyjson_val *item,
          const std::string &pointer,
          u32 line,
          program_record &record,
          std::unordered_set<u32> &ids
        ) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a field must be a JSON object");
                return false;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_FIELD_MEMBERS,
              {},
              "a field"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            program_field field = {};
            bool valid = true;
            // Field ids are the record's own: a renamed field stays the one it was.
            if (const std::optional<u32> id = read_id(members, pointer, line, DOCUMENT_ID_LIMIT, ids)) {
                field.id = *id;
            } else {
                valid = false;
            }
            const json_member *name = find_member(members, "name");
            if (name == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, "a field needs a \"name\"");
                valid = false;
            } else if (const std::optional<std::string_view> text = mReader.read_string(*name, pointer + "/name")) {
                const u32 nameLine = mReader.line_of(name->key, line);
                const auto same = [&text](const program_field &other) { return other.name == *text; };
                if (!check_name(*text, pointer + "/name", nameLine)) {
                    valid = false;
                } else if (*text == record.name) {
                    mReader.fail(
                      "UI_MEMBER_RESERVED_NAME",
                      pointer + "/name",
                      nameLine,
                      std::format("a field cannot take its record's name '{}'", *text)
                    );
                    valid = false;
                } else if (std::any_of(record.fields.begin(), record.fields.end(), same)) {
                    mReader.fail(
                      "UI_DUPLICATE_NAME",
                      pointer + "/name",
                      nameLine,
                      std::format("'{}' names two fields", *text)
                    );
                    valid = false;
                }
                field.name = std::string(*text);
            } else {
                valid = false;
            }

            const std::optional<document_value_type> type = read_value_type(members, pointer, line, true);
            if (!type) {
                return false;
            }
            field.kind = type->kind;
            field.type = type->type;
            field.assetType = type->assetType;
            if (const json_member *defaultValue = find_member(members, "default")) {
                std::optional<program_value> value = read_literal(
                  mReader,
                  mOut.program.contract,
                  defaultValue->value,
                  literal_type{.kind = field.kind, .type = field.type},
                  pointer + "/default",
                  mReader.line_of(defaultValue->key, line),
                  mOut.assets
                );
                if (value) {
                    field.defaultValue = std::move(*value);
                } else {
                    valid = false;
                }
            } else {
                field.defaultValue = zero_literal(mOut.program.contract, field.kind, field.type);
            }
            record.fields.push_back(std::move(field));
            return valid;
        }

        std::optional<document_value_type> document_reader::read_value_type(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          bool field
        ) {
            const json_member *kind = find_member(members, "kind");
            if (kind == nullptr) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/kind",
                  line,
                  std::format("a {} needs a \"kind\"", field ? "field" : "property")
                );
                return std::nullopt;
            }
            const std::optional<std::string_view> kindName = mReader.read_string(*kind, pointer + "/kind");
            if (!kindName) {
                return std::nullopt;
            }
            const u32 kindLine = mReader.line_of(kind->key, line);
            const std::optional<program_kind> named = find_kind(*kindName);
            if (!named) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/kind",
                  kindLine,
                  std::format("'{}' is not a value kind", *kindName)
                );
                return std::nullopt;
            }
            document_value_type type = {};
            type.kind = *named;
            if (field && (type.kind == program_kind::ANCHOR || type.kind == program_kind::RECORD ||
                          type.kind == program_kind::LIST)) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/kind",
                  kindLine,
                  std::format("a record's field cannot be of kind {}", *kindName)
                );
                return std::nullopt;
            }

            for (const document_type_member &entry : DOCUMENT_TYPE_MEMBERS) {
                const json_member *member = find_member(members, entry.name);
                const std::string memberPointer = std::format("{}/{}", pointer, entry.name);
                if (entry.kind != type.kind) {
                    if (member != nullptr) {
                        mReader.fail(
                          "UI_SCHEMA",
                          memberPointer,
                          mReader.line_of(member->key, line),
                          std::format("\"{}\" belongs to kind {}", entry.name, program_kind_name(entry.kind))
                        );
                        return std::nullopt;
                    }
                    continue;
                }
                if (member == nullptr && type.kind != program_kind::ASSET) {
                    mReader.fail(
                      "UI_SCHEMA",
                      memberPointer,
                      line,
                      std::format("kind {} needs \"{}\", the name of its type", *kindName, entry.name)
                    );
                    return std::nullopt;
                }
                if (member == nullptr) {
                    continue;       // an ASSET that may name any asset
                }
                const std::optional<std::string_view> name = mReader.read_string(*member, memberPointer);
                if (!name || !find_type(*name, memberPointer, mReader.line_of(member->key, line), type)) {
                    return std::nullopt;
                }
            }
            return type;
        }

        bool document_reader::find_type(
          std::string_view name,
          const std::string &pointer,
          u32 line,
          document_value_type &type
        ) {
            const auto position_of = [](const auto &names, const auto &matches) {
                const auto found = std::find_if(names.begin(), names.end(), matches);
                return found == names.end() ? PROGRAM_NONE : static_cast<u16>(found - names.begin());
            };
            const auto named = [name](const auto &declared) { return declared.name == name; };
            const program_contract &contract = mOut.program.contract;
            if (type.kind == program_kind::ASSET) {
                const u16 position = position_of(DOCUMENT_ASSET_TYPES, [name](std::string_view entry) {
                    return entry == name;
                });
                if (position != PROGRAM_NONE) {
                    type.assetType = static_cast<program_asset_type>(position + 1);
                    return true;
                }
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format("\"assetType\" must be image, document, audio or font, not '{}'", name)
                );
                return false;
            }
            const bool isEnum = type.kind == program_kind::ENUM;
            type.type = isEnum ? position_of(contract.enums, named) : position_of(contract.records, named);
            if (type.type == PROGRAM_NONE && (mTypesRefused || document_contains(mRefusedTypes, name))) {
                return false;       // the type itself was reported
            }
            if (type.type == PROGRAM_NONE) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format("'{}' is not {} of the contract", name, isEnum ? "an enum" : "a record")
                );
                return false;
            }
            return true;
        }

        void document_reader::read_event(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "an event must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_EVENT_MEMBERS,
              {},
              "an event"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            refuse_access(members, pointer, line);
            program_event event = {};
            bool valid = true;
            if (const std::optional<u32> id = read_id(members, pointer, line, mNextMemberId, mMemberIds)) {
                event.id = *id;
            } else {
                valid = false;
            }
            if (const json_member *name = find_member(members, "name")) {
                if (std::optional<std::string> text = read_name(*name, pointer + "/name", true)) {
                    event.name = std::move(*text);
                } else {
                    valid = false;
                }
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, "an event needs a \"name\"");
                valid = false;
            }
            if (const json_member *payload = find_member(members, "payload")) {
                const u32 payloadLine = mReader.line_of(payload->key, line);
                if (!yyjson_is_arr(payload->value)) {
                    mReader.fail("UI_SCHEMA", pointer + "/payload", payloadLine, "\"payload\" must be an array");
                    valid = false;
                } else if (yyjson_arr_size(payload->value) != 0) {
                    mReader.fail(
                      "UI_NOT_YET_SUPPORTED",
                      pointer + "/payload",
                      payloadLine,
                      "event payload fields are not supported in this version of the engine"
                    );
                    valid = false;
                }
            }
            if (valid) {
                mOut.program.contract.events.push_back(std::move(event));
            }
        }

        // The nodes Game code reaches (7.1).
        void document_reader::read_elements() {
            if (!mElements) {
                return;
            }
            const std::string list = "/contract/elements";
            const u32 line = mReader.line_of(mElements->key, 1);
            if (!yyjson_is_arr(mElements->value)) {
                mReader.fail("UI_SCHEMA", list, line, "\"elements\" must be an array");
                return;
            }
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(mElements->value);
            while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                read_element(item, std::format("{}/{}", list, index++), line);
            }
            program_contract &contract = mOut.program.contract;
            const auto by_id = [](const program_element &left, const program_element &right) {
                return left.id < right.id;
            };
            std::stable_sort(contract.elements.begin(), contract.elements.end(), by_id);
            usize slots = contract.properties.size() + contract.events.size();
            for (const program_element &element : contract.elements) {
                slots += element.members.size();
            }
            if (slots > DOCUMENT_MAX_ENTRIES - 1) {
                const std::string message =
                  std::format("a contract holds at most {} members, its elements' included", DOCUMENT_MAX_ENTRIES - 1);
                mReader.fail("UI_SCHEMA", list, line, message);
            }
            mOut.index_members();
        }

        void document_reader::read_element(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "an element must be a JSON object");
                return;
            }
            const std::vector<json_member> members =
              mReader.members(item, pointer, DOCUMENT_ELEMENT_FORM, {}, "an element");
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            program_element element = {};
            const std::optional<u32> id = read_id(members, pointer, line, mNextMemberId, mMemberIds);
            element.id = id.value_or(0);

            const json_member *node = find_member(members, "node");
            const u32 nodeLine = node != nullptr ? mReader.line_of(node->key, line) : line;
            const std::optional<u32> nodeId = node != nullptr ? mReader.read_id_value(node->value) : std::nullopt;
            const std::optional<u16> target = nodeId ? mOut.find_node(*nodeId) : std::nullopt;
            if (!nodeId) {
                mReader.fail("UI_SCHEMA", pointer + "/node", nodeLine, "an element needs a \"node\", a node's id");
            } else if (!target) {
                mReader.fail("UI_UNKNOWN_NODE", pointer + "/node", nodeLine, "\"node\" names no node of the document");
            } else if (mForms.is_row_node(*target)) {
                const std::string_view message = "a node of a row's template is drawn in every row; no element has it";
                mReader.fail("UI_SCHEMA", pointer + "/node", nodeLine, std::string(message));
            } else {
                mExposed.resize(mOut.program.nodes.size(), false);
                if (mExposed[*target]) {
                    mReader.fail("UI_SCHEMA", pointer + "/node", nodeLine, "another element names this node");
                }
                mExposed[*target] = true;
            }

            // An element may have the name of its own node, and usually does.
            const json_member *name = find_member(members, "name");
            const std::string_view nodeName =
              target ? std::string_view(mOut.program.nodes[*target].name) : std::string_view();
            if (name == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, "an element needs a \"name\"");
            } else if (!nodeName.empty() && yyjson_is_str(name->value) && document_string(name->value) == nodeName &&
                       nodeName != mOut.program.contract.name) {
                element.name = nodeName;
            } else if (target) {
                element.name = read_name(*name, pointer + "/name", true).value_or(std::string());
            } else if (const std::optional<std::string_view> text = mReader.read_string(*name, pointer + "/name")) {
                (void) check_name(*text, pointer + "/name", mReader.line_of(name->key, line));
            }
            if (!target) {
                return;     // whether the name is taken depends on the node
            }
            element.node = *target;
            if (const json_member *list = find_member(members, "members")) {
                read_element_members(*list, pointer + "/members", element);
            }
            mOut.program.contract.elements.push_back(std::move(element));
        }

        void document_reader::read_element_members(
          const json_member &member,
          const std::string &pointer,
          program_element &element
        ) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_arr(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, "\"members\" must be an array");
                return;
            }
            const program_node &node = mOut.program.nodes[element.node];
            const bool untyped = mForms.is_untyped(element.node);
            std::array<bool, ELEMENT_MEMBER_COUNT> listed = {};
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                const std::string at = std::format("{}/{}", pointer, index++);
                const std::string_view name = yyjson_is_str(item) ? document_string(item) : std::string_view();
                const auto known = std::find(ELEMENT_MEMBER_NAMES.begin(), ELEMENT_MEMBER_NAMES.end(), name);
                if (known == ELEMENT_MEMBER_NAMES.end()) {
                    const std::string_view message =
                      "an element's member is visible, enabled, text, colour, image or value";
                    mReader.fail("UI_SCHEMA", at, line, std::string(message));
                    continue;
                }
                const usize place = static_cast<usize>(known - ELEMENT_MEMBER_NAMES.begin());
                const element_member kind = static_cast<element_member>(place);
                // A box's picture and a button's text come with later versions.
                const bool box = node.container.kind == container_kind::NONE &&
                  (node.type == node_type::PANEL || node.type == node_type::BUTTON);
                const bool later = untyped || (box && kind == element_member::IMAGE) ||
                  (node.slider && kind == element_member::VALUE) ||
                  (node.type == node_type::BUTTON && kind == element_member::LABEL_TEXT);
                if (listed[place]) {
                    mReader.fail("UI_SCHEMA", at, line, std::format("\"{}\" is listed twice", name));
                } else if (has_element_member(node, kind)) {
                    listed[place] = true;
                } else if (later) {
                    mForms.refuse(at, line, std::format("\"{}\" of this node", name));
                } else {
                    mReader.fail("UI_SCHEMA", at, line, std::format("this node has no \"{}\"", name));
                }
            }
            for (usize place = 0; place < listed.size(); ++place) {
                if (listed[place]) {
                    element.members.push_back(static_cast<element_member>(place));
                }
            }
        }

        /*---------------------------------------------------------------------------*/
        // Nodes and their layout

        void document_reader::read_node(yyjson_val *item, const std::string &pointer, u32 line, u16 parent, u32 depth) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a node must be a JSON object");
                return;
            }
            if (depth >= PROGRAM_MAX_DEPTH || mOut.program.nodes.size() >= DOCUMENT_MAX_ENTRIES - 1) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format(
                    "a document holds at most {} nodes, nested at most {} deep",
                    DOCUMENT_MAX_ENTRIES - 1,
                    PROGRAM_MAX_DEPTH
                  )
                );
                return;
            }

            // The type first: it decides which members are known.
            std::optional<document_type_shape> shape = std::nullopt;
            yyjson_val *typeValue = yyjson_obj_get(item, "type");
            const bool nested = typeValue == nullptr && yyjson_obj_get(item, "use") != nullptr;
            if (typeValue == nullptr && !nested) {
                mReader.fail("UI_SCHEMA", pointer + "/type", line, "a node needs a \"type\", or a widget to \"use\"");
                return;
            }
            const u32 typeLine = mReader.line_of(typeValue, line);
            if (!nested && !yyjson_is_str(typeValue)) {
                mReader.fail("UI_SCHEMA", pointer + "/type", typeLine, "\"type\" must be a string");
                return;
            }
            const std::string_view typeName = nested ? std::string_view("use") : document_string(typeValue);
            shape = nested ? std::optional(document_type_shape{.type = node_type::PANEL, .nested = true})
                           : document_shape_of(typeName);
            if (!shape && typeName == "toggle" && mForms.read_group_member(item, pointer, line, parent)) {
                return;
            }
            if (!shape) {
                const bool later = document_contains(DOCUMENT_TYPES_LATER, typeName);
                mReader.fail(
                  later ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
                  pointer + "/type",
                  typeLine,
                  later ? std::format("the type '{}' is not supported in this version of the engine", typeName)
                        : std::format("'{}' is not an element type", typeName)
                );
                return;
            }

            std::vector<std::string_view> known(DOCUMENT_NODE_MEMBERS.begin(), DOCUMENT_NODE_MEMBERS.end());
            known.insert(known.end(), STORED_NODE_MEMBERS.begin(), STORED_NODE_MEMBERS.end());
            std::vector<std::string_view> later(DOCUMENT_NODE_LATER.begin(), DOCUMENT_NODE_LATER.end());
            if (shape->children) {
                known.emplace_back("children");
            }
            if (shape->text) {
                known.insert(known.end(), {"text", "font", "size"});
                known.insert(known.end(), DOCUMENT_LABEL_MEMBERS.begin(), DOCUMENT_LABEL_MEMBERS.end());
                known.insert(known.end(), STORED_LABEL_MEMBERS.begin(), STORED_LABEL_MEMBERS.end());
            }
            if (typeName == "slider") {
                known.insert(known.end(), {"min", "max", "step", "keyStep", "value", "knobWidth", "trackHeight"});
                known.emplace_back("trackColour");
                later.insert(later.end(), {"axis", "wheelStep", "trackPress", "range"});
            }
            if (shape->type == node_type::BUTTON) {
                known.insert(known.end(), STORED_BUTTON_MEMBERS.begin(), STORED_BUTTON_MEMBERS.end());
            }
            if (shape->nested) {
                known.insert(known.end(), STORED_USE_MEMBERS.begin(), STORED_USE_MEMBERS.end());
            } else if (shape->textInput) {
                known.insert(known.end(), TEXT_INPUT_MEMBERS.begin(), TEXT_INPUT_MEMBERS.end());
            } else if (shape->image) {
                known.emplace_back("image");
                known.emplace_back("slice");
            } else if (shape->container == nullptr && shape->type != node_type::LABEL) {
                later.emplace_back("image");        // a box's picture comes with its border
                later.emplace_back("slice");
            }
            if (shape->enabled) {
                known.emplace_back("enabled");
            }
            if (shape->container == nullptr) {
                if (!shape->nested) {
                    known.emplace_back("colour");
                }
            } else {
                // A container's lists end in empty names where they are shorter than their arrays.
                known.insert(known.end(), shape->container->members.begin(), shape->container->members.end());
                known.insert(known.end(), STORED_CONTAINER_MEMBERS.begin(), STORED_CONTAINER_MEMBERS.end());
                known.emplace_back("focusScope");
                known.emplace_back("repeat");
                if (shape->container->kind != container_kind::GRID) {
                    known.emplace_back("columns");
                }
                later.insert(later.end(), shape->container->later.begin(), shape->container->later.end());
                std::erase(known, std::string_view());
                std::erase(later, std::string_view());
            }
            if (typeName == "panel") {
                known.emplace_back("focusScope");
            }
            std::erase_if(later, [&known](std::string_view name) { return document_contains(known, name); });
            const std::string where = nested ? std::string("a nested widget")
                                             : std::format("a node of type '{}'", typeName);
            const std::vector<json_member> members = mReader.members(item, pointer, known, later, where);

            program_node node = {};
            node.type = shape->type;
            if (typeName == "slider") {
                const auto number = [&](std::string_view name, f32 fallback) {
                    const auto *member = find_member(members, name);
                    return member ? mReader.read_number(*member, pointer + "/" + std::string(name)).value_or(fallback)
                                  : fallback;
                };
                auto &slider = node.slider.emplace();
                slider.minimum = number("min", 0.0f);
                slider.maximum = number("max", 1.0f);
                slider.step = number("step", 0.0f);
                const f64 span = static_cast<f64>(slider.maximum) - static_cast<f64>(slider.minimum);
                const f32 byKey = std::max(std::numeric_limits<f32>::denorm_min(), static_cast<f32>(span * 0.05));
                slider.keyStep = number("keyStep", std::max(byKey, slider.step));
                slider.value = number("value", slider.minimum);
                if (slider.minimum >= slider.maximum) {
                    mReader.fail("UI_SCHEMA", pointer + "/max", line, "max must be greater than min");
                } else if (slider.step < 0.0f) {
                    mReader.fail("UI_SCHEMA", pointer + "/step", line, "step must be zero or positive");
                } else if (slider.keyStep <= 0.0f) {
                    mReader.fail("UI_SCHEMA", pointer + "/keyStep", line, "keyStep must be positive");
                } else {
                    slider.value = std::clamp(slider.value, slider.minimum, slider.maximum);
                }
            }
            node.parent = parent;
            node.colour = shape->colour;
            node.size = shape->text ? DOCUMENT_LABEL_SIZE : 0.0f;
            node.image.kind = program_kind::ASSET;
            node.font.kind = program_kind::ASSET;
            if (const std::optional<u32> id = read_id(members, pointer, line, mNextNodeId, mNodeIds)) {
                node.id = *id;
            }
            if (const json_member *name = find_member(members, "name")) {
                if (std::optional<std::string> text = read_name(*name, pointer + "/name", false)) {
                    node.name = std::move(*text);
                }
            }
            if (node.slider) {
                const auto slider_label = [&node] {
                    return node.name.empty() ? std::to_string(node.id) : node.name;
                };
                const auto dimension = [&](std::string_view prop) -> std::optional<f32> {
                    const auto *member = find_member(members, prop);
                    if (!member) {
                        return std::nullopt;
                    }
                    const f64 value = yyjson_get_num(member->value);
                    if (yyjson_is_num(member->value) && value > 0.0 &&
                        value <= static_cast<f64>(std::numeric_limits<f32>::max()) && static_cast<f32>(value) > 0.0f) {
                        return static_cast<f32>(value);
                    }
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/" + std::string(prop),
                      mReader.line_of(member->key, line),
                      std::format("Slider '{}' needs a finite {} greater than zero", slider_label(), prop)
                    );
                    return std::nullopt;
                };
                node.slider->knobWidth = dimension("knobWidth");
                node.slider->trackHeight = dimension("trackHeight");
                if (const auto *track = find_member(members, "trackColour")) {
                    node.slider->trackColour = read_colour_literal(track->value);
                    if (!node.slider->trackColour) {
                        mReader.fail(
                          "UI_SCHEMA",
                          pointer + "/trackColour",
                          mReader.line_of(track->key, line),
                          std::format("Slider '{}' needs trackColour as a linear [r, g, b, a] array", slider_label())
                        );
                    }
                }
            }
            if (shape->container != nullptr) {
                node.container.kind = shape->container->kind;
                read_container(members, pointer, line, node);
            }
            if (const json_member *layout = find_member(members, "layout")) {
                const container_layout around = parent != PROGRAM_NONE ? mOut.program.nodes[parent].container
                                                                       : container_layout{};
                read_layout(*layout, pointer + "/layout", around, find_member(members, "popup") != nullptr, node);
            }
            if (const json_member *visible = find_member(members, "visible")) {
                node.visible = mReader.read_bool(*visible, pointer + "/visible").value_or(true);
            }
            if (const json_member *opacity = find_member(members, "opacity")) {
                read_unit(*opacity, pointer + "/opacity", node.opacity);
            }
            if (const json_member *clip = find_member(members, "clip")) {
                node.clip = mReader.read_bool(*clip, pointer + "/clip").value_or(false);
            }
            if (const json_member *fullBleed = find_member(members, "fullBleed")) {
                node.fullBleed = mReader.read_bool(*fullBleed, pointer + "/fullBleed").value_or(false);
                const bool popup = find_member(members, "popup") != nullptr;
                if (node.fullBleed && !popup && !bleeds(mOut.program.nodes, node)) {
                    warn(
                      "UI_PLACEMENT_UNUSED",
                      pointer + "/fullBleed",
                      mReader.line_of(fullBleed->key, line),
                      "the container places this node, so \"fullBleed\" has no effect here: put the node beside the "
                      "container, not in it"
                    );
                }
            }
            if (const json_member *transform = find_member(members, "renderTransform")) {
                read_transform(*transform, pointer + "/renderTransform", node.transform);
            }
            if (const json_member *slice = find_member(members, "slice")) {
                read_slice(*slice, pointer + "/slice", node.slice);
            }
            if (const json_member *enabled = find_member(members, "enabled")) {
                node.enabled = mReader.read_bool(*enabled, pointer + "/enabled").value_or(true);
            }
            if (const json_member *colour = find_member(members, "colour")) {
                const std::optional<program_value> value = read_literal(
                  mReader,
                  mOut.program.contract,
                  colour->value,
                  literal_type{.kind = program_kind::COLOUR},
                  pointer + "/colour",
                  mReader.line_of(colour->key, line),
                  mOut.assets
                );
                if (value) {
                    node.colour = value->numbers;
                }
            }
            const json_member *text = shape->text ? find_member(members, "text") : nullptr;
            if (text != nullptr) {
                const std::optional<program_value> value = read_literal(
                  mReader,
                  mOut.program.contract,
                  text->value,
                  literal_type{.kind = program_kind::STRING},
                  pointer + "/text",
                  mReader.line_of(text->key, line),
                  mOut.assets
                );
                if (value) {
                    node.text = value->text;
                }
            }
            const json_member *size = shape->text ? find_member(members, "size") : nullptr;
            if (size != nullptr) {
                const std::optional<f32> value = mReader.read_number(*size, pointer + "/size");
                if (value && *value > 0.0f) {
                    node.size = *value;
                } else if (value) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/size",
                      mReader.line_of(size->key, line),
                      "\"size\" must be above 0"
                    );
                }
            }
            if (node.type == node_type::LABEL) {
                read_text_layout(members, pointer, line, node);
            }
            using asset_member = std::pair<std::string_view, program_value *>;
            const std::array<asset_member, 2> assetMembers = {
              asset_member{"image", &node.image}, asset_member{"font", &node.font}
            };
            for (const auto &[memberName, target] : assetMembers) {
                const json_member *member = shape->textInput ? nullptr : find_member(members, memberName);
                if (member == nullptr) {
                    continue;
                }
                std::optional<program_value> value = read_literal(
                  mReader,
                  mOut.program.contract,
                  member->value,
                  literal_type{.kind = program_kind::ASSET},
                  pointer + "/" + std::string(memberName),
                  mReader.line_of(member->key, line),
                  mOut.assets
                );
                if (value) {
                    *target = std::move(*value);
                }
            }

            const u16 index = static_cast<u16>(mOut.program.nodes.size());
            if (node.type == node_type::LABEL) {
                mOut.program.textNodes.push_back(program_text_node{
                  .nodeId = node.id,
                  .source = node.font.text.empty() ? program_family_source::NONE : program_family_source::LITERAL,
                });
            }
            if (parent != PROGRAM_NONE) {
                // Link as the parent's last child.
                u16 &last = mLastChildren[parent];
                (last == PROGRAM_NONE ? mOut.program.nodes[parent].firstChild
                                      : mOut.program.nodes[last].nextSibling) = index;
                last = index;
            }
            mLastChildren.push_back(PROGRAM_NONE);
            if (node.id != 0) {
                mOut.nodeIndices.try_emplace(node.id, index);
            }
            const bool split = node.container.kind == container_kind::SPLIT;
            mOut.program.nodes.push_back(std::move(node));
            mForms.read_node(members, pointer, line, index, mTemplateOf, shape->textInput);
            if (typeName == "switcher" || typeName == "scale_box") {
                mForms.read_chooser(typeName, members, pointer, typeLine);
            }

            // An inline row template is read as a child of the repeat's container.
            const json_member *repeat = find_member(members, "repeat");
            yyjson_val *row = repeat != nullptr && yyjson_is_obj(repeat->value)
              ? yyjson_obj_get(repeat->value, "template")
              : nullptr;
            if (yyjson_is_obj(row)) {
                const u16 outer = std::exchange(mTemplateOf, index);
                read_node(row, pointer + "/repeat/template", mReader.line_of(repeat->key, line), index, depth + 1);
                mTemplateOf = outer;
            }

            const json_member *children = find_member(members, "children");
            if (split && (children == nullptr || yyjson_arr_size(children->value) != 2)) {
                mReader.fail(
                  "UI_SPLIT_CHILDREN",
                  pointer + "/children",
                  children != nullptr ? mReader.line_of(children->key, line) : line,
                  "a split has exactly two children, its panes"
                );
            }
            if (children != nullptr) {
                const u32 childrenLine = mReader.line_of(children->key, line);
                if (!yyjson_is_arr(children->value)) {
                    mReader.fail("UI_SCHEMA", pointer + "/children", childrenLine, "\"children\" must be an array");
                    return;
                }
                usize childIndex = 0;
                yyjson_arr_iter iterator = yyjson_arr_iter_with(children->value);
                yyjson_val *child = nullptr;
                while ((child = yyjson_arr_iter_next(&iterator)) != nullptr) {
                    const std::string childPointer = std::format("{}/children/{}", pointer, childIndex);
                    read_node(child, childPointer, childrenLine, index, depth + 1);
                    ++childIndex;
                }
            }
        }

        // How a label's text runs past its rectangle (12.2).
        void document_reader::read_text_layout(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          program_node &node
        ) {
            if (const json_member *wrap = find_member(members, "wrap")) {
                node.wrap = mReader.read_bool(*wrap, pointer + "/wrap").value_or(false);
            }
            if (const json_member *lines = find_member(members, "maxLines")) {
                const u64 count = yyjson_get_uint(lines->value);
                if (yyjson_is_uint(lines->value) && count <= std::numeric_limits<u16>::max()) {
                    node.maxLines = static_cast<u16>(count);
                } else {
                    const u32 linesLine = mReader.line_of(lines->key, line);
                    const std::string problem = "\"maxLines\" is a whole number up to 65535; 0 is any number";
                    mReader.fail("UI_SCHEMA", pointer + "/maxLines", linesLine, problem);
                }
            }
            if (const json_member *scale = find_member(members, "minScale")) {
                const f32 value = mReader.read_number(*scale, pointer + "/minScale").value_or(node.minScale);
                if (value > 0.0f && value <= 1.0f) {
                    node.minScale = value;
                } else {
                    const u32 scaleLine = mReader.line_of(scale->key, line);
                    mReader.fail("UI_SCHEMA", pointer + "/minScale", scaleLine, "\"minScale\" is above 0, up to 1");
                }
            }
            const json_member *overflow = find_member(members, "overflow");
            const std::optional<u8> choice = overflow != nullptr
              ? mReader.read_choice(*overflow, pointer + "/overflow", DOCUMENT_OVERFLOWS)
              : std::nullopt;
            if (!choice) {
                return;
            }
            if (*choice != DOCUMENT_MARQUEE) {
                node.overflow = static_cast<text_overflow>(*choice);
                return;
            }
            const u32 overflowLine = mReader.line_of(overflow->key, line);
            if (node.wrap) {
                mReader.fail(
                  "UI_MARQUEE_WRAPS",
                  pointer + "/overflow",
                  overflowLine,
                  "a MARQUEE runs along one line, so its label does not \"wrap\""
                );
                return;
            }
            mForms.refuse(pointer + "/overflow", overflowLine, "\"overflow\": \"MARQUEE\"");
        }

        /*---------------------------------------------------------------------------*/
        // Values the nodes share

        bool document_reader::read_vector(
          const json_member &member,
          const std::string &pointer,
          std::string_view form,
          std::span<f32> out
        ) {
            bool valid = yyjson_is_arr(member.value) && yyjson_arr_size(member.value) == out.size();
            bool token = false;
            for (usize index = 0; index < out.size() && valid; ++index) {
                yyjson_val *item = yyjson_arr_get(member.value, index);
                const f64 number = yyjson_get_num(item);
                token = token || yyjson_is_str(item);
                valid = yyjson_is_num(item) && std::fabs(number) <= static_cast<f64>(std::numeric_limits<f32>::max());
                out[index] = valid ? static_cast<f32>(number) : 0.0f;
            }
            if (!valid) {
                const bool spacing = token && (member.name == "padding" || member.name == "margin");
                mReader.fail(
                  spacing ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
                  pointer,
                  mReader.line_of(member.key, 1),
                  spacing ? std::string(DOCUMENT_TOKEN_REFUSED)
                          : std::format("\"{}\" must be {}", member.name, form)
                );
            }
            return valid;
        }

        void document_reader::read_sides(
          const json_member &member,
          const std::string &pointer,
          std::array<f32, 4> &out
        ) {
            std::array<f32, 4> sides = {};
            if (!read_vector(member, pointer, "[left, top, right, bottom]", sides)) {
                return;
            }
            if (std::any_of(sides.begin(), sides.end(), [](f32 side) { return side < 0.0f; })) {
                mReader.fail(
                  "UI_LAYOUT_INVALID",
                  pointer,
                  mReader.line_of(member.key, 1),
                  std::format("\"{}\" is 0 or more on every side", member.name)
                );
                return;
            }
            out = sides;
        }

        void document_reader::read_length(
          std::span<const json_member> members,
          std::string_view name,
          const std::string &pointer,
          f32 &out
        ) {
            const json_member *member = find_member(members, name);
            if (member == nullptr) {
                return;
            }
            const std::string lengthPointer = std::format("{}/{}", pointer, name);
            const u32 line = mReader.line_of(member->key, 1);
            if (yyjson_is_str(member->value) && (name == "gap" || name == "spacing")) {
                mReader.fail("UI_NOT_YET_SUPPORTED", lengthPointer, line, std::string(DOCUMENT_TOKEN_REFUSED));
                return;
            }
            const std::optional<f32> length = mReader.read_number(*member, lengthPointer);
            if (!length) {
                return;
            }
            if (*length < 0.0f) {
                mReader.fail("UI_LAYOUT_INVALID", lengthPointer, line, std::format("\"{}\" is 0 or more", name));
                return;
            }
            out = *length;
        }

        /*---------------------------------------------------------------------------*/
        // Placement

        void document_reader::read_layout(
          const json_member &member,
          const std::string &pointer,
          const container_layout &parent,
          bool popup,
          program_node &node
        ) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, "\"layout\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_LAYOUT_MEMBERS,
              {},
              "a layout"
            );
            const json_member *x = find_member(members, "x");
            const json_member *y = find_member(members, "y");
            if (x != nullptr) {
                read_axis(*x, pointer + "/x", parent, container_axis::ROW, popup, node.x);
            }
            if (y != nullptr) {
                read_axis(*y, pointer + "/y", parent, container_axis::COLUMN, popup, node.y);
            }
            if (const json_member *pivot = find_member(members, "pivot")) {
                const u32 pivotLine = mReader.line_of(pivot->key, line);
                std::array<f32, 2> point = {};
                if (read_vector(*pivot, pointer + "/pivot", "[x, y]", point)) {
                    const auto outside = [](f32 value) { return value < 0.0f || value > 1.0f; };
                    if (std::any_of(point.begin(), point.end(), outside)) {
                        mReader.fail("UI_LAYOUT_INVALID", pointer + "/pivot", pivotLine, "a pivot is from 0 to 1");
                    } else {
                        node.pivot = point;
                    }
                }
            }
            if (const json_member *padding = find_member(members, "padding")) {
                read_sides(*padding, pointer + "/padding", node.padding);
            }
            if (const json_member *margin = find_member(members, "margin")) {
                read_sides(*margin, pointer + "/margin", node.margin);
                const bool used = !popup &&
                  (parent.kind == container_kind::STACK || parent.kind == container_kind::GRID ||
                   parent.kind == container_kind::WRAP || parent.kind == container_kind::OVERLAY);
                if (!used && node.margin != std::array<f32, 4>{}) {
                    const std::string instead = popup
                      ? std::string("the \"offset\" of a popup keeps it from its anchor")
                      : arranges_children(parent.kind)
                      ? std::format("the \"padding\" of the {} insets this node", document_container_name(parent.kind))
                      : std::string("place this node with \"position\" or \"insets\"");
                    warn(
                      "UI_MARGIN_UNUSED",
                      pointer + "/margin",
                      mReader.line_of(margin->key, line),
                      std::format(
                        "only a stack, a grid, a wrap or an overlay uses its children's \"margin\": {}",
                        instead
                      )
                    );
                }
            }
            if (const json_member *aspect = find_member(members, "aspect")) {
                read_node_aspect(*aspect, pointer + "/aspect", x, y);
            }
        }

        // A node's own aspect ratio: checked, then refused at the compile step until layout runs it.
        void document_reader::read_node_aspect(
          const json_member &member,
          const std::string &pointer,
          const json_member *x,
          const json_member *y
        ) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a node's \"aspect\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_NODE_ASPECT_MEMBERS,
              {},
              "a node's aspect"
            );
            const json_member *ratio = find_member(members, "ratio");
            if (ratio == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/ratio", line, "a node's \"aspect\" needs a \"ratio\"");
            } else if (!yyjson_is_str(ratio->value)) {      // a string is a member's name
                const std::optional<f32> value = mReader.read_number(*ratio, pointer + "/ratio");
                if (value && !(*value > 0.0f)) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/ratio",
                      mReader.line_of(ratio->key, line),
                      "a node's aspect ratio is above 0"
                    );
                }
            }
            bool followsWidth = true;
            if (const json_member *follow = find_member(members, "follow")) {
                const std::string followPointer = pointer + "/follow";
                followsWidth = mReader.read_choice(*follow, followPointer, DOCUMENT_ASPECT_FOLLOWS).value_or(0) == 0;
            }
            const json_member *other = followsWidth ? y : x;
            if (other != nullptr && yyjson_obj_get(other->value, "size") != nullptr) {
                warn(
                  "UI_ASPECT_SIZE_IGNORED",
                  pointer,
                  line,
                  std::format("the ratio sets the size on the {} axis, so its own \"size\" is ignored", other->name)
                );
            }
            mForms.refuse(pointer, line, "a node's \"aspect\"");
        }

        // Where a container's child or a popup says it is: something else places it ('reason'), so this is checked and
        // then has no effect.
        void document_reader::read_unused_placement(
          std::span<const json_member> members,
          const std::string &pointer,
          std::string_view reason
        ) {
            const json_member *anchor = find_member(members, "anchor");
            const json_member *position = find_member(members, "position");
            const json_member *insets = find_member(members, "insets");
            if (anchor == nullptr && position != nullptr) {
                (void) mReader.read_number(*position, pointer + "/position");
            }
            if (anchor == nullptr && insets != nullptr) {
                std::array<f32, 2> ends = {};
                (void) read_vector(*insets, pointer + "/insets", "[start, end]", ends);
            }
            const json_member *first = anchor != nullptr ? anchor : position != nullptr ? position : insets;
            if (first != nullptr) {
                warn(
                  "UI_PLACEMENT_UNUSED",
                  std::format("{}/{}", pointer, first->name),
                  mReader.line_of(first->key, 1),
                  std::format("{}, so \"{}\" has no effect here", reason, first->name)
                );
            }
        }

        void document_reader::read_axis(
          const json_member &member,
          const std::string &pointer,
          const container_layout &parent,
          container_axis which,
          bool popup,
          axis_placement &axis
        ) {
            const bool arranged = !popup && arranges_children(parent.kind);
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, std::format("\"{}\" must be a JSON object", member.name));
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_AXIS_MEMBERS,
              {},
              "a layout axis"
            );
            // A container ignores where its children say they are, so a child may leave the anchor out. So may a popup:
            // it stands where its own form says.
            const json_member *anchor = find_member(members, "anchor");
            axis_placement unused = {};
            if (anchor != nullptr) {
                if (!read_anchor(members, *anchor, pointer, line, popup ? unused : axis)) {
                    return;
                }
            } else if (!arranged && !popup) {
                mReader.fail("UI_SCHEMA", pointer + "/anchor", line, "a layout axis needs an \"anchor\"");
                return;
            }
            if (arranged) {
                const std::string_view name = document_container_name(parent.kind);
                const std::string reason = std::format("the {} places its children by \"align\" and \"size\"", name);
                read_unused_placement(members, pointer, reason);
            } else if (popup) {
                read_unused_placement(members, pointer, "a popup stands beside its anchor");
            }
            if (const json_member *align = find_member(members, "align")) {
                const bool along = runs_along_an_axis(parent.kind) && running_axis(parent) == which;
                if (along) {
                    // One after another; a stack's "justify" places all of them together.
                    const bool row = which == container_axis::ROW;
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/align",
                      mReader.line_of(align->key, line),
                      std::format(
                        "a {} lays its children out along {} and aligns them on {}",
                        document_container_name(parent.kind),
                        row ? "x" : "y",
                        row ? "y" : "x"
                      )
                    );
                } else if (!arranged) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/align",
                      mReader.line_of(align->key, line),
                      popup ? "\"align\" is for a child of a container; a popup's own \"align\" is in its \"popup\""
                            : "\"align\" is for a child of a container; an anchored node is placed by its anchor"
                    );
                } else if (const std::optional<u8> choice = mReader.read_choice(
                             *align,
                             pointer + "/align",
                             DOCUMENT_ALIGNMENTS
                           )) {
                    axis.align = static_cast<child_align>(*choice + 1);     // after INHERIT
                }
            }
            if (const json_member *size = find_member(members, "size")) {
                read_size(*size, pointer + "/size", arranged, popup, axis);
            }
        }

        // The anchor and what places the node against it; false when the anchor is no anchor.
        bool document_reader::read_anchor(
          std::span<const json_member> members,
          const json_member &anchor,
          const std::string &pointer,
          u32 line,
          axis_placement &axis
        ) {
            const u32 anchorLine = mReader.line_of(anchor.key, line);
            const auto in_unit = [](yyjson_val *value) {
                return yyjson_is_num(value) && yyjson_get_num(value) >= 0.0 && yyjson_get_num(value) <= 1.0;
            };
            if (yyjson_is_num(anchor.value)) {
                if (!in_unit(anchor.value)) {
                    mReader.fail("UI_LAYOUT_INVALID", pointer + "/anchor", anchorLine, "an anchor is from 0 to 1");
                    return false;
                }
                axis.placement = axis_placement::mode::POINT;
                axis.anchor = static_cast<f32>(yyjson_get_num(anchor.value));
            } else if (yyjson_is_arr(anchor.value) && yyjson_arr_size(anchor.value) == 2) {
                yyjson_val *start = yyjson_arr_get(anchor.value, 0);
                yyjson_val *end = yyjson_arr_get(anchor.value, 1);
                if (!in_unit(start) || !in_unit(end) || !(yyjson_get_num(start) < yyjson_get_num(end))) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/anchor",
                      anchorLine,
                      "a stretch anchor is [start, end] with 0 <= start < end <= 1"
                    );
                    return false;
                }
                axis.placement = axis_placement::mode::STRETCH;
                axis.anchor = static_cast<f32>(yyjson_get_num(start));
                axis.anchorEnd = static_cast<f32>(yyjson_get_num(end));
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/anchor", anchorLine, "an anchor is a number or [start, end]");
                return false;
            }
            const bool point = axis.placement == axis_placement::mode::POINT;
            if (const json_member *position = find_member(members, "position")) {
                if (!point) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/position",
                      mReader.line_of(position->key, line),
                      "a stretch axis is placed by \"insets\", not \"position\""
                    );
                } else if (const std::optional<f32> value = mReader.read_number(*position, pointer + "/position")) {
                    axis.position = *value;
                }
            }
            if (const json_member *insets = find_member(members, "insets")) {
                std::array<f32, 2> ends = {};
                if (point) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/insets",
                      mReader.line_of(insets->key, line),
                      "a point axis is placed by \"position\", not \"insets\""
                    );
                } else if (read_vector(*insets, pointer + "/insets", "[start, end]", ends)) {
                    axis.insetStart = ends[0];
                    axis.insetEnd = ends[1];
                }
            }
            return true;
        }

        void document_reader::read_size(
          const json_member &member,
          const std::string &pointer,
          bool arranged,
          bool popup,
          axis_placement &axis
        ) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, "\"size\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_SIZE_MEMBERS,
              {},
              "a size"
            );
            using size_mode = axis_placement::size_mode;
            if (const json_member *mode = find_member(members, "mode")) {
                const std::string modePointer = pointer + "/mode";
                const u32 modeLine = mReader.line_of(mode->key, line);
                const std::optional<u8> choice = mReader.read_choice(*mode, modePointer, DOCUMENT_SIZE_MODES);
                if (!choice) {
                    return;
                }
                const size_mode wanted = static_cast<size_mode>(*choice);
                if (!arranged && !popup && axis.placement == axis_placement::mode::STRETCH) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      modePointer,
                      modeLine,
                      "a stretch axis takes its size from its parent: only \"min\" and \"max\" apply"
                    );
                    return;
                }
                if (!arranged && wanted == size_mode::FILL) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      modePointer,
                      modeLine,
                      popup ? "FILL shares a container's space; a popup's axis is FIXED or FIT"
                            : "FILL shares a container's space; an anchored axis is FIXED or FIT"
                    );
                    return;
                }
                axis.size = wanted;
            }
            const std::array<std::pair<std::string_view, f32 *>, 4> fields = {{
              {"value", &axis.sizeValue},
              {"min", &axis.sizeMin},
              {"max", &axis.sizeMax},
              {"weight", &axis.weight},
            }};
            for (const auto &[name, target] : fields) {
                read_length(members, name, pointer, *target);
            }
            const auto only_with = [&](std::string_view name, size_mode mode, std::string_view rule) {
                if (axis.size != mode && find_member(members, name) != nullptr) {
                    mReader.fail("UI_LAYOUT_INVALID", std::format("{}/{}", pointer, name), line, std::string(rule));
                }
            };
            only_with("value", size_mode::FIXED, "only a FIXED size has a \"value\"");
            only_with("weight", size_mode::FILL, "only a FILL size has a \"weight\"");
            if (axis.size == size_mode::FIXED && find_member(members, "value") == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/value", line, "a FIXED size needs a \"value\"");
            }
            if (!(axis.weight >= PROGRAM_MIN_WEIGHT && axis.weight <= PROGRAM_MAX_WEIGHT)) {
                mReader.fail(
                  "UI_LAYOUT_INVALID",
                  pointer + "/weight",
                  line,
                  "a \"weight\" is from 0.000001 to 1000000"
                );
            }
            if (axis.sizeMin > axis.sizeMax) {
                mReader.fail("UI_LAYOUT_INVALID", pointer, line, "\"min\" is above \"max\"");
            }
        }

        /*---------------------------------------------------------------------------*/
        // Containers, the render transform and the aspect frame

        void document_reader::read_container(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          program_node &node
        ) {
            container_layout &container = node.container;
            const bool alongAxis = container.kind == container_kind::STACK ||
              container.kind == container_kind::SCROLL_VIEW || container.kind == container_kind::SPLIT;
            if (const json_member *axis = find_member(members, "axis")) {
                container.axis = static_cast<container_axis>(
                  mReader.read_choice(*axis, pointer + "/axis", DOCUMENT_CONTAINER_AXES).value_or(0)
                );
            } else if (alongAxis) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/axis",
                  line,
                  std::format("a {} needs an \"axis\": ROW or COLUMN", document_container_name(container.kind))
                );
            }
            if (const json_member *align = find_member(members, "alignItems")) {
                const std::string alignPointer = pointer + "/alignItems";
                const u8 choice = mReader.read_choice(*align, alignPointer, DOCUMENT_ALIGNMENTS).value_or(0);
                container.alignItems = static_cast<child_align>(choice + 1);    // after INHERIT
            }
            if (const json_member *justify = find_member(members, "justify")) {
                container.justify = static_cast<container_justify>(
                  mReader.read_choice(*justify, pointer + "/justify", DOCUMENT_JUSTIFICATIONS).value_or(0)
                );
            }
            read_length(members, "gap", pointer, container.gap);
            read_length(members, "spacing", pointer, container.gap);
            read_length(members, "minFirst", pointer, container.minFirst);
            read_length(members, "minSecond", pointer, container.minSecond);
            read_length(members, "divider", pointer, container.divider);
            if (const json_member *ratio = find_member(members, "ratio")) {
                read_unit(*ratio, pointer + "/ratio", container.ratio);
            }
            if (container.kind == container_kind::GRID) {
                read_grid(members, pointer, line, container);
            }
        }

        void document_reader::read_grid(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          container_layout &grid
        ) {
            const json_member *columns = find_member(members, "columns");
            const json_member *cellSize = find_member(members, "cellSize");
            if (columns != nullptr && yyjson_is_obj(columns->value)) {
                columns = nullptr;      // a column set for the rows inside (11.9), which the stored forms read
            }
            if ((columns == nullptr) == (cellSize == nullptr)) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + (columns == nullptr ? "/columns" : "/cellSize"),
                  line,
                  "a grid has either \"columns\", their number, or \"cellSize\", [width, height]"
                );
                return;
            }
            if (columns != nullptr) {
                grid.columns = read_capacity(*columns, pointer + "/columns", PROGRAM_MAX_GRID_COLUMNS).value_or(1);
                return;
            }
            std::array<f32, 2> cell = {};
            if (!read_vector(*cellSize, pointer + "/cellSize", "[width, height]", cell)) {
                return;
            }
            if (!(cell[0] > 0.0f) || !(cell[1] > 0.0f)) {
                mReader.fail(
                  "UI_LAYOUT_INVALID",
                  pointer + "/cellSize",
                  mReader.line_of(cellSize->key, line),
                  "a cell's width and height are above 0"
                );
                return;
            }
            grid.cellSize = cell;
        }

        void document_reader::read_unit(const json_member &member, const std::string &pointer, f32 &out) {
            const std::optional<f32> value = mReader.read_number(member, pointer);
            if (value && (*value < 0.0f || *value > 1.0f)) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  mReader.line_of(member.key, 1),
                  std::format("\"{}\" is from 0 to 1", member.name)
                );
            } else if (value) {
                out = *value;
            }
        }

        void document_reader::read_transform(
          const json_member &member,
          const std::string &pointer,
          render_transform &transform
        ) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, "\"renderTransform\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_TRANSFORM_MEMBERS,
              {},
              "a render transform"
            );
            const std::array<std::pair<std::string_view, std::array<f32, 2> *>, 3> pairs = {{
              {"translate", &transform.translate},
              {"scale", &transform.scale},
              {"skew", &transform.skew},
            }};
            for (const auto &[name, target] : pairs) {
                const json_member *part = find_member(members, name);
                std::array<f32, 2> read = {};
                if (part != nullptr && read_vector(*part, std::format("{}/{}", pointer, name), "[x, y]", read)) {
                    *target = read;
                }
            }
            const auto steep = [](f32 degrees) { return std::fabs(degrees) > PROGRAM_MAX_SKEW; };
            if (std::any_of(transform.skew.begin(), transform.skew.end(), steep)) {
                mReader.fail(
                  "UI_SKEW_RANGE",
                  pointer + "/skew",
                  mReader.line_of(find_member(members, "skew")->key, line),
                  std::format("a skew is from -{0} to {0} degrees", PROGRAM_MAX_SKEW)
                );
            }
            if (const json_member *rotate = find_member(members, "rotate")) {
                transform.rotate = mReader.read_number(*rotate, pointer + "/rotate").value_or(0.0f);
            }
        }

        void document_reader::read_slice(
          const json_member &member,
          const std::string &pointer,
          std::array<u16, 4> &out
        ) {
            bool valid = yyjson_is_arr(member.value) && yyjson_arr_size(member.value) == out.size();
            for (usize side = 0; side < out.size() && valid; ++side) {
                yyjson_val *item = yyjson_arr_get(member.value, side);
                valid = yyjson_is_uint(item) && yyjson_get_uint(item) <= std::numeric_limits<u16>::max();
                out[side] = valid ? static_cast<u16>(yyjson_get_uint(item)) : u16{0};
            }
            if (!valid) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  mReader.line_of(member.key, 1),
                  std::format(
                    "\"slice\" must be [left, top, right, bottom] in whole image pixels, 0 to {}",
                    std::numeric_limits<u16>::max()
                  )
                );
            }
        }

        void document_reader::warn(std::string_view code, std::string pointer, u32 line, std::string message) {
            mOut.warnings.push_back(ui_diagnostic{
              .code = std::string(code),
              .file = {},
              .pointer = std::move(pointer),
              .line = line,
              .message = std::move(message),
            });
        }

        /*---------------------------------------------------------------------------*/
        // Routes

        void document_reader::read_routes(const json_member &member) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_arr(member.value)) {
                mReader.fail("UI_SCHEMA", "/routes", line, "\"routes\" must be an array");
                return;
            }
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string pointer = std::format("/routes/{}", index++);
                if (!yyjson_is_obj(item)) {
                    mReader.fail("UI_SCHEMA", pointer, line, "a route must be a JSON object");
                    continue;
                }
                const std::vector<json_member> members = mReader.members(
                  item,
                  pointer,
                  DOCUMENT_ROUTE_MEMBERS,
                  DOCUMENT_ROUTE_LATER,
                  "a route"
                );
                const u32 routeLine = members.empty() ? line : mReader.line_of(members.front().key, line);
                program_route route = {};
                bool valid = true;

                // A route runs on a node's event, or on an input action.
                const json_member *node = find_member(members, "node");
                const json_member *input = find_member(members, "action");
                if (input != nullptr) {
                    if (node != nullptr || find_member(members, "on") != nullptr) {
                        mReader.fail(
                          "UI_SCHEMA",
                          pointer + "/action",
                          mReader.line_of(input->key, routeLine),
                          "a route has a \"node\" and its event, or an \"action\", not both"
                        );
                    } else if (mForms.read_action_name(*input, pointer + "/action")) {
                        if (document_string(input->value) == "MENU" && find_member(members, "focused") == nullptr &&
                            find_member(members, "prompt") == nullptr) {
                            if (read_actions(members, pointer, routeLine, route)) {
                                mOut.program.routes.push_back(std::move(route));
                            }
                            continue;
                        }
                        const u32 inputLine = mReader.line_of(input->key, routeLine);
                        mForms.refuse(pointer + "/action", inputLine, "a route on an input action");
                    }
                    mForms.read_trigger(members, pointer);
                    (void) read_actions(members, pointer, routeLine, route);
                    continue;
                }
                for (const std::string_view name : {std::string_view("prompt"), std::string_view("focused")}) {
                    if (const json_member *stray = find_member(members, name)) {
                        mReader.fail(
                          "UI_SCHEMA",
                          std::format("{}/{}", pointer, name),
                          mReader.line_of(stray->key, routeLine),
                          std::format("\"{}\" goes with a route on an \"action\"", name)
                        );
                    }
                }
                if (node == nullptr) {
                    mReader.fail("UI_SCHEMA", pointer + "/node", routeLine, "a route needs a \"node\"");
                    continue;
                }
                const u32 nodeLine = mReader.line_of(node->key, routeLine);
                const std::optional<u32> nodeId = mReader.read_id_value(node->value);
                const std::optional<u16> nodeIndex = nodeId ? mOut.find_node(*nodeId) : std::nullopt;
                if (!nodeId && !yyjson_is_uint(node->value)) {
                    mReader.fail("UI_SCHEMA", pointer + "/node", nodeLine, "\"node\" must be a node id");
                    valid = false;
                } else if (!nodeIndex) {
                    mReader.fail(
                      "UI_UNKNOWN_NODE",
                      pointer + "/node",
                      nodeLine,
                      "\"node\" names no node of the document"
                    );
                    valid = false;
                } else {
                    route.node = *nodeIndex;
                }

                const json_member *on = find_member(members, "on");
                if (on == nullptr) {
                    mReader.fail("UI_SCHEMA", pointer + "/on", routeLine, "a route needs \"on\"");
                    valid = false;
                } else if (const std::optional<std::string_view> text = mReader.read_string(*on, pointer + "/on")) {
                    const u32 onLine = mReader.line_of(on->key, routeLine);
                    const bool slider = nodeIndex && mOut.program.nodes[*nodeIndex].slider.has_value();
                    if (slider && (*text == "user_value_edited" || *text == "value_changed")) {
                        route.trigger = *text == "value_changed" ? route_trigger::CHANGE : route_trigger::EDIT;
                    } else if (*text != "clicked") {
                        if (!nodeIndex || !mForms.read_event(*text, *nodeIndex, pointer + "/on", onLine)) {
                            mReader.fail(
                              "UI_NOT_YET_SUPPORTED",
                              pointer + "/on",
                              onLine,
                              std::format("the event '{}' is not supported in this version of the engine", *text)
                            );
                        }
                        valid = false;
                    } else if (slider || (nodeIndex && mOut.program.nodes[*nodeIndex].type != node_type::BUTTON)) {
                        const std::string_view message = "only a button raises \"clicked\"";
                        mReader.fail("UI_ROUTE_INVALID", pointer + "/node", nodeLine, std::string(message));
                        valid = false;
                    }
                } else {
                    valid = false;
                }

                if (read_actions(members, pointer, routeLine, route) && valid) {
                    mOut.program.routes.push_back(std::move(route));
                }
            }
        }

        bool document_reader::read_actions(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          program_route &route
        ) {
            bool valid = true;
            const json_member *actions = find_member(members, "do");
            if (actions == nullptr || !yyjson_is_arr(actions->value)) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/do",
                  actions != nullptr ? mReader.line_of(actions->key, line) : line,
                  "a route needs \"do\", an array of actions"
                );
                return false;
            }
            const u32 actionsLine = mReader.line_of(actions->key, line);
            usize actionIndex = 0;
            yyjson_arr_iter actionIterator = yyjson_arr_iter_with(actions->value);
            yyjson_val *action = nullptr;
            while ((action = yyjson_arr_iter_next(&actionIterator)) != nullptr) {
                const std::string actionPointer = std::format("{}/do/{}", pointer, actionIndex++);
                yyjson_val *op = yyjson_is_obj(action) ? yyjson_obj_get(action, "do") : nullptr;
                if (op == nullptr || !yyjson_is_str(op)) {
                    mReader.fail("UI_SCHEMA", actionPointer, actionsLine, "an action is an object with \"do\"");
                    valid = false;
                    continue;
                }
                const std::string_view opName = document_string(op);
                const u32 opLine = mReader.line_of(op, actionsLine);
                if (opName != "emit") {
                    if (!mForms.read_action(opName, action, actionPointer, opLine, route)) {
                        mForms.report_unread_action(opName, actionPointer, opLine);
                        valid = false;
                    }
                    continue;
                }
                const std::vector<json_member> actionMembers = mReader.members(
                  action,
                  actionPointer,
                  DOCUMENT_EMIT_MEMBERS,
                  DOCUMENT_EMIT_LATER,
                  "an emit action"
                );
                const json_member *event = find_member(actionMembers, "event");
                if (event == nullptr) {
                    mReader.fail("UI_SCHEMA", actionPointer + "/event", opLine, "\"emit\" needs an \"event\"");
                    valid = false;
                    continue;
                }
                const std::optional<std::string_view> eventName =
                  mReader.read_string(*event, actionPointer + "/event");
                if (!eventName) {
                    valid = false;
                    continue;
                }
                const program_contract &contract = mOut.program.contract;
                const u16 eventIndex = mOut.find_member(*eventName);
                if (eventIndex == PROGRAM_NONE && mForms.is_event(*eventName)) {
                    const u32 eventLine = mReader.line_of(event->key, opLine);
                    mForms.refuse(actionPointer + "/event", eventLine, "an event below EXPOSED");
                    valid = false;
                    continue;
                }
                if (eventIndex == PROGRAM_NONE || eventIndex < contract.properties.size()) {
                    mReader.fail(
                      "UI_UNKNOWN_EVENT",
                      actionPointer + "/event",
                      mReader.line_of(event->key, opLine),
                      std::format("'{}' is not an event of the contract", *eventName)
                    );
                    valid = false;
                    continue;
                }
                route.actions.push_back(program_action{.operation = program_action::op::EMIT, .event = eventIndex});
            }
            return valid;
        }
    }

    /*---------------------------------------------------------------------------*/
    // Reading and resolving a document

    bool check_header(json_reader &reader, std::span<const json_member> members) {
        const json_member *format = find_member(members, "format");
        const bool formatValid =
          format != nullptr && yyjson_is_str(format->value) && document_string(format->value) == DOCUMENT_FORMAT;
        if (!formatValid) {
            reader.fail(
              "UI_SCHEMA",
              "/format",
              format != nullptr ? reader.line_of(format->key, 1) : 1,
              std::format("a UI document's \"format\" must be \"{}\"", DOCUMENT_FORMAT)
            );
            return false;
        }
        const json_member *version = find_member(members, "version");
        if (version == nullptr || !yyjson_is_uint(version->value) || yyjson_get_uint(version->value) == 0) {
            reader.fail(
              "UI_SCHEMA",
              "/version",
              version != nullptr ? reader.line_of(version->key, 1) : 1,
              "a UI document needs a \"version\", a whole number from 1"
            );
            return false;
        }
        if (yyjson_get_uint(version->value) != DOCUMENT_VERSION) {
            reader.fail(
              "UI_UNSUPPORTED_VERSION",
              "/version",
              reader.line_of(version->key, 1),
              std::format(
                "version {} is newer than this engine reads ({})",
                yyjson_get_uint(version->value),
                DOCUMENT_VERSION
              )
            );
            return false;
        }
        return true;
    }

    std::optional<program_kind> find_kind(std::string_view name) noexcept {
        for (u8 number = 0; number < PROGRAM_KIND_COUNT; ++number) {
            const program_kind kind = static_cast<program_kind>(number);
            if (program_kind_name(kind) == name) {
                return kind;
            }
        }
        return std::nullopt;
    }

    std::optional<u16> parsed_document::find_node(u32 id) const {
        const auto found = nodeIndices.find(id);
        return found != nodeIndices.end() ? std::optional(found->second) : std::nullopt;
    }

    u16 parsed_document::find_member(std::string_view name) const {
        const auto found = memberIndices.find(std::string(name));
        return found != memberIndices.end() ? found->second : PROGRAM_NONE;
    }

    void parsed_document::index_members() {
        memberIndices.clear();
        usize index = 0;
        const auto note = [this, &index](const std::string &name) {
            if (index < PROGRAM_NONE) {
                memberIndices.try_emplace(name, static_cast<u16>(index));
            }
            ++index;
        };
        for (const program_property &property : program.contract.properties) {
            note(property.name);
        }
        index = program.contract.first_event();
        for (const program_event &event : program.contract.events) {
            note(event.name);
        }
    }

    std::optional<member_facts> parsed_document::find_property(std::string_view name) const {
        const std::vector<program_property> &properties = program.contract.properties;
        if (const u16 index = find_member(name); index < properties.size()) {
            const program_property &property = properties[index];
            return member_facts{
              .kind = property.kind,
              .assetType = property.assetType,
              .record = property.kind == program_kind::LIST ? property.type : PROGRAM_NONE,
              .property = index,
              .input = property.direction == program_direction::INPUT
            };
        }
        const own_member *own = find_own(name);
        if (own == nullptr || own->sort != member_sort::PROPERTY) {
            return std::nullopt;
        }
        return member_facts{.kind = own->kind, .record = own->record};
    }

    const own_member *parsed_document::find_own(std::string_view name) const {
        const auto found = ownIndices.find(std::string(name));
        return found != ownIndices.end() ? &ownMembers[found->second] : nullptr;
    }

    const own_member *parsed_document::find_own(u32 id) const {
        const auto found = ownIds.find(id);
        return found != ownIds.end() ? &ownMembers[found->second] : nullptr;
    }

    bool deny_access(
      json_reader &reader,
      const own_member *member,
      std::string_view written,
      std::string pointer,
      u32 line
    ) {
        if (member == nullptr || member->access != member_access::PRIVATE) {
            return false;
        }
        const u32 declaring = member->id / DOCUMENT_ID_LIMIT;
        if (reader.level_of(written) == declaring) {
            return false;
        }
        const std::string message =
          std::format("'{}' is PRIVATE to {}, so no other document names it", member->name, reader.file_at(declaring));
        reader.fail("UI_ACCESS_DENIED", std::move(pointer), line, message);
        return true;
    }

    namespace {

        // The bases were read by themselves without a problem, so one told in their files follows from what this
        // document says. Beside a problem of its own it is dropped. Alone it is told at "extends", with the place in
        // the base in its text. A widget that a base's list spawns is the base's to tell all the same.
        void document_take_problems(std::vector<ui_diagnostic> &diagnostics, const std::string &file, u32 line) {
            const auto follows = [&file](const ui_diagnostic &diagnostic) {
                return diagnostic.file != file && diagnostic.code != "UI_SPAWN_CYCLE";
            };
            if (!std::all_of(diagnostics.begin(), diagnostics.end(), follows)) {
                std::erase_if(diagnostics, follows);
                return;
            }
            for (ui_diagnostic &diagnostic : diagnostics) {
                diagnostic.message = std::format(
                  "with what this document changes, {}:{} is wrong at '{}': {}",
                  diagnostic.file,
                  diagnostic.line,
                  diagnostic.pointer,
                  diagnostic.message
                );
                diagnostic.file = file;
                diagnostic.pointer = "/extends";
                diagnostic.line = line;
            }
        }
    }

    core::result<parsed_document> parse_document(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics,
      const document_source &bases
    ) {
        diagnostics.clear();
        json_reader reader(text, file, diagnostics);
        parsed_document document = {};
        std::vector<ui_diagnostic> inherited = {};      // the warnings of putting a chain together
        const u32 extendsLine = reader.line_of(yyjson_obj_get(reader.root(), "extends"), 1);
        if (yyjson_obj_get(reader.root(), "extends") != nullptr) {
            std::optional<std::vector<program_ancestor>> chain = flatten_chain(reader, file, bases, inherited);
            if (!chain) {
                reader.settle(diagnostics, false);
                return document_error(diagnostics);
            }
            document.program.ancestors = std::move(*chain);
        }
        if (yyjson_val *root = reader.root(); root != nullptr) {
            document_reader(reader, document).read(root);
        }
        reader.settle(diagnostics, true);
        if (!diagnostics.empty()) {
            if (!document.program.ancestors.empty()) {
                document_take_problems(diagnostics, std::string(file), extendsLine);
            }
            return document_error(diagnostics);
        }
        reader.settle(document.later, true);
        reader.settle(document.warnings, true);
        reader.settle(inherited, false);
        document.warnings.insert(document.warnings.end(), inherited.begin(), inherited.end());
        for (asset_site &site : document.assets) {
            std::vector<ui_diagnostic> placed = {ui_diagnostic{.pointer = site.pointer, .line = site.line}};
            reader.settle(placed, true);
            site.pointer = std::move(placed[0].pointer);
            site.line = placed[0].line;
            site.file = std::move(placed[0].file);
        }
        return document;
    }

    core::result<ui_program> resolve_document(
      parsed_document document,
      const asset_resolver &resolver,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    ) {
        diagnostics.clear();
        std::unordered_map<std::string, core::uuid> resolved = {};
        for (const asset_site &site : document.assets) {
            if (resolved.contains(site.path)) {
                continue;
            }
            const std::optional<core::uuid> id = resolver ? resolver(site.path) : std::nullopt;
            if (!id || id->is_null()) {
                diagnostics.push_back(ui_diagnostic{
                  .code = "UI_ASSET_NOT_FOUND",
                  .file = site.file.empty() ? std::string(file) : site.file,
                  .pointer = site.pointer,
                  .line = site.line,
                  .message = std::format("no asset has the path '{}'", site.path),
                });
                continue;
            }
            resolved.emplace(site.path, *id);
        }
        if (!diagnostics.empty()) {
            return document_error(diagnostics);
        }

        ui_program &program = document.program;
        // A RECORD's and a LIST's assets are in their items, which the reader nests four deep at most.
        const auto resolve = [&resolved, &program](const auto &self, program_value &value) -> void {
            for (program_value &item : value.items) {
                self(self, item);
            }
            if (value.kind != program_kind::ASSET || value.text.empty()) {
                return;
            }
            if (const auto found = resolved.find(value.text); found != resolved.end()) {
                value.asset = found->second;
                program.dependencies.push_back(found->second);
            }
        };
        for (program_record &record : program.contract.records) {
            for (program_field &field : record.fields) {
                resolve(resolve, field.defaultValue);
            }
        }
        for (program_property &property : program.contract.properties) {
            resolve(resolve, property.defaultValue);
        }
        for (program_node &node : program.nodes) {
            resolve(resolve, node.image);
            resolve(resolve, node.font);
        }
        for (program_binding &binding : program.bindings) {
            for (program_converter &converter : binding.converters) {
                resolve(resolve, converter.whenTrue);
                resolve(resolve, converter.whenFalse);
                for (program_value &value : converter.cases) {
                    resolve(resolve, value);
                }
            }
        }
        for (program_text_node &textNode : program.textNodes) {
            if (const std::optional<u16> node = document.find_node(textNode.nodeId)) {
                textNode.family = program.nodes[*node].font.asset;
            }
        }
        std::sort(program.dependencies.begin(), program.dependencies.end());
        program.dependencies.erase(
          std::unique(program.dependencies.begin(), program.dependencies.end()),
          program.dependencies.end()
        );
        return std::move(document.program);
    }
}
