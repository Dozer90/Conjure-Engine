#pragma once

#include "conjure/renderer/components.h"

// The game and the editor's Priority List compare the same keys. These are also used when explaining a
// disabled row, which never enters the extraction's candidate set.
namespace conjure::renderer {

    [[nodiscard]] constexpr bool prefer_camera(bool main, i32 priority, bool bestMain, i32 bestPriority) noexcept {
        return (main && !bestMain) || (main == bestMain && priority > bestPriority);
    }

    [[nodiscard]] constexpr u32 sprite_texture_key(u64 hash) noexcept {
        return static_cast<u32>(hash ^ (hash >> 32)) & 0x7FFF'FFFFu;
    }

    [[nodiscard]] constexpr bool ribbon_before_sprite(i16 layer, i16 order, i16 spriteLayer, i16 spriteOrder) noexcept {
        return layer != spriteLayer ? layer < spriteLayer : order < spriteOrder;
    }

    /// <summary>
    /// Whether a scene component competes for a group.
    /// </summary>
    [[nodiscard]] inline bool overrides_group(const render_settings_component &component, usize group) noexcept {
        switch (static_cast<render_settings_group>(group)) {
            case render_settings_group::POST_PROCESS: {
                return component.overridePostProcess;
            }
            case render_settings_group::SHADOWS: {
                return component.overrideShadows;
            }
            case render_settings_group::SSAO: {
                return component.overrideSsao;
            }
            case render_settings_group::ANTI_ALIASING: {
                return component.overrideAntiAliasing;
            }
            case render_settings_group::COUNT: {
                return false;
            }
        }
        return false;
    }

    /// <summary>
    /// The tie-break between two candidates of equal priority: the lower guid first, candidates without a
    /// guid after every candidate that has one, then the lower entity index.
    /// </summary>
    [[nodiscard]] inline bool wins_tie(
      const scene_settings_candidate &left,
      const scene_settings_candidate &right
    ) noexcept {
        const bool leftHasGuid = !left.guid.is_null();
        const bool rightHasGuid = !right.guid.is_null();
        if (leftHasGuid != rightHasGuid) {
            return leftHasGuid;
        }
        if (leftHasGuid && left.guid != right.guid) {
            return left.guid < right.guid;
        }
        return left.entityIndex < right.entityIndex;
    }
}
