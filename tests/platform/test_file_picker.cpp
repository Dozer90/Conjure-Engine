#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "platform_test_support.h"

#include "conjure/platform/event.h"
#include "conjure/platform/file_picker.h"
#include "conjure/platform/window.h"
#include "platform/file_picker_internal.h"

#include "conjure/core/log.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// file_picker.h (#316): the system's file and folder picker, which waits for the person. A window of the null backend
// never gets one; zenity's and kdialog's arguments, output and failures, the start folder, the check of the path given
// back and the input a waiting picker drops are checked on every host through the plain functions of
// file_picker_internal.h, which pick() and both backends call. The dialogs themselves need a person: a hands-on check
// with the real mouse covers them.

using namespace conjure;
using namespace conjure::platform;
using namespace conjure::platform::detail;

namespace {
    // "Über 日本" in UTF-8, spelt out so the source's encoding plays no part.
    constexpr std::string_view NON_LATIN = "\xC3\x9C" "ber \xE6\x97\xA5\xE6\x9C\xAC";

    /// <summary>
    /// A request with an image filter and the any-file filter, opening in a folder with a space and non-Latin text.
    /// </summary>
    [[nodiscard]] file_picker_request request_of(file_picker_kind kind) {
        file_picker_request request = {};
        request.kind = kind;
        request.filters = {{"Images", "png jpg"}, {"All files", "*"}};
        request.folder = "/home/my games/" + std::string(NON_LATIN);
        return request;
    }
}

TEST_SUITE("platform/file_picker") {

    TEST_CASE("file_picker - a window of the null backend has none, says why and never opens") {
        const std::unique_ptr<window> owner = test_support::create_null_window();
        file_picker picker(*owner);
        CHECK_FALSE(picker.available());
        CHECK(picker.unavailable_reason().find("type the path") != std::string_view::npos);
        CHECK_FALSE(picker.pick(request_of(file_picker_kind::OPEN_FILE)).has_value());
    }

    TEST_CASE("dropped_while_picking - presses, text and scrolls go, releases, moves and window events stay") {
        CHECK(dropped_while_picking(event(key_event{.keyCode = key::A, .action = button_action::PRESS})));
        CHECK(dropped_while_picking(event(key_event{.keyCode = key::A, .action = button_action::REPEAT})));
        CHECK_FALSE(dropped_while_picking(event(key_event{.keyCode = key::A, .action = button_action::RELEASE})));
        CHECK(dropped_while_picking(event(mouse_button_event{.action = button_action::PRESS})));
        CHECK_FALSE(dropped_while_picking(event(mouse_button_event{.action = button_action::RELEASE})));
        CHECK(dropped_while_picking(event(text_event{.codepoint = 0x41})));
        // A move is not dropped alone: filter_while_picking keeps the newest.
        CHECK_FALSE(dropped_while_picking(event(mouse_move_event{})));
        CHECK(dropped_while_picking(event(mouse_scroll_event{})));
        CHECK_FALSE(dropped_while_picking(event(focus_event{})));
        CHECK_FALSE(dropped_while_picking(event(close_event{})));
        CHECK_FALSE(dropped_while_picking(event(framebuffer_resized_event{})));
    }

    TEST_CASE("filter_while_picking - the dropped input goes, the newest pointer move stays, the order is kept") {
        const auto moveTo = [](f32 x) {
            return event(mouse_move_event{.position = math::vec2(x, 10.0f)});
        };
        // Before 'from': what the window held when the dialog opened, never touched.
        std::vector<event> pending = {
          moveTo(1.0f),
          event(mouse_button_event{.action = button_action::PRESS}),
          moveTo(2.0f),
          event(cursor_enter_event{.entered = false}),
          event(mouse_button_event{.action = button_action::RELEASE}),
          moveTo(3.0f),
          event(text_event{.codepoint = 0x41}),
          event(cursor_enter_event{.entered = true}),
          moveTo(4.0f),
          event(mouse_scroll_event{}),
        };
        filter_while_picking(pending, 2);
        REQUIRE(pending.size() == 6);
        CHECK(event_as<mouse_move_event>(pending[0])->position.x == doctest::Approx(1.0f));
        CHECK(event_as<mouse_button_event>(pending[1])->action == button_action::PRESS);
        CHECK_FALSE(event_as<cursor_enter_event>(pending[2])->entered);
        CHECK(event_as<mouse_button_event>(pending[3])->action == button_action::RELEASE);
        CHECK(event_as<cursor_enter_event>(pending[4])->entered);
        CHECK(event_as<mouse_move_event>(pending[5])->position.x == doctest::Approx(4.0f));
        // A later wait with a newer move replaces the one an earlier wait kept; one without a move keeps it.
        pending.push_back(moveTo(5.0f));
        filter_while_picking(pending, 2);
        REQUIRE(pending.size() == 6);
        CHECK(event_as<mouse_move_event>(pending[5])->position.x == doctest::Approx(5.0f));
        pending.push_back(event(key_event{.keyCode = key::A, .action = button_action::PRESS}));
        filter_while_picking(pending, 2);
        REQUIRE(pending.size() == 6);
        CHECK(event_as<mouse_move_event>(pending[5])->position.x == doctest::Approx(5.0f));
        // A start past the end filters nothing.
        filter_while_picking(pending, 99);
        CHECK(pending.size() == 6);
    }

    TEST_CASE("filter_patterns - extensions become patterns, '*' stays, extra spaces are skipped") {
        CHECK(filter_patterns("png jpg", ' ') == "*.png *.jpg");
        CHECK(filter_patterns(" png  jpg ", ';') == "*.png;*.jpg");
        CHECK(filter_patterns("*", ';') == "*");
        CHECK(filter_patterns("", ' ').empty());
    }

    TEST_CASE("picker_arguments - zenity: one argument each, the folder and the filters as they are") {
        const std::string folder = "--filename=/home/my games/" + std::string(NON_LATIN) + "/";
        CHECK(picker_arguments("zenity", request_of(file_picker_kind::OPEN_FILE)) ==
              std::vector<std::string>{
                "--file-selection",
                folder,
                "--file-filter=Images | *.png *.jpg",
                "--file-filter=All files | *",
              });
        // A folder takes no filters; without a start folder, the system's choice.
        CHECK(picker_arguments("zenity", request_of(file_picker_kind::PICK_FOLDER)) ==
              std::vector<std::string>{"--file-selection", "--directory", folder});
        CHECK(picker_arguments("zenity", {.kind = file_picker_kind::PICK_FOLDER}) ==
              std::vector<std::string>{"--file-selection", "--directory"});
    }

    TEST_CASE("picker_arguments - kdialog: the dialog's option, the start, then the filters a line each") {
        const std::string folder = "/home/my games/" + std::string(NON_LATIN);
        CHECK(picker_arguments("kdialog", request_of(file_picker_kind::OPEN_FILE)) ==
              std::vector<std::string>{"--getopenfilename", folder, "Images (*.png *.jpg)\nAll files (*)"});
        CHECK(picker_arguments("kdialog", request_of(file_picker_kind::PICK_FOLDER)) ==
              std::vector<std::string>{"--getexistingdirectory", folder});
        // No folder starts in the working folder; a start that would read as an option is made a path.
        CHECK(picker_arguments("kdialog", {.kind = file_picker_kind::PICK_FOLDER}) ==
              std::vector<std::string>{"--getexistingdirectory", "."});
        CHECK(picker_arguments("kdialog", {.kind = file_picker_kind::OPEN_FILE, .folder = "-x"}) ==
              std::vector<std::string>{"--getopenfilename", "./-x"});
    }

    TEST_CASE("picker_arguments - an X11 parent window id ties the dialog to the editor's window") {
        const file_picker_request request = {.kind = file_picker_kind::PICK_FOLDER};
        CHECK(picker_arguments("zenity", request, 4194311) ==
              std::vector<std::string>{"--file-selection", "--attach=4194311", "--directory"});
        CHECK(picker_arguments("kdialog", request, 4194311) ==
              std::vector<std::string>{"--attach", "4194311", "--getexistingdirectory", "."});
    }

    TEST_CASE("picker_output_path - the output without its final break, spaces and UTF-8 kept, nothing is no answer") {
        const std::string path = "/home/my games/" + std::string(NON_LATIN) + "/hero idle.png";
        CHECK(picker_output_path(path + "\n") == std::optional<std::string>(path));
        CHECK(picker_output_path(path + "\r\n") == std::optional<std::string>(path));
        CHECK(picker_output_path(path) == std::optional<std::string>(path));
        // A line break inside the name (legal on Linux) stays: only the final one goes.
        CHECK(picker_output_path("/home/a/art\nold\n") == std::optional<std::string>("/home/a/art\nold"));
        CHECK(picker_output_path(path + "\n/second line\n") == std::optional<std::string>(path + "\n/second line"));
        CHECK_FALSE(picker_output_path("").has_value());
        CHECK_FALSE(picker_output_path("\n").has_value());
        CHECK_FALSE(picker_output_path("\r\n").has_value());
    }

    TEST_CASE("picker_exit_problem - a pick or a cancel is fine, any other code names the program and its error") {
        CHECK(picker_exit_problem("zenity", 0, "Gtk-WARNING: theme").empty());
        CHECK(picker_exit_problem("kdialog", 1, "").empty());
        // A missing library (127), a GTK abort (SIGTRAP, -5), a rejected option (255): the first line that says
        // something.
        CHECK(picker_exit_problem("zenity", 127, "\nzenity: error while loading shared libraries: libgtk\nmore\n") ==
              "zenity ended with exit code 127: zenity: error while loading shared libraries: libgtk");
        CHECK(picker_exit_problem("zenity", -5, "  \r\nGLib-GIO-ERROR: No GSettings schemas\r\n") ==
              "zenity ended with exit code -5: GLib-GIO-ERROR: No GSettings schemas");
        CHECK(picker_exit_problem("kdialog", 255, "") == "kdialog ended with exit code 255 and said nothing");
    }

    TEST_CASE("absolute_folder - a relative start folder is taken against the working folder, with '/'") {
        CHECK(absolute_folder("").empty());
        const std::string relative = absolute_folder("builds/linux");
        const std::filesystem::path made(std::u8string(relative.begin(), relative.end()));
        CHECK(made.is_absolute());
        CHECK(made == std::filesystem::current_path() / "builds" / "linux");
        CHECK(relative.find('\\') == std::string::npos);
        CHECK(relative.ends_with("/builds/linux"));
        // An absolute folder keeps its text (Windows adds the drive to a rooted one).
        const std::string here = absolute_folder(relative);
        CHECK(here == relative);
    }

    TEST_CASE("checked_pick - a path that exists is the pick, one that does not is logged and no pick") {
        const testing::temp_directory scratch("file_picker");
        const std::filesystem::path file = scratch.write_file(std::string(NON_LATIN) + ".png", "x");
        const std::u8string fileText = file.generic_u8string();
        const std::string picked(fileText.begin(), fileText.end());
        const std::u8string folderText = scratch.path().generic_u8string();
        const std::string folder(folderText.begin(), folderText.end());
        testing::log_capture logs = {};
        CHECK(checked_pick(picked) == std::optional<std::string>(picked));
        CHECK(checked_pick(folder) == std::optional<std::string>(folder));
        CHECK_FALSE(checked_pick(std::nullopt).has_value());
        CHECK(logs.count(core::log_level::WARN) == 0);
        // What a cut answer would give: a path that is not there.
        CHECK_FALSE(checked_pick(folder + "/art").has_value());
        CHECK(logs.contains(core::log_level::WARN, "does not exist"));
    }
}
