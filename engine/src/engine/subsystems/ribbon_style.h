#pragma once

#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/core/types.h"

#include <algorithm>

namespace conjure::engine {

    template <typename Settings>
    [[nodiscard]] renderer::ribbon ribbon_style(
      const Settings &settings,
      renderer::renderer &instance
    ) {
        renderer::ribbon strip = {};
        strip.startColour = settings.startColour;
        strip.endColour = settings.endColour;
        if (const auto *material = settings.material.get(); material != nullptr) {
            const auto &desc = material->desc();
            strip.startColour *= desc.baseColourFactor;
            strip.endColour *= desc.baseColourFactor;
            const auto &base = desc.textures[static_cast<usize>(renderer::material_texture::BASE_COLOUR)];
            strip.texture = instance.find_texture(base.id());
        }
        strip.startWidth = std::max(0.0f, settings.startWidth);
        strip.endWidth = std::max(0.0f, settings.endWidth);
        strip.flat = settings.flat;
        strip.roundStart = settings.roundStart;
        strip.roundEnd = settings.roundEnd;
        strip.layer = settings.layer;
        strip.order = settings.order;
        return strip;
    }
}
