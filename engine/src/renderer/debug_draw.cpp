#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/log_category.h"

#include "renderer/debug_font.h"

#include "conjure/core/platform_detect.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr math::vec4 AXIS_X_COLOUR = math::vec4(1.0f, 0.1f, 0.1f, 1.0f);
    constexpr math::vec4 AXIS_Y_COLOUR = math::vec4(0.1f, 1.0f, 0.1f, 1.0f);
    constexpr math::vec4 AXIS_Z_COLOUR = math::vec4(0.1f, 0.3f, 1.0f, 1.0f);

    /// <summary>
    /// The pairs of corner indices (aabb::corners order) that make the twelve box edges.
    /// </summary>
    constexpr std::array<std::pair<u32, u32>, 12> BOX_EDGES = {{
      {0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
    }};

    /// <summary>
    /// The pairs of frustum::corners indices (near 0..3, far 4..7, each bottom-left, bottom-right,
    /// top-right, top-left) that make the twelve frustum edges.
    /// </summary>
    constexpr std::array<std::pair<u32, u32>, 12> FRUSTUM_EDGES = {{
      {0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
    }};

    [[nodiscard]] u8 to_unorm8(f32 value) noexcept {
        return static_cast<u8>(std::lround(math::saturate(value) * 255.0f));
    }

    /// <summary>
    /// True when text can be expanded against the view: its picture has a positive finite height.
    /// </summary>
    [[nodiscard]] bool has_text_view(const debug_text_view &view) noexcept {
        return std::isfinite(view.viewportHeightPixels) && view.viewportHeightPixels > 0.0f;
    }

    /// <summary>
    /// The view's UI scale, or 1 when it is not a positive finite number.
    /// </summary>
    [[nodiscard]] f32 text_ui_scale(const debug_text_view &view) noexcept {
        if (!std::isfinite(view.uiScale) || !(view.uiScale > 0.0f)) {
            return 1.0f;
        }
        return view.uiScale;
    }

    /// <summary>
    /// The world size of one framebuffer pixel at 'anchor' seen through the view: 2 d tan(fov / 2) / H at the
    /// view depth d for a perspective camera, orthographicHeight / H for an orthographic one. 0 when the anchor
    /// is at or behind a perspective camera's eye, or when the camera gives no positive finite size.
    /// </summary>
    [[nodiscard]] f32 world_per_pixel(const debug_text_view &view, const math::vec3 &anchor) noexcept {
        const camera &lens = view.cameraData;
        f32 size = 0.0f;
        if (lens.projection == projection_type::ORTHOGRAPHIC) {
            size = lens.orthographicHeight / view.viewportHeightPixels;
        } else {
            const math::vec3 eye = math::vec3(view.worldFromView[3]);
            const math::vec3 backAxis = math::vec3(view.worldFromView[2]);
            const math::vec3 back = math::safe_normalize(backAxis, math::vec3(0.0f, 0.0f, 1.0f));
            const f32 depth = glm::dot(eye - anchor, back);
            if (!(depth > 0.0f)) {
                return 0.0f;
            }
            size = 2.0f * depth * std::tan(lens.verticalFovRadians * 0.5f) / view.viewportHeightPixels;
        }
        if (!std::isfinite(size) || !(size > 0.0f)) {
            return 0.0f;
        }
        return size;
    }

    /// <summary>
    /// Code points on the line of 'text' that starts at 'offset': up to the next line feed or the end.
    /// </summary>
    [[nodiscard]] u32 line_glyph_count(std::string_view text, usize offset) noexcept {
        u32 count = 0;
        while (offset < text.size() && text[offset] != '\n') {
            CONJURE_UNUSED(next_utf8_code_point(text, offset));
            ++count;
        }
        return count;
    }

    /// <summary>
    /// The bytes of a text record in its arena.
    /// </summary>
    [[nodiscard]] std::string_view arena_text(const std::vector<char> &arena, u32 offset, u32 length) noexcept {
        return std::string_view(arena.data() + offset, length);
    }
}

u32 conjure::renderer::pack_debug_colour(const math::vec4 &colour) noexcept {
    return static_cast<u32>(to_unorm8(colour.x)) | (static_cast<u32>(to_unorm8(colour.y)) << 8) |
      (static_cast<u32>(to_unorm8(colour.z)) << 16) | (static_cast<u32>(to_unorm8(colour.w)) << 24);
}

/*===========================================================================*/
/*===========================================================================*/
// debug_draw_buffer

debug_draw_buffer::debug_draw_buffer() {}

debug_draw_buffer::~debug_draw_buffer() {}

void debug_draw_buffer::line(const math::vec3 &a, const math::vec3 &b, const math::vec4 &colour, debug_depth depth) {
    push_line(a, b, pack_debug_colour(colour), depth);
}

void debug_draw_buffer::box(const math::aabb &box, const math::vec4 &colour, debug_depth depth) {
    if (!box.is_valid()) {
        return;
    }
    const std::array<math::vec3, 8> corners = box.corners();
    const u32 packed = pack_debug_colour(colour);
    for (const auto &[first, second] : BOX_EDGES) {
        push_line(corners[first], corners[second], packed, depth);
    }
}

void debug_draw_buffer::sphere(
  const math::vec3 &centre,
  f32 radius,
  const math::vec4 &colour,
  debug_depth depth,
  u32 segments
) {
    const u32 steps = std::max<u32>(segments, 3);
    const u32 packed = pack_debug_colour(colour);
    const f32 stepAngle = math::TWO_PI / static_cast<f32>(steps);
    for (u32 index = 0; index < steps; ++index) {
        const f32 angle0 = stepAngle * static_cast<f32>(index);
        const f32 angle1 = stepAngle * static_cast<f32>(index + 1);
        const f32 c0 = std::cos(angle0) * radius;
        const f32 s0 = std::sin(angle0) * radius;
        const f32 c1 = std::cos(angle1) * radius;
        const f32 s1 = std::sin(angle1) * radius;
        push_line(centre + math::vec3(c0, s0, 0.0f), centre + math::vec3(c1, s1, 0.0f), packed, depth);
        push_line(centre + math::vec3(c0, 0.0f, s0), centre + math::vec3(c1, 0.0f, s1), packed, depth);
        push_line(centre + math::vec3(0.0f, c0, s0), centre + math::vec3(0.0f, c1, s1), packed, depth);
    }
}

void debug_draw_buffer::frustum(const math::mat4 &clipFromWorld, const math::vec4 &colour, debug_depth depth) {
    const std::array<math::vec3, 8> corners = math::frustum::corners(glm::inverse(clipFromWorld));
    const u32 packed = pack_debug_colour(colour);
    for (const auto &[first, second] : FRUSTUM_EDGES) {
        push_line(corners[first], corners[second], packed, depth);
    }
}

void debug_draw_buffer::axes(const math::mat4 &worldFromLocal, f32 length, debug_depth depth) {
    const math::vec3 origin = math::vec3(worldFromLocal[3]);
    const math::vec3 axisX = math::safe_normalize(math::vec3(worldFromLocal[0]), math::vec3(1.0f, 0.0f, 0.0f));
    const math::vec3 axisY = math::safe_normalize(math::vec3(worldFromLocal[1]), math::vec3(0.0f, 1.0f, 0.0f));
    const math::vec3 axisZ = math::safe_normalize(math::vec3(worldFromLocal[2]), math::vec3(0.0f, 0.0f, 1.0f));
    push_line(origin, origin + axisX * length, pack_debug_colour(AXIS_X_COLOUR), depth);
    push_line(origin, origin + axisY * length, pack_debug_colour(AXIS_Y_COLOUR), depth);
    push_line(origin, origin + axisZ * length, pack_debug_colour(AXIS_Z_COLOUR), depth);
}

void debug_draw_buffer::grid(
  const math::vec3 &centre,
  u32 halfLines,
  f32 spacing,
  const math::vec4 &colour,
  debug_depth depth
) {
    const u32 packed = pack_debug_colour(colour);
    const f32 extent = spacing * static_cast<f32>(halfLines);
    for (u32 index = 0; index <= halfLines * 2; ++index) {
        const f32 offset = spacing * static_cast<f32>(index) - extent;
        push_line(
          centre + math::vec3(offset, 0.0f, -extent),
          centre + math::vec3(offset, 0.0f, extent),
          packed,
          depth
        );
        push_line(
          centre + math::vec3(-extent, 0.0f, offset),
          centre + math::vec3(extent, 0.0f, offset),
          packed,
          depth
        );
    }
}

void debug_draw_buffer::append(const debug_draw_buffer &other) {
    for (usize index = 0; index + 1 < other.mDepthTested.size(); index += 2) {
        push_line(
          other.mDepthTested[index].position,
          other.mDepthTested[index + 1].position,
          other.mDepthTested[index].colour,
          debug_depth::TESTED
        );
    }
    for (usize index = 0; index + 1 < other.mOverlay.size(); index += 2) {
        push_line(
          other.mOverlay[index].position,
          other.mOverlay[index + 1].position,
          other.mOverlay[index].colour,
          debug_depth::OVERLAY
        );
    }
    // What the source already refused (the facade's immediate list) still counts for the frame.
    mDropped += other.mDropped;
}

void debug_draw_buffer::clear() noexcept {
    mDepthTested.clear();
    mOverlay.clear();
    mDropped = 0;
}

void debug_draw_buffer::push_line(const math::vec3 &a, const math::vec3 &b, u32 packed, debug_depth depth) {
    std::vector<debug_vertex> &list = depth == debug_depth::TESTED ? mDepthTested : mOverlay;
    if (list.size() + 2 > MAX_DEBUG_VERTICES) {
        mDropped += 2;
        return;
    }
    debug_vertex first = {};
    first.position = a;
    first.colour = packed;
    debug_vertex second = {};
    second.position = b;
    second.colour = packed;
    list.push_back(first);
    list.push_back(second);
}

/*===========================================================================*/
/*===========================================================================*/
// debug_draw

debug_draw::debug_draw() {}

debug_draw::~debug_draw() {}

void debug_draw::line(
  const math::vec3 &a,
  const math::vec3 &b,
  const math::vec4 &colour,
  f32 durationSeconds,
  debug_depth depth
) {
    // Immediate shapes go straight into the frame list, without a temporary buffer per call. A duration that is not
    // positive, NaN included, makes a shape immediate in every call: as a timed entry a NaN could never expire.
    if (!(durationSeconds > 0.0f)) {
        const std::scoped_lock lock(mMutex);
        mImmediate.line(a, b, colour, depth);
        return;
    }
    debug_draw_buffer shape = {};
    shape.line(a, b, colour, depth);
    add_timed(std::move(shape), durationSeconds);
}

void debug_draw::box(const math::aabb &box, const math::vec4 &colour, f32 durationSeconds, debug_depth depth) {
    if (!(durationSeconds > 0.0f)) {
        const std::scoped_lock lock(mMutex);
        mImmediate.box(box, colour, depth);
        return;
    }
    debug_draw_buffer shape = {};
    shape.box(box, colour, depth);
    add_timed(std::move(shape), durationSeconds);
}

void debug_draw::sphere(
  const math::vec3 &centre,
  f32 radius,
  const math::vec4 &colour,
  f32 durationSeconds,
  debug_depth depth
) {
    if (!(durationSeconds > 0.0f)) {
        const std::scoped_lock lock(mMutex);
        mImmediate.sphere(centre, radius, colour, depth);
        return;
    }
    debug_draw_buffer shape = {};
    shape.sphere(centre, radius, colour, depth);
    add_timed(std::move(shape), durationSeconds);
}

void debug_draw::axes(const math::mat4 &worldFromLocal, f32 length, f32 durationSeconds, debug_depth depth) {
    if (!(durationSeconds > 0.0f)) {
        const std::scoped_lock lock(mMutex);
        mImmediate.axes(worldFromLocal, length, depth);
        return;
    }
    debug_draw_buffer shape = {};
    shape.axes(worldFromLocal, length, depth);
    add_timed(std::move(shape), durationSeconds);
}

void debug_draw::text(
  const math::vec3 &anchor,
  std::string_view utf8,
  const math::vec4 &colour,
  f32 durationSeconds,
  debug_depth depth
) {
    if (utf8.empty()) {
        return;
    }
    const usize kept = utf8_prefix_length(utf8, MAX_DEBUG_TEXT_BYTES);
    const std::string_view bytes = utf8.substr(0, kept);
    // A NaN duration counts as this frame's text, as it does for the shapes: as timed text it could never expire.
    const bool timed = durationSeconds > 0.0f;
    text_record record = {};
    record.anchor = anchor;
    record.colour = pack_debug_colour(colour);
    record.depth = depth;
    record.length = static_cast<u32>(bytes.size());
    record.remainingSeconds = timed ? static_cast<f64>(durationSeconds) : 0.0;

    const std::scoped_lock lock(mMutex);
    const usize queuedBytes = mImmediateTextBytes.size() + mTimedTextBytes.size();
    if (queuedBytes + bytes.size() > MAX_DEBUG_TEXT_ARENA_BYTES) {
        ++mStats.textDroppedArenaFull;
        return;
    }
    std::vector<char> &arena = timed ? mTimedTextBytes : mImmediateTextBytes;
    record.offset = static_cast<u32>(arena.size());
    arena.insert(arena.end(), bytes.begin(), bytes.end());
    if (timed) {
        mTimedText.push_back(record);
    } else {
        mImmediateText.push_back(record);
    }
    ++mStats.textQueued;
    if (kept < utf8.size()) {
        ++mStats.textTruncated;
    }
}

void debug_draw::submit(const debug_draw_buffer &shape, f32 durationSeconds) {
    if (!(durationSeconds > 0.0f)) {
        const std::scoped_lock lock(mMutex);
        mImmediate.append(shape);
        return;
    }
    add_timed(debug_draw_buffer(shape), durationSeconds);
}

void debug_draw::add_timed(debug_draw_buffer &&shape, f32 durationSeconds) {
    // Empty submissions would otherwise grow the list without spending any of the vertex budget.
    if (shape.empty()) {
        return;
    }
    const usize tested = shape.depth_tested().size();
    const usize overlay = shape.overlay().size();
    timed_entry entry = {.shape = std::move(shape), .remainingSeconds = static_cast<f64>(durationSeconds)};
    {
        const std::scoped_lock lock(mMutex);
        if (mTimedDepthVertices + tested <= MAX_DEBUG_VERTICES &&
            mTimedOverlayVertices + overlay <= MAX_DEBUG_VERTICES) {
            mTimed.push_back(std::move(entry));
            mTimedDepthVertices += tested;
            mTimedOverlayVertices += overlay;
            return;
        }
        ++mStats.timedShapesDropped;
        mTimedDroppedThisFrame = true;
        if (mTimedOverflowWarned) {
            return;
        }
        mTimedOverflowWarned = true;
    }
    // Log sinks can call back into the drawer.
    CONJURE_LOG_WARN(
      LOG_RENDERER,
      "debug_draw: dropping timed shapes that exceed MAX_DEBUG_VERTICES ({}) per depth mode",
      MAX_DEBUG_VERTICES
    );
}

void debug_draw::tick(f32 deltaSeconds) {
    const std::scoped_lock lock(mMutex);
    for (timed_entry &entry : mTimed) {
        entry.remainingSeconds -= static_cast<f64>(deltaSeconds);
        if (entry.remainingSeconds <= 0.0) {
            mTimedDepthVertices -= entry.shape.depth_tested().size();
            mTimedOverlayVertices -= entry.shape.overlay().size();
        }
    }
    std::erase_if(mTimed, [](const timed_entry &entry) {
        return entry.remainingSeconds <= 0.0;
    });
    // A frame without a fixed step may submit nothing while the lists are still full (R19).
    if (!mTimedDroppedThisFrame && mTimedDepthVertices <= MAX_DEBUG_VERTICES / 2 &&
        mTimedOverlayVertices <= MAX_DEBUG_VERTICES / 2) {
        mTimedOverflowWarned = false;
    }
    mTimedDroppedThisFrame = false;

    // The live text records move to the front of their list and their bytes to the front of the arena, in
    // order, so the arena never holds the bytes of expired text and keeps its capacity.
    usize liveRecords = 0;
    u32 liveBytes = 0;
    for (usize index = 0; index < mTimedText.size(); ++index) {
        text_record record = mTimedText[index];
        record.remainingSeconds -= static_cast<f64>(deltaSeconds);
        if (record.remainingSeconds <= 0.0) {
            continue;
        }
        if (record.offset != liveBytes) {
            std::memmove(mTimedTextBytes.data() + liveBytes, mTimedTextBytes.data() + record.offset, record.length);
            record.offset = liveBytes;
        }
        liveBytes += record.length;
        mTimedText[liveRecords] = record;
        ++liveRecords;
    }
    mTimedText.resize(liveRecords);
    mTimedTextBytes.resize(liveBytes);
}

void debug_draw::append_to(debug_draw_buffer &target) {
    append_to(target, debug_text_view{});
}

void debug_draw::append_to(debug_draw_buffer &target, const debug_text_view &view) {
    const std::scoped_lock lock(mMutex);
    const usize verticesBefore = target.depth_tested().size() + target.overlay().size();
    target.append(mImmediate);
    mImmediate.clear();
    for (const timed_entry &entry : mTimed) {
        target.append(entry.shape);
    }

    if (has_text_view(view)) {
        for (const text_record &record : mImmediateText) {
            expand_text(target, record, arena_text(mImmediateTextBytes, record.offset, record.length), view);
        }
        for (const text_record &record : mTimedText) {
            expand_text(target, record, arena_text(mTimedTextBytes, record.offset, record.length), view);
        }
    } else {
        mStats.textDroppedWithoutView += mImmediateText.size();
    }
    mImmediateText.clear();
    mImmediateTextBytes.clear();

    // Appending only adds, and both lists are capped at MAX_DEBUG_VERTICES, so the difference fits.
    const usize verticesAfter = target.depth_tested().size() + target.overlay().size();
    mStats.lastAppendVertices = static_cast<u32>(verticesAfter - verticesBefore);
}

usize debug_draw::timed_entry_count() const {
    const std::scoped_lock lock(mMutex);
    return mTimed.size();
}

debug_draw_stats debug_draw::stats() const {
    const std::scoped_lock lock(mMutex);
    return mStats;
}

void debug_draw::clear() {
    const std::scoped_lock lock(mMutex);
    mImmediate.clear();
    mTimed.clear();
    mTimedDepthVertices = 0;
    mTimedOverlayVertices = 0;
    mImmediateText.clear();
    mImmediateTextBytes.clear();
    mTimedText.clear();
    mTimedTextBytes.clear();
}

void debug_draw::expand_text(
  debug_draw_buffer &target,
  const text_record &record,
  std::string_view utf8,
  const debug_text_view &view
) {
    const f32 pixelSize = world_per_pixel(view, record.anchor);
    if (pixelSize <= 0.0f) {
        return;
    }
    // One font unit in world space along the camera's right and up axes: the cap height of
    // DEBUG_TEXT_PIXEL_HEIGHT * uiScale pixels spans DEBUG_FONT_CELL_HEIGHT units.
    const f32 capHeight = DEBUG_TEXT_PIXEL_HEIGHT * text_ui_scale(view) * pixelSize;
    const f32 unit = capHeight / static_cast<f32>(DEBUG_FONT_CELL_HEIGHT);
    const math::vec3 right = math::safe_normalize(math::vec3(view.worldFromView[0]), math::vec3(1.0f, 0.0f, 0.0f));
    const math::vec3 up = math::safe_normalize(math::vec3(view.worldFromView[1]), math::vec3(0.0f, 1.0f, 0.0f));
    const math::vec3 unitRight = right * unit;
    const math::vec3 unitUp = up * unit;

    usize offset = 0;
    f32 baseline = 0.0f;
    while (true) {
        // Centred on the anchor; the last glyph of a line has no gap after it.
        const i32 glyphs = static_cast<i32>(line_glyph_count(utf8, offset));
        const f32 width = glyphs == 0
          ? 0.0f
          : static_cast<f32>(glyphs * DEBUG_FONT_ADVANCE - (DEBUG_FONT_ADVANCE - DEBUG_FONT_CELL_WIDTH));
        f32 pen = -0.5f * width;
        while (offset < utf8.size() && utf8[offset] != '\n') {
            const char32_t codePoint = next_utf8_code_point(utf8, offset);
            for (const debug_glyph_segment &segment : debug_glyph(codePoint)) {
                const math::vec3 from = record.anchor + unitRight * (pen + static_cast<f32>(segment.from_x()))
                  + unitUp * (baseline + static_cast<f32>(segment.from_y()));
                const math::vec3 to = record.anchor + unitRight * (pen + static_cast<f32>(segment.to_x()))
                  + unitUp * (baseline + static_cast<f32>(segment.to_y()));
                target.push_line(from, to, record.colour, record.depth);
            }
            pen += static_cast<f32>(DEBUG_FONT_ADVANCE);
        }
        if (offset >= utf8.size()) {
            return;
        }
        ++offset;                                           // the line feed
        baseline -= static_cast<f32>(DEBUG_FONT_LINE_HEIGHT);
    }
}
