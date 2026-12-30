#include "editor/ui/panels/script_rows.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/project_lists.h"
    #include "editor/core/script_build.h"

    #include "conjure/editor/editor_context.h"
    #include "conjure/editor/play_controller.h"
    #include "conjure/editor/play_edit_log.h"

    #include "conjure/core/json/value.h"
    #include "conjure/core/reflect/field_info.h"
    #include "conjure/engine/project.h"
    #include "conjure/scripting/script_fields.h"
    #include "conjure/scripting/script_runtime.h"

    #include <algorithm>
    #include <cmath>
    #include <format>
    #include <limits>
    #include <optional>
    #include <string_view>
    #include <unordered_set>
    #include <utility>

namespace conjure::editor::ui {

    namespace {
        /// <summary>
        /// Script metadata pairs each name with a signed payload. Incomplete metadata is not an ordinal list.
        /// </summary>
        [[nodiscard]] std::optional<core::reflect::enum_info> script_choices(const core::json::value &meta) {
            const auto names = meta["enumNames"];
            const auto values = meta["enumValues"];
            const auto flags = meta["enumFlags"];
            if (!names.is_array() || !values.is_array() || names.size() == 0 || names.size() != values.size() ||
                (flags.is_valid() && !flags.is_bool())) {
                return std::nullopt;
            }
            core::reflect::enum_info choices = {};
            std::unordered_set<std::string_view> seen = {};
            choices.isSigned = true;
            choices.isFlags = flags.as_bool();
            for (usize index = 0; index < names.size(); ++index) {
                const std::string_view name = names[index].as_string();
                const i64 number = values[index].as_i64(std::numeric_limits<i64>::max());
                if (name.empty() || !values[index].is_integer() || number < std::numeric_limits<i32>::min() ||
                    number > std::numeric_limits<i32>::max() || !seen.insert(name).second) {
                    return std::nullopt;
                }
                choices.values.emplace_back(name, number);
            }
            return choices;
        }

        /// <summary>
        /// Only Inspector edits obey [Range]. Integer limits round inwards, float limits to the nearest float.
        /// Missing endpoints and intervals outside the type's range leave the control unrestricted.
        /// </summary>
        [[nodiscard]] std::optional<property_number_range> script_range(const scripting::script_field_info &field) {
            using kind = scripting::script_field_kind;
            const auto element = field.kind == kind::LIST ? field.elementKind : field.kind;
            const auto meta = field.meta.root();
            if (!meta["min"].is_number() || !meta["max"].is_number() || meta["layerMask"].as_bool()) {
                return std::nullopt;
            }
            f64 low = meta["min"].as_f64();
            f64 high = meta["max"].as_f64();
            if (!std::isfinite(low) || !std::isfinite(high) || low >= high) {
                return std::nullopt;
            }
            if (element == kind::INT32 || element == kind::INT64) {
                const bool narrow = element == kind::INT32;
                const f64 start = narrow ? static_cast<f64>(std::numeric_limits<i32>::min()) :
                  static_cast<f64>(std::numeric_limits<i64>::min());
                // 2^63, the first invalid positive long, also represents long.MaxValue as a double.
                low = std::max(std::ceil(low), start);
                high = std::min(std::floor(high), narrow ? -start - 1.0 : -start);
                if (low >= -start) {
                    return std::nullopt;
                }
            } else if (element == kind::FLOAT) {
                constexpr f64 LIMIT = static_cast<f64>(std::numeric_limits<f32>::max());
                if (low > LIMIT || high < -LIMIT) {
                    return std::nullopt;
                }
                low = static_cast<f64>(static_cast<f32>(std::max(low, -LIMIT)));
                high = static_cast<f64>(static_cast<f32>(std::min(high, LIMIT)));
            } else if (element != kind::DOUBLE) {
                return std::nullopt;
            }
            if (low > high) {
                return std::nullopt;
            }
            return property_number_range{low, high};
        }

        /// <summary>Use the element type even for an empty list. A vacant reference keeps its wire spelling.</summary>
        [[nodiscard]] core::json::document new_script_item(scripting::script_field_kind element) {
            using kind = scripting::script_field_kind;
            switch (element) {
                case kind::BOOL:
                    return core::json::init_value(false).to_document();
                case kind::ASSET:
                case kind::STRING:
                    return core::json::init_value("").to_document();
                case kind::FLOAT:
                case kind::DOUBLE:
                    return core::json::init_value(0.0).to_document();
                case kind::VEC2:
                    return core::json::array({0.0, 0.0});
                case kind::VEC3:
                    return core::json::array({0.0, 0.0, 0.0});
                case kind::VEC4:
                case kind::QUAT:
                case kind::COLOR:
                    return core::json::array({0.0, 0.0, 0.0, 0.0});
                default:
                    return core::json::init_value(0).to_document();
            }
        }
    }

    const scripting::script_class_info *script_class_of(editor_context &context, u64 hash) {
        if (const auto *scripts = context.scripts()) {
            return scripts->class_info(hash);
        }
        const auto *runtime = context.scripting();
        return runtime != nullptr ? runtime->classes().find(hash) : nullptr;
    }

    u64 script_class_revision(editor_context &context) {
        if (const auto *scripts = context.scripts()) {
            return scripts->class_revision();
        }
        const auto *runtime = context.scripting();
        return runtime != nullptr ? runtime->classes().revision() : 0;
    }

    bool follows_code(editor_context &context, u64 hash) {
        auto *scripts = context.scripts();
        return context.play().is_editing() &&
          (scripts == nullptr || scripts->section(hash, "").state != engine::script_section_state::MISSING);
    }

    script_names script_names_of(const script_section *status, std::string_view stored) {
        script_names names = {};
        names.missing = status != nullptr && status->state == engine::script_section_state::MISSING;
        names.full = status != nullptr ? std::string_view(status->name) : stored;
        const usize dot = names.full.rfind('.');
        std::string_view own = names.full;
        if (dot != std::string_view::npos) {
            names.nameSpace = names.full.substr(0, dot);
            own = names.full.substr(dot + 1);
        }
        names.title = names.missing ? "Missing Script" : own.empty() ? "Script" : own;
        return names;
    }

    script_rows script_rows_of(
      const scripting::script_class_info *type,
      const core::json::value &own,
      bool defaults
    ) {
        script_rows rows = {};
        std::vector<std::string> names = {};
        if (type != nullptr) {
            for (const scripting::script_field_info *field : type->fields_in_order()) {
                if (!field->meta.root()["hidden"].as_bool(false) && (defaults || own.contains(field->name))) {
                    names.push_back(field->name);
                }
            }
        }
        const auto declared = static_cast<isize>(names.size());
        for (const core::json::member held : own.members()) {
            if (type == nullptr || type->find_field(held.key) == nullptr) {
                names.emplace_back(held.key);
            }
        }
        std::sort(names.begin() + declared, names.end());
        for (const std::string &name : names) {
            const core::json::value held = own[name];
            const scripting::script_field_info *field = type != nullptr ? type->find_field(name) : nullptr;
            if (field == nullptr) {
                rows.shown.set(name, held);
                continue;
            }
            const core::json::value value = defaults ? scripting::field_value(*field, held) : held;
            if (!value.is_valid() || value.is_null()) {
                rows.shown.set(name, nullptr);
                rows.readOnly.push_back(name);
                continue;
            }
            rows.shown.set(name, scripting::field_numbers(*field, value));
        }
        return rows;
    }

    bool prepare_script_paste(const scripting::script_field_info &field, core::json::document &part) {
        using kind = scripting::script_field_kind;
        const auto range = script_range(field);
        if (!range.has_value()) {
            return true;
        }
        const auto element = field.kind == kind::LIST ? field.elementKind : field.kind;
        const bool integer = element == kind::INT32 || element == kind::INT64;
        const bool list = part.root().is_array();
        auto result = list ? core::json::document::array() : core::json::document();
        const auto write = [&](auto number) {
            if (list) {
                result.push_back(number);
            } else {
                result = core::json::init_value(number).to_document();
            }
        };
        const auto limit = [&](const core::json::value &number) {
            if (!number.is_number() || !std::isfinite(number.as_f64())) {
                return false;
            }
            if (!integer) {
                write(std::clamp(number.as_f64(), range->minimum, range->maximum));
                return true;
            }
            // Reject overflow before applying [Range]. Clamping must not turn a failed read into an endpoint.
            const auto value = number.to<i64>();
            if (!value.has_value() || (element == kind::INT32 && !std::in_range<i32>(value.value()))) {
                return false;
            }
            constexpr i64 HIGHEST = std::numeric_limits<i64>::max();
            const auto low = static_cast<i64>(range->minimum);
            const auto high = range->maximum >= static_cast<f64>(HIGHEST) ?
              HIGHEST : static_cast<i64>(range->maximum);
            write(std::clamp(value.value(), low, high));
            return true;
        };
        if (list) {
            for (const auto item : part.root()) {
                if (!limit(item)) {
                    return false;
                }
            }
        } else if (!limit(part.root())) {
            return false;
        }
        part = std::move(result);
        return true;
    }

    u32 field_shape(const scripting::script_field_info *field) noexcept {
        if (field == nullptr) {
            return 0;
        }
        const bool list = field->kind == scripting::script_field_kind::LIST;
        return 1 + static_cast<u32>(field->kind) * 256 + (list ? static_cast<u32>(field->elementKind) : 0);
    }

    json_member_info script_member_info(
      const scripting::script_field_info *field, const engine::project *project
    ) {
        json_member_info known = {};
        if (field == nullptr) {
            return known;
        }
        known.declaredType = field_shape(field);
        known.list = field->kind == scripting::script_field_kind::LIST;
        if (known.list) {
            known.newItem = new_script_item(field->elementKind);
            known.elementType = scripting::to_string(field->elementKind);
        }
        known.help = field->meta.root()["tooltip"].as_string();
        known.category = field->meta.root()["category"].as_string();
        known.range = script_range(*field);
        switch (known.list ? field->elementKind : field->kind) {
            case scripting::script_field_kind::FLOAT:
                // Without a range its finite values draw as the doubles their JSON holds, so an infinite one does too.
                known.kind = known.range.has_value() ? core::reflect::field_kind::F32 : core::reflect::field_kind::F64;
                break;
            case scripting::script_field_kind::DOUBLE:
                known.kind = core::reflect::field_kind::F64;
                break;
            case scripting::script_field_kind::ENUM:
                known.choices = script_choices(field->meta.root());
                known.readOnly = !known.choices.has_value();
                known.kind = known.readOnly ? core::reflect::field_kind::COUNT : core::reflect::field_kind::ENUM;
                break;
            case scripting::script_field_kind::INT32:
                known.kind = core::reflect::field_kind::I32;
                if (field->meta.root()["layerMask"].as_bool() && project != nullptr) {
                    const auto current = project_lists::read(project->description());
                    if (!current.has_value()) {
                        break;
                    }
                    const auto &lists = current.value();
                    auto &choices = known.choices.emplace();
                    choices.isSigned = true;
                    choices.isFlags = true;
                    // Unnamed bits stay editable. Sign-extend bit 31 just like the stored Int32 value.
                    for (usize slot = 0; slot < 32; ++slot) {
                        const auto label = slot < lists.collisions.size()
                          ? std::format("{} {}", slot, lists.collision_label(slot))
                          : std::format("Layer {}", slot);
                        const i32 bit = slot == 31 ? std::numeric_limits<i32>::min() : (i32{1} << slot);
                        choices.values.emplace_back(label, bit);
                    }
                    known.kind = core::reflect::field_kind::ENUM;
                }
                break;
            case scripting::script_field_kind::ENTITY:
                known.kind = core::reflect::field_kind::ENTITY;
                break;
            case scripting::script_field_kind::INT64:
                known.kind = core::reflect::field_kind::I64;
                break;
            case scripting::script_field_kind::ASSET:
                known.kind = core::reflect::field_kind::ASSET_REF;
                known.assetType = field->meta.root()["assetType"].as_string();
                break;
            default:
                break;
        }
        return known;
    }

    bool fits_script_field(const scripting::script_field_info &field, const core::json::value &item) {
        using scripting::script_field_kind;
        if (!scripting::is_value_compatible(field.kind, field.elementKind, item)) {
            return false;
        }
        const bool list = field.kind == script_field_kind::LIST;
        const script_field_kind kind = list ? field.elementKind : field.kind;
        const bool narrow = kind == script_field_kind::INT32 || kind == script_field_kind::ENUM;
        if (!narrow && kind != script_field_kind::INT64) {
            return true;
        }
        const auto whole = [narrow](const core::json::value &number) {
            // long.MaxValue and the next integer have the same double representation.
            return narrow ? number.to<i32>().has_value() : number.to<i64>().has_value();
        };
        if (!list) {
            return whole(item);
        }
        for (const core::json::value element : item) {
            if (!whole(element)) {
                return false;
            }
        }
        return true;
    }

    core::json::document script_defaults(const scripting::script_class_info *type) {
        core::json::document defaults = core::json::document::object();
        if (type == nullptr) {
            return defaults;
        }
        for (const scripting::script_field_info &field : type->fields) {
            const core::json::value start = field.defaultValue.root();
            if (start.is_valid() && !start.is_null() && !field.meta.root()["hidden"].as_bool(false)) {
                defaults.set(field.name, scripting::field_numbers(field, start));
            }
        }
        return defaults;
    }

    core::json::document own_fields_after(
      const scripting::script_class_info *type,
      const core::json::value &own,
      const core::json::document &shown,
      const core::json::document &edited,
      const core::json::document *codeValues
    ) {
        core::json::document kept = own.is_object() ? core::json::document::from_value(own) :
          core::json::document::object();
        for (const core::json::member field : edited.root().members()) {
            if (field.item == shown.root()[field.key]) {
                continue;
            }
            const scripting::script_field_info *declared = type != nullptr ? type->find_field(field.key) : nullptr;
            if (codeValues != nullptr && same_json_value(field.item, codeValues->root()[field.key])) {
                (void) kept.erase(field.key);
            } else if (declared != nullptr) {
                kept.set(field.key, scripting::field_numbers(*declared, field.item));
            } else {
                kept.set(field.key, field.item);
            }
        }
        return kept;
    }
}
#endif
