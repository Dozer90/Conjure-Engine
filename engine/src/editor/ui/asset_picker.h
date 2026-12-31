#pragma once

#include "editor/ui/asset_pictures.h"

#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/protocol/protocol_message.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::assets {
    class asset_database;
    struct asset_record;
}

namespace conjure::editor::ui {

    // A picker belongs to the workspace. A standalone panel has one of its own. Only an open list holds names.
    class asset_picker final {
        public:
            static constexpr std::string_view TEXTURE = "conjure.renderer.texture";

            static constexpr std::string_view ENVIRONMENT = "conjure.renderer.environment";

            struct target {
                std::string_view type = {};
                bool path = false;             // a setting stores the canonical path instead of the uuid
                bool sky = false;             // the Scene Inspector's environment picture
                bool file = false;             // a file of the project's assets, not a part of one or an engine asset
                u64 revision = 0;              // a material or ordered list's edit generation
                bool separateClear = false;    // the list supplies its own removal button
            };

            enum class change : u8 {
                NONE,
                INPUT,                         // the field's typing and drop path
                PICKED,
                CLEARED
            };

        private:
            struct choice {
                assets::asset_id id = {};
                std::string name = {};
                std::string path = {};
                std::string_view icon = {};
            };

            editor_context *mContext = nullptr;
            const assets::asset_database *mDatabase = nullptr;
            asset_pictures mPictures{picture_user::PICKER};
            assets::asset_id mReveal = {};
            std::vector<choice> mChoices = {};
            std::vector<kit::list_row> mRows = {};
            kit::popup_list_search mSearch = {};
            std::optional<usize> mSelected = {};
            bool mUsed = false;
            u32 mPopup = 0;
            bool mListed = false;
            bool mFocus = false;

        public:
            // Start lazily, once per frame even when several panels ask.
            void begin(editor_context &context);
            [[nodiscard]] assets::asset_id end();

            // 'files' offers only files of the project's assets: no part of one, such as a picture inside a model.
            [[nodiscard]] std::optional<std::string> replacement(
              std::string_view type, std::string_view excluded, const std::optional<kit::rect> &area, bool opening,
              bool files = false
            );

            [[nodiscard]] change draw(
              std::string_view key,
              std::string &value,
              kit::asset_slot_props props,
              const std::optional<kit::rect> &area,
              const target &field
            );

        private:
            void collect(const target &field, const assets::asset_id &held, bool pictures,
              std::string_view excluded = {});
            [[nodiscard]] std::optional<usize> grid(const std::optional<kit::rect> &area, bool sky);
            [[nodiscard]] u64 picture(const assets::asset_id &id);
            [[nodiscard]] bool fits(const assets::asset_record &record, const target &field) const;
    };

}
