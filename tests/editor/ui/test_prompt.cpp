#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/ui/prompt.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstdlib>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// prompt.h: what works in a prompt whatever it looks like. Its boxes scroll to their end and keep their place, a list
// that is kept is measured once, a text breaks at its line breaks, the names of files lead to the right place, and
// Enter presses the button it should.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    void frames(kit_test::kit_test_frame &frame, const std::function<void()> &body, int count = 1) {
        for (int index = 0; index < count; ++index) {
            (void) frame.frame(body);
        }
    }

    /// <summary>
    /// Every recorded item of a key, in the order they were drawn.
    /// </summary>
    [[nodiscard]] std::vector<kit::record_item> all_of(kit_test::kit_test_frame &frame, std::string_view key) {
        const auto &record = frame.kit().record();
        std::vector<kit::record_item> found = {};
        for (const auto &item : record.items()) {
            if (record.key_of(item) == key) {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// The label with exactly this text; nullptr when the last frame drew none.
    /// </summary>
    [[nodiscard]] const kit::record_item *label_with(kit_test::kit_test_frame &frame, std::string_view text) {
        const auto &record = frame.kit().record();
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL && record.text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The texts of a prompt's lines, in the order they were drawn.
    /// </summary>
    [[nodiscard]] std::vector<std::string> texts_of(kit_test::kit_test_frame &frame) {
        std::vector<std::string> texts = {};
        for (const auto &item : all_of(frame, "text")) {
            texts.emplace_back(frame.kit().record().text_of(item));
        }
        return texts;
    }

    /// <summary>
    /// The scrolling window of a view, by the id the view recorded.
    /// </summary>
    [[nodiscard]] const ImGuiWindow *view_window(u32 id) {
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// Rolls the wheel over 'at', a notch a frame: down for negative notches.
    /// </summary>
    void roll_wheel(
      kit_test::kit_test_frame &frame,
      const math::vec2 &at,
      int notches,
      const std::function<void()> &body
    ) {
        frame.set_mouse(at, false);
        frames(frame, body);
        for (int notch = 0; notch < std::abs(notches); ++notch) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, notches < 0 ? -1.0f : 1.0f);
            frames(frame, body);
        }
        frames(frame, body);
    }

    /// <summary>
    /// Fixed metrics that count how often they are asked.
    /// </summary>
    class counting_metrics final : public kit::text_metrics {
        private:
            kit::fixed_text_metrics mMetrics{};
            mutable usize mCount = 0;

        public:
            [[nodiscard]] math::vec2 measure(kit::type_role role, std::string_view text) const override {
                ++mCount;
                return mMetrics.measure(role, text);
            }

            [[nodiscard]] usize count() const noexcept {
                return mCount;
            }
    };
}

TEST_SUITE("editor/ui/prompt") {
    TEST_CASE("prompt - the wheel scrolls a content box to its last line") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const std::function<void()> body = [] {
            prompt question("Delete Files");
            question.begin_content_box();
            for (int index = 0; index < 30; ++index) {
                question.add_text_line(std::format("File {}", index));
            }
            question.end_content_box();
            question.draw_lines();
        };
        frames(frame, body, 2);
        const kit::rect box = CONJURE_REQUIRE_NOT_NULL(frame.kit().record().find("content")).bounds;
        REQUIRE(label_with(frame, "File 0") != nullptr);
        REQUIRE(label_with(frame, "File 29") == nullptr);
        roll_wheel(frame, box.centre(), -40, body);
        CHECK(label_with(frame, "File 0") == nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(label_with(frame, "File 29")).bounds.max.y <= box.max.y);
    }

    TEST_CASE("prompt - a long list that is kept is measured once and shows its last line") {
        constexpr usize COUNT = 3000;
        const counting_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const auto list = std::make_shared<prompt>();
        list->begin_content_box();
        // Words, as a line that is only a name needs no measuring.
        for (usize index = 0; index < COUNT; ++index) {
            list->add_text_line(std::format("File {}", index));
        }
        list->end_content_box();
        // The question itself is made again in every frame, as the panels do.
        const std::function<void()> body = [&] {
            prompt question("Import Files");
            question.add_text_line("The following files will be imported:");
            question.add_content(list);
            question.draw_lines();
        };
        frames(frame, body, 2);
        const usize before = metrics.count();
        REQUIRE(before >= COUNT);
        frames(frame, body);
        CHECK(metrics.count() - before < COUNT / 10);
        const kit::rect box = CONJURE_REQUIRE_NOT_NULL(frame.kit().record().find("content")).bounds;
        REQUIRE(label_with(frame, "File 0") != nullptr);
        frame.set_mouse(box.centre(), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -static_cast<f32>(COUNT));
        frames(frame, body, 3);
        CHECK(label_with(frame, "File 0") == nullptr);
        const auto last = std::format("File {}", COUNT - 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(label_with(frame, last)).bounds.max.y <= box.max.y);
    }

    TEST_CASE("prompt - a list that is kept is laid out again when its texts get wider") {
        const kit::fixed_text_metrics narrow(0.6f);
        const kit::fixed_text_metrics wide(1.2f);
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&narrow);
        const auto list = std::make_shared<prompt>();
        list->begin_content_box();
        list->add_text_line(std::string(120, 'x'));
        list->end_content_box();
        const auto height_of = [&] {
            frames(frame, [&] {
                prompt question("Files");
                question.add_content(list);
                question.draw_lines();
            }, 2);
            return CONJURE_REQUIRE_NOT_NULL(frame.kit().record().find("content")).bounds.height();
        };
        const f32 before = height_of();
        frame.kit().set_metrics(&wide);
        CHECK(height_of() > before);
        frame.kit().set_metrics(&narrow);
        CHECK(height_of() == before);
    }

    TEST_CASE("prompt - a line break in a text starts a row, and one at its end does not") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const auto height_of = [&](const string_builder &text) {
            frames(frame, [&] {
                prompt question("Export Failed");
                question.add_text_line(text);
                question.draw_lines();
            });
            return CONJURE_REQUIRE_NOT_NULL(frame.kit().record().find("line")).bounds.height();
        };
        const f32 row = height_of("One");
        CHECK(height_of("One\nTwo") == 2.0f * row);
        CHECK(height_of("One\r\nTwo\r\n") == 2.0f * row);
        CHECK(height_of("One\n\nThree") == 3.0f * row);
        CHECK(height_of(string_builder("One\n").append_problem("Two")) == 2.0f * row);
        CHECK(height_of(string_builder("One\n").append_asset_ref("assets://two.png")) == 2.0f * row);
        const std::string wide(200, 'x');
        CHECK(height_of(wide) > row);
        CHECK(height_of(wide + "\nLast") == height_of(wide) + row);
    }

    TEST_CASE("prompt - a step's log stays where it was scrolled to while an earlier step changes") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        bool open = true;
        bool running = false;
        const auto log_of = [](std::string_view name) {
            std::vector<string_builder> lines = {};
            for (int index = 0; index < 20; ++index) {
                lines.emplace_back(std::format("{} {}", name, index));
            }
            return lines;
        };
        // A step only looks at its log.
        const auto cooked = log_of("Cooked");
        const auto packed = log_of("Packed");
        const std::function<void()> body = [&] {
            prompt question("Export");
            prompt_step first = {.name = "Cook", .state = running ? step_state::RUNNING : step_state::DONE};
            first.log = cooked;
            first.open = open;
            first.done = 1;
            first.total = 4;
            question.add_step(std::move(first), [](bool) {});
            question.add_step(
              {.name = "Pack", .state = step_state::DONE, .log = packed, .open = true}, [](bool) {}
            );
            question.draw_lines();
        };
        frames(frame, body, 2);
        REQUIRE(all_of(frame, "lines").size() == 2);
        const auto log = all_of(frame, "lines").back();
        roll_wheel(frame, log.bounds.centre(), 2, body);
        const auto &window = CONJURE_REQUIRE_NOT_NULL(view_window(log.id));
        const f32 scroll = window.Scroll.y;
        REQUIRE(scroll > 0.0f);
        REQUIRE(scroll < window.ScrollMax.y);
        SUBCASE("its log closes") {
            open = false;
        }
        SUBCASE("its bar shows") {
            running = true;
        }
        frames(frame, body, 2);
        REQUIRE(all_of(frame, "lines").size() == (open ? usize{2} : usize{1}));
        CHECK(all_of(frame, "lines").back().id == log.id);
        CHECK(window.Active);
        CHECK(window.Scroll.y == scroll);
    }

    TEST_CASE("prompt - files of one name are told apart by their folders") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        std::vector<std::string> files = {};
        bool names = false;
        SUBCASE("files to import") {
            names = true;
            files = {"assets://a/icon.png", "assets://b/icon.png", "assets://b/other.png"};
        }
        SUBCASE("assets") {
            files = {"assets://a/icon.png", "assets://b/icon.png", "assets://b/other.png"};
        }
        SUBCASE("one in the assets and one outside") {
            files = {"scripts/Two.cs", "assets/scripts/Two.cs", "scripts/Other.cs"};
        }
        frames(frame, [&] {
            prompt question("Files");
            if (names) {
                question.add_name_lines(files);
            } else {
                question.add_asset_lines(files);
            }
            question.draw_lines();
        });
        const auto texts = texts_of(frame);
        REQUIRE(texts.size() == 3);
        CHECK(texts[0] != texts[1]);
        CHECK(texts[2].find('/') == std::string::npos);
    }

    TEST_CASE("prompt - the name of a file leads to the Assets panel only when it is there") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        frame.kit().set_link_check([](std::string_view place) { return place == "assets/a/b.png"; });
        std::string file = {};
        std::string tooltip = {};
        std::string link = {};
        SUBCASE("an asset") {
            file = "assets://a/b.png";
            tooltip = "assets/a/b.png";
            link = tooltip;
        }
        SUBCASE("an asset that is gone") {
            file = "assets://a/gone.png";
            tooltip = "Missing: assets/a/gone.png";
        }
        SUBCASE("a file outside the assets") {
            file = "scripts/Swing.cs";
            tooltip = file;
        }
        const std::function<void()> body = [&] {
            prompt question("Files");
            question.add_asset_lines({file});
            question.draw_lines();
        };
        frames(frame, body);
        const auto &line = CONJURE_REQUIRE_NOT_NULL(frame.kit().record().find("text"));
        const math::vec2 at(line.bounds.min.x + 30.0f, line.bounds.centre().y);
        frame.set_mouse(at, false);
        frames(frame, body, 60);
        CHECK(label_with(frame, tooltip) != nullptr);
        frame.set_mouse(at, true);
        frames(frame, body);
        frame.set_mouse(at, false);
        frames(frame, body);
        CHECK(frame.kit().take_link() == link);
    }

    TEST_CASE("prompt - a recovered scene that was never saved is not called a missing file") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        // Without a check every file counts as there, and nothing could be called missing.
        frame.kit().set_link_check([](std::string_view) { return false; });
        const std::function<void()> body = [] {
            prompts::recovery request = {};
            request.files.push_back({"Harbour", "now"});
            prompts::recovery_prompt(std::move(request)).draw_lines();
        };
        frames(frame, body);
        const auto &line = CONJURE_REQUIRE_NOT_NULL(label_with(frame, "Harbour"));
        frame.set_mouse(math::vec2(line.bounds.min.x + 30.0f, line.bounds.centre().y), false);
        frames(frame, body, 60);
        for (const auto &item : frame.kit().record().items()) {
            CHECK_FALSE(frame.kit().record().text_of(item).starts_with("Missing"));
        }
    }

    TEST_CASE("prompt - Enter presses the primary button, also beside a destructive one") {
        const kit::fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bool enabled = true;
        SUBCASE("enabled") {}
        SUBCASE("disabled") {
            enabled = false;
        }
        bool opened = false;
        bool shown = false;
        int kept = 0;
        int discarded = 0;
        const std::function<void()> body = [&] {
            if (!std::exchange(opened, true)) {
                kit::open_popup("recovery");
            }
            prompts::recovery request = {};
            request.files.push_back({"assets://main.scene.json", "now"});
            request.keep = [&] {
                ++kept;
                return true;
            };
            request.discard = [&] {
                ++discarded;
                return true;
            };
            prompt question = prompts::recovery_prompt(std::move(request));
            question.set_button_enabled("Keep", enabled);
            question.draw("recovery");
            shown = kit::is_popup_open("recovery");
        };
        frames(frame, body, 3);
        REQUIRE(shown);
        kit_test::key(ImGuiKey_Enter, true);
        frames(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        frames(frame, body, 2);
        CHECK(kept == (enabled ? 1 : 0));
        CHECK(discarded == 0);
        CHECK(shown == !enabled);
    }
}
