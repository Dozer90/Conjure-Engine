#pragma once

#include "conjure/editor/editor_command.h"

#include "conjure/core/api.h"
#include "conjure/core/image.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Screenshots (docs/design/04_editor.md 3.10, R12): view.screenshot parks its request, the service waits the
// asked number of frames, captures an RGBA8 image through its backend on the main thread, then hands the image
// to a core::jobs job that encodes the file (PNG, or lossless JPEG XL through the renderer's encoder) and writes
// it (a 16384 x 16384 capture must not stall the frame); the job posts the completion back to the main thread,
// which answers {path, width, height, frame, format}, the size of the picture taken. Without a job system the encode
// runs inline. The renderer backend draws the scene through the requested camera ("editor", "game" or a camera
// entity), in the requested shading (debugView), into a render target of the requested size and captures it through
// renderer::read_back once a frame has been rendered into it. A "game" picture while a game runs in a scene with no
// camera and gameUi enabled holds only the game UI over black (docs/design/19_ui_system.md 13.18). It uses the Game
// panel's picture size, or the window's size without a Game panel, regardless of the requested dimensions. On
// the null RHI (every headless run) there is no backend and the request fails with NOT_AVAILABLE. Tests install a
// memory backend that paints a solid colour.

namespace conjure::editor {

    class editor_context;

    /// <summary>
    /// The file a screenshot is written as. PNG is the default: golden images, review tools and every viewer read
    /// it. JPEG_XL is a lossless JPEG XL file (the same pixels, usually a smaller file), encoded by the renderer
    /// module, so a build without the renderer cannot write it.
    /// </summary>
    enum class screenshot_format : u8 {
        PNG = 0,
        JPEG_XL
    };

    /// <summary>
    /// The wire name of a format: "png" or "jxl".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(screenshot_format format) noexcept;

    /// <summary>
    /// Parses a wire name ("png" or "jxl", exactly); nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<screenshot_format> parse_screenshot_format(std::string_view text) noexcept;

    /// <summary>
    /// The format a path's extension names: ".png" or ".jxl" in any case; nullopt for any other extension or none.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<screenshot_format> screenshot_format_of(const std::filesystem::path &path);

    struct screenshot_request {
        std::filesystem::path path = {};
        // "editor", "game" or an entity guid (view.screenshot resolves a path or name to it).
        std::string camera = "editor";
        // What is written to 'path', whatever its extension (parse_request derives it from the extension).
        screenshot_format format = screenshot_format::PNG;
        // "lit" or "ambient_occlusion", as the protocol spells it (parse_shading_mode in editor_context.h): the
        // picture's own shading, whatever mode view.set_debug_view set for the Scene panel.
        std::string debugView = "lit";
        // The picture's size, a "game" picture's black bars included (project.json "window.aspect_ratio"); a "game"
        // picture of the game UI alone has its surface's size instead.
        u32 width = 1280;
        u32 height = 720;
        u32 waitFrames = 0;
        // Include visible game UI on a lit game or entity camera. With no game camera, false refuses a UI-only view.
        bool gameUi = true;
    };

    /// <summary>
    /// Produces the pixels. begin() runs when the request is accepted and arranges for the picture to be drawn
    /// in the frame being built; prepare_frame() runs on every later frame the request still waits, to have it
    /// drawn again; frame_rendered() says whether a frame has been drawn since it was last asked; capture()
    /// runs once enough frames were.
    /// </summary>
    class CONJURE_API screenshot_backend {
        public:
            screenshot_backend();
            virtual ~screenshot_backend();

            screenshot_backend(const screenshot_backend &) = delete;
            screenshot_backend &operator=(const screenshot_backend &) = delete;

        public:
            [[nodiscard]] virtual core::result<void> begin(const screenshot_request &request) = 0;

            /// <summary>
            /// Asks for the picture to be drawn in the frame being built. The default does nothing (a backend
            /// that needs no frame, such as memory_screenshot_backend).
            /// </summary>
            virtual void prepare_frame(const screenshot_request &request);

            /// <summary>
            /// True when a frame was drawn for the request since the last call (or since begin()). The service
            /// counts a waited frame only then, so a request is never captured before the engine has rendered
            /// what begin() asked for. The default is true.
            /// </summary>
            [[nodiscard]] virtual bool frame_rendered(const screenshot_request &request);

            [[nodiscard]] virtual core::result<core::image> capture(const screenshot_request &request) = 0;

            /// <summary>
            /// Releases a cancelled capture on a live backend after its last submitted frame.
            /// </summary>
            virtual void release() noexcept;

            /// <summary>
            /// Forgets what begin() set up without touching the engine. The service calls it when it cancels
            /// its waiting requests, which happens when the engine restarts or shuts down: the renderer the
            /// backend drew with may already be gone, and takes its own resources with it. The default does
            /// nothing.
            /// </summary>
            virtual void abandon() noexcept;
    };

    /// <summary>
    /// A backend that paints every pixel one colour (tests, documentation runs).
    /// </summary>
    class CONJURE_API memory_screenshot_backend final : public screenshot_backend {
        private:
            core::rgba8 mColour = core::rgba8{32, 64, 96, 255};
            u32 mBegun = 0;
            u32 mCaptured = 0;

        public:
            explicit memory_screenshot_backend(core::rgba8 colour = core::rgba8{32, 64, 96, 255});
            ~memory_screenshot_backend() override;

        public:
            [[nodiscard]] core::result<void> begin(const screenshot_request &request) override;
            [[nodiscard]] core::result<core::image> capture(const screenshot_request &request) override;

            [[nodiscard]] u32 begun() const noexcept {
                return mBegun;
            }

            [[nodiscard]] u32 captured() const noexcept {
                return mCaptured;
            }
    };

    class CONJURE_API screenshot_service {
        private:
            struct pending {
                screenshot_request request = {};
                async_reply reply = {};
                u32 framesLeft = 0;
                bool begun = false;     // the backend's begin() ran for it; only the first request's has
            };

            editor_context *mContext = nullptr;
            std::unique_ptr<screenshot_backend> mBackend = nullptr;
            std::optional<u64> mCancelledFrame = {};    // wait for the last submitted view to finish
            std::vector<pending> mPending = {};
            std::shared_ptr<bool> mAlive = nullptr;         // completions posted from jobs check it before touching us
            u32 mCompleted = 0;
            u32 mEncoding = 0;                              // captures handed to a job and not yet completed
            u32 mEncodingEpoch = 0;                         // cancel_pending() raises it: older captures do not count

        public:
            explicit screenshot_service(editor_context &context);
            ~screenshot_service();

            screenshot_service(const screenshot_service &) = delete;
            screenshot_service &operator=(const screenshot_service &) = delete;

        public:
            /// <summary>
            /// Installs the backend (nullptr = none: requests fail with NOT_AVAILABLE).
            /// </summary>
            void set_backend(std::unique_ptr<screenshot_backend> backend);

            [[nodiscard]] bool available() const noexcept {
                return mBackend != nullptr;
            }

            /// <summary>
            /// Validates and parks a request: INVALID_ARGS for an empty path or a zero size; NOT_AVAILABLE for a
            /// format this build cannot write (supports()) and without a backend. On failure the reply is
            /// completed with that error. Pictures are taken one at a time, in request order: a request made while
            /// another waits is begun with the backend when its turn comes, and a refusal by the backend (a camera
            /// that does not exist) is answered then.
            /// </summary>
            void request(const screenshot_request &value, async_reply reply);

            /// <summary>
            /// Once per frame, for the first request: counts down its wait (a frame counts once the backend
            /// drew one for it), has the backend draw it again while it waits, captures it when due and hands
            /// the image to a job that encodes it in the request's format (a JPEG XL encode also spreads over
            /// the job system's workers), writes and completes the reply on the main thread (IO_ERROR when the
            /// file cannot be encoded or written); the request behind it is begun in the same call.
            /// </summary>
            void tick();

            /// <summary>
            /// Cancel pictures still waiting for a frame. Already captured images keep their replies and jobs.
            /// </summary>
            void cancel_waiting(std::string_view reason);

            /// <summary>
            /// Fails every waiting request with CANCELLED (engine restart, shutdown) and forgets it. Captures
            /// already encoding finish writing their file, and their reply is the dispatcher's to cancel, but
            /// encoding_count() stops counting them: an engine that shuts down drops their completions with its
            /// main-thread queue, so they would be counted for ever.
            /// </summary>
            void cancel_pending();

            /// <summary>
            /// Requests still waiting for their frame (not the captures being encoded).
            /// </summary>
            [[nodiscard]] usize pending_count() const noexcept {
                return mPending.size();
            }

            /// <summary>
            /// Captures handed to a job since the last cancel_pending() whose completion has not run yet.
            /// </summary>
            [[nodiscard]] u32 encoding_count() const noexcept {
                return mEncoding;
            }

            [[nodiscard]] u32 completed_count() const noexcept {
                return mCompleted;
            }

            /// <summary>
            /// Parses the view.screenshot arguments: INVALID_ARGS for an empty path, a zero or oversized size
            /// (above 16384), a format other than "png" or "jxl", a format the path's ".png" / ".jxl" extension
            /// contradicts, an empty camera, a gameUi that is not true or false, a debugView other than "lit" or
            /// "ambient_occlusion" (default "lit"), or a waitFrames outside 0..100000. Without "format" the extension
            /// decides (screenshot_format_of) and any other path is a PNG. Any camera other than "editor" /
            /// "game" names an entity, which view.screenshot resolves to its guid.
            /// </summary>
            [[nodiscard]] static core::result<screenshot_request> parse_request(const core::json::value &args);

            /// <summary>
            /// True when this build can write the format: PNG always, JPEG_XL when the renderer module (which
            /// holds the JPEG XL encoder) is compiled in.
            /// </summary>
            [[nodiscard]] static bool supports(screenshot_format format) noexcept;

            /// <summary>
            /// The renderer-backed backend when the context has a renderer on a real device; nullptr on the
            /// null device, without rendering or without the renderer compiled in.
            /// </summary>
            [[nodiscard]] static std::unique_ptr<screenshot_backend> create_renderer_backend(editor_context &context);

        private:
            void encode_and_complete(screenshot_request request, async_reply reply, core::image image);
            void finish(const screenshot_request &request, const async_reply &reply, const core::result<void> &written);
    };
}
