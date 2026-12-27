#include "conjure/ui/ui_document.h"
#include "conjure/ui/contract.h"

#include "model/document.h"
#include "model/program.h"

#include "conjure/assets/asset_importer.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace conjure::ui {

    // The model's vocabulary mirrors the public one value for value (model/program.h), so conversion is a cast.
    static_assert(static_cast<u8>(detail::program_kind::BOOL) == static_cast<u8>(value_kind::BOOL));
    static_assert(static_cast<u8>(detail::program_kind::INT) == static_cast<u8>(value_kind::INT));
    static_assert(static_cast<u8>(detail::program_kind::FLOAT) == static_cast<u8>(value_kind::FLOAT));
    static_assert(static_cast<u8>(detail::program_kind::COLOUR) == static_cast<u8>(value_kind::COLOUR));
    static_assert(static_cast<u8>(detail::program_kind::STRING) == static_cast<u8>(value_kind::STRING));
    static_assert(static_cast<u8>(detail::program_kind::ASSET) == static_cast<u8>(value_kind::ASSET));
    static_assert(static_cast<u8>(detail::program_direction::SHARED) == static_cast<u8>(member_direction::SHARED));
    static_assert(static_cast<u8>(detail::program_direction::INPUT) == static_cast<u8>(member_direction::INPUT));
    static_assert(static_cast<u8>(detail::program_direction::OUTPUT) == static_cast<u8>(member_direction::OUTPUT));
    static_assert(static_cast<u8>(detail::program_family_source::NONE) == static_cast<u8>(text_family_source::NONE));
    static_assert(
      static_cast<u8>(detail::program_family_source::LITERAL) == static_cast<u8>(text_family_source::LITERAL)
    );
    static_assert(detail::PROGRAM_NONE == NO_MEMBER && detail::PROGRAM_NONE == NO_NODE);
    static_assert(detail::PROGRAM_STRING_CAPACITY == DEFAULT_STRING_CAPACITY);
    static_assert(detail::PROGRAM_STRING_MAX_BYTES == MAX_STRING_BYTES);
    static_assert(detail::DOCUMENT_VERSION == UI_DOCUMENT_VERSION && detail::DOCUMENT_FORMAT == UI_DOCUMENT_FORMAT);

    namespace {

        [[nodiscard]] contract ui_document_contract_of(const detail::program_contract &source) {
            contract out = {};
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
                  .index = static_cast<member_index>(source.properties.size() + out.events.size()),
                });
            }
            return out;
        }

        // The default views the program's bytes: the program outlives every layout built from it.
        [[nodiscard]] value_view ui_document_default_of(const detail::program_value &value) noexcept {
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
                out.push_back(text_node{
                  .nodeId = node.nodeId,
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

        ui_document document = {};
        document.mId = id;
        document.mContract = ui_document_contract_of(program->contract);
        document.mMembers.reserve(program->contract.properties.size());
        for (const detail::program_property &property : program->contract.properties) {
            member_layout layout = {};
            layout.defaultValue = ui_document_default_of(property.defaultValue);
            if (property.kind == detail::program_kind::STRING) {
                layout.capacity = property.maxBytes;
            }
            layout.direction = static_cast<member_direction>(property.direction);
            document.mMembers.push_back(layout);
        }
        document.mTextNodes = ui_document_text_nodes_of(*program);
        document.mProgram = std::move(program);
        return document;
    }

    core::result<std::vector<std::string>> document_asset_pointers(std::string_view text, std::string_view file) {
        std::vector<ui_diagnostic> diagnostics = {};
        CONJURE_TRY_ASSIGN(const auto parsed, detail::parse_document(text, file, diagnostics));
        std::vector<std::string> pointers = {};
        for (const auto &site : parsed.assets) {
            pointers.push_back(site.pointer);
        }
        return pointers;
    }

    core::result<contract> parse_ui_contract(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics,
      const assets::asset_path_resolver &resolver
    ) {
        core::result<detail::parsed_document> parsed = detail::parse_document(text, file, diagnostics);
        if (!parsed.has_value()) {
            return std::move(parsed).get_error();
        }
        if (resolver) {
            CONJURE_TRY_ASSIGN(
              const detail::ui_program program,
              detail::resolve_document(std::move(parsed).value(), resolver, file, diagnostics)
            );
            return ui_document_contract_of(program.contract);
        }
        return ui_document_contract_of(parsed.value().program.contract);
    }

    core::result<std::vector<text_node>> read_text_nodes(std::span<const std::byte> payload) {
        core::result<detail::ui_program> decoded = detail::decode_program(payload);
        if (!decoded.has_value()) {
            return std::move(decoded).get_error();
        }
        return ui_document_text_nodes_of(decoded.value());
    }
}
