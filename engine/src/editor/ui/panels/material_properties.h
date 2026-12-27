#pragma once

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace conjure::editor::ui {

    struct material_read;
    struct material_map;
    class import_changes;
    class asset_picker;

    // One Properties panel has one active material gesture. All drawing uses the same UUID.
    class material_properties {
        private:
            assets::asset_record mFile = {};
            std::filesystem::path mProject = {};
            u64 mAttempt = 0;
            u64 mSession = 0;
            bool mEditing = true;
            bool mPreview = false;
            bool mVisited = false;
            std::shared_ptr<material_read> mRead = {};
            std::shared_ptr<material_read> mPending = {};
            core::json::document mDefaults = {};
            core::json::document mHeld = {};
            std::string mField = {};
            std::string_view mHeldForm = {};   // a stable id from COLOUR_FORMS during an edit
            std::string mProblem = {};
            std::array<std::shared_ptr<material_map>, 3> mMaps = {};
            assets::asset_id mFix = {};
            std::string mFixPath = {};

        public:
            material_properties();
            ~material_properties();

        public:
            void update(editor_context &context, assets::asset_id shown);
            void cancel(editor_context &context);
            [[nodiscard]] bool active(assets::asset_id shown) const;
            void draw(
              editor_context &context,
              asset_picker &picker,
              kit::property_grid &grid,
              const assets::asset_record &file,
              u64 attempt,
              const import_changes &changes,
              bool editable
            );
            [[nodiscard]] assets::asset_id take_fix();
            [[nodiscard]] bool can_copy(const assets::asset_record &part) const;
            [[nodiscard]] assets::asset_id copy(editor_context &context);
            void fix(editor_context &context, const import_changes &changes, assets::asset_id texture);
            [[nodiscard]] const std::string &problem() const noexcept {
                return mProblem;
            }

        private:
            void load(editor_context &context, const assets::asset_record &file);
            void finish_preview(editor_context &context);
            void row(
              editor_context &context,
              kit::property_section &section,
              std::string_view key,
              std::string_view title,
              std::string_view help,
              bool editable
            );
            void commit(
              editor_context &context,
              std::string_view key,
              std::string_view title,
              const core::json::document &value
            );
            void texture(
              editor_context &context,
              asset_picker &picker,
              kit::property_section &section,
              std::string_view key,
              std::string_view title,
              std::string_view help,
              bool editable
            );
            void map_warning(
              editor_context &context,
              kit::property_section &section,
              usize index,
              const import_changes &changes,
              bool editable
            );
    };
}

#endif
