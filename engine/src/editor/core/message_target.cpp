#include "editor/core/message_target.h"

#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <system_error>
#include <vector>

namespace conjure::editor {

    namespace {
        constexpr std::string_view LABEL_START = "entity ";
        constexpr std::string_view ASSETS_FOLDER = "assets/";
        constexpr std::string_view ASSETS_SCHEME = "assets://";
        constexpr std::string_view NOT_IN_SCENE = "Not in this scene";

        struct text_label {
            ecs::entity entity = ecs::NULL_ENTITY;
            std::string_view rest = {};             // from the name on: a name can hold a closing bracket
        };

        /// <summary>
        /// Reads "2:1 (" at the front of 'text'.
        /// </summary>
        [[nodiscard]] std::optional<text_label> read_label(std::string_view text) noexcept {
            const char *const end = text.data() + text.size();
            text_label label = {};
            const auto index = std::from_chars(text.data(), end, label.entity.index);
            if (index.ec != std::errc{} || index.ptr == end || *index.ptr != ':') {
                return std::nullopt;
            }
            const auto generation = std::from_chars(index.ptr + 1, end, label.entity.generation);
            if (generation.ec != std::errc{}) {
                return std::nullopt;
            }
            label.rest = std::string_view(generation.ptr, static_cast<usize>(end - generation.ptr));
            if (!label.rest.starts_with(" (")) {
                return std::nullopt;
            }
            label.rest.remove_prefix(2);
            return label;
        }

        /// <summary>
        /// The objects whose name 'rest' begins with, up to a closing bracket. A name can hold brackets itself, so the
        /// longest name that the scene has counts.
        /// </summary>
        [[nodiscard]] std::vector<ecs::entity> find_named(const scene::scene &scene, std::string_view rest) {
            constexpr usize LONGEST = 256;
            rest = rest.substr(0, LONGEST);
            std::vector<ecs::entity> named = {};
            constexpr usize NONE = std::string_view::npos;
            for (usize end = rest.rfind(')'); end != NONE && end > 0; end = rest.rfind(')', end - 1)) {
                scene.find_by_name(core::string_id(rest.substr(0, end)), named);
                if (!named.empty()) {
                    break;
                }
            }
            return named;
        }

        /// <summary>
        /// The object a label in the text names; its 'missing' is set when the scene has none of that name.
        /// </summary>
        [[nodiscard]] message_target find_labelled(const scene::scene &scene, std::string_view text) {
            message_target target = {};
            for (usize at = text.find(LABEL_START); at != std::string_view::npos; at = text.find(LABEL_START, at + 1)) {
                const auto label = read_label(text.substr(at + LABEL_START.size()));
                if (!label.has_value()) {
                    continue;
                }
                if (scene.world().is_alive(label->entity)) {
                    const core::string_id name = scene.name_of(label->entity);
                    const bool same = !name.view().empty() && label->rest.starts_with(name.view()) &&
                      label->rest.substr(name.view().size()).starts_with(')');
                    if (const auto id = scene.guid_of(label->entity); same && id.has_value()) {
                        return {.object = *id};
                    }
                }
                const std::vector<ecs::entity> named = find_named(scene, label->rest);
                if (named.size() == 1) {
                    if (const auto id = scene.guid_of(named.front()); id.has_value()) {
                        return {.object = *id};
                    }
                }
                if (named.empty()) {
                    target.missing = NOT_IN_SCENE;
                }
            }
            return target;
        }

        /// <summary>
        /// Whether the project has 'place' (a path from "assets") as a file or folder that Assets shows.
        /// </summary>
        [[nodiscard]] bool is_in_assets(const assets::asset_database &database, std::string_view place) {
            const std::string_view inside = place.substr(ASSETS_FOLDER.size());
            if (const auto id = database.find_by_path(std::format("{}{}", ASSETS_SCHEME, inside)); id.has_value()) {
                // Assets keeps the row of a file that went, but not a script's.
                return !inside.ends_with(".cs") ||
                  database.status_of(*id) != assets::asset_record_status::MISSING_SOURCE;
            }
            const auto mount = std::ranges::find(database.mounts(), "assets", &assets::asset_mount::name);
            if (mount == database.mounts().end() || mount->fileSystem == nullptr) {
                return false;
            }
            const auto stat = mount->fileSystem->stat(core::vfs::path_utils::join(mount->rootPath, inside));
            return stat.has_value() && stat.value().isDirectory;
        }

        /// <summary>
        /// The longest front of 'place' (a path from "assets") that is a file or folder there, or "". A path ends at a
        /// quote or a line's end at the latest, and can have a place in the file or the rest of a sentence after it.
        /// </summary>
        [[nodiscard]] std::string_view find_file(const assets::asset_database &database, std::string_view place) {
            constexpr usize LONGEST = 512;
            constexpr std::string_view BREAKS = " ,;:#()[]{}";
            place = place.substr(0, std::min(place.find_first_of("\r\n\t'\"`<>|*?"), LONGEST));
            while (place.size() > ASSETS_FOLDER.size()) {
                if (is_in_assets(database, place)) {
                    return place;
                }
                const usize cut = place.find_last_of(BREAKS);
                if (const char last = place.back(); last == '.' || last == '/') {
                    place.remove_suffix(1);
                } else if (cut == std::string_view::npos || cut < ASSETS_FOLDER.size()) {
                    break;
                } else {
                    place = place.substr(0, cut);
                }
            }
            return {};
        }
    }

    message_target find_message_target(
      editor_context &context,
      std::string_view text,
      const core::log_subject &subject
    ) {
        message_target target = {};
        if (!subject.object.is_null()) {
            if (context.has_scene() && !context.scene().find_guid(subject.object).is_null()) {
                target.object = subject.object;
            } else {
                target.missing = NOT_IN_SCENE;
            }
            return target;
        }
        if (context.has_scene()) {
            target = find_labelled(context.scene(), text);
            if (target.found()) {
                return target;
            }
        }
        const assets::asset_database *const database = context.asset_database();
        if (database == nullptr) {
            return target;
        }
        // The compiler writes a path with the system's own separators, and an asset's own begins with "assets://".
        std::string line(text);
        std::ranges::replace(line, '\\', '/');
        for (usize at = line.find(ASSETS_SCHEME); at != std::string::npos; at = line.find(ASSETS_SCHEME, at)) {
            line.replace(at, ASSETS_SCHEME.size(), ASSETS_FOLDER);
        }
        const std::string_view all = line;
        for (usize at = all.find(ASSETS_FOLDER); at != std::string_view::npos; at = all.find(ASSETS_FOLDER, at + 1)) {
            constexpr std::string_view BEFORE = " /'\"`([<\n\t";
            constexpr std::string_view AFTER = " .,;:'\"`)]>\r\n\t";
            const usize inside = at + ASSETS_FOLDER.size();
            const bool begins = at == 0 || BEFORE.find(all[at - 1]) != std::string_view::npos;
            if (!begins || inside >= all.size() || AFTER.find(all[inside]) != std::string_view::npos) {
                continue;                           // part of another name, or the assets folder itself
            }
            if (const std::string_view file = find_file(*database, all.substr(at)); !file.empty()) {
                return {.path = std::string(file)};
            }
            if (target.missing.empty()) {
                target.missing = "Not in Assets";
            }
        }
        return target;
    }
}
