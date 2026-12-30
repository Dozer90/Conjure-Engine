#include "conjure/renderer/components.h"

#include "conjure/renderer/sprite_sheet.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/hash.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    // Cache a one-based index (zero means unresolved, until a clip or frame is synced).
    constexpr u32 NO_SPRITE = sprite_sheet::MAX_FRAMES + 1;
    constexpr u32 NO_SHEET = NO_SPRITE + 1;
    constexpr u32 NO_NAME = NO_SHEET + 1;
    constexpr u32 LOAD_FAILED = NO_NAME + 1;
    constexpr u32 NOT_LOADED = LOAD_FAILED + 1;

    [[nodiscard]] u64 name_key(core::string_id name) noexcept {
        return name.hash() == core::hash::fnv1a64(std::string_view{}) ? 0 : name.hash();
    }

    [[nodiscard]] u32 shown_cell(const sprite_playback &clock) noexcept {
        return clock.usingClip ? clock.first - 1 + static_cast<u32>(clock.cursor) : clock.index - 1;
    }

    // apply_sheet already interned every spelling, including generated names. Keep only the key
    // across a hot reload, and leave the name table lookup to the scripts that ask.
    [[nodiscard]] core::string_id cell_name(const sprite_sheet &sheet, const sprite_playback &clock) noexcept {
        return core::string_id::from_hash(core::hash::fnv1a64(sheet.names[shown_cell(clock)]));
    }

    [[nodiscard]] math::vec4 cell_uv(
      const texture_asset &texture, const sprite_component &sprite, u32 cell
    ) noexcept {
        math::vec4 rect = texture.grid()->uv(cell, texture.filter() != sampler_filter::POINT);
        if (sprite.uvRect.x > sprite.uvRect.z) {
            std::swap(rect.x, rect.z);
        }
        if (sprite.uvRect.y > sprite.uvRect.w) {
            std::swap(rect.y, rect.w);
        }
        return rect;
    }
}

math::vec4 sprite_animation_component::authored_uv(const sprite_component &sprite) const noexcept {
    const texture_asset *texture = sprite.texture.get();
    if (texture == nullptr || texture->sheet() == nullptr) {
        return sprite.uvRect;
    }
    const bool animate = name_key(clip) != 0;
    const u64 key = name_key(animate ? clip : frame);
    const u32 index = key == 0 ? 1 : texture->sheet_index(key, animate);
    if (index == 0) {
        return sprite.uvRect;
    }
    const u32 cell = animate ? texture->sheet()->clips[index - 1].first - 1 : index - 1;
    return cell_uv(*texture, sprite, cell);
}

std::string_view sprite_playback::play(
  const sprite_animation_component &data, const sprite_component &sprite, core::string_id name, bool restart
) noexcept {
    const u64 key = name_key(name);
    if (key == 0) {
        return "Choose a clip name.";
    }
    if (sprite.texture.id().is_null()) {
        return "Choose a picture for the Sprite.";
    }
    const texture_asset *texture = sprite.texture.get();
    if (texture != nullptr) {
        if (texture->sheet() == nullptr) {
            return "The picture has no sprite sheet.";
        }
        const bool current = usingClip && index != 0 && index <= sprite_sheet::MAX_CLIPS && selected == key &&
          version == sprite.texture.version() && textureKey == sprite.texture.id().hash();
        if (!current && texture->sheet_index(key, true) == 0) {
            return "No such clip on this picture.";
        }
    } else if (sprite.texture.state() == assets::asset_state::FAILED) {
        return "The picture failed to load.";
    }

    // Only the final request before sync determines a change of clip. An intervening request
    // for another name must not reset the cursor of the clip still on screen.
    restartRequested = restart || stopped || !playing || (requested == key && restartRequested);
    authored = name_key(data.clip);
    requested = key;
    stopped = false;
    return {};
}

void sprite_playback::stop(const sprite_animation_component &data) noexcept {
    if (stopped && requested == 0 && authored == name_key(data.clip)) {
        return;
    }
    authored = name_key(data.clip);
    requested = 0;
    stopped = true;
    restartRequested = false;
    index = 0;
}

bool sprite_playback::is_playing(const sprite_animation_component &data) const noexcept {
    const u64 key = name_key(data.clip);
    if (authored != key) {
        return key != 0;
    }
    // Stop changes the displayed pose and the last sync's answer together.
    // Before sync, index can still name a still frame or a previous lookup failure.
    const bool starting = index == 0 || restartRequested;
    return playing || (!stopped && starting && (requested != 0 || key != 0));
}

std::string_view sprite_playback::advance(
  const sprite_animation_component &data, const sprite_component *sprite, f32 delta, u64 syncNumber
) noexcept {
    lastSync = syncNumber == 0 ? lastSync + 1 : syncNumber;
    enteredThisSync = 0;
    const u64 clip = name_key(data.clip);
    if (authored != clip) {
        authored = clip;
        requested = 0;
        stopped = false;
        restartRequested = false;
    }
    const bool restart = std::exchange(restartRequested, false);
    const u64 wanted = requested != 0 ? requested : clip;
    const bool animate = !stopped && wanted != 0;
    const u64 key = animate ? wanted : name_key(data.frame);
    const u64 picture = sprite != nullptr ? sprite->texture.id().hash() : 0;
    const u32 revision = sprite != nullptr ? sprite->texture.version() : 0;
    const bool changed = key != selected || usingClip != animate || textureKey != picture;
    const bool reloaded = version != revision;
    if (changed || reloaded) {
        selected = key;
        usingClip = animate;
        textureKey = picture;
        version = revision;
        if (changed) {
            index = 0;
        }
    }

    const texture_asset *texture = sprite != nullptr ? sprite->texture.get() : nullptr;
    const sprite_sheet *sheet = texture != nullptr ? texture->sheet() : nullptr;
    if (sheet == nullptr) {
        shownName = {};
        playing = false;
        const bool unpublished = sprite != nullptr && texture == nullptr && !sprite->texture.id().is_null();
        const auto state = unpublished ? sprite->texture.state() : assets::asset_state::UNLOADED;
        if (state == assets::asset_state::QUEUED || state == assets::asset_state::LOADING ||
          state == assets::asset_state::FINALISING || state == assets::asset_state::RELOADING) {
            index = 0;
            return {};
        }
        const u32 missingPicture = state == assets::asset_state::FAILED ? LOAD_FAILED : NOT_LOADED;
        const u32 missing = sprite == nullptr ? NO_SPRITE : (unpublished ? missingPicture : NO_SHEET);
        if (index == missing) {
            return {};
        }
        index = missing;
        if (unpublished) {
            return missing == LOAD_FAILED ? "The picture failed to load." : "The picture is not loaded.";
        }
        return sprite == nullptr ? "Add a Sprite to this object." : "Choose a picture with a sprite sheet.";
    }
    if (restart) {
        index = 0;
    }
    if (index == 0 || reloaded || (index > sprite_sheet::MAX_FRAMES && index != NO_NAME)) {
        const bool wasClip = animate && index > 0 && index <= sprite_sheet::MAX_CLIPS;
        index = !animate && key == 0 ? 1 : texture->sheet_index(key, animate);
        if (index == 0) {
            index = NO_NAME;
            shownName = {};
            playing = false;
            return animate ? "Clip missing from the sprite sheet." : "Frame missing from the sprite sheet.";
        }
        if (!animate) {
            shownName = cell_name(*sheet, *this);
            entries = 0;
            runStart = 0;
            playing = false;
            return {};
        }
        const sprite_clip &range = sheet->clips[index - 1];
        fps = range.fps;
        if (!wasClip || first != range.first || last != range.last) {
            first = range.first;
            last = range.last;
            cursor = 0.0;
            playing = true;
            shownName = cell_name(*sheet, *this);
            runStart = lastSync;
            entries = 1;
            enteredThisSync = 1;
            return {};   // the first picture must be drawn even on a long frame
        }
        shownName = cell_name(*sheet, *this);
    }
    if (!animate || index > sheet->clips.size()) {
        return {};
    }
    if (data.loop) {
        playing = true;
    }
    if (!playing || !std::isfinite(delta) || delta <= 0.0f || !std::isfinite(data.speed) || data.speed <= 0.0f) {
        return {};
    }
    const f64 count = static_cast<f64>(last - first + 1);
    const auto before = static_cast<u32>(cursor);
    cursor += static_cast<f64>(delta) * static_cast<f64>(std::min(data.speed, 16.0f)) * static_cast<f64>(fps);
    // Count whole boundaries before wrapping. A non-looping clip enters its last pose just
    // once, even if the tick that reaches it would also take us past its end.
    const f64 crossed = (data.loop ? cursor : std::min(cursor, count - 1.0)) - static_cast<f64>(before);
    constexpr u64 MAX_ENTRIES = std::numeric_limits<u64>::max();
    enteredThisSync = crossed >= static_cast<f64>(MAX_ENTRIES) ? MAX_ENTRIES : static_cast<u64>(crossed);
    entries += enteredThisSync;
    if (cursor >= count) {
        if (data.loop) {
            cursor = std::fmod(cursor, count);
        } else {
            cursor = count - 1.0;
            playing = false;
        }
    }
    if (static_cast<u32>(cursor) != before) {
        shownName = cell_name(*sheet, *this);
    }
    return {};
}

f64 sprite_playback::position() const noexcept {
    if (!usingClip || shownName.is_null()) {
        return 0.0;
    }
    return (playing ? cursor : static_cast<f64>(last - first + 1)) / static_cast<f64>(fps);
}

math::vec4 sprite_playback::uv(const sprite_component &sprite) const noexcept {
    if (index == 0 || index > sprite_sheet::MAX_FRAMES || version != sprite.texture.version()
      || textureKey != sprite.texture.id().hash()) {
        return sprite.uvRect;
    }
    const texture_asset *texture = sprite.texture.get();
    if (texture == nullptr || texture->sheet() == nullptr) {
        return sprite.uvRect;
    }
    if (usingClip && index > texture->sheet()->clips.size()) {
        return sprite.uvRect;
    }
    return cell_uv(*texture, sprite, shown_cell(*this));
}
