#include "editor/ui/panels/asset_parts.h"

#include "conjure/core/uuid.h"

#include <algorithm>
#include <format>
#include <optional>
#include <tuple>

namespace conjure::editor::ui {

    namespace {
        /// <summary>
        /// True when 'subPath' lies below one of 'sorted', the sub paths in the order of their bytes.
        /// </summary>
        [[nodiscard]] bool inside_another(std::string_view subPath, std::span<const std::string_view> sorted) {
            for (usize slash = subPath.find('/'); slash != std::string_view::npos;
                 slash = subPath.find('/', slash + 1)) {
                if (std::ranges::binary_search(sorted, subPath.substr(0, slash))) {
                    return true;
                }
            }
            return false;
        }
    }

    std::vector<asset_part> parts_of_asset(
      std::span<const assets::asset_record> records,
      const assets::asset_id &holder,
      assets::asset_type_id type
    ) {
        std::vector<const assets::asset_record *> held = {};
        std::vector<std::string_view> paths = {};
        for (const assets::asset_record &record : records) {
            if (record.is_sub_asset() && record.parentId == holder && record.type == type) {
                held.push_back(&record);
                paths.push_back(record.subPath);
            }
        }
        std::ranges::sort(paths);
        std::erase_if(held, [&paths](const assets::asset_record *record) {
            return inside_another(record->subPath, paths);
        });
        // An importer numbers what a file holds ("mesh/2" before "mesh/10"): the shorter number is the smaller one.
        std::ranges::sort(held, {}, [](const assets::asset_record *record) {
            return std::tuple(record->subPath.size(), std::string_view(record->subPath));
        });
        std::vector<asset_part> parts = {};
        parts.reserve(held.size());
        for (usize index = 0; index < held.size(); ++index) {
            const std::string &name = held[index]->displayName;
            const auto before = held.begin() + static_cast<isize>(index);
            const auto same = std::count_if(held.begin(), before, [&name](const assets::asset_record *earlier) {
                return earlier->displayName == name;
            });
            parts.push_back({
              .guid = held[index]->id.to_string(),
              .name = same > 0 ? std::format("{} ({})", name, same + 1) : name,
            });
        }
        return parts;
    }

    asset_part_cache::asset_part_cache() = default;

    asset_part_cache::~asset_part_cache() = default;

    std::span<const asset_part> asset_part_cache::find(
      const assets::asset_database *database,
      std::string_view holder,
      std::string_view type
    ) {
        if (database == nullptr) {
            return {};
        }
        const u64 revision = database->revision();
        if (database != mDatabase || revision != mRevision || holder != mHolder || type != mType) {
            mDatabase = database;
            mRevision = revision;
            mHolder.assign(holder);
            mType.assign(type);
            mParts.clear();
            const std::optional<core::uuid> id = core::uuid::parse(holder);
            const assets::asset_type_desc *known = database->types().find(type);
            if (id.has_value() && known != nullptr) {
                mParts = parts_of_asset(database->records(), *id, known->id);
            }
        }
        return mParts;
    }
}
