#pragma once

#include "conjure/editor/ui/property_drawer.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"

#include "conjure/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The assets of one type inside another asset, for a slot a model is dropped on (#431): a mesh slot takes the model's
// mesh, or offers the ones it has.

namespace conjure::editor::ui {

    /// <summary>
    /// The assets of the type 'type' that 'holder' holds among 'records', each with its name, in the order of its file.
    /// A piece of another one of them (a sub path below its own, "mesh/0/part/1" of "mesh/0") is left out: the whole is
    /// what a person means. Two of one name are told apart by a number ("Wheel", "Wheel (2)"). Pure.
    /// </summary>
    [[nodiscard]] std::vector<asset_part> parts_of_asset(
      std::span<const assets::asset_record> records,
      const assets::asset_id &holder,
      assets::asset_type_id type
    );

    /// <summary>
    /// The parts of the asset asked for last, kept until the asset database changes: a drag asks every frame, and the
    /// database lists its records only as a copy of all of them.
    /// </summary>
    class asset_part_cache final {
        private:
            const assets::asset_database *mDatabase = nullptr;
            std::string mHolder = "";
            std::string mType = "";
            u64 mRevision = 0;
            std::vector<asset_part> mParts = {};

        public:
            asset_part_cache();
            ~asset_part_cache();

            asset_part_cache(const asset_part_cache &) = delete;
            asset_part_cache &operator=(const asset_part_cache &) = delete;

            /// <summary>
            /// The parts of the type registered as 'type' of the asset with the guid 'holder' (parts_of_asset); none
            /// without a database or for a guid or a type it does not know. Valid until the next call.
            /// </summary>
            [[nodiscard]] std::span<const asset_part> find(
              const assets::asset_database *database,
              std::string_view holder,
              std::string_view type
            );
    };
}
