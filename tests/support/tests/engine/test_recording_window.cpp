#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/recording_window.h"

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/platform/backend.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"

#include <memory>
#include <string>
#include <vector>

// recording_window.h: a window that forwards every call to the window it wraps and records the cursor shapes and
// modes set through it, in order, so a case can see calls the wrapped window's state hides.

using namespace conjure;
using namespace conjure::testing;

namespace {

    [[nodiscard]] std::unique_ptr<platform::null_backend> recording_window_inner() {
        platform::window_desc desc = {};
        desc.backend = platform::backend_kind::NULL_BACKEND;
        desc.title = "recorded";
        desc.width = 640;
        desc.height = 480;
        return platform::null_backend::create(desc);
    }
}

TEST_SUITE("testing/recording_window") {

    TEST_CASE("recording_window - every call reaches the wrapped window, which it does not claim to be") {
        log_capture logs = {};
        const std::unique_ptr<platform::null_backend> inner = recording_window_inner();
        recording_window window(*inner);
        CHECK(window.backend() == platform::backend_kind::NULL_BACKEND);
        CHECK(window.as_null() == nullptr);
        CHECK(window.title() == "recorded");
        CHECK(window.window_size() == math::uvec2(640, 480));
        window.set_title("renamed");
        CHECK(inner->title() == "renamed");
        window.set_size(math::uvec2(320, 200));
        CHECK(inner->window_size() == math::uvec2(320, 200));
        CHECK(window.framebuffer_size() == inner->framebuffer_size());
        CONJURE_CHECK_OK(window.set_clipboard_text("copied"));
        const core::result<std::string> text = inner->clipboard_text();
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == "copied");
        window.request_close();
        CHECK(inner->should_close());
        window.cancel_close();
        CHECK_FALSE(window.should_close());
        CHECK(window.mCursorShapes.empty());
        CHECK(window.mCursorModes.empty());
    }

    TEST_CASE("recording_window - cursor shapes and modes are recorded in order, repeats included, and cleared") {
        using platform::cursor_mode;
        using platform::cursor_shape;
        log_capture logs = {};
        const std::unique_ptr<platform::null_backend> inner = recording_window_inner();
        recording_window window(*inner);

        window.set_cursor_shape(cursor_shape::I_BEAM);
        window.set_cursor_shape(cursor_shape::I_BEAM);
        window.set_cursor_shape(cursor_shape::NONE);
        CHECK(inner->current_cursor_shape() == cursor_shape::NONE);
        CHECK(window.mCursorShapes ==
              std::vector<cursor_shape>{cursor_shape::I_BEAM, cursor_shape::I_BEAM, cursor_shape::NONE});
        CONJURE_CHECK_OK(window.set_cursor_mode(cursor_mode::CAPTURED));
        CHECK(inner->current_cursor_mode() == cursor_mode::CAPTURED);
        CHECK(window.mCursorModes == std::vector<cursor_mode>{cursor_mode::CAPTURED});

        // A change made on the wrapped window directly shows through the getters and is not recorded.
        inner->set_cursor_shape(cursor_shape::ARROW);
        CHECK(window.current_cursor_shape() == cursor_shape::ARROW);
        CHECK(window.mCursorShapes.size() == 3);

        window.clear();
        CHECK(window.mCursorShapes.empty());
        CHECK(window.mCursorModes.empty());
        CHECK(window.current_cursor_mode() == cursor_mode::CAPTURED);
    }
}
