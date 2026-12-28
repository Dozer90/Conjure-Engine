#include "ui_assets.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/contract.h"
#include "conjure/ui/value_data.h"

#include "model/document.h"
#include "model/program.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/core/error.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace conjure::ui {

    // The model's vocabulary mirrors the public one value for value (model/program.h), so conversion is a cast.
    static_assert(static_cast<u8>(detail::program_kind::BOOL) == static_cast<u8>(value_kind::BOOL));
    static_assert(static_cast<u8>(detail::program_kind::INT) == static_cast<u8>(value_kind::INT));
    static_assert(static_cast<u8>(detail::program_kind::FLOAT) == static_cast<u8>(value_kind::FLOAT));
    static_assert(static_cast<u8>(detail::program_kind::ENUM) == static_cast<u8>(value_kind::ENUM));
    static_assert(static_cast<u8>(detail::program_kind::COLOUR) == static_cast<u8>(value_kind::COLOUR));
    static_assert(static_cast<u8>(detail::program_kind::STRING) == static_cast<u8>(value_kind::STRING));
    static_assert(static_cast<u8>(detail::program_kind::LOCALISED_TEXT) == static_cast<u8>(value_kind::LOCALISED_TEXT));
    static_assert(static_cast<u8>(detail::program_kind::ASSET) == static_cast<u8>(value_kind::ASSET));
    static_assert(static_cast<u8>(detail::program_kind::ID) == static_cast<u8>(value_kind::ID));
    static_assert(static_cast<u8>(detail::program_kind::DATETIME) == static_cast<u8>(value_kind::DATETIME));
    static_assert(static_cast<u8>(detail::program_kind::ANCHOR) == static_cast<u8>(value_kind::ANCHOR));
    static_assert(static_cast<u8>(detail::program_kind::RECORD) == static_cast<u8>(value_kind::RECORD));
    static_assert(static_cast<u8>(detail::program_kind::LIST) == static_cast<u8>(value_kind::LIST));
    static_assert(static_cast<u8>(detail::program_kind::DURATION) == static_cast<u8>(value_kind::DURATION));
    static_assert(static_cast<u8>(detail::program_direction::SHARED) == static_cast<u8>(member_direction::SHARED));
    static_assert(static_cast<u8>(detail::program_direction::INPUT) == static_cast<u8>(member_direction::INPUT));
    static_assert(static_cast<u8>(detail::program_direction::OUTPUT) == static_cast<u8>(member_direction::OUTPUT));
    static_assert(static_cast<u8>(detail::program_family_source::NONE) == static_cast<u8>(text_family_source::NONE));
    static_assert(
      static_cast<u8>(detail::program_family_source::LITERAL) == static_cast<u8>(text_family_source::LITERAL)
    );
    static_assert(static_cast<u8>(detail::program_family_source::BOUND) == static_cast<u8>(text_family_source::BOUND));
    static_assert(detail::PROGRAM_NONE == NO_MEMBER && detail::PROGRAM_NONE == NO_NODE);
    static_assert(detail::PROGRAM_STRING_CAPACITY == DEFAULT_STRING_CAPACITY);
    static_assert(detail::PROGRAM_STRING_MAX_BYTES == MAX_STRING_BYTES);
    static_assert(detail::PROGRAM_LIST_MAX_ROWS == MAX_LIST_ROWS);
    static_assert(detail::DOCUMENT_VERSION == UI_DOCUMENT_VERSION && detail::DOCUMENT_FORMAT == UI_DOCUMENT_FORMAT);

    namespace {

        [[nodiscard]] contract ui_document_contract_of(const detail::ui_program &program) {
            const detail::program_contract &source = program.contract;
            contract out = {};
            out.ancestors.reserve(program.ancestors.size());
            for (const detail::program_ancestor &ancestor : program.ancestors) {
                out.ancestors.push_back(contract_ancestor{
                  .hash = ancestor.hash,
                  .properties = ancestor.properties,
                  .elementMembers = ancestor.elementMembers,
                  .events = ancestor.events,
                });
            }
            out.name = source.name;
            out.hash = source.hash;
            out.properties.reserve(source.properties.size());
            for (const detail::program_property &property : source.properties) {
                out.properties.push_back(contract_property{
                  .id = property.id,
                  .name = property.name,
                  .kind = static_cast<value_kind>(property.kind),
                  .direction = static_cast<member_direction>(property.direction),
                  .index = static_cast<member_index>(out.properties.size()),
                  .maxBytes = property.maxBytes,
                });
            }
            out.events.reserve(source.events.size());
            for (const detail::program_event &event : source.events) {
                out.events.push_back(contract_event{
                  .id = event.id,
                  .name = event.name,
                  .index = static_cast<member_index>(source.first_event() + out.events.size()),
                });
            }
            out.elements.reserve(source.elements.size());
            for (const detail::program_element &element : source.elements) {
                out.elements.push_back(contract_element{.id = element.id, .name = element.name});
            }
            return out;
        }

        void ui_document_encode(std::string &out, const detail::program_value &value);

        // A STRING views the program's bytes; a LOCALISED_TEXT, a RECORD and a LIST view what 'encoded' gets.
        [[nodiscard]] value_view ui_document_view_of(const detail::program_value &value, std::string &encoded) {
            switch (value.kind) {
                case detail::program_kind::BOOL:
                    return value_view::of_bool(value.integer != 0);
                case detail::program_kind::INT:
                    return value_view::of_int(value.integer);
                case detail::program_kind::FLOAT:
                    return value_view::of_float(value.numbers[0]);
                case detail::program_kind::COLOUR:
                    return value_view::of_colour(
                      math::vec4(value.numbers[0], value.numbers[1], value.numbers[2], value.numbers[3])
                    );
                case detail::program_kind::STRING:
                    return value_view::of_string(value.text);
                case detail::program_kind::ASSET:
                    return value_view::of_asset(value.asset);
                case detail::program_kind::ENUM:
                    return value_view::of_enum(static_cast<u32>(value.integer));
                case detail::program_kind::ID:
                    return value_view::of_id(value.wide);
                case detail::program_kind::DATETIME:
                    return value_view::of_datetime(detail::program_milliseconds(value));
                case detail::program_kind::DURATION:
                    return value_view::of_duration(detail::program_milliseconds(value));
                case detail::program_kind::ANCHOR:
                    return value_view::of_anchor({});
                case detail::program_kind::LOCALISED_TEXT:
                case detail::program_kind::RECORD:
                case detail::program_kind::LIST:
                    ui_document_encode(encoded, value);
                    return value_view::of_bytes(static_cast<value_kind>(value.kind), encoded);
            }
            return {};
        }

        // The bytes of a LOCALISED_TEXT, a RECORD or a LIST (value_data.h) into 'out', which is empty.
        void ui_document_encode(std::string &out, const detail::program_value &value) {
            if (value.kind == detail::program_kind::LIST) {
                list_writer rows = {};
                for (const detail::program_value &item : value.items) {
                    std::string row = {};
                    ui_document_encode(row, item);
                    rows.add_row(row);
                }
                out = rows.finish().bytes();
                return;
            }
            const bool text = value.kind == detail::program_kind::LOCALISED_TEXT;
            if (text) {
                append_field(out, value_view::of_string(value.text));
            }
            for (usize index = 0; index < value.items.size(); ++index) {
                if (text) {
                    append_field(out, value_view::of_string(value.names[index]));
                }
                std::string nested = {};
                append_field(out, ui_document_view_of(value.items[index], nested));
            }
        }

        // The types of the contract's records, which the store holds their values to.
        [[nodiscard]] std::vector<std::shared_ptr<const record_type>> ui_document_records_of(
          const detail::program_contract &source
        ) {
            std::vector<std::shared_ptr<const record_type>> out = {};
            out.reserve(source.records.size());
            for (const detail::program_record &record : source.records) {
                record_type type = {};
                type.fields.reserve(record.fields.size());
                for (const detail::program_field &field : record.fields) {
                    const bool named = field.kind == detail::program_kind::ENUM;
                    type.fields.push_back(field_type{
                      .kind = static_cast<value_kind>(field.kind),
                      .enumValues = named ? static_cast<u32>(source.enums[field.type].values.size()) : 0u,
                    });
                }
                out.push_back(std::make_shared<const record_type>(std::move(type)));
            }
            return out;
        }

        // What a LIST reserves for its rows, taking each text in them for a short one: longer ones grow the buffer.
        [[nodiscard]] u32 ui_document_list_capacity(const record_type &row, u32 rows) noexcept {
            constexpr usize shortText = 32;
            usize bytes = sizeof(u32);      // where the row ends
            for (const field_type &field : row.fields) {
                bytes += 1 + (views_bytes(field.kind) ? sizeof(u32) + shortText : inline_size(field.kind));
            }
            return static_cast<u32>(std::min<usize>(sizeof(u32) + bytes * rows, MAX_ENCODED_BYTES));
        }

        // What an exposed element's listed member holds before anyone writes it: its node's value.
        [[nodiscard]] value_view ui_document_member_of(
          const detail::program_node &node,
          detail::element_member member
        ) noexcept {
            switch (member) {
                case detail::element_member::VISIBLE:
                    return value_view::of_bool(node.visible);
                case detail::element_member::ENABLED:
                    return value_view::of_bool(node.enabled);
                case detail::element_member::LABEL_TEXT:
                    return value_view::of_string(node.text);
                case detail::element_member::COLOUR:
                    return value_view::of_colour(
                      math::vec4(node.colour[0], node.colour[1], node.colour[2], node.colour[3])
                    );
                case detail::element_member::IMAGE:
                    return value_view::of_asset(node.image.asset);
                case detail::element_member::VALUE:
                    break;      // no node of this version has one
            }
            return {};
        }

        [[nodiscard]] std::vector<text_node> ui_document_text_nodes_of(const detail::ui_program &program) {
            std::vector<text_node> out = {};
            out.reserve(program.textNodes.size());
            for (const detail::program_text_node &node : program.textNodes) {
                const auto same = [&node](const detail::program_node &candidate) {
                    return candidate.id == node.nodeId;
                };
                const auto named = std::find_if(program.nodes.begin(), program.nodes.end(), same);
                const usize level = node.nodeId / detail::DOCUMENT_ID_LIMIT;
                out.push_back(text_node{
                  .nodeId = node.nodeId % detail::DOCUMENT_ID_LIMIT,
                  .levelsUp = static_cast<u32>(program.ancestors.size() - std::min(level, program.ancestors.size())),
                  .name = named != program.nodes.end() ? named->name : std::string(),
                  .source = static_cast<text_family_source>(node.source),
                  .family = node.family,
                });
            }
            return out;
        }
    }

    const contract_property *contract::find_property(std::string_view memberName) const noexcept {
        for (const contract_property &property : properties) {
            if (property.name == memberName) {
                return &property;
            }
        }
        return nullptr;
    }

    member_index contract::own_index(u64 contractHash, member_index member) const noexcept {
        if (contractHash == hash) {
            return member;
        }
        for (const contract_ancestor &ancestor : ancestors) {
            if (ancestor.hash != contractHash) {
                continue;
            }
            // An ancestor's members of a sort stand before the ones added below it.
            const usize firstEvent = events.empty() ? 0 : events.front().index;
            const usize place = member;
            if (place < ancestor.properties) {
                return member;
            }
            const usize elementMember = place - ancestor.properties;
            if (elementMember < ancestor.elementMembers) {
                return static_cast<member_index>(properties.size() + elementMember);
            }
            const usize event = elementMember - ancestor.elementMembers;
            return event < ancestor.events ? static_cast<member_index>(firstEvent + event) : NO_MEMBER;
        }
        return NO_MEMBER;
    }

    const contract_event *contract::find_event(std::string_view memberName) const noexcept {
        for (const contract_event &event : events) {
            if (event.name == memberName) {
                return &event;
            }
        }
        return nullptr;
    }

    ui_document::ui_document() = default;
    ui_document::~ui_document() = default;
    ui_document::ui_document(const ui_document &other) = default;
    ui_document &ui_document::operator=(const ui_document &other) = default;
    ui_document::ui_document(ui_document &&other) noexcept = default;
    ui_document &ui_document::operator=(ui_document &&other) noexcept = default;

    core::result<ui_document> ui_document::from_payload(assets::asset_id id, std::span<const std::byte> payload) {
        core::result<detail::ui_program> decoded = detail::decode_program(payload);
        if (!decoded.has_value()) {
            return std::move(decoded).get_error();
        }
        auto program = std::make_shared<const detail::ui_program>(std::move(decoded).value());
        const detail::program_contract &source = program->contract;

        ui_document document = {};
        document.mId = id;
        document.mContract = ui_document_contract_of(*program);
        document.mMembers.reserve(source.first_event());
        const std::vector<std::shared_ptr<const record_type>> records = ui_document_records_of(source);
        // A place for each property's bytes at once, so that no default moves while the later ones are written.
        const auto defaults = std::make_shared<std::vector<std::string>>(source.properties.size());
        for (usize index = 0; index < source.properties.size(); ++index) {
            const detail::program_property &property = source.properties[index];
            member_layout layout = {};
            layout.defaultValue = ui_document_view_of(property.defaultValue, (*defaults)[index]);
            layout.direction = static_cast<member_direction>(property.direction);
            if (layout.defaultValue.bytes().size() > MAX_ENCODED_BYTES) {
                return core::make_error(
                  ui_error::DOCUMENT_INVALID,
                  "the default of '{}' takes more than {} bytes",
                  property.name,
                  MAX_ENCODED_BYTES
                );
            }
            if (property.kind == detail::program_kind::STRING) {
                layout.capacity = property.maxBytes;
            } else if (property.kind == detail::program_kind::ENUM) {
                layout.enumValues = static_cast<u32>(source.enums[property.type].values.size());
            } else if (property.kind == detail::program_kind::RECORD || property.kind == detail::program_kind::LIST) {
                layout.record = records[property.type];
                layout.capacity = ui_document_list_capacity(*layout.record, std::max(property.maxRows, 1u));
            }
            document.mMembers.push_back(std::move(layout));
        }
        for (const detail::program_element &element : source.elements) {
            for (const detail::element_member member : element.members) {
                member_layout layout = {};
                layout.defaultValue = ui_document_member_of(program->nodes[element.node], member);
                document.mMembers.push_back(std::move(layout));
            }
        }
        document.mDefaults = defaults;
        document.mTextNodes = ui_document_text_nodes_of(*program);
        document.mProgram = std::move(program);
        return document;
    }

    core::result<std::vector<std::string>> document_asset_pointers(
      std::string_view text,
      std::string_view file,
      const ui_source_reader &bases,
      const std::function<void(std::string_view, std::string_view)> &inherited,
      const std::function<void(std::string_view)> &required
    ) {
        std::vector<ui_diagnostic> diagnostics = {};
        CONJURE_TRY_ASSIGN(const auto parsed, detail::parse_document(text, file, diagnostics, bases));
        std::vector<std::string> pointers = {};
        if (!parsed.program.ancestors.empty()) {
            pointers.emplace_back("/extends");
        }
        for (const auto &site : parsed.assets) {
            if (site.file.empty() || site.file == file) {
                pointers.push_back(site.pointer);
                if (site.required && required) {
                    required(site.pointer);
                }
            } else if (inherited) {
                inherited(site.path, site.file);
            }
        }
        return pointers;
    }

    core::result<contract> parse_ui_contract(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics,
      const assets::asset_path_resolver &resolver,
      const ui_source_reader &bases
    ) {
        core::result<detail::parsed_document> parsed = detail::parse_document(text, file, diagnostics, bases);
        if (!parsed.has_value()) {
            return std::move(parsed).get_error();
        }
        static_assert(detail::DOCUMENT_EXTENSION == UI_DOCUMENT_EXTENSION);
        CONJURE_TRY(detail::check_supported(parsed.value(), file, diagnostics));
        if (resolver) {
            CONJURE_TRY_ASSIGN(
              const detail::ui_program program,
              detail::resolve_document(std::move(parsed).value(), resolver, file, diagnostics)
            );
            return ui_document_contract_of(program);
        }
        return ui_document_contract_of(parsed.value().program);
    }

    core::result<std::vector<text_node>> read_text_nodes(std::span<const std::byte> payload) {
        core::result<detail::ui_program> decoded = detail::decode_program(payload);
        if (!decoded.has_value()) {
            return std::move(decoded).get_error();
        }
        return ui_document_text_nodes_of(decoded.value());
    }
}

namespace conjure::ui::detail {

    core::result<void> check_supported(
      const parsed_document &document,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    ) {
        for (const ui_diagnostic &form : document.later) {
            diagnostics.push_back(form);
            if (form.file.empty()) {
                diagnostics.back().file = std::string(file);
            }
        }
        if (!diagnostics.empty()) {
            return document_error(diagnostics);
        }
        return core::status::success();
    }
}
