#include "conjure/renderer/sprite_sheet.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_set>
#include <utility>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr u32 SHEET_LIMIT = 16384;

    [[nodiscard]] core::error bad_sheet(std::string_view message) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "spriteSheet: {}", message);
    }

    [[nodiscard]] core::result<u32> sheet_number(
      const core::json::value &source,
      std::string_view key,
      u32 fallback,
      u32 minimum,
      u32 maximum,
      std::string_view clip = {}
    ) {
        const auto field = source[key];
        const f64 number = field.is_valid() ? field.as_f64(-1.0) : static_cast<f64>(fallback);
        if (!std::isfinite(number) || number < minimum || number > maximum || number != std::trunc(number)) {
            if (!clip.empty()) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "spriteSheet: clip '{}' needs an integer {} from {} to {}", clip, key, minimum, maximum
                );
            }
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "spriteSheet.{} must be an integer from {} to {}",
              key,
              minimum,
              maximum
            );
        }
        return static_cast<u32>(number);
    }

    [[nodiscard]] bool accept_sheet_name(std::string_view name, std::unordered_set<u64> &seen) {
        if (name.size() > 64 || core::str::trim(name).empty() || !core::str::is_valid_utf8(name)) {
            return false;
        }
        for (const char letter : name) {
            if (static_cast<u8>(letter) < 32 || letter == 127) {
                return false;
            }
        }
        const u64 key = core::hash::fnv1a64(name);
        return key != 0 && seen.insert(key).second;
    }

    [[nodiscard]] core::result<void> check_sheet_name(
      std::string_view kind,
      std::string_view name,
      std::unordered_set<u64> &seen
    ) {
        if (name.size() == 17 && name.front() == '#' &&
          core::str::parse_uint(name.substr(1), 16).has_value()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "spriteSheet: rename {} {} '{}'. Scenes read # followed by 16 hex digits as a hash.",
              kind,
              seen.size() + 1,
              name
            );
        }
        if (!accept_sheet_name(name, seen)) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "spriteSheet: use distinct, nonblank {} names of up to 64 bytes without control characters",
              kind
            );
        }
        return core::result<void>::success();
    }
}

math::vec4 sprite_grid::uv(u32 index, bool linear) const noexcept {
    const u32 left = margin + index % columns * (width + spacing);
    const u32 top = margin + index / columns * (height + spacing);
    const u32 across = margin + columns * width + (columns - 1) * spacing + unusedRight;
    const u32 down = margin + rows * height + (rows - 1) * spacing + unusedBottom;
    const f32 inset = linear ? 0.5f : 0.0f;
    const math::vec4 pixels = math::vec4(left, top, left + width, top + height);
    return (pixels + math::vec4(inset, inset, -inset, -inset)) / math::vec4(across, down, across, down);
}

core::result<sprite_grid> sprite_sheet::layout(u32 width, u32 height) const {
    if (x == 0 || y == 0 || x > SHEET_LIMIT || y > SHEET_LIMIT || width > SHEET_LIMIT || height > SHEET_LIMIT ||
      margin > SHEET_LIMIT || spacing > SHEET_LIMIT || width == 0 || height == 0) {
        return bad_sheet("dimensions out of range");
    }
    sprite_grid cut = {};
    if (cellSize) {
        if (width < margin + x || height < margin + y) {
            return bad_sheet("no whole cell fits after the margin");
        }
        cut.margin = margin;
        cut.spacing = spacing;
        cut.width = x;
        cut.height = y;
        cut.columns = 1 + (width - margin - x) / (x + spacing);
        cut.rows = 1 + (height - margin - y) / (y + spacing);
        cut.unusedRight = width - margin - x - (cut.columns - 1) * (x + spacing);
        cut.unusedBottom = height - margin - y - (cut.rows - 1) * (y + spacing);
    } else {
        if (width % x != 0 || height % y != 0) {
            return bad_sheet("the grid must divide the picture exactly");
        }
        cut.columns = x;
        cut.rows = y;
        cut.width = width / x;
        cut.height = height / y;
    }
    const u32 count = cut.columns * cut.rows;
    if (count > MAX_FRAMES) {
        return bad_sheet("a sheet can have at most 4096 frames");
    }
    if (!names.empty() && names.size() != count) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT, "spriteSheet: {} frame names for {} frames", names.size(), count
        );
    }
    for (const auto &clip : clips) {
        if (clip.last > count) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "spriteSheet: clip '{}' ends at frame {}, but the picture has {} frames", clip.name, clip.last, count
            );
        }
    }
    return cut;
}

core::result<sprite_sheet> sprite_sheet::from_json(const core::json::value &source) {
    if (!source.is_object()) {
        return bad_sheet("expected an object");
    }
    for (const auto &member : source.members()) {
        const auto key = member.key;
        if (key != "mode" && key != "x" && key != "y" && key != "margin" && key != "spacing" &&
          key != "names" && key != "clips") {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "spriteSheet: unknown setting '{}'", key);
        }
    }
    sprite_sheet sheet = {};
    if (source.contains("mode")) {
        const auto mode = source["mode"].as_string();
        if (mode != "grid" && mode != "cell") {
            return bad_sheet("mode must be grid or cell");
        }
        sheet.cellSize = mode == "cell";
    }
    CONJURE_TRY_ASSIGN(sheet.x, sheet_number(source, "x", 1, 1, SHEET_LIMIT));
    CONJURE_TRY_ASSIGN(sheet.y, sheet_number(source, "y", 1, 1, SHEET_LIMIT));
    CONJURE_TRY_ASSIGN(sheet.margin, sheet_number(source, "margin", 0, 0, SHEET_LIMIT));
    CONJURE_TRY_ASSIGN(sheet.spacing, sheet_number(source, "spacing", 0, 0, SHEET_LIMIT));
    if (!sheet.cellSize && (sheet.margin != 0 || sheet.spacing != 0)) {
        return bad_sheet("margin and spacing need mode cell; send null to remove them");
    }
    std::unordered_set<u64> seen = {};
    if (const auto list = source["names"]; list.is_valid()) {
        if (!list.is_array() || list.size() == 0 || list.size() > MAX_FRAMES) {
            return bad_sheet("names must be an array of 1 to 4096 frame names");
        }
        for (const auto entry : list) {
            const auto name = entry.as_string();
            CONJURE_TRY(check_sheet_name("frame", name, seen));
            sheet.names.emplace_back(name);
        }
    }
    seen.clear();
    if (const auto list = source["clips"]; list.is_valid()) {
        if (!list.is_array() || list.size() > MAX_CLIPS) {
            return bad_sheet("clips must be an array of up to 128 clips");
        }
        for (const auto entry : list) {
            const auto name = entry["name"].as_string();
            CONJURE_TRY(check_sheet_name("clip", name, seen));
            for (const auto &member : entry.members()) {
                if (member.key != "name" && member.key != "first" && member.key != "last" && member.key != "fps") {
                    return bad_sheet("unknown clip setting");
                }
            }
            sprite_clip clip = {.name = std::string(name)};
            CONJURE_TRY_ASSIGN(clip.first, sheet_number(entry, "first", 0, 1, MAX_FRAMES, name));
            CONJURE_TRY_ASSIGN(clip.last, sheet_number(entry, "last", 0, clip.first, MAX_FRAMES, name));
            CONJURE_TRY_ASSIGN(clip.fps, sheet_number(entry, "fps", 12, 1, 120, name));
            sheet.clips.push_back(std::move(clip));
        }
    }
    if (!sheet.cellSize) {
        CONJURE_TRY(sheet.layout(sheet.x, sheet.y));
    }
    return sheet;
}

void sprite_sheet::to_json(core::json::writer &out) const {
    out.begin_object();
    out.key("mode");
    out.value(cellSize ? "cell" : "grid");
    out.key("x");
    out.value(x);
    out.key("y");
    out.value(y);
    if (cellSize) {
        out.key("margin");
        out.value(margin);
        out.key("spacing");
        out.value(spacing);
    }
    if (!names.empty()) {
        out.key("names");
        out.begin_array();
        for (const auto &frame : names) {
            out.value(frame);
        }
        out.end_array();
    }
    out.key("clips");
    out.begin_array();
    for (const auto &clip : clips) {
        out.begin_object();
        out.key("name");
        out.value(clip.name);
        out.key("first");
        out.value(clip.first);
        out.key("last");
        out.value(clip.last);
        out.key("fps");
        out.value(clip.fps);
        out.end_object();
    }
    out.end_array();
    out.end_object();
}
