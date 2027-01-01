#include "editor/ui/object_clipboard.h"

#include "editor/core/prefab_view.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/view_placement.h"
#include "editor/ui/panels/entity_menu.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/platform/key.h"
#include "conjure/scene/hierarchy.h"

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace conjure::editor {
    struct held_objects {
        std::string text = {};
        scene_moment moment = {};
        u64 revision = 0;
        u64 history = 0;
        std::vector<std::pair<ecs::entity, ecs::entity>> roots = {};
        std::string message = {};
        u32 frames = 0;
    };
}

namespace conjure::editor::ui {
    namespace object_clipboard {
        namespace {
            using core::uuid;
            using core::json::document;

            void tell(editor_context &context, std::string text) {
                auto &held = context.object_transfer();
                if (!held) {
                    held = std::make_shared<held_objects>();
                }
                held->message = std::move(text);
                held->frames = 240;
            }

            bool refused(editor_context &context, std::string message) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
                tell(context, std::move(message));
                return false;
            }

            bool current(editor_context &context, const held_objects &held) {
                return held.moment == context.moment() && held.revision == context.revision() &&
                  held.history == context.undo().revision() && available(context);
            }

            // A group already at the end of its sibling lists has nowhere to go. Compare backwards so that
            // selecting the last several together does not generate a series of moves that cancel each other.
            bool at_end(const scene::scene &scene, const objects::group &copied, const objects::placement &where) {
                std::map<uuid, usize> seen = {};
                if (where.position && *where.position != math::vec3(copied.roots.front().world[3])) {
                    return false;
                }
                for (auto it = copied.roots.rbegin(); it != copied.roots.rend(); ++it) {
                    const auto parent = where.parent.value_or(it->parent);
                    if (parent != it->parent) {
                        return false;
                    }
                    const auto entry = scene.find_guid(it->id);
                    const auto count = ++seen[parent];
                    if (parent.is_null()) {
                        const auto roots = scene.roots();
                        if (count > roots.size() || roots[roots.size() - count].entity != entry) {
                            return false;
                        }
                    } else {
                        const auto list = scene.tree().children_of(scene.find_guid(parent));
                        if (count > list.size() || list[list.size() - count] != entry) {
                            return false;
                        }
                    }
                }
                return true;
            }

            // A refused group can advance the revision while rolling back. A retry may still move the originals,
            // but only if the entire Cut snapshot survived that rollback.
            void check_rollback(editor_context &context, held_objects &held, const objects::group &copied) {
                if (held.revision == context.revision() || held.moment != context.moment() ||
                  held.history != context.undo().revision() || !available(context)) {
                    return;
                }
                std::vector<ecs::entity> roots = {};
                for (const auto &root : held.roots) {
                    if (!context.scene().contains(root.first)) {
                        return;
                    }
                    roots.push_back(root.first);
                }
                auto restored = objects::capture(context, roots);
                if (restored.has_value()) {
                    restored->copy = copied.copy;
                    restored->cut = true;
                    const auto text = objects::write(*restored);
                    if (text.has_value() && text->to_string() == held.text) {
                        held.revision = context.revision();
                    }
                }
            }

            bool move_roots(
              editor_context &context, held_objects &held,
              const objects::group &copied, const objects::placement &where
            ) {
                const auto &scene = context.scene();
                if (held.roots.size() != copied.roots.size() || context.undo().frozen()) {
                    return refused(context, "The objects cannot be moved right now.");
                }
                const auto offset = where.position ? *where.position - math::vec3(copied.roots.front().world[3]) :
                  math::vec3(0.0f);
                bool approximate = false;
                std::vector<command_request> steps = {};
                std::vector<uuid> ids = {};
                for (const auto &pose : copied.roots) {
                    const auto original = scene.find_guid(pose.id);
                    const auto previous = scene.find_guid(pose.parent);
                    if (original.is_null() || held.roots[ids.size()] != std::pair{original, previous} ||
                      previous != scene.tree().parent_of(original)) {
                        return refused(context, "The cut objects changed. Cut them again.");
                    }
                    const auto parent = where.parent.value_or(pose.parent);
                    const auto under = scene.find_guid(parent);
                    if (!parent.is_null() && under.is_null()) {
                        return refused(context, "The object to paste under has gone.");
                    }
                    for (auto above = under; !above.is_null(); above = scene.tree().parent_of(above)) {
                        if (above == original) {
                            return refused(context, "An object cannot move into itself or one of its children.");
                        }
                    }
                    auto args = core::json::object({{"entity", pose.id.to_string()}, {"keepWorld", false}});
                    if (!parent.is_null()) {
                        args.set("parent", parent.to_string());
                    }
                    const auto basis = view_placement::world_matrix(scene, under).value_or(math::mat4(1.0f));
                    if (const auto local = objects::local_at(pose, offset, basis, approximate)) {
                        args.set("localTransform", editor::support::transform_json(*local));
                    }
                    ids.push_back(pose.id);
                    steps.push_back({"entity.set_parent", std::move(args)});
                }
                if (kit::clipboard_text() != held.text || !current(context, held)) {
                    context.object_transfer().reset();
                    return refused(context, "The clipboard or scene changed. Paste again.");
                }
                if (!at_end(scene, copied, where) && !entity_menu::edit_selection(context, "Move objects", steps)) {
                    check_rollback(context, held, copied);
                    return refused(context, "Could not move the objects. See the Console for details.");
                }
                context.object_transfer().reset();
                std::ranges::reverse(ids);
                context.selection().set(ids);
                context.selection().rebuild(scene);
                if (approximate) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "The parent scale changed the pose. The nearest transform was used.");
                }
                return true;
            }
        }

        bool available(editor_context &context) {
            return objects::available(context);
        }

        bool can_cut(editor_context &context, uuid target) {
            if (!available(context)) {
                return false;
            }
            const auto *draft = context.editing_prefab();
            if (!draft) {
                return true;
            }
            const auto root = context.scene().guid_of(draft->root).value();
            const auto selected = context.selection().guids();
            return !target.is_null() && std::ranges::find(selected, target) == selected.end() ?
              target != root : std::ranges::find(selected, root) == selected.end();
        }

        std::string_view notice(editor_context &context) {
            // The status bar draws outside the panel scopes. Never clear a parked Cut here.
            const auto *front = context.viewed_prefab();
            const prefab_target scope(context, front ? front->address() : prefab_address{});
            if (front && front != context.editing_prefab()) {
                return {};
            }
            auto &held = context.object_transfer();
            if (!held) {
                return {};
            }
            if (kit::key_pressed(platform::key::ESCAPE) || (!held->text.empty() && !current(context, *held))) {
                held.reset();
                return {};
            }
            if (held->frames != 0) {
                --held->frames;
                return held->message;
            }
            if (held->text.empty()) {
                held.reset();
                return {};
            }
            return "Paste here to move the objects, or press Escape to cancel.";
        }

        bool copy(editor_context &context, uuid target, bool cut) {
            if (!available(context) || (cut && !can_cut(context, target))) {
                return false;
            }
            auto &selection = context.selection();
            const auto &scene = context.scene();
            selection.rebuild(scene);
            std::vector<ecs::entity> selected = {};
            if (!target.is_null() && !selection.contains(scene.find_guid(target))) {
                if (scene.find_guid(target).is_null()) {
                    return false;
                }
                selected.push_back(scene.find_guid(target));
            } else {
                for (const auto id : selection.guids()) {
                    selected.push_back(scene.find_guid(id));
                }
            }
            auto packet = objects::capture(context, selected);
            if (!packet.has_value()) {
                return refused(context, packet.get_error().message());
            }
            packet->cut = cut;
            const auto written = objects::write(*packet);
            if (!written.has_value()) {
                return refused(context, written.get_error().message());
            }

            const auto text = written->to_string();
            auto &held = context.object_transfer();
            held.reset();
            kit::set_clipboard_text(text);
            if (kit::clipboard_text() != text) {
                return refused(context, "Could not put the objects on the clipboard.");
            }
            if (cut) {
                held = std::make_shared<held_objects>();
                held->text = text;
                held->moment = context.moment();
                held->revision = context.revision();
                held->history = context.undo().revision();
                for (const auto &root : packet->roots) {
                    held->roots.emplace_back(scene.find_guid(root.id), scene.find_guid(root.parent));
                }
            }
            return true;
        }

        u64 menu_clipboard(editor_context &context) {
            if (!available(context)) {
                return 0;
            }
            const auto text = kit::clipboard_text();
            auto &held = context.object_transfer();
            if (held && !held->text.empty() && held->text != text) {
                held.reset();
            }
            // A damaged or newer object document still gets its explanation when the person chooses Paste.
            const auto start = text.find_first_not_of(" \t\r\n");
            if (start == std::string::npos || text[start] != '{' || text.find("\"format\"") == std::string::npos ||
              text.find(objects::MARKER) == std::string::npos) {
                return 0;
            }
            return core::hash::fnv1a64(text);
        }

        bool draw_menu(editor_context &context, u64 clipboard, uuid target) {
            const bool edit = available(context);
            if (!target.is_null()) {
                if (kit::menu_item("copy", {.label = "Copy", .shortcut = "Ctrl+C", .enabled = edit})) {
                    (void) copy(context, target, false);
                }
                if (kit::menu_item("cut", {
                    .label = "Cut", .shortcut = "Ctrl+X", .enabled = can_cut(context, target)
                })) {
                    (void) copy(context, target, true);
                }
            }
            return kit::menu_item("paste", {.label = "Paste", .shortcut = "Ctrl+V", .enabled = edit && clipboard != 0});
        }

        bool shortcuts(editor_context &context, bool focused) {
            if (!focused || !available(context) || kit::any_popup_open() || kit::text_input_active() ||
              kit::application_focus_lost() || kit::mouse_down(kit::mouse_button::LEFT) ||
              kit::mouse_down(kit::mouse_button::RIGHT) || kit::mouse_down(kit::mouse_button::MIDDLE)) {
                return false;
            }
            constexpr auto CONTROL = platform::key_modifier_flags::CONTROL;
            const bool copying = kit::shortcut(platform::key::C, CONTROL);
            const bool cutting = kit::shortcut(platform::key::X, CONTROL);
            const bool pasting = kit::shortcut(platform::key::V, CONTROL);
            if ((copying || cutting) && !context.selection().empty()) {
                (void) copy(context, {}, cutting);
                return false;
            }
            return pasting;
        }

        bool paste(editor_context &context, objects::placement where, bool keepDepth, u64 expected) {
            if (!available(context)) {
                return false;
            }
            const auto text = kit::clipboard_text();
            auto &held = context.object_transfer();
            if (held && (held->text != text || !current(context, *held))) {
                held.reset();
            }
            if (expected != 0 && core::hash::fnv1a64(text) != expected) {
                return refused(context, "The clipboard changed. Paste again.");
            }
            const auto packet = objects::parse(text, context.components());
            if (!packet.has_value()) {
                return refused(context, packet.get_error().message());
            }
            if (where.position) {
                where.parent = uuid{};
                if (keepDepth) {
                    where.position->z = packet->roots.front().world[3].z;
                }
            }
            if (auto *draft = context.editing_prefab(); draft && where.parent && where.parent->is_null()) {
                where.parent = context.scene().guid_of(draft->root).value();
            }
            if (held && !held->text.empty() && packet->cut && packet->source == context.scene_token()) {
                const auto pending = held;
                return move_roots(context, *pending, *packet, where);
            }
            const auto parsed = document::parse(text);
            if (!parsed.has_value()) {
                return refused(context, "Copy the objects again before pasting.");
            }
            auto args = core::json::object({{"document", *parsed}});
            if (where.parent && !where.parent->is_null()) {
                args.set("parent", where.parent->to_string());
            } else if (where.parent) {
                args.set_null("parent");
            }
            if (where.position) {
                args.set("position", editor::support::vec3_json(*where.position));
            }
            const auto result = context.dispatcher().execute({"entity.paste", std::move(args)});
            if (!result.has_value()) {
                return refused(context, result.get_error().message());
            }
            held.reset();
            context.selection().rebuild(context.scene());
            if (packet->cut && packet->source != context.scene_token()) {
                tell(context, std::format("Pasted copies. The originals are still in {}.", packet->file.name));
            }
            return true;
        }
    }
}
