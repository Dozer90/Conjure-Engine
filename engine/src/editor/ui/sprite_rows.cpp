#include "editor/ui/sprite_rows.h"

#include "editor/core/component_access.h"
#include "editor/core/sprite_choices.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/sprite_sheet.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui::sprite_rows {

    bool paired(editor_context &context, core::uuid guid) {
        const auto &scene = context.scene();
        const auto entity = scene.find_guid(guid);
        const auto sprite = context.components().find(core::string_id(PICTURE));
        const auto pose = context.components().find(core::string_id(ANIMATION));
        return !entity.is_null() && sprite.is_valid() && pose.is_valid() &&
          scene.world().has_raw(entity, sprite) && scene.world().has_raw(entity, pose);
    }

    void copy_pair(editor_context &context, core::uuid guid) {
        const auto &scene = context.scene();
        const auto entity = scene.find_guid(guid);
        const auto picture = context.components().find(core::string_id(PICTURE));
        const auto animation = context.components().find(core::string_id(ANIMATION));
        const auto sprite = access::read_component(scene, entity, picture);
        const auto pose = access::read_component(scene, entity, animation);
        if (sprite.has_value() && pose.has_value()) {
            const auto enabled = core::json::object({
              {"sprite", scene.world().is_component_enabled(entity, picture)},
              {"sprite_animation", scene.world().is_component_enabled(entity, animation)},
            });
            const auto both = core::json::object({
              {"sprite", sprite.value()}, {"sprite_animation", pose.value()}, {"enabled", enabled},
            });
            kit::set_clipboard_text(both.to_string(true));
        }
    }

    void remove(editor_context &context) {
        std::vector<command_request> steps = {};
        for (const auto &guid : context.selection().guids()) {
            const auto target = guid.to_string();
            if (paired(context, guid)) {
                steps.push_back({"component.remove", core::json::object({{"entity", target}, {"type", ANIMATION}})});
            }
            steps.push_back({"component.remove", core::json::object({{"entity", target}, {"type", PICTURE}})});
        }
        entity_menu::edit_selection(context, "Remove Sprite", steps);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        // A snapshot for this draw. Never retain pointers across a reimport or structural edit.
        struct sprite_target {
            core::uuid guid = {};
            core::uuid texture = {};
            const renderer::texture_asset *picture = nullptr;
            renderer::sprite_animation_component pose = {};
            bool present = false;
            bool disabled = false;

            [[nodiscard]] const renderer::sprite_sheet *sheet() const {
                return picture ? picture->sheet() : nullptr;
            }

            [[nodiscard]] bool animated() const {
                return !disabled && !pose.clip.is_null() && pose.clip.hash() != core::hash::fnv1a64(std::string_view{});
            }
        };

        using targets = std::span<const sprite_target>;

        [[nodiscard]] std::vector<sprite_target> read_sprites(editor_context &context, ecs::component_id animation) {
            const auto &scene = context.scene();
            const auto &world = scene.world();
            const auto picture = context.components().find(core::string_id(PICTURE));
            if (!picture.is_valid()) {
                return {};
            }
            std::vector<sprite_target> items = {};
            items.reserve(context.selection().size());
            for (const auto &guid : context.selection().guids()) {
                const auto entity = scene.find_guid(guid);
                const auto *sprite = static_cast<const renderer::sprite_component *>(world.get_raw(entity, picture));
                if (!sprite) {
                    return {};
                }
                sprite_target item = {.guid = guid, .texture = sprite->texture.id(), .picture = sprite->texture.get()};
                const auto *pose = static_cast<const renderer::sprite_animation_component *>(
                  world.get_raw(entity, animation)
                );
                if (pose) {
                    item.pose = *pose;
                    item.present = true;
                    item.disabled = !world.is_component_enabled(entity, animation);
                }
                items.push_back(item);
            }
            return items;
        }

        // Only a name common to every selected picture can be assigned by a single list choice.
        [[nodiscard]] std::vector<std::string_view> choices(targets items, bool clip) {
            std::vector<std::string_view> names = {};
            const auto *first = items.front().sheet();
            if (first == nullptr) {
                return names;
            }
            if (clip) {
                for (const auto &entry : first->clips) {
                    names.push_back(entry.name);
                }
            } else {
                names.assign(first->names.begin(), first->names.end());
            }
            for (const auto &item : items.subspan(1)) {
                if (item.sheet() == nullptr) {
                    return {};
                }
                if (item.sheet() != first) {
                    std::erase_if(names, [&](std::string_view name) {
                        return item.picture->sheet_index(core::hash::fnv1a64(name), clip) == 0;
                    });
                }
            }
            return names;
        }

        enum class sprite_edit : u8 { FRAME, CLIP, TURN_ON, TURN_OFF, RESET_CLIP };

        [[nodiscard]] std::string spelling(core::string_id id) {
            return id.is_null() ? std::string() : id.to_string();
        }

        // Build the entire batch before adding even one part. Enabling a disabled part belongs to the same edit.
        void change_pose(
          editor_context &context, targets items, sprite_edit edit, std::string_view chosen,
          std::string_view scope, std::string &needsChoice
        ) {
            const bool frame = edit == sprite_edit::FRAME;
            const std::string_view field = frame ? "frame" : "clip";
            std::vector<command_request> steps = {};
            sprite_choices::changes memories = {};
            for (const auto &item : items) {
                const std::string old = spelling(frame ? item.pose.frame : item.pose.clip);
                std::string next(chosen);
                if (edit == sprite_edit::TURN_ON) {
                    if (item.animated()) {
                        continue;
                    }
                    const auto key = sprite_choices::key(context, item.guid, item.texture);
                    next = old.empty() ? sprite_choices::last(context, item.guid, key) : std::string_view(old);
                    const auto *sheet = item.sheet();
                    if (next.empty() && sheet != nullptr && !sheet->clips.empty()) {
                        next = sheet->clips.front().name;
                    }
                    if (next.empty() || !item.picture ||
                      item.picture->sheet_index(core::hash::fnv1a64(next), true) == 0) {
                        needsChoice = scope;
                        return;
                    }
                }
                if (edit == sprite_edit::RESET_CLIP) {
                    memories[{item.guid, sprite_choices::key(context, item.guid, item.texture)}] = {};
                } else if (!frame && next.empty() && !old.empty()) {
                    memories[{item.guid, sprite_choices::key(context, item.guid, item.texture)}] = old;
                }
                const auto guid = item.guid.to_string();
                const auto value = next.empty() ? core::string_id{}.to_string() : next;
                if (!item.present) {
                    steps.push_back({"component.add", core::json::object({
                      {"entity", guid}, {"type", ANIMATION}, {"value", core::json::object({{field, value}})},
                    })});
                } else if (old != next) {
                    steps.push_back({"component.set", core::json::object({
                      {"entity", guid}, {"path", std::format("{}.{}", ANIMATION, field)}, {"value", value},
                    })});
                }
                if (item.disabled) {
                    steps.push_back({"component.set_enabled", core::json::object({
                      {"entity", guid}, {"type", ANIMATION}, {"enabled", true},
                    })});
                }
            }
            if (entity_menu::edit_selection(context, frame ? "Set Sprite Frame" : "Set Sprite Clip", steps)) {
                sprite_choices::remember(context, memories);
                needsChoice.clear();
            }
        }

        struct sprite_control {
            std::string_view label = {};
            std::string_view key = {};
            std::string_view field = {};
            std::string_view hint = {};
            bool mixed = false;
            bool differs = false;
            bool readOnly = false;
        };

        // Animated and Clip represent one value. Both point at the actual clip field for pins and change marks.
        template <class Draw>
        [[nodiscard]] field_menu_reply sprite_row(
          const sprite_control &control, kit::property_section &section, std::string_view scope,
          const property_marks &pins, const core::json::value &value, bool many,
          const std::function<bool(const core::json::value &)> &fits, Draw draw
        ) {
            const auto path = std::format("{}.{}", ANIMATION, control.field);
            const auto pointer = std::format("/{}", control.field);
            const property_field property = {.path = path, .pointer = pointer};
            auto marks = pins.marks ? pins.marks(property) : property_field_marks{};
            marks.marks.differs = control.differs;
            const kit::property_row row(section, control.key, {
              .label = control.label, .hint = control.hint, .marks = marks.marks, .pinLabel = marks.pinLabel,
              .changeLabel = marks.changeLabel, .readOnly = control.readOnly, .mixed = control.mixed,
              .valueClicks = true, .pasteScope = scope,
            });
            const kit::id_scope owner(scope);
            draw(row);
            const field_menu menu = {
              .name = control.field, .marks = marks, .value = value, .resets = !control.readOnly && control.differs,
              .fits = fits, .singleOnly = many,
            };
            const auto reply = draw_field_menu(clicks_of(row), menu);
            if ((row.pin_pressed() || reply.pin) && pins.pinPressed) {
                pins.pinPressed(property);
            }
            return reply;
        }

        [[nodiscard]] bool choose_name(
          editor_context &context, kit::property_section &section, std::string_view scope,
          const property_marks &pins, targets items, bool clip, std::string &needsChoice
        ) {
            const auto id = [clip](const sprite_target &item) {
                return clip ? item.pose.clip : item.pose.frame;
            };
            const auto &first = items.front();
            const auto current = spelling(id(first));
            const bool mixed = std::ranges::any_of(items, [&](const auto &item) {
                return id(item) != id(first) || item.disabled != first.disabled;
            });
            const auto field = clip ? "clip" : "frame";
            const sprite_control control = {
              clip ? "Clip" : "Frame", clip ? "/clip" : "/frame", field,
              clip ? "The clip to play instead of the still frame." : "The still frame when no clip is playing.",
              mixed, mixed || !current.empty(),
            };
            const auto held = core::json::object({{field, current}});
            const auto fits = [&](const core::json::value &value) {
                if (!value.is_string()) {
                    return false;
                }
                if (value.as_string().empty()) {
                    return true;
                }
                const auto key = core::hash::fnv1a64(value.as_string());
                return std::ranges::all_of(items, [key, clip](const auto &item) {
                    return item.picture && item.picture->sheet_index(key, clip) != 0;
                });
            };
            std::optional<std::string_view> chosen = {};
            const auto reply = sprite_row(control, section, scope, pins, held.root()[field], items.size() > 1,
              fits, [&](const kit::property_row &row) {
                  const std::string_view text = current.empty() ?
                    (clip ? "Choose a clip" : "First Frame") : std::string_view(current);
                  if (kit::dropdown("value", {
                    .value = text, .look = kit::dropdown_look::FIELD, .height = kit::control_height::TINY,
                    .open = kit::is_popup_open("names"), .marks = row.field_marks(),
                    .placeholder = clip && current.empty(),
                  }, row.line(0))) {
                      kit::open_popup("names");
                  }
                  const kit::popup_menu menu("names", {.anchor = row.line(0)});
                  if (!menu.open()) {
                      return;
                  }
                  // Only enumerate the sheet (up to 4096 names) while its menu is open.
                  const bool show = !mixed && !first.disabled && first.present;
                  if (!clip) {
                      if (kit::menu_choice("first", "First Frame", show && current.empty())) {
                          chosen = std::string_view();
                      }
                      kit::menu_separator();
                  }
                  for (const auto name : choices(items, clip)) {
                      const kit::id_scope choice(name);
                      if (kit::menu_choice("name", name, show && current == name)) {
                          chosen = name;
                      }
                  }
              });
            if (!chosen && !reply.reset && !reply.pasted) {
                return false;
            }
            const auto next = reply.pasted ? reply.pasted->root().as_string() : chosen.value_or(std::string_view());
            const auto edit = !clip ? sprite_edit::FRAME : reply.reset ? sprite_edit::RESET_CLIP : sprite_edit::CLIP;
            change_pose(context, items, edit, next, scope, needsChoice);
            return true;
        }

        void draw_playback(
          editor_context &context, kit::property_section &section, const property_drawer_registry &drawers,
          inspector_selection *selection, std::string_view scope, const property_marks &pins, ecs::component_id id
        ) {
            // Reuse the ordinary reflected fields, including relative number edits across a selection.
            const auto &scene = context.scene();
            const auto guid = selection ? selection->primary() : context.selection().primary();
            const auto entity = scene.find_guid(guid);
            auto edited = access::read_component(scene, entity, id);
            const auto defaults = access::default_component(scene, id);
            const auto *type = context.components().info(id).reflection;
            if (!type || !edited.has_value() || !defaults.has_value()) {
                return;
            }
            auto playback = *type;
            std::erase_if(playback.fields, [](const auto &field) {
                return field.name == "frame" || field.name == "clip";
            });
            property_values values = {};
            values.defaults = &defaults.value();
            values.fits = [&](const property_field &field, const core::json::value &pasted) {
                auto next = edited.value();
                return next.set_pointer(field.pointer, pasted) &&
                  access::check_component(scene, entity, id, next.root()).has_value();
            };
            if (selection) {
                values.selection = selection->read(context, id);
                if (!values.selection) {
                    return;
                }
            }
            property_walk walk = {};
            walk.basePath = ANIMATION;
            walk.marks = &pins;
            walk.values = &values;
            walk.valueScope = scope;
            const bool changed = drawers.draw_object(playback, edited.value(), false, section, walk);
            if (selection) {
                selection->apply(context, id);
            } else if (changed) {
                (void) support::run_command(context, "component.set", core::json::object({
                  {"entity", guid.to_string()}, {"path", ANIMATION}, {"value", edited.value()},
                }), support::coalesce_key(guid.to_string(), ANIMATION));
            }
        }
    }

    void draw(
      editor_context &context, kit::property_section &section, const property_drawer_registry &drawers,
      inspector_selection *selection, std::string_view scope, const property_marks &pins, std::string &needsChoice
    ) {
        const auto id = context.components().find(core::string_id(ANIMATION));
        if (!id.is_valid()) {
            return;
        }
        const auto items = read_sprites(context, id);
        if (items.empty()) {
            return;
        }
        if (needsChoice != scope) {
            needsChoice.clear();
        }
        if (std::ranges::any_of(items, &sprite_target::disabled)) {
            section.note("Animation disabled. Choose a frame or clip to enable it.", kit::colour_token::WARNING);
        }
        const bool sheets = std::ranges::all_of(items, [](const auto &item) { return item.sheet() != nullptr; });
        if (sheets && choose_name(context, section, scope, pins, items, false, needsChoice)) {
            return;
        }
        const bool available = sheets && std::ranges::all_of(items, [](const auto &item) {
            const auto *sheet = item.sheet();
            return sheet != nullptr && !sheet->clips.empty();
        });
        const bool animated = std::ranges::all_of(items, &sprite_target::animated);
        const bool mixed = !animated && std::ranges::any_of(items, &sprite_target::animated);
        const sprite_control control = {
            "Animated", "/animated", "clip", "Play a clip instead of the still frame.", mixed,
            animated || mixed, !available,
        };
        bool pressed = false;
        const auto held = core::json::object({{"animated", animated}});
        const auto reply = sprite_row(control, section, scope, pins, held.root()["animated"], items.size() > 1,
          [available](const core::json::value &value) { return available && value.is_bool(); },
          [&](const kit::property_row &row) {
              pressed = kit::checkbox("value", {
                .label = available ? "" : "Choose a sheet with clips.", .checked = animated,
                .name = "Animated", .marks = row.field_marks(), .labelColour = kit::colour_token::MUTED,
                .partly = mixed,
              }, row.line(0));
          });
        if (available && (pressed || reply.pasted || reply.reset)) {
            const bool on = reply.pasted ? reply.pasted->root().as_bool() : !reply.reset && !animated;
            change_pose(context, items, on ? sprite_edit::TURN_ON : sprite_edit::TURN_OFF, {}, scope, needsChoice);
            return;
        }
        if (!needsChoice.empty()) {
            section.note("The remembered clip is missing. Choose a clip.", kit::colour_token::WARNING);
        }
        if ((animated || !needsChoice.empty()) &&
          choose_name(context, section, scope, pins, items, true, needsChoice)) {
            return;
        }
        if (animated) {
            draw_playback(context, section, drawers, selection, scope, pins, id);
        }
    }
#else
    void draw(
      editor_context &, kit::property_section &, const property_drawer_registry &, inspector_selection *,
      std::string_view, const property_marks &, std::string &
    ) {}
#endif
}
