#include "editor/ui/panels/project_list_sections.h"

#include "editor/ui/copy_name_menu.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/components.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/components.h"
#endif

#include <algorithm>
#include <array>
#include <bitset>
#include <format>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

namespace {
    constexpr std::string_view RUNNING_NOTE = "Stop the game to change this list.";

    // Split one line without taking a second row on a narrow dock.
    [[nodiscard]] kit::rect list_part(const kit::rect &line, usize index, usize count) {
        const f32 gap = 4.0f * kit::require_kit().tokens().scale;
        const f32 step = (line.width() + gap) / static_cast<f32>(count);
        return kit::rect::at(
          {line.min.x + step * static_cast<f32>(index), line.min.y}, {std::max(0.0f, step - gap), line.height()}
        );
    }

    [[nodiscard]] kit::rect list_line(kit::property_section &section) {
        return section.place(math::vec2(0.0f, kit::height_of(kit::field_height::REGULAR, kit::require_kit().tokens())));
    }

    [[nodiscard]] std::string new_list_name(std::string_view prefix, usize index, const auto &taken) {
        for (;;) {
            auto name = std::format("{} {}", prefix, index);
            if (!taken(name)) {
                return name;
            }
            ++index;
        }
    }

    [[nodiscard]] std::string joined_names(const std::vector<std::string_view> &names) {
        std::string text = {};
        for (usize index = 0; index < names.size(); ++index) {
            if (index != 0) {
                text += index + 1 < names.size() ? ", " : names.size() > 2 ? ", and " : " and ";
            }
            text += names[index];
        }
        return text;
    }

    // A right click still copies the file path of the item. Rename commits on Enter or leaving the field.
    bool list_name(
      kit::property_section &section, std::string_view key, std::string_view number, std::string &value,
      std::string_view action, std::string_view copyName, bool missing = false
    ) {
        const kit::property_row row(section, key, {.label = number, .hint = "Type a new name to rename it."});
        const auto slot = row.line(0);
        // The button shows its whole label. In a narrow panel the name gives way, and scrolls while it is edited.
        const kit::button_props button = {.label = action, .fill = true};
        const f32 natural = kit::measure(button, kit::require_kit().metrics(), kit::require_kit().tokens()).x;
        const f32 width = action.empty() ? 0.0f : std::min(natural, slot.width() * 0.65f);
        auto text = slot;
        if (width > 0.0f) {
            text.max.x -= width + 4.0f * kit::require_kit().tokens().scale;
        }
        if (missing) {
            kit::label({.text = value, .colour = kit::colour_token::MUTED}, text);
            (void) kit::tooltip(value);
        } else {
            auto name = value;
            const auto placeholder = std::format("Layer {}", number);
            if (kit::text_field("value", name, {.placeholder = placeholder, .unbounded = true}, text).committed) {
                value = std::move(name);
            }
        }
        draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, copyName);
        if (action.empty()) {
            return false;
        }
        auto place = slot;
        place.min.x = place.max.x - width;
        return kit::button("action", button, place);
    }
}

bool project_list_sections::pending() const noexcept {
    return !mUndo.empty();
}

void project_list_sections::discard() {
    mUndo.clear();
    mDraft = mBase;
    mReview.clear();
    mError.clear();
    mDragging = 0;
}

bool project_list_sections::undo() {
    if (!pending()) {
        return false;
    }
    mDraft = std::move(mUndo.back());
    mUndo.pop_back();
    mReview.clear();
    mError.clear();
    mDragging = 0;
    return true;
}

void project_list_sections::record(project_lists next) {
    if (next == mDraft) {
        return;
    }
    mReview.clear();
    const auto valid = next.validate();
    if (!valid.has_value()) {
        mError = valid.get_error().message();
        return;
    }
    mError.clear();
    if (next == mBase) {
        discard();
        return;
    }
    constexpr usize MAX_EDITS = 64;
    if (mUndo.size() == MAX_EDITS) {
        mUndo.erase(mUndo.begin() + 1);
    }
    mUndo.push_back(std::move(mDraft));
    mDraft = std::move(next);
}

bool project_list_sections::apply(editor_context &context) {
    if (!pending()) {
        return true;
    }
    if (!context.play().is_editing()) {
        mError = "Stop the game before applying list changes.";
        return false;
    }
    if (context.project() == nullptr || mRoot != context.project()->root_directory()) {
        mError = "The project changed. Reopen the original project before saving.";
        return false;
    }
    const auto current = project_lists::read(context.project()->description());
    if (!current.has_value()) {
        mError = current.get_error().message();
        return false;
    }
    // A command client could have edited a list since this panel started its draft. The settings
    // command checks the further step from the editor's copy to the actual file under the writer lock.
    const auto patch = mDraft.patch(mBase);
    const auto other = current.value().patch(mBase);
    for (const auto key : {"layers", "extensions", "audio"}) {
        if (patch.root().contains(key) && other.root().contains(key)) {
            const auto field = std::string_view(key) == "extensions" ? "extensions.physics_layers" :
              std::string_view(key) == "audio" ? "audio.groups" : "layers";
            mError = std::format("{} changed while you edited it. Revert to see the current list.", field);
            return false;
        }
    }
    const auto result = support::run_command(
      context, "project.set_settings", core::json::object({{"settings", patch}})
    );
    if (!result.has_value()) {
        mError = support::error_text(result.get_error());
        return false;
    }
    mBase = mDraft;
    discard();
    return true;
}

std::string project_list_sections::impacts(editor_context &context) const {
    std::bitset<32> cleared = {};
    std::bitset<32> removed = {};
    std::vector<core::string_id> groups = {};
    std::vector<std::string_view> layerNames = {};
    std::vector<std::string_view> groupNames = {};
    std::string routes = {};
    for (usize index = 0; index < mBase.objects.size(); ++index) {
        const auto &old = mBase.objects[index];
        if (old.empty() || old == mDraft.objects[index]) {
            continue;
        }
        cleared.set(index, mDraft.objects[index].empty());
        if (std::ranges::find(mDraft.objects, old) == mDraft.objects.end()) {
            layerNames.push_back(old);
        }
    }
    for (usize index = 0; index < mBase.collisions.size(); ++index) {
        if (mBase.retired[index]) {
            continue;
        }
        removed.set(index, mDraft.retired[index]);
        if (mDraft.retired[index] || mBase.collisions[index] != mDraft.collisions[index]) {
            layerNames.push_back(mBase.collisions[index]);
        }
    }
    for (const auto &old : mBase.groups) {
        if (std::ranges::find(mDraft.groups, old.name, &sound_group_row::name) != mDraft.groups.end()) {
            continue;
        }
        groups.push_back(core::string_id::intern(old.name));
        groupNames.push_back(old.name);
        for (const auto &child : mBase.groups) {
            const auto found = std::ranges::find(mDraft.groups, child.name, &sound_group_row::name);
            if (child.parent == old.name && found != mDraft.groups.end()) {
                routes += std::format("{} will play through {}. ", child.name, mDraft.sound_label(found->parent));
            }
        }
    }
    if (layerNames.empty() && groupNames.empty() && cleared.none()) {
        return {};
    }
    // Only count when the user asks to apply or close. Include switched-off objects and components.
    usize unnamed = 0;
    usize bodies = 0;
    usize sounds = 0;
    if (context.has_scene()) {
        const auto &scene = context.scene();
        std::vector<ecs::entity> entities = {};
        scene::scene_serializer::collect_hierarchy_order(scene, entities);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        // The audio module publishes the type name. Its ECS registration belongs to the engine.
        const auto sourceId = context.components().find(core::string_id(audio::AUDIO_SOURCE_TYPE_NAME));
#endif
        for (const auto entity : entities) {
            const auto object = scene.layer_of(entity);
            if (object < cleared.size() && cleared[object]) {
                ++unnamed;
            }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            const auto count = [&]<typename Body>() {
                if (context.components().id_of<Body>().is_valid()) {
                    const auto *body = scene.world().get<Body>(entity);
                    if (body != nullptr && body->layer < removed.size() && removed[body->layer]) {
                        ++bodies;
                    }
                }
            };
            count.operator()<physics::rigid_body>();
            count.operator()<physics::character_controller>();
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
            if (!groups.empty() && sourceId.is_valid()) {
                const auto *source = static_cast<const audio::audio_source *>(scene.world().get_raw(entity, sourceId));
                if (source != nullptr && std::ranges::find(groups, source->group) != groups.end()) {
                    ++sounds;
                }
            }
#endif
        }
    }
    // One short sentence per thing that changes, and nothing about what stays as it is.
    std::string text = {};
    if (unnamed > 0) {
        text += std::format("In this scene, {} without a layer name. ",
          unnamed == 1 ? std::string("1 object is left") : std::format("{} objects are left", unnamed));
    }
    if (bodies > 0) {
        text += std::format("In this scene, {} the collisions of {}. ",
          bodies == 1 ? std::string("1 object changes to") : std::format("{} objects change to", bodies),
          mDraft.collisions.front());
    }
    if (sounds > 0) {
        text += std::format("In this scene, {} through Master. ",
          sounds == 1 ? std::string("1 sound plays") : std::format("{} sounds play", sounds));
    }
    text += routes;
    if (!layerNames.empty()) {
        text += std::format("Scripts may still use {}. ", joined_names(layerNames));
    }
    if (!groupNames.empty()) {
        text += std::format("Other scenes, prefabs, and scripts may still use {}. ", joined_names(groupNames));
    }
    if (!text.empty()) {
        text.pop_back();
    }
    return text;
}

std::string project_list_sections::question(editor_context &context) const {
    if (!pending()) {
        return {};
    }
    const auto patch = mDraft.patch(mBase);
    std::vector<std::string_view> items = {};
    if (patch.root().contains("layers")) {
        items.push_back("Object Layers");
    }
    if (patch.root().contains("extensions")) {
        items.push_back("Collision Layers and Collides With");
    }
    if (patch.root().contains("audio")) {
        items.push_back("Sound Groups");
    }
    std::string result = std::format("Apply changes to {}?", joined_names(items));
    if (const auto warning = impacts(context); !warning.empty()) {
        result += " " + warning;
    }
    return result;
}

void project_list_sections::actions(editor_context &context, kit::property_section &section) {
    if (!mError.empty()) {
        support::section_note(section, mError, kit::colour_token::ERR);
    }
    if (!pending()) {
        return;
    }
    if (!mReview.empty()) {
        support::section_note(section, mReview, kit::colour_token::BODY_TEXT);
        const auto line = list_line(section);
        if (kit::button("cancel", {.label = "Cancel", .fill = true}, list_part(line, 0, 2))) {
            mReview.clear();
        }
        if (kit::button("confirm", {.label = "Apply Changes", .fill = true}, list_part(line, 1, 2))) {
            (void) apply(context);
        }
        return;
    }
    section.note("Unsaved List Changes");
    const auto line = list_line(section);
    if (kit::button("undo", {.label = "Undo", .fill = true}, list_part(line, 0, 3))) {
        (void) undo();
    }
    if (kit::button("revert", {.label = "Revert", .fill = true}, list_part(line, 1, 3))) {
        discard();
    }
    if (kit::button("apply", {.label = "Apply", .look = kit::button_look::PRIMARY, .fill = true},
          list_part(line, 2, 3))) {
        mReview = impacts(context);
        if (mReview.empty()) {
            (void) apply(context);
        }
    }
}

void project_list_sections::draw_objects(
  kit::property_section &section, const project_lists &shown, project_lists &next
) {
    support::section_note(section, "Find objects by layer in scripts. Clearing a name keeps its number.",
      kit::colour_token::FAINT);
    if (shown.objects.empty()) {
        const kit::property_row row(section, "/layers/#none", {.hint = "Choose Add to name an object layer."});
        kit::label({.text = "None", .colour = kit::colour_token::MUTED}, row.line(0));
    }
    for (usize index = 0; index < shown.objects.size(); ++index) {
        auto &name = next.objects[index];
        if (list_name(section, std::format("/layers/{}", index), std::to_string(index), name,
              name.empty() ? "" : "Remove", std::format("layers[{}]", index))) {
            name.clear();
        }
    }
    if (shown.objects.size() < 32 || std::ranges::find(shown.objects, "") != shown.objects.end()) {
        if (kit::button("add", {.label = "Add", .fill = true}, list_line(section))) {
            const auto hole = std::ranges::find(next.objects, "");
            const usize slot = static_cast<usize>(hole - next.objects.begin());
            auto name = new_list_name("Layer", slot, [&](const auto &candidate) {
                return std::ranges::find(next.objects, candidate) != next.objects.end();
            });
            if (hole != next.objects.end()) {
                *hole = std::move(name);
            } else {
                next.objects.push_back(std::move(name));
            }
        }
    }
}

void project_list_sections::draw_collisions(
  kit::property_section &section, const project_lists &shown, project_lists &next
) {
    support::section_note(section, "Set Collision Layer on a body or character. Changes take effect at the next Play.",
      kit::colour_token::FAINT);
    for (usize index = 0; index < shown.collisions.size(); ++index) {
        auto name = shown.collision_label(index);
        const auto action = index == 0 ? "" : shown.retired[index] ? "Restore" : "Remove";
        if (list_name(section, std::format("collision_{}", index), std::to_string(index), name, action,
              std::format("extensions.physics_layers.names[{}]", index), shown.retired[index])) {
            next.retired.flip(index);
        } else if (!shown.retired[index]) {
            next.collisions[index] = std::move(name);
        }
    }
    if (shown.collisions.size() < 32) {
        if (kit::button("add", {.label = "Add", .fill = true}, list_line(section))) {
            next.collisions.push_back(new_list_name("Layer", shown.collisions.size(), [&](const auto &candidate) {
                return std::ranges::find(next.collisions, candidate) != next.collisions.end();
            }));
        }
    } else if (shown.retired.any()) {
        support::section_note(section, "All 32 slots are in use. Restore a layer.", kit::colour_token::FAINT);
    }
}

void project_list_sections::draw_pairs(const project_lists &shown, project_lists &next, usize pageSize) {
    const auto &tokens = kit::require_kit().tokens();
    const f32 width = kit::available_width();
    std::vector<usize> active = {};
    for (usize index = 0; index < shown.collisions.size(); ++index) {
        if (!shown.retired[index]) {
            active.push_back(index);
        }
    }
    const usize pages = (active.size() + pageSize - 1) / pageSize;
    mPage = std::min(mPage, pages - 1);
    const usize start = mPage * pageSize;
    const usize stop = std::min(active.size(), start + pageSize);
    std::array<std::string, 12> headers = {};
    std::vector<kit::table_column> columns = {{"Layer", {kit::slot_kind::FILL, 0.0f, 1.0f}}};
    for (usize column = start; column < stop; ++column) {
        auto &header = headers[column - start];
        header = std::to_string(active[column]);
        columns.push_back({header, {kit::slot_kind::FIXED, 24.0f}, kit::text_align::CENTRE});
    }
    // The table owns its own scrolling region, immediately below the property section (which restores
    // its host and cursor on destruction). Each column carries a stable slot number, even after a gap.
    const auto height = tokens.px(kit::metric::TABLE_HEADER) +
      static_cast<f32>(std::min<usize>(active.size(), 12)) * tokens.px(kit::metric::TABLE_ROW);
    kit::table_view table("collision_pairs", {.columns = columns, .rows = active.size(), .size = {width, height}});
    while (table.step()) {
        for (usize i = table.first(); i < table.last(); ++i) {
            const auto a = active[i];
            const kit::table_row row(table, i);
            row.text(0, std::format("{} {}", a, shown.collisions[a]));
            for (usize column = start; column < stop; ++column) {
                const auto b = active[column];
                const auto pair = std::format("{} × {}", shown.collisions[a], shown.collisions[b]);
                const bool checked = next.contact(a, b);
                const kit::checkbox_props props = {.checked = checked, .name = pair};
                if (kit::checkbox(std::format("{}_{}", a, b), props, row.cell(1 + column - start))) {
                    next.set_contact(a, b, !checked);
                }
                (void) kit::tooltip(pair);
            }
        }
    }
}

void project_list_sections::draw_groups(
  kit::property_section &section, const project_lists &shown, project_lists &next
) {
    support::section_note(section, "Master is the root. New routes and volumes take effect at the next Play.",
      kit::colour_token::FAINT);
    std::vector<std::string_view> names = {"Master"};
    for (const auto &group : shown.groups) {
        names.push_back(group.name);
    }
    for (usize index = 0; index < shown.groups.size(); ++index) {
        const auto &group = shown.groups[index];
        const auto path = std::format("audio.groups[{}]", index);
        auto name = group.name;
        if (list_name(section, path, "Name", name, "Remove", path + ".name")) {
            next.remove_group(index);
            mDragging = 0;
            break;
        }
        if (name != group.name) {
            next.rename_group(index, name);
        }
        {
            const kit::property_row row(section, path + ".parent", {.label = "Parent"});
            const auto found = std::ranges::find(names, group.parent);
            usize parent = group.parent.empty() ? 0 : static_cast<usize>(found - names.begin());
            if (kit::enum_field("parent", parent, {.names = names}, row.line(0)).committed && parent < names.size()) {
                next.groups[index].parent = parent == 0 ? std::string{} : next.groups[parent - 1].name;
            }
            draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, path + ".parent");
        }
        {
            const kit::property_row row(section, path + ".gain", {.label = "Volume"});
            f64 number = mDragging == index + 1 ? mGain : static_cast<f64>(group.gain);
            const kit::number_field_props props = {.minimum = 0.0, .maximum = 2.0};
            const auto edit = kit::number_field("gain", number, props, row.line(0));
            if (edit.started || edit.changed) {
                mDragging = index + 1;
                mGain = number;
            }
            if (edit.committed || edit.cancelled) {
                mDragging = 0;
                if (edit.committed) {
                    next.groups[index].gain = static_cast<f32>(number);
                }
            }
            draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, path + ".gain");
        }
    }
    if (shown.groups.size() < 31 && kit::button("add", {.label = "Add", .fill = true}, list_line(section))) {
        const auto name = new_list_name("Group", shown.groups.size() + 1, [&](const auto &candidate) {
            return std::ranges::find(next.groups, candidate, &sound_group_row::name) != next.groups.end();
        });
        next.groups.push_back({.name = name});
    }
}

void project_list_sections::draw(editor_context &context, kit::property_grid &grid) {
    const auto &project = *context.project();
    if (mRoot != project.root_directory()) {
        discard();
        mRoot = project.root_directory();
        mPage = 0;
    }
    const bool running = !context.play().is_editing();
    auto shown = mDraft;
    if (running || !pending()) {
        const auto current = project_lists::read(project.description());
        if (!current.has_value()) {
            kit::property_section error(grid, "list_error", {.title = "Project Lists"});
            if (error.open()) {
                support::section_note(error, current.get_error().message(), kit::colour_token::ERR);
            }
            return;
        }
        shown = current.value();
        if (!pending()) {
            mBase = shown;
            mDraft = mBase;
        }
    }

    auto next = shown;
    {
        kit::property_section section(grid, "layers", {.title = "Object Layers"});
        if (section.open()) {
            if (running) {
                section.note(RUNNING_NOTE);
            }
            const kit::disabled_scope locked(running);
            draw_objects(section, shown, next);
        }
    }
    const usize perPage = kit::available_width() >= 480.0f * kit::require_kit().tokens().scale ? 12 : 4;
    bool showPairs = false;
    {
        kit::property_section section(grid, "collision_layers", {.title = "Collision Layers"});
        if (section.open()) {
            showPairs = true;
            if (running) {
                section.note(RUNNING_NOTE);
            }
            {
                const kit::disabled_scope locked(running);
                draw_collisions(section, shown, next);
            }
            const usize count = shown.collisions.size() - shown.retired.count();
            const usize pages = (count + perPage - 1) / perPage;
            mPage = std::min(mPage, pages - 1);
            section.note("Collides With", kit::colour_token::BODY_TEXT);
            if (pages > 1) {
                const auto line = list_line(section);
                if (kit::button("back", {.label = "Previous", .fill = true}, list_part(line, 0, 3))) {
                    mPage = mPage == 0 ? pages - 1 : mPage - 1;
                }
                const auto page = std::format("{} of {}", mPage + 1, pages);
                kit::label({.text = page}, list_part(line, 1, 3));
                if (kit::button("next", {.label = "Next", .fill = true}, list_part(line, 2, 3))) {
                    mPage = (mPage + 1) % pages;
                }
            }
        }
    }
    if (showPairs) {
        const kit::disabled_scope locked(running);
        draw_pairs(shown, next, perPage);
    }
    {
        kit::property_section section(grid, "sound_groups", {.title = "Sound Groups"});
        if (section.open()) {
            if (running) {
                section.note(RUNNING_NOTE);
            }
            const kit::disabled_scope locked(running);
            draw_groups(section, shown, next);
        }
    }
    if (!running) {
        record(std::move(next));
    }
    if (pending() || !mError.empty()) {
        kit::property_section section(grid, "list_changes", {.title = "List Changes"});
        if (section.open()) {
            if (running) {
                support::section_note(section, "Your list changes are waiting until you stop the game.",
                  kit::colour_token::FAINT);
            } else {
                actions(context, section);
            }
        }
    }
}
}
