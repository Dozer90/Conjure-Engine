#pragma once

#include "conjure/renderer/camera.h"
#include "conjure/renderer/limits.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <mutex>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

// Debug lines (docs/design/02_renderer.md 3.10). debug_draw_buffer collects line vertices into a
// depth-tested list and an overlay list; the renderer uploads both once per frame. debug_draw is the
// facade the engine owns: it keeps timed entries alive across frames, is guarded by a mutex because
// physics and scripting may call it from jobs, and appends everything to the write scene each frame.
// Debug text (wave 3 GAP-CSHARP 2.5) is drawn as lines too, from a small built-in stroke font: it is
// stored as text and expanded against the camera of each append, so a label faces the camera of that
// view (the engine's extraction passes the main camera) and keeps a constant height in a picture of
// the view's height; another view showing the same frame sees it as that camera does. It is debug
// drawing, not a text renderer: printable ASCII only (lowercase drawn as uppercase, anything else as '?').

namespace conjure::renderer {

    /// <summary>
    /// One line vertex as the GPU consumes it (gpu_debug_vertex): position and an RGBA8 colour.
    /// </summary>
    struct debug_vertex {
        math::vec3 position = math::vec3(0.0f);
        u32 colour = 0xFFFFFFFFu;               // RGBA8, red in the low byte

        [[nodiscard]] bool operator==(const debug_vertex &other) const noexcept = default;
    };

    static_assert(sizeof(debug_vertex) == 16, "debug_vertex mirrors gpu_debug_vertex");
    static_assert(std::is_trivially_copyable_v<debug_vertex>, "debug_vertex is uploaded verbatim");

    /// <summary>
    /// Packs a linear colour with components in [0, 1] into RGBA8 (red in the low byte).
    /// </summary>
    [[nodiscard]] CONJURE_API u32 pack_debug_colour(const math::vec4 &colour) noexcept;

    /// <summary>
    /// How a debug line meets the scene: hidden behind geometry (TESTED) or drawn on top (OVERLAY). A
    /// typed argument, so it can never be confused with the facade's duration in the same position.
    /// </summary>
    enum class debug_depth : u8 {
        TESTED,
        OVERLAY
    };

    /// <summary>
    /// Cap height of debug text in framebuffer pixels at UI scale 1 (14 px at 100 %, 21 px at 150 %).
    /// </summary>
    inline constexpr f32 DEBUG_TEXT_PIXEL_HEIGHT = 14.0f;

    /// <summary>
    /// Bytes of UTF-8 one debug_draw::text call keeps; longer text is cut at a code point and counted.
    /// </summary>
    inline constexpr u32 MAX_DEBUG_TEXT_BYTES = 1024;

    /// <summary>
    /// Bytes of queued debug text (this frame's and the timed text together) a debug_draw holds at most; a
    /// call that would go over it is dropped and counted.
    /// </summary>
    inline constexpr u32 MAX_DEBUG_TEXT_ARENA_BYTES = 64 * 1024;

    /// <summary>
    /// The camera debug text faces, built by the engine's extraction from the main camera each frame. A
    /// viewportHeightPixels that is not a positive finite number means there is no view: the text queued for
    /// this frame is dropped and counted, and the timed text waits for an append that has a view.
    /// </summary>
    struct debug_text_view {
        math::mat4 worldFromView = math::mat4(1.0f);    // the camera's pose: right +X, up +Y, looking down -Z
        camera cameraData = {};
        f32 viewportHeightPixels = 0.0f;                // the height of the picture the camera fills
        f32 uiScale = 1.0f;                             // engine::game_screen::uiScale; not positive finite = 1
    };

    /// <summary>
    /// What a debug_draw did with text and timed shapes, and the size of its last append. The counters are
    /// cumulative over the drawer's life.
    /// </summary>
    struct debug_draw_stats {
        u64 textQueued = 0;                 // text calls kept (truncated ones included)
        u64 textTruncated = 0;              // calls cut to MAX_DEBUG_TEXT_BYTES
        u64 textDroppedWithoutView = 0;     // this-frame text appended without a view
        u64 textDroppedArenaFull = 0;       // calls refused at MAX_DEBUG_TEXT_ARENA_BYTES
        u32 lastAppendVertices = 0;         // vertices (lines and text) the last append_to added to its target
        u64 timedShapesDropped = 0;         // whole calls refused at the timed vertex limit

        [[nodiscard]] bool operator==(const debug_draw_stats &other) const noexcept = default;
    };

    /// <summary>
    /// Line primitives collected for one frame. Each shape call appends pairs of vertices to the
    /// depth-tested or the overlay list; the lists are capped at MAX_DEBUG_VERTICES each (excess is
    /// dropped and counted).
    /// </summary>
    class CONJURE_API debug_draw_buffer {
        private:
            std::vector<debug_vertex> mDepthTested = {};
            std::vector<debug_vertex> mOverlay = {};
            u32 mDropped = 0;

        public:
            debug_draw_buffer();
            ~debug_draw_buffer();

            debug_draw_buffer(const debug_draw_buffer &) = default;
            debug_draw_buffer &operator=(const debug_draw_buffer &) = default;
            debug_draw_buffer(debug_draw_buffer &&) noexcept = default;
            debug_draw_buffer &operator=(debug_draw_buffer &&) noexcept = default;

        public:
            /// <summary>
            /// One line from a to b.
            /// </summary>
            void line(
              const math::vec3 &a,
              const math::vec3 &b,
              const math::vec4 &colour,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// The twelve edges of a box (24 vertices). An invalid box adds nothing.
            /// </summary>
            void box(const math::aabb &box, const math::vec4 &colour, debug_depth depth = debug_depth::TESTED);

            /// <summary>
            /// Three great circles of 'segments' lines each.
            /// </summary>
            void sphere(
              const math::vec3 &centre,
              f32 radius,
              const math::vec4 &colour,
              debug_depth depth = debug_depth::TESTED,
              u32 segments = 24
            );

            /// <summary>
            /// The twelve edges of the view volume of a clip-from-world matrix (24 vertices).
            /// </summary>
            void frustum(
              const math::mat4 &clipFromWorld,
              const math::vec4 &colour,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// Three axis lines (red X, green Y, blue Z) of 'length' from the origin of a transform.
            /// </summary>
            void axes(const math::mat4 &worldFromLocal, f32 length = 1.0f, debug_depth depth = debug_depth::TESTED);

            /// <summary>
            /// A grid in the XZ plane centred on 'centre': (2 * halfLines + 1) lines along each axis,
            /// 'spacing' apart.
            /// </summary>
            void grid(
              const math::vec3 &centre,
              u32 halfLines,
              f32 spacing,
              const math::vec4 &colour,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// Appends every vertex of another buffer and adds its dropped count to this one's.
            /// </summary>
            void append(const debug_draw_buffer &other);

            /// <summary>
            /// Empties both lists and resets the dropped counter; capacity is kept.
            /// </summary>
            void clear() noexcept;

            [[nodiscard]] std::span<const debug_vertex> depth_tested() const noexcept {
                return mDepthTested;
            }

            [[nodiscard]] std::span<const debug_vertex> overlay() const noexcept {
                return mOverlay;
            }

            /// <summary>
            /// Vertices refused because a list was at MAX_DEBUG_VERTICES.
            /// </summary>
            [[nodiscard]] u32 dropped_count() const noexcept {
                return mDropped;
            }

            [[nodiscard]] bool empty() const noexcept {
                return mDepthTested.empty() && mOverlay.empty();
            }

        private:
            // The facade writes expanded debug text with the colour it already packed.
            friend class debug_draw;

            void push_line(const math::vec3 &a, const math::vec3 &b, u32 packed, debug_depth depth);
    };

    /// <summary>
    /// The engine-owned facade: immediate shapes and text (drawn for one frame) and timed shapes and text
    /// (kept for durationSeconds). Thread-safe; append_to() and tick() run on the main thread each frame.
    /// Immediate shapes are written straight into the frame list under the mutex; only timed shapes
    /// build a buffer of their own (outside the lock). Timed shapes share MAX_DEBUG_VERTICES per depth
    /// mode. A call exceeding either budget is dropped whole and counted in timedShapesDropped. The first
    /// drop warns. A tick without drops arms the warning again once both lists are at most half full.
    /// Empty shapes occupy no timed entry.
    /// Text is kept as text in two byte arenas (this frame's and the timed one) that keep their capacity,
    /// so a steady frame allocates nothing once they have grown, and append_to expands it into lines
    /// against the view it is given.
    /// </summary>
    class CONJURE_API debug_draw {
        private:
            struct timed_entry {
                debug_draw_buffer shape = {};
                f32 remainingSeconds = 0.0f;
            };

            /// <summary>
            /// One text call: where it is anchored, how it is drawn and where its bytes are in its arena.
            /// </summary>
            struct text_record {
                math::vec3 anchor = math::vec3(0.0f);
                u32 colour = 0xFFFFFFFFu;               // packed like debug_vertex::colour
                debug_depth depth = debug_depth::OVERLAY;
                u32 offset = 0;                         // first byte in the record's arena
                u32 length = 0;                         // bytes in the arena
                f32 remainingSeconds = 0.0f;            // timed text only
            };

            mutable std::mutex mMutex = {};
            debug_draw_buffer mImmediate = {};
            std::vector<timed_entry> mTimed = {};
            usize mTimedDepthVertices = 0;
            usize mTimedOverlayVertices = 0;
            bool mTimedDroppedThisFrame = false;
            bool mTimedOverflowWarned = false;
            std::vector<text_record> mImmediateText = {};
            std::vector<char> mImmediateTextBytes = {};
            std::vector<text_record> mTimedText = {};   // in arena order: the offsets grow along the list
            std::vector<char> mTimedTextBytes = {};
            debug_draw_stats mStats = {};

        public:
            debug_draw();
            ~debug_draw();

            debug_draw(const debug_draw &) = delete;
            debug_draw &operator=(const debug_draw &) = delete;

        public:
            /// <summary>
            /// A line that lives this frame (durationSeconds not positive, NaN included) or for durationSeconds.
            /// </summary>
            void line(
              const math::vec3 &a,
              const math::vec3 &b,
              const math::vec4 &colour,
              f32 durationSeconds = 0.0f,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// A box (debug_draw_buffer::box) that lives this frame (durationSeconds not positive, NaN included) or for
            /// durationSeconds.
            /// </summary>
            void box(
              const math::aabb &box,
              const math::vec4 &colour,
              f32 durationSeconds = 0.0f,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// A sphere (debug_draw_buffer::sphere) that lives this frame (durationSeconds not positive, NaN
            /// included) or for durationSeconds.
            /// </summary>
            void sphere(
              const math::vec3 &centre,
              f32 radius,
              const math::vec4 &colour,
              f32 durationSeconds = 0.0f,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// Axis lines (debug_draw_buffer::axes) that live this frame (durationSeconds not positive, NaN
            /// included) or for durationSeconds.
            /// </summary>
            void axes(
              const math::mat4 &worldFromLocal,
              f32 length = 1.0f,
              f32 durationSeconds = 0.0f,
              debug_depth depth = debug_depth::TESTED
            );

            /// <summary>
            /// Debug text that lives this frame (durationSeconds not positive, NaN included) or for durationSeconds,
            /// drawn by append_to as lines of the built-in stroke font in the plane of the view's camera: each line
            /// centred horizontally on 'anchor', the first baseline through it and each line feed starting a line
            /// below, DEBUG_TEXT_PIXEL_HEIGHT times the view's UI scale pixels of its viewportHeightPixels high at
            /// any distance. OVERLAY by default, so a label stays visible inside what it names. Text longer than
            /// MAX_DEBUG_TEXT_BYTES is cut at a code point (textTruncated); a call that would take the queued text over
            /// MAX_DEBUG_TEXT_ARENA_BYTES is dropped (textDroppedArenaFull). Empty text queues and counts nothing. Each
            /// malformed UTF-8 byte draws '?'.
            /// </summary>
            void text(
              const math::vec3 &anchor,
              std::string_view utf8,
              const math::vec4 &colour,
              f32 durationSeconds = 0.0f,
              debug_depth depth = debug_depth::OVERLAY
            );

            /// <summary>
            /// Adds a prepared buffer as an immediate (durationSeconds not positive, NaN included) or timed entry.
            /// </summary>
            void submit(const debug_draw_buffer &shape, f32 durationSeconds = 0.0f);

            /// <summary>
            /// Ages the timed shapes and text and drops the expired ones; the bytes of expired text are
            /// reclaimed (the timed arena is compacted and keeps its capacity).
            /// </summary>
            void tick(f32 deltaSeconds);

            /// <summary>
            /// append_to(target, view) without a view: the shapes are appended, this frame's text is dropped
            /// and counted, and the timed text is kept but not drawn.
            /// </summary>
            void append_to(debug_draw_buffer &target);

            /// <summary>
            /// Appends the immediate shapes and every live timed shape to 'target', expands this frame's text
            /// and every live timed text against 'view' into lines there, and clears the immediate shapes and
            /// text. Without a view (see debug_text_view) this frame's text is dropped and counted in
            /// textDroppedWithoutView and the timed text is not drawn this time. Text anchored at or behind a
            /// perspective camera's eye draws nothing. Records the vertices it added in lastAppendVertices.
            /// </summary>
            void append_to(debug_draw_buffer &target, const debug_text_view &view);

            /// <summary>
            /// Number of timed shapes still alive (timed text is not counted).
            /// </summary>
            [[nodiscard]] usize timed_entry_count() const;

            /// <summary>
            /// The text and timed shape counters and the size of the last append_to.
            /// </summary>
            [[nodiscard]] debug_draw_stats stats() const;

            /// <summary>
            /// Drops every immediate and timed shape and text; the counters are kept.
            /// </summary>
            void clear();

        private:
            void add_timed(debug_draw_buffer &&shape, f32 durationSeconds);
            static void expand_text(
              debug_draw_buffer &target,
              const text_record &record,
              std::string_view utf8,
              const debug_text_view &view
            );
    };
}
