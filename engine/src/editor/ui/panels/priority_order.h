#pragma once

#include "conjure/core/platform_detect.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/renderer/render_settings.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui::priorities {

    enum class group : u8 { POST, CAMERAS, SCENE, DRAWING };
    enum class kind : u8 { VOLUME, OVERRIDE, CAMERA, SETTINGS, SPRITE, LINE, TRAIL };

    struct setting {
        std::string_view label = {};
        renderer::render_settings_group layer = renderer::render_settings_group::POST_PROCESS;
        std::string_view field = {};     // the member in the camera or scene group
        std::string_view local = {};     // the volume's flat name and the key in the renderer's blend trace
    };

    [[nodiscard]] std::span<const setting> settings(group selected) noexcept;
    [[nodiscard]] std::string_view component(kind type) noexcept;
    [[nodiscard]] std::string pointer(kind type, setting value);
    [[nodiscard]] std::string override_pointer(kind type, setting value);

    struct entry {
        ecs::entity entity = {};
        core::uuid guid = {};
        kind type = {};
        usize sequence = 0;
        i32 priority = 0;
        bool main = false;
        i16 layer = 0;
        i16 order = 0;
        u64 spriteKey = 0;
        bool screen = false;
        bool winner = false;
        bool excluded = false;
        f32 weight = 1.0f;
        std::string result = {};

        void exclude(std::string_view reason);
    };

    // A snapshot contains identities, never pointers into chunks. The panel holds this order while a field is
    // being dragged. A completed gesture, changed input column or different scene rebuilds it on the next draw.
    class order_list {
        private:
            std::vector<u64> mVersions = {};
            std::vector<u64> mProbe = {};
            std::vector<entry> mRows = {};
            ecs::entity mCamera = {};
            std::string mBlend = {};

        public:
            order_list();
            ~order_list();

        public:
            /// <summary>Refresh when an input changed. Returns true if row values need to be read again.</summary>
            bool refresh(editor_context &context, group selected, usize index);

            [[nodiscard]] std::span<const entry> rows() const noexcept {
                return mRows;
            }

            [[nodiscard]] ecs::entity camera() const noexcept {
                return mCamera;
            }

            [[nodiscard]] std::string_view blend() const noexcept {
                return mBlend;
            }
    };
}

#endif
