#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/prompt.h"

#include "editor/kit/typography.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// prompt.h, first what works in a prompt whatever it looks like: its boxes scroll to their end and keep their place, a
// list that is kept is measured once, a text breaks at its line breaks, the names of files lead to the right place, and
// Enter presses the button it should. Then the one look of the editor's questions and messages at every UI scale: a
// title with an optional icon, lines of text, labels in a column, darker boxes with their sub-titles, assets by icon
// and name, and a row of buttons. Last the ready-made prompts.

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

    /*-----------------------------------------------------------------------*/
    // A prompt that is up

    /// <summary>
    /// The UI scales a prompt is looked at.
    /// </summary>
    constexpr std::array<f32, 3> SCALES = {1.0f, 1.5f, 2.0f};

    // The prompt's measures at 100 %.
    constexpr f32 WIDTH = 420.0f;
    constexpr f32 INSET = 16.0f;            // from the window's edge to what is in it
    constexpr f32 LINE_GAP = 12.0f;
    constexpr f32 TEXT_LINE = 18.0f;
    constexpr f32 LIST_GAP = 5.0f;          // between the lines of a list or a form
    constexpr f32 TITLE_LINE = 20.0f;
    constexpr f32 TITLE_ICON = 18.0f;
    constexpr f32 ICON = 14.0f;             // before the name of an asset
    constexpr f32 ICON_GAP = 5.0f;
    constexpr f32 BOX_SIDE = 10.0f;
    constexpr f32 BOX_TOP = 8.0f;

    constexpr std::array<kit::colour_token, 3> TEXT_COLOURS = {
      kit::colour_token::BODY_TEXT, kit::colour_token::STRONG, kit::colour_token::MUTED,
    };

    /// <summary>
    /// How far a letter's own edge may lie from where its text starts or ends, in pixels at 100 %.
    /// </summary>
    constexpr f32 LETTER_EDGE = 2.0f;

    struct prompt_screen {
        f32 scale = 1.0f;
        math::vec2 display = math::vec2(1920.0f, 1200.0f);
        bool fonts = true;              // the bundled fonts. Without them every letter is as wide, and none is drawn
    };

    /// <summary>
    /// A button of the prompt's row.
    /// </summary>
    struct shown_button {
        std::string label = {};
        kit::record_item item = {};
    };

    [[nodiscard]] math::vec2 place_of(const ImDrawVert &vertex) {
        return math::vec2(vertex.pos.x, vertex.pos.y);
    }

    /// <summary>
    /// ImGui draws a letter as an upright rectangle that shows a piece of the font's picture. Four vertices of anything
    /// else either stand differently or show one point of it.
    /// </summary>
    [[nodiscard]] bool is_letter(const ImVector<ImDrawVert> &vertices, int first) {
        if (first + 3 >= vertices.Size) {
            return false;
        }
        const ImDrawVert &a = vertices[first];
        const ImDrawVert &b = vertices[first + 1];
        const ImDrawVert &c = vertices[first + 2];
        const ImDrawVert &d = vertices[first + 3];
        const bool upright = a.pos.y == b.pos.y && b.pos.x == c.pos.x && c.pos.y == d.pos.y && d.pos.x == a.pos.x;
        const bool picture = a.uv.y == b.uv.y && b.uv.x == c.uv.x && c.uv.y == d.uv.y && d.uv.x == a.uv.x &&
          a.uv.x != b.uv.x;
        return upright && picture && a.col == b.col && b.col == c.col && c.col == d.col;
    }

    void include(std::optional<kit::rect> &whole, const kit::rect &part) {
        if (!whole.has_value()) {
            whole = part;
            return;
        }
        whole->min = math::vec2(std::min(whole->min.x, part.min.x), std::min(whole->min.y, part.min.y));
        whole->max = math::vec2(std::max(whole->max.x, part.max.x), std::max(whole->max.y, part.max.y));
    }

    /// <summary>
    /// A prompt that is up, in Midnight, with a pointer and a keyboard for it. It is made again in every frame, as the
    /// panels do, so 'make' can follow the test's values. It has come to rest when the constructor returns.
    /// </summary>
    class asked_prompt final {
        private:
            static constexpr std::string_view KEY = "question";

            kit::fixed_text_metrics mMetrics;
            kit_test::kit_test_frame mFrame;
            std::function<prompt()> mMake;
            bool mAsked = false;
            bool mOpen = false;

        public:
            explicit asked_prompt(std::function<prompt()> make, const prompt_screen &screen = {}) :
                mMetrics(0.6f, screen.scale),
                mFrame(screen.display),
                mMake(std::move(make)) {
                auto &context = mFrame.kit();
                const theme &midnight = kit_test::builtin("Midnight");
                context.apply_theme(midnight, screen.scale);
                if (screen.fonts) {
                    const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
                    CONJURE_REQUIRE_OK(context.type().try_rebuild(midnight, screen.scale, folders));
                } else {
                    context.set_metrics(&mMetrics);
                }
                // As in the editor. Without it the button that has the keyboard would not count.
                ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
                // Its height comes from its first frame, and its place from its height.
                draw(4);
                REQUIRE(mOpen);
            }

        public:
            void draw(int count = 1) {
                frames(mFrame, [this] {
                    if (!std::exchange(mAsked, true)) {
                        kit::open_popup(KEY);
                    }
                    prompt question = mMake();
                    question.draw(KEY);
                    mOpen = kit::is_popup_open(KEY);
                }, count);
            }

            /// <summary>
            /// A key that goes down and up.
            /// </summary>
            void press(ImGuiKey which) {
                kit_test::key(which, true);
                draw();
                kit_test::key(which, false);
                draw(2);
            }

            void click(const math::vec2 &at) {
                mFrame.set_mouse(at, false);
                draw();
                mFrame.set_mouse(at, true);
                draw();
                mFrame.set_mouse(at, false);
                draw(2);
            }

            void click_button(std::string_view label) {
                CAPTURE(label);
                const auto row = buttons();
                const auto shown = std::ranges::find(row, label, &shown_button::label);
                REQUIRE(shown != row.end());
                click(shown->item.bounds.centre());
            }

            /// <summary>
            /// Leaves the pointer at a place until a tooltip would show.
            /// </summary>
            void rest_pointer(const math::vec2 &at) {
                mFrame.set_mouse(at, false);
                draw(60);
            }

            /// <summary>
            /// Turns the wheel down over a place, further than any list is long.
            /// </summary>
            void scroll_to_end(const math::vec2 &at) {
                constexpr f32 NOTCHES = 10000.0f;
                mFrame.set_mouse(at, false);
                draw();
                ImGui::GetIO().AddMouseWheelEvent(0.0f, -NOTCHES);
                draw(3);
            }

        public:
            /// <summary>
            /// Whether the prompt was still up after the last frame.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            [[nodiscard]] kit::kit_context &widgets() noexcept {
                return mFrame.kit();
            }

            /// <summary>
            /// A length at 100 % in the prompt's pixels.
            /// </summary>
            [[nodiscard]] f32 px(f32 base) noexcept {
                return kit::popup_px(base, widgets().tokens());
            }

            [[nodiscard]] f32 width_of(std::string_view words, kit::type_role role = kit::type_role::BODY) {
                return widgets().metrics().measure(role, words).x;
            }

            /// <summary>
            /// The prompt's own window.
            /// </summary>
            [[nodiscard]] kit::rect window() {
                const ImGuiWindow &found = popup();
                return kit::rect::at(math::vec2(found.Pos.x, found.Pos.y), math::vec2(found.Size.x, found.Size.y));
            }

            [[nodiscard]] kit::record_item title() {
                return CONJURE_REQUIRE_NOT_NULL(widgets().record().find(KEY));
            }

            [[nodiscard]] std::string title_text() {
                return std::string(widgets().record().text_of(title()));
            }

            [[nodiscard]] std::vector<kit::record_item> items(std::string_view key) {
                return all_of(mFrame, key);
            }

            /// <summary>
            /// The place of the only content box.
            /// </summary>
            [[nodiscard]] kit::rect box() {
                const auto boxes = items("content");
                REQUIRE(boxes.size() == 1);
                return boxes.front().bounds;
            }

            /// <summary>
            /// The texts of the lines, in the order they were drawn. A label comes before its text.
            /// </summary>
            [[nodiscard]] std::vector<std::string> texts() {
                return texts_of(mFrame);
            }

            [[nodiscard]] bool shows(std::string_view words) {
                const auto shown = texts();
                return std::ranges::find(shown, words) != shown.end();
            }

            /// <summary>
            /// The place of the line, or label, with exactly this text. The test fails without one.
            /// </summary>
            [[nodiscard]] kit::rect text(std::string_view words) {
                CAPTURE(words);
                const auto lines = items("text");
                const auto found = std::ranges::find_if(lines, [&](const kit::record_item &item) {
                    return widgets().record().text_of(item) == words;
                });
                REQUIRE(found != lines.end());
                return found->bounds;
            }

            /// <summary>
            /// From left to right.
            /// </summary>
            [[nodiscard]] std::vector<shown_button> buttons() {
                std::vector<shown_button> found = {};
                for (const std::string_view key : {"confirm", "alternative", "extra", "cancel"}) {
                    for (const auto &item : items(key)) {
                        found.push_back({std::string(widgets().record().text_of(item)), item});
                    }
                }
                std::ranges::sort(found, {}, [](const shown_button &shown) { return shown.item.bounds.min.x; });
                return found;
            }

            [[nodiscard]] std::vector<std::string> button_labels() {
                std::vector<std::string> labels = {};
                for (const auto &shown : buttons()) {
                    labels.push_back(shown.label);
                }
                return labels;
            }

            /// <summary>
            /// The tooltip that is up, empty for none.
            /// </summary>
            [[nodiscard]] std::string tooltip() {
                const auto &all = ImGui::GetCurrentContext()->Windows;
                const bool up = std::any_of(all.begin(), all.end(), [](const ImGuiWindow *candidate) {
                    return candidate->Active && (candidate->Flags & ImGuiWindowFlags_Tooltip) != 0;
                });
                std::string found = {};
                // A prompt's own lines have a key.
                for (const auto &item : items("")) {
                    if (up && item.kind == kit::widget_kind::LABEL) {
                        found = widgets().record().text_of(item);
                    }
                }
                return found;
            }

        public:
            /// <summary>
            /// Around the letters of a colour in an area of the prompt; nullopt for none.
            /// </summary>
            [[nodiscard]] std::optional<kit::rect> letters(kit::colour_token colour, const kit::rect &area) {
                return drawn(colour, area, true);
            }

            /// <summary>
            /// Around what else has this colour there: fills, outlines, and icons.
            /// </summary>
            [[nodiscard]] std::optional<kit::rect> shapes(kit::colour_token colour, const kit::rect &area) {
                return drawn(colour, area, false);
            }

            /// <summary>
            /// The squares in which the prompt shows this icon, at this size (at 100 %) and in this colour.
            /// </summary>
            [[nodiscard]] std::vector<kit::rect> icons(std::string_view name, f32 size, kit::colour_token colour) {
                constexpr f32 PLACE = 64.0f;
                constexpr f32 ROUNDING = 0.01f;
                REQUIRE(widgets().icons().contains(name));
                // The icon drawn alone, whose shape is then looked for in the prompt.
                ImDrawList alone(ImGui::GetDrawListSharedData());
                alone._ResetForNewFrame();
                alone.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(4096.0f, 4096.0f));
                const kit::painter paint(alone, widgets());
                paint.icon(name, math::vec2(PLACE, PLACE), px(size), colour);
                const auto &shape = alone.VtxBuffer;
                REQUIRE(shape.Size > 0);
                std::vector<kit::rect> found = {};
                for (const ImGuiWindow *part : windows()) {
                    const auto &vertices = part->DrawList->VtxBuffer;
                    for (int first = 0; first + shape.Size <= vertices.Size; ++first) {
                        // An icon stands on whole pixels.
                        const math::vec2 way = place_of(vertices[first]) - place_of(shape[0]);
                        const math::vec2 shift(std::round(way.x), std::round(way.y));
                        bool same = true;
                        for (int index = 0; index < shape.Size && same; ++index) {
                            const auto &vertex = vertices[first + index];
                            const math::vec2 off = place_of(vertex) - place_of(shape[index]) - shift;
                            same = vertex.col == shape[index].col && std::abs(off.x) < ROUNDING &&
                              std::abs(off.y) < ROUNDING;
                        }
                        if (same) {
                            const math::vec2 corner = shift + math::vec2(PLACE, PLACE);
                            found.push_back(kit::rect::at(corner, math::vec2(px(size), px(size))));
                        }
                    }
                }
                return found;
            }

            /// <summary>
            /// The place of the icon before an asset's name in a line. The test fails unless there is exactly one.
            /// </summary>
            [[nodiscard]] kit::rect asset_icon(std::string_view name, const kit::rect &line) {
                CAPTURE(name);
                std::vector<kit::rect> found = {};
                for (const auto &place : icons(name, ICON, kit::colour_token::MUTED)) {
                    if (line.contains(place.centre())) {
                        found.push_back(place);
                    }
                }
                REQUIRE(found.size() == 1);
                return found.front();
            }

        private:
            [[nodiscard]] const ImGuiWindow &popup() {
                ImGuiWindow &around = CONJURE_REQUIRE_NOT_NULL(ImGui::FindWindowByName("Kit"));
                const u32 id = around.GetID(KEY.data(), KEY.data() + KEY.size());
                const auto name = std::format("##Popup_{:08x}", id);
                const ImGuiWindow &found = CONJURE_REQUIRE_NOT_NULL(ImGui::FindWindowByName(name.c_str()));
                REQUIRE(found.Active);
                REQUIRE_FALSE(found.Hidden);
                return found;
            }

            /// <summary>
            /// The prompt's window and those inside it, such as a box that scrolls.
            /// </summary>
            [[nodiscard]] std::vector<const ImGuiWindow *> windows() {
                const ImGuiWindow &whole = popup();
                std::vector<const ImGuiWindow *> found = {};
                for (const ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
                    if (candidate->Active && !candidate->Hidden && candidate->RootWindow == &whole) {
                        found.push_back(candidate);
                    }
                }
                return found;
            }

            [[nodiscard]] std::optional<kit::rect> drawn(
              kit::colour_token colour,
              const kit::rect &area,
              bool asLetters
            ) {
                const theme_colour &value = widgets().tokens().colour(colour);
                const ImU32 packed = IM_COL32(value.r, value.g, value.b, value.a);
                std::optional<kit::rect> found = std::nullopt;
                for (const ImGuiWindow *part : windows()) {
                    const auto &vertices = part->DrawList->VtxBuffer;
                    for (int index = 0; index < vertices.Size;) {
                        const bool letter = is_letter(vertices, index);
                        const int last = letter ? index + 2 : index;
                        const kit::rect place{place_of(vertices[index]), place_of(vertices[last])};
                        if (letter == asLetters && vertices[index].col == packed && area.contains(place.centre())) {
                            include(found, place);
                        }
                        index += letter ? 4 : 1;
                    }
                }
                return found;
            }
    };

    /*-----------------------------------------------------------------------*/
    // The buttons

    struct button_kind {
        std::string_view label = {};
        button_look look = button_look::PLAIN;
    };

    /// <summary>
    /// The four buttons a prompt can have, in their order.
    /// </summary>
    constexpr std::array<button_kind, 4> FOUR_BUTTONS = {{
        {"Keep", button_look::PRIMARY},
        {"Save As...", button_look::PLAIN},
        {"Discard", button_look::DESTRUCTIVE},
        {"Later", button_look::PLAIN},
    }};

    /// <summary>
    /// What was pressed, by name.
    /// </summary>
    using presses = std::vector<std::string>;

    [[nodiscard]] presses only(std::string_view label) {
        return {std::string(label)};
    }

    [[nodiscard]] bool close_to(f32 left, f32 right, f32 distance = 1.0f) {
        return std::abs(left - right) <= distance;
    }

    /// <summary>
    /// The buttons stand in one row at the right, in this order, a small gap apart and inside the prompt.
    /// </summary>
    void check_button_row(asked_prompt &asked, const std::vector<std::string> &labels) {
        CHECK(asked.button_labels() == labels);
        const auto row = asked.buttons();
        REQUIRE_FALSE(row.empty());
        const kit::rect window = asked.window();
        const auto &tokens = asked.widgets().tokens();
        for (usize index = 0; index < row.size(); ++index) {
            CAPTURE(row[index].label);
            const kit::rect &place = row[index].item.bounds;
            CHECK(place.min.y == row.front().item.bounds.min.y);
            CHECK(place.height() == tokens.px(kit::metric::CONTROL_HEIGHT));
            CHECK(place.width() >= asked.width_of(row[index].label, kit::type_role::CONTROL));
            if (index != 0) {
                const f32 gap = place.min.x - row[index - 1].item.bounds.max.x;
                CHECK(close_to(gap, tokens.px(kit::metric::GAP_ROW)));
            }
        }
        CHECK(row.front().item.bounds.min.x >= window.min.x + asked.px(INSET));
        CHECK(close_to(row.back().item.bounds.max.x, window.max.x - asked.px(INSET)));
        CHECK(close_to(row.back().item.bounds.max.y, window.max.y - asked.px(INSET)));
    }

    /// <summary>
    /// How a button looks at rest: the main one is filled in blue, a destructive one has a red outline and red letters,
    /// and any other one neither.
    /// </summary>
    void check_button_look(asked_prompt &asked, const kit::rect &place, button_look look) {
        // The outline is drawn on the edge itself.
        const kit::rect around = place.inset(-2.0f);
        const auto blue = asked.shapes(kit::colour_token::ACCENT_FILL, around);
        const auto red = asked.shapes(kit::colour_token::ERR, around);
        CHECK(blue.has_value() == (look == button_look::PRIMARY));
        CHECK(red.has_value() == (look == button_look::DESTRUCTIVE));
        if (blue) {
            CHECK(kit_test::near(*blue, place));
        }
        if (red) {
            CHECK(kit_test::near(*red, place, 2.0f));
        }
        const auto colour = look == button_look::PRIMARY ? kit::colour_token::ACCENT_FILL_TEXT :
          look == button_look::DESTRUCTIVE ? kit::colour_token::ERR : kit::colour_token::BODY_TEXT;
        CHECK(asked.letters(colour, place).has_value());
        if (look == button_look::PLAIN) {
            const auto grey = asked.shapes(kit::colour_token::CONTROL, place);
            REQUIRE(grey.has_value());
            CHECK(kit_test::near(*grey, place));
        }
    }

    [[nodiscard]] std::vector<std::string> file_paths(usize count) {
        std::vector<std::string> paths = {};
        for (usize index = 0; index < count; ++index) {
            paths.push_back(std::format("assets://textures/file_{}.png", index));
        }
        return paths;
    }

    /// <summary>
    /// What a button of a ready-made prompt does here: it counts and lets the prompt close.
    /// </summary>
    [[nodiscard]] prompt_action count_in(int &count) {
        return [&count] {
            ++count;
            return true;
        };
    }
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
        auto state = step_state::DONE;
        usize cookedFiles = 1;
        const auto log_of = [](std::string_view name) {
            std::vector<string_builder> lines = {};
            for (int index = 0; index < 20; ++index) {
                lines.emplace_back(std::format("{} {}", name, index));
            }
            return lines;
        };
        // A step only looks at its log, so the test keeps both.
        const auto cooked = log_of("Cooked");
        const auto packed = log_of("Packed");
        const std::function<void()> body = [&] {
            prompt question("Export");
            prompt_step first = {.name = "Cook", .state = state};
            first.log = cooked;
            first.open = open;
            first.done = cookedFiles;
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
        REQUIRE(all_of(frame, "running").empty());
        SUBCASE("its log closes") {
            open = false;
        }
        SUBCASE("a ring shows around its number") {
            state = step_state::RUNNING;
        }
        SUBCASE("its ring fills") {
            state = step_state::RUNNING;
            frames(frame, body, 2);
            cookedFiles = 4;
        }
        SUBCASE("it fails") {
            state = step_state::FAILED;
        }
        frames(frame, body, 2);
        CHECK(all_of(frame, "running").size() == (state == step_state::RUNNING ? usize{1} : usize{0}));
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

    /*-----------------------------------------------------------------------*/
    // The look

    TEST_CASE("prompt - a larger title stands beside its icon at the top left") {
        const auto make = [] {
            prompt question("File Recovery", icons::IMPORTANT);
            question.add_text_line("One line of text.");
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect window = asked.window();
            const auto title = asked.title();
            CHECK(asked.widgets().record().text_of(title) == "File Recovery");
            CHECK(title.bounds.min.x == window.min.x + asked.px(INSET));
            CHECK(title.bounds.min.y == window.min.y + asked.px(INSET));
            CHECK(title.bounds.max.x == window.max.x - asked.px(INSET));
            CHECK(title.bounds.height() == asked.px(TITLE_LINE));

            const auto icon = asked.icons("asset.problem", TITLE_ICON, kit::colour_token::WARNING);
            REQUIRE(icon.size() == 1);
            CHECK(icon.front().min.x == title.bounds.min.x);
            CHECK(close_to(icon.front().centre().y, title.bounds.centre().y));

            const auto letters = asked.letters(kit::colour_token::STRONG, title.bounds);
            REQUIRE(letters.has_value());
            CHECK(close_to(letters->min.x, icon.front().max.x + asked.px(8.0f), LETTER_EDGE * scale));
            // Larger than the bold text of a line.
            const f32 bold = asked.width_of("File Recovery", kit::type_role::HEADING);
            CHECK(close_to(letters->width(), bold * 1.25f, 2.0f * LETTER_EDGE * scale));
            CHECK(letters->width() > bold * 1.15f);
            CHECK(asked.text("One line of text.").min.y == title.bounds.max.y + asked.px(LINE_GAP));
        }
    }

    TEST_CASE("prompt - a title has the icon it was given, and without one starts at the edge") {
        prompt_icon icon = icons::NONE;
        const auto make = [&] {
            prompt question("Rename Scene", icon);
            question.add_text_line("One line of text.");
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        asked_prompt asked(make);
        const kit::rect title = asked.title().bounds;
        const auto letters = asked.letters(kit::colour_token::STRONG, title);
        REQUIRE(letters.has_value());
        CHECK(close_to(letters->min.x, title.min.x, LETTER_EDGE));
        for (const auto colour : {kit::colour_token::WARNING, kit::colour_token::ERR, kit::colour_token::MUTED}) {
            CHECK_FALSE(asked.shapes(colour, title).has_value());
        }
        icon = icons::FAILED;
        asked.draw(2);
        CHECK(asked.icons("asset.problem", TITLE_ICON, kit::colour_token::ERR).size() == 1);
        CHECK(asked.icons("asset.problem", TITLE_ICON, kit::colour_token::WARNING).empty());
        icon = icons::SCENE;
        asked.draw(2);
        CHECK(asked.icons("tile.scene", TITLE_ICON, kit::colour_token::MUTED).size() == 1);
        CHECK(asked.icons("asset.problem", TITLE_ICON, kit::colour_token::ERR).empty());
    }

    TEST_CASE("prompt - a long title takes more lines and leaves the prompt as wide as it was") {
        const auto make = [] {
            prompt question(
              "Delete the Harbour, the Lighthouse, and Everything Else That Belongs to the Old Island",
              icons::IMPORTANT
            );
            question.add_text_line("One line of text.");
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect title = asked.title().bounds;
            const f32 line = asked.px(TITLE_LINE);
            const f32 lines = title.height() / line;
            CHECK(asked.window().width() == asked.px(WIDTH));
            REQUIRE(lines >= 2.0f);
            CHECK(lines == std::floor(lines));
            // Every line starts beside the icon, also those below it, and ends inside the prompt.
            const f32 left = title.min.x + asked.px(TITLE_ICON) + asked.px(8.0f);
            for (f32 top = title.min.y; top < title.max.y; top += line) {
                const kit::rect row = {{title.min.x, top}, {title.max.x, top + line}};
                const auto letters = asked.letters(kit::colour_token::STRONG, row);
                REQUIRE(letters.has_value());
                CHECK(close_to(letters->min.x, left, LETTER_EDGE * scale));
                CHECK(letters->max.x <= title.max.x + 1.0f);
            }
            CHECK(asked.text("One line of text.").min.y == title.max.y + asked.px(LINE_GAP));
        }
    }

    TEST_CASE("prompt - the pieces of a line follow each other in their own colours") {
        const auto make = [] {
            string_builder line("Words ");
            line.append_strong("That Stand Out ").append_note("Note ").append_warning("Warning ");
            line.append_problem("Problem");
            prompt question("Colours");
            question.add_text_line(std::move(line));
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        struct shown_piece {
            kit::colour_token colour = kit::colour_token::BODY_TEXT;
            std::string_view text = {};
            kit::type_role role = kit::type_role::BODY;
        };
        const std::array<shown_piece, 5> pieces = {{
            {kit::colour_token::BODY_TEXT, "Words "},
            {kit::colour_token::STRONG, "That Stand Out ", kit::type_role::HEADING},
            {kit::colour_token::MUTED, "Note "},
            {kit::colour_token::WARNING, "Warning "},
            {kit::colour_token::ERR, "Problem"},
        }};
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect line = asked.text("Words That Stand Out Note Warning Problem");
            CHECK(line.height() == asked.px(TEXT_LINE));
            // Words that stand out are bolder, and so wider.
            REQUIRE(asked.width_of(pieces[1].text, kit::type_role::HEADING) > asked.width_of(pieces[1].text));
            f32 left = line.min.x;
            for (const auto &[colour, text, role] : pieces) {
                CAPTURE(text);
                const auto letters = asked.letters(colour, line);
                REQUIRE(letters.has_value());
                CHECK(close_to(letters->min.x, left, LETTER_EDGE * scale));
                left += asked.width_of(text, role);
                CHECK(letters->max.x <= left + scale);
            }
        }
    }

    TEST_CASE("prompt - a line that is too long goes on below, between two words") {
        const std::string word(30, 'n');
        const std::string text = word + " " + word + " " + word;
        const auto make = [&] {
            prompt question("Rows");
            question.add_text_line(text);
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect line = asked.text(text);
            const f32 row = asked.px(TEXT_LINE);
            const f32 wordWidth = asked.width_of(word);
            // One of them fills more than half of a row.
            REQUIRE(wordWidth < line.width());
            REQUIRE(2.0f * wordWidth > line.width());
            CHECK(line.width() == asked.px(WIDTH) - 2.0f * asked.px(INSET));
            REQUIRE(line.height() == 3.0f * row);
            for (f32 top = line.min.y; top < line.max.y; top += row) {
                const auto letters = asked.letters(
                  kit::colour_token::BODY_TEXT, {{line.min.x, top}, {line.max.x, top + row}}
                );
                REQUIRE(letters.has_value());
                CHECK(close_to(letters->min.x, line.min.x, LETTER_EDGE * scale));
                CHECK(close_to(letters->width(), wordWidth, 2.0f * LETTER_EDGE * scale));
            }
        }
    }

    TEST_CASE("prompt - quiet labels stand in a column, and their texts in the next one") {
        std::string_view longest = {};
        SUBCASE("short labels") {
            longest = "Last Saved";
        }
        SUBCASE("a long label") {
            longest = "The Scene That Opens First";
        }
        const auto make = [&] {
            prompt question("Scene");
            question.add_label_line("Name", "Harbour");
            question.add_label_line(longest, "Yesterday");
            question.add_label_line("Size", "48.2 KB");
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const f32 left = asked.window().min.x + asked.px(INSET);
            // The column is as wide as the widest label, but never narrower than that of a form.
            const f32 column = std::max(asked.width_of(longest), asked.px(90.0f)) + asked.px(14.0f);
            const std::array<std::pair<std::string_view, std::string_view>, 3> lines = {{
                {"Name", "Harbour"}, {longest, "Yesterday"}, {"Size", "48.2 KB"},
            }};
            f32 top = asked.text("Name").min.y;
            for (const auto &[label, text] : lines) {
                CAPTURE(label);
                const kit::rect name = asked.text(label);
                const kit::rect value = asked.text(text);
                CHECK(name.min.x == left);
                CHECK(close_to(value.min.x, left + column));
                CHECK(name.min.y == top);
                CHECK(value.min.y == top);
                top += asked.px(TEXT_LINE) + asked.px(LIST_GAP);
                const auto quiet = asked.letters(kit::colour_token::MUTED, name);
                const auto plain = asked.letters(kit::colour_token::BODY_TEXT, value);
                REQUIRE(quiet.has_value());
                REQUIRE(plain.has_value());
                CHECK(close_to(quiet->min.x, left, LETTER_EDGE * scale));
                CHECK(close_to(plain->min.x, value.min.x, LETTER_EDGE * scale));
                CHECK(quiet->max.x < plain->min.x);
            }
        }
    }

    TEST_CASE("prompt - a content box is darker and holds its sub-titles over their lines") {
        const auto make = [] {
            prompt question("Broken Reference");
            question.add_text_line("Before the box.");
            question.begin_content_box();
            question.add_subtitle("Used By");
            question.add_text_line("One line");
            question.add_text_line("Another line");
            question.add_subtitle("Left Out");
            question.add_text_line("The last line");
            question.end_content_box();
            question.add_text_line("After the box.");
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect window = asked.window();
            const kit::rect box = asked.box();
            CHECK(box.min.x == window.min.x + asked.px(INSET));
            CHECK(box.max.x == window.max.x - asked.px(INSET));
            CHECK(box.min.y == asked.text("Before the box.").max.y + asked.px(LINE_GAP));
            CHECK(asked.text("After the box.").min.y == box.max.y + asked.px(LINE_GAP));
            const auto fill = asked.shapes(kit::colour_token::SUNKEN, window);
            REQUIRE(fill.has_value());
            CHECK(kit_test::near(*fill, box));

            // From the box's top to its bottom, each with the gap above it.
            const std::array<std::pair<std::string_view, f32>, 5> lines = {{
                {"Used By", BOX_TOP}, {"One line", LIST_GAP}, {"Another line", LIST_GAP}, {"Left Out", 10.0f},
                {"The last line", LIST_GAP},
            }};
            f32 bottom = box.min.y;
            for (const auto &[text, gap] : lines) {
                CAPTURE(text);
                const kit::rect line = asked.text(text);
                CHECK(line.min.x == box.min.x + asked.px(BOX_SIDE));
                CHECK(line.max.x == box.max.x - asked.px(BOX_SIDE));
                CHECK(line.min.y == bottom + asked.px(gap));
                CHECK(line.height() == asked.px(TEXT_LINE));
                bottom = line.max.y;
                const bool subtitle = text == "Used By" || text == "Left Out";
                CHECK(asked.letters(kit::colour_token::STRONG, line).has_value() == subtitle);
                CHECK(asked.letters(kit::colour_token::BODY_TEXT, line).has_value() == !subtitle);
            }
            CHECK(box.max.y == bottom + asked.px(BOX_TOP));
        }
    }

    TEST_CASE("prompt - a content box fills its columns from left to right, and a sub-title takes a row") {
        const auto make = [] {
            prompt question("Files");
            question.begin_content_box({.columns = 3});
            for (const std::string_view text : {"A1", "B1", "C1"}) {
                question.add_text_line(text);
            }
            question.add_subtitle("Below");
            for (const std::string_view text : {"A2", "B2"}) {
                question.add_text_line(text);
            }
            question.end_content_box();
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale, .fonts = false});
            const kit::rect inside = asked.box().inset(asked.px(BOX_SIDE), asked.px(BOX_TOP));
            const f32 gap = asked.px(16.0f);
            const f32 column = (inside.width() - 2.0f * gap) / 3.0f;
            for (usize index = 0; index < 3; ++index) {
                CAPTURE(index);
                const auto letter = static_cast<char>('A' + index);
                const f32 left = inside.min.x + (column + gap) * static_cast<f32>(index);
                const kit::rect first = asked.text(std::format("{}1", letter));
                CHECK(close_to(first.min.x, left, 0.01f));
                CHECK(close_to(first.max.x, left + column, 0.01f));
                CHECK(first.min.y == inside.min.y);
                if (index < 2) {
                    const kit::rect second = asked.text(std::format("{}2", letter));
                    CHECK(close_to(second.min.x, left, 0.01f));
                    CHECK(second.min.y == asked.text("Below").max.y + asked.px(LIST_GAP));
                }
            }
            CHECK(asked.text("Below").width() == inside.width());
            CHECK(asked.text("Below").min.y == asked.text("A1").max.y + asked.px(10.0f));
        }
    }

    TEST_CASE("prompt - a content box sets its texts at the left, in the middle, or at the right") {
        auto align = kit::text_align::LEFT;
        const auto make = [&] {
            prompt question("Files");
            question.begin_content_box({.align = align});
            question.add_text_line("Short");
            question.end_content_box();
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        asked_prompt asked(make);
        const auto letters_of = [&] {
            asked.draw(2);
            const auto letters = asked.letters(kit::colour_token::BODY_TEXT, asked.text("Short"));
            REQUIRE(letters.has_value());
            return *letters;
        };
        const kit::rect line = asked.text("Short");
        CHECK(close_to(letters_of().min.x, line.min.x, LETTER_EDGE));
        align = kit::text_align::CENTRE;
        CHECK(close_to(letters_of().centre().x, line.centre().x, LETTER_EDGE));
        align = kit::text_align::RIGHT;
        CHECK(close_to(letters_of().max.x, line.max.x, LETTER_EDGE));
    }

    TEST_CASE("prompt - the labels in a content box share the room of the widest of their column") {
        const auto make = [] {
            prompt question("File Recovery");
            question.add_label_line("Outside", "Its own column");
            question.begin_content_box({.columns = 2});
            question.add_label_line("File", "Harbour");
            question.add_label_line("In", "scenes");
            question.add_label_line("Last Saved", "Yesterday");
            question.add_label_line("Size", "48.2 KB");
            question.end_content_box();
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const f32 gap = asked.px(16.0f);
            for (const auto &[label, text, widest] : {
                   std::array<std::string_view, 3>{"File", "Harbour", "Last Saved"},
                   std::array<std::string_view, 3>{"Last Saved", "Yesterday", "Last Saved"},
                   std::array<std::string_view, 3>{"In", "scenes", "Size"},
                   std::array<std::string_view, 3>{"Size", "48.2 KB", "Size"},
                 }) {
                CAPTURE(label);
                const kit::rect name = asked.text(label);
                const kit::rect value = asked.text(text);
                CHECK(close_to(value.min.x - name.min.x, asked.width_of(widest) + gap));
                CHECK(value.min.y == name.min.y);
                CHECK(asked.letters(kit::colour_token::MUTED, name).has_value());
                CHECK(asked.letters(kit::colour_token::BODY_TEXT, value).has_value());
            }
            CHECK(asked.text("Last Saved").min.x == asked.text("File").min.x);
            CHECK(asked.text("In").min.x > asked.text("Yesterday").max.x);
        }
    }

    TEST_CASE("prompt - an asset in a sentence is its icon and its name in white") {
        const auto make = [] {
            string_builder line("Delete ");
            line.append_asset_ref("assets://textures/door.png").append("?");
            prompt question("Delete File");
            question.add_text_line(std::move(line));
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect line = asked.text("Delete door.png?");
            CHECK(line.height() == asked.px(TEXT_LINE));
            const f32 before = line.min.x + asked.width_of("Delete ");
            const f32 name = asked.width_of("door.png");
            const kit::rect icon = asked.asset_icon("tile.texture", line);
            CHECK(close_to(icon.min.x, before));
            CHECK(close_to(icon.centre().y, line.centre().y));
            const auto white = asked.letters(kit::colour_token::STRONG, line);
            REQUIRE(white.has_value());
            const f32 left = icon.max.x + asked.px(ICON_GAP);
            CHECK(close_to(white->min.x, left, LETTER_EDGE * scale));
            CHECK(close_to(white->max.x, left + name, LETTER_EDGE * scale));
            // The words around it stay in the colour of the text, and nothing lies on anything else.
            const auto words = asked.letters(kit::colour_token::BODY_TEXT, line);
            REQUIRE(words.has_value());
            CHECK(close_to(words->min.x, line.min.x, LETTER_EDGE * scale));
            CHECK(words->max.x > white->max.x);
            const auto first = asked.letters(kit::colour_token::BODY_TEXT, {line.min, {icon.min.x, line.max.y}});
            REQUIRE(first.has_value());
            const kit::rect between = {{icon.min.x, line.min.y}, {left + name - scale, line.max.y}};
            CHECK(first->max.x < icon.min.x);
            CHECK_FALSE(asked.letters(kit::colour_token::BODY_TEXT, between).has_value());
        }
    }

    TEST_CASE("prompt - the name of an asset stays whole and goes to the next row with its icon") {
        const std::string words(40, 'n');
        const std::string_view name = "a_long_name_of_a_picture.png";
        const auto make = [&] {
            string_builder line(words + " ");
            line.append_asset_ref(std::format("assets://textures/{}", name));
            prompt question("Delete File");
            question.add_text_line(std::move(line));
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        asked_prompt asked(make);
        const kit::rect line = asked.text(std::format("{} {}", words, name));
        REQUIRE(asked.width_of(words) + asked.width_of(name) > line.width());
        REQUIRE(line.height() == 2.0f * TEXT_LINE);
        const kit::rect second = {{line.min.x, line.min.y + TEXT_LINE}, line.max};
        CHECK(asked.asset_icon("tile.texture", line).min.x == line.min.x);
        CHECK(asked.asset_icon("tile.texture", line).min.y > second.min.y);
        const auto white = asked.letters(kit::colour_token::STRONG, line);
        REQUIRE(white.has_value());
        CHECK(white->min.y >= second.min.y);
        CHECK(close_to(white->width(), asked.width_of(name), 2.0f * LETTER_EDGE));
    }

    TEST_CASE("prompt - each kind of asset has the icon of its kind, and a scene or prefab only its name") {
        struct kind {
            std::string_view file = {};
            std::string_view icon = {};
            std::string_view name = {};
        };
        constexpr std::array<kind, 15> KINDS = {{
            {"scenes/harbour.scene.json", "tile.scene", "harbour"},
            {"prefabs/crate.prefab.json", "tile.prefab", "crate"},
            {"scripts/Swing.cs", "tile.script", "Swing.cs"},
            {"wood.cmat", "tile.material", "wood.cmat"},
            {"menu.ui.json", "tile.ui", "menu.ui.json"},
            {"title.font.json", "tile.font", "title.font.json"},
            {"letters.ttf", "tile.font", "letters.ttf"},
            {"boat.glb", "tile.model", "boat.glb"},
            {"door.PNG", "tile.texture", "door.PNG"},
            {"door.jxl", "tile.texture", "door.jxl"},
            {"evening.hdr", "tile.environment", "evening.hdr"},
            {"waves.ogg", "tile.sound", "waves.ogg"},
            {"notes.txt", "tile.file", "notes.txt"},
            {"textures", "asset.folder", "textures"},
            {"old.things/textures/", "asset.folder", "textures"},
        }};
        for (const auto &[file, icon, name] : KINDS) {
            CAPTURE(file);
            const auto make = [&] {
                prompt question("Files");
                question.add_asset_lines({std::format("assets://{}", file)});
                question.add_button("OK", button_look::PRIMARY);
                return question;
            };
            asked_prompt asked(make, {.fonts = false});
            const kit::rect line = asked.text(name);
            CHECK(asked.asset_icon(icon, line).min.x == line.min.x);
        }
    }

    TEST_CASE("prompt - an asset shows its place under the pointer, and a click leads there without an answer") {
        const auto make = [] {
            prompt question("Files");
            question.add_text_line(string_builder("Delete ").append_asset_ref("assets://textures/door.png"));
            question.add_text_line(string_builder().append_asset_ref("textures/gone.png"));
            question.add_text_line(string_builder().append_file_ref("notes/plan.txt"));
            question.add_text_line(string_builder().append_name("Lamp", icons::SCENE));
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        asked_prompt asked(make);
        asked.widgets().set_link_check([](std::string_view place) { return place == "assets/textures/door.png"; });
        struct target {
            std::string_view line = {};
            std::string_view tooltip = {};
            std::string_view link = {};
            std::string_view icon = {};
        };
        const std::array<target, 4> targets = {{
            {"Delete door.png", "assets/textures/door.png", "assets/textures/door.png", "tile.texture"},
            {"gone.png", "Missing: assets/textures/gone.png", {}, "tile.texture"},
            {"plan.txt", "notes/plan.txt", {}, "tile.file"},
            {"Lamp", {}, {}, "tile.scene"},
        }};
        for (const auto &[text, tooltip, link, icon] : targets) {
            CAPTURE(text);
            const kit::rect line = asked.text(text);
            const auto name = asked.letters(kit::colour_token::STRONG, line);
            REQUIRE(name.has_value());
            for (const math::vec2 at : {asked.asset_icon(icon, line).centre(), name->centre()}) {
                CAPTURE(at.x);
                asked.rest_pointer(at);
                CHECK(asked.tooltip() == tooltip);
                CHECK((ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand) == !link.empty());
                asked.click(at);
                CHECK(asked.widgets().take_link() == link);
                CHECK(asked.open());
            }
            // Only the asset itself answers, not the rest of its line.
            const math::vec2 beside(name->max.x + 20.0f, line.centre().y);
            asked.rest_pointer(beside);
            CHECK(asked.tooltip().empty());
            asked.click(beside);
            CHECK(asked.widgets().take_link().empty());
        }
        const kit::rect words = asked.text("Delete door.png");
        asked.rest_pointer({words.min.x + 5.0f, words.centre().y});
        CHECK(asked.tooltip().empty());
    }

    TEST_CASE("prompt - a full path is bold text without a folder's icon, and stays inside the prompt") {
        const std::string path = "D:/Games/Harbour/Builds/Windows/A_Folder_With_a_Name_as_Long_as_This/"
          "Another_Folder_With_a_Name_as_Long_as_This";
        const auto make = [&] {
            prompt question("Export");
            question.add_text_line("The game will be in");
            question.add_text_line(string_builder().append_strong(path));
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect line = asked.text(path);
            CHECK(line.height() >= 2.0f * asked.px(TEXT_LINE));
            const auto letters = asked.letters(kit::colour_token::STRONG, line);
            REQUIRE(letters.has_value());
            CHECK(close_to(letters->min.x, line.min.x, LETTER_EDGE * scale));
            CHECK(letters->max.x <= line.max.x + 1.0f);
            for (const auto colour : TEXT_COLOURS) {
                CHECK_FALSE(asked.shapes(colour, line).has_value());
            }
            asked.rest_pointer(line.min + math::vec2(asked.px(30.0f), asked.px(9.0f)));
            CHECK(asked.tooltip().empty());
            asked.click(line.min + math::vec2(asked.px(30.0f), asked.px(9.0f)));
            CHECK(asked.widgets().take_link().empty());
        }
    }

    TEST_CASE("prompt - the main button is first and blue, a destructive one outlined in red, and Cancel last") {
        std::vector<button_kind> added = {};
        SUBCASE("a main one") {
            added = {{"Move", button_look::PRIMARY}, {"Cancel"}};
        }
        SUBCASE("a main one and another one") {
            added = {{"Save", button_look::PRIMARY}, {"Don't Save"}, {"Cancel"}};
        }
        SUBCASE("a destructive one") {
            added = {{"Delete", button_look::DESTRUCTIVE}, {"Cancel"}};
        }
        SUBCASE("a destructive one and another one") {
            added = {{"Delete", button_look::DESTRUCTIVE}, {"Change Limit..."}, {"Cancel"}};
        }
        SUBCASE("a main one and a destructive one") {
            added = {{"Replace...", button_look::PRIMARY}, {"Remove References", button_look::DESTRUCTIVE}, {"Cancel"}};
        }
        SUBCASE("only one") {
            added = {{"OK", button_look::PRIMARY}};
        }
        SUBCASE("all four") {
            added.assign(FOUR_BUTTONS.begin(), FOUR_BUTTONS.end());
        }
        const auto make = [&] {
            prompt question("Question");
            question.add_text_line("One line of text.");
            for (const auto &[label, look] : added) {
                question.add_button(label, look);
            }
            return question;
        };
        std::vector<std::string> labels = {};
        for (const auto &kind : added) {
            labels.emplace_back(kind.label);
        }
        // The other rows look the same at every scale once the widest one does.
        for (const f32 scale : SCALES) {
            if (scale != 1.0f && added.size() != FOUR_BUTTONS.size()) {
                continue;
            }
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            check_button_row(asked, labels);
            const auto row = asked.buttons();
            REQUIRE(row.size() == added.size());
            for (usize index = 0; index < row.size(); ++index) {
                CAPTURE(row[index].label);
                check_button_look(asked, row[index].item.bounds, added[index].look);
            }
            const auto &tokens = asked.widgets().tokens();
            const auto blue = tokens.colour(kit::colour_token::ACCENT_FILL);
            CHECK(blue.b > std::max(blue.r, blue.g));
            const auto red = tokens.colour(kit::colour_token::ERR);
            CHECK(red.r > std::max(red.g, red.b));
        }
    }

    TEST_CASE("prompt - every button does its own thing, and the prompt closes unless that says no") {
        bool closes = true;
        SUBCASE("it closes") {}
        SUBCASE("it stays") {
            closes = false;
        }
        for (const auto &pressed : FOUR_BUTTONS) {
            CAPTURE(pressed.label);
            presses done = {};
            const auto make = [&] {
                prompt question("File Recovery");
                question.add_text_line("One line of text.");
                for (const auto &kind : FOUR_BUTTONS) {
                    question.add_button(kind.label, kind.look, [&done, &closes, label = kind.label] {
                        done.emplace_back(label);
                        return closes;
                    });
                }
                return question;
            };
            asked_prompt asked(make, {.fonts = false});
            asked.click_button(pressed.label);
            CHECK(done == only(pressed.label));
            CHECK(asked.open() == !closes);
        }
    }

    TEST_CASE("prompt - Enter presses the main button and Escape the way out, and neither one a red button") {
        struct key_row {
            std::vector<button_kind> buttons = {};
            std::string_view enter = {};        // nothing: Enter may at most press the way out
            std::string_view escape = {};
        };
        const std::vector<key_row> rows = {
            {{{"Move", button_look::PRIMARY}, {"Cancel"}}, "Move", "Cancel"},
            {{{"Save", button_look::PRIMARY}, {"Don't Save"}, {"Cancel"}}, "Save", "Cancel"},
            {{{"Delete", button_look::DESTRUCTIVE}, {"Cancel"}}, {}, "Cancel"},
            {{{"Delete", button_look::DESTRUCTIVE}, {"Change Limit..."}, {"Cancel"}}, {}, "Cancel"},
            {
                {{"Replace...", button_look::PRIMARY}, {"Remove References", button_look::DESTRUCTIVE}, {"Cancel"}},
                "Replace...",
                "Cancel"
            },
            {{FOUR_BUTTONS.begin(), FOUR_BUTTONS.end()}, "Keep", "Later"},
            {{{"OK", button_look::PRIMARY}}, "OK", "OK"},
        };
        for (const auto &row : rows) {
            CAPTURE(row.buttons.front().label);
            CAPTURE(row.buttons.size());
            presses done = {};
            const auto make = [&] {
                prompt question("Question");
                question.add_text_line("One line of text.");
                for (const auto &kind : row.buttons) {
                    question.add_button(kind.label, kind.look, [&done, label = kind.label] {
                        done.emplace_back(label);
                    });
                }
                return question;
            };
            {
                asked_prompt asked(make, {.fonts = false});
                asked.press(ImGuiKey_Escape);
                CHECK(done == only(row.escape));
                CHECK_FALSE(asked.open());
            }
            done.clear();
            {
                asked_prompt asked(make, {.fonts = false});
                asked.press(ImGuiKey_Enter);
                if (row.enter.empty()) {
                    CHECK(std::ranges::all_of(done, [&](const std::string &label) { return label == row.escape; }));
                } else {
                    CHECK(done == only(row.enter));
                    CHECK_FALSE(asked.open());
                }
            }
        }
    }

    TEST_CASE("prompt - a prompt that wants a decision on purpose gives Enter no main button") {
        presses done = {};
        const auto make = [&] {
            prompt question("Trust Project", icons::IMPORTANT);
            question.set_enter_presses(false);
            question.add_text_line("One line of text.");
            question.add_button("Trust and Open", button_look::PRIMARY, [&] { done.emplace_back("Trust and Open"); });
            question.add_button("Cancel", button_look::PLAIN, [&] { done.emplace_back("Cancel"); });
            return question;
        };
        asked_prompt asked(make, {.fonts = false});
        SUBCASE("Enter") {
            asked.press(ImGuiKey_Enter);
            CHECK(std::ranges::find(done, "Trust and Open") == done.end());
        }
        SUBCASE("Escape") {
            asked.press(ImGuiKey_Escape);
            CHECK(done == only("Cancel"));
        }
        SUBCASE("a click") {
            asked.click_button("Trust and Open");
            CHECK(done == only("Trust and Open"));
        }
    }

    TEST_CASE("prompt - a button that is off is dimmed and takes neither a click nor Enter") {
        for (const std::string_view off : {"Keep", "Save As...", "Discard"}) {
            CAPTURE(off);
            presses done = {};
            const auto make = [&] {
                prompt question("File Recovery");
                question.add_text_line("One line of text.");
                for (const auto &kind : FOUR_BUTTONS) {
                    question.add_button(kind.label, kind.look, [&done, label = kind.label] {
                        done.emplace_back(label);
                    });
                }
                question.set_button_enabled(off, false);
                return question;
            };
            asked_prompt asked(make);
            for (const auto &shown : asked.buttons()) {
                CAPTURE(shown.label);
                const bool dimmed = shown.label == off;
                CHECK(shown.item.has(kit::item_state_flags::DISABLED) == dimmed);
                CHECK(asked.letters(kit::colour_token::DISABLED_TEXT, shown.item.bounds).has_value() == dimmed);
            }
            asked.click_button(off);
            CHECK(done.empty());
            CHECK(asked.open());
            asked.press(ImGuiKey_Enter);
            // The main button is Enter's only while it is on.
            CHECK(done == (off == "Keep" ? presses() : only("Keep")));
        }
    }

    TEST_CASE("prompt - a list that is too long for its box scrolls, and a shorter one shows whole") {
        usize count = 8;
        const auto make = [&] {
            prompt question("Delete Files");
            question.add_text_line("The following files will be deleted:");
            question.begin_content_box();
            question.add_asset_lines(file_paths(count));
            question.end_content_box();
            question.add_button("Delete", button_look::DESTRUCTIVE);
            question.add_button("Cancel");
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            count = 8;
            asked_prompt asked(make, {.scale = scale, .fonts = false});
            const f32 step = asked.px(TEXT_LINE) + asked.px(LIST_GAP);
            CHECK(asked.items("lines").empty());
            CHECK(asked.text("file_7.png").max.y == asked.box().max.y - asked.px(BOX_TOP));

            // Half of the ninth line shows that there is more.
            count = 9;
            asked.draw(3);
            CHECK(asked.items("lines").size() == 1);
            const kit::rect box = asked.box();
            CHECK(close_to(box.height(), 8.5f * step + 2.0f * asked.px(BOX_TOP), 2.0f));
            CHECK(asked.text("file_8.png").min.y < box.max.y - asked.px(BOX_TOP));
            CHECK(asked.text("file_8.png").max.y > box.max.y - asked.px(BOX_TOP));

            // However long the list is, the prompt is as tall and its buttons stay where they are.
            const kit::rect window = asked.window();
            const auto row = asked.buttons();
            count = 200;
            asked.draw(3);
            CHECK(kit_test::near(asked.window(), window, 0.0f));
            CHECK(kit_test::near(asked.box(), box, 0.0f));
            CHECK_FALSE(asked.shows("file_199.png"));
            asked.scroll_to_end(box.centre());
            CHECK_FALSE(asked.shows("file_0.png"));
            CHECK(asked.text("file_199.png").max.y <= box.max.y);
            CHECK(kit_test::near(asked.window(), window, 0.0f));
            REQUIRE(asked.buttons().size() == row.size());
            for (usize index = 0; index < row.size(); ++index) {
                CHECK(kit_test::near(asked.buttons()[index].item.bounds, row[index].item.bounds, 0.0f));
            }
        }
    }

    TEST_CASE("prompt - a list that is cut short says how many more there are") {
        usize most = 3;
        const auto make = [&] {
            prompt question("Files");
            question.add_asset_lines(file_paths(5), most);
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        asked_prompt asked(make);
        CHECK(asked.texts() == std::vector<std::string>{"file_0.png", "file_1.png", "file_2.png", "and 2 more"});
        CHECK(asked.letters(kit::colour_token::MUTED, asked.text("and 2 more")).has_value());
        most = 5;
        asked.draw(3);
        CHECK(asked.texts().size() == 5);
        CHECK(asked.texts().back() == "file_4.png");
    }

    TEST_CASE("prompt - a prompt has its own width, whatever is in it") {
        f32 width = 0.0f;
        const std::string name(150, 'n');
        const auto make = [&] {
            prompt question("Question");
            if (width > 0.0f) {
                question.set_width(width);
            }
            question.add_text_line(string_builder().append_asset_ref(std::format("assets://{}.png", name)));
            question.add_text_line(std::string(300, 'w'));
            question.add_label_line("Name", std::string(300, 'w'));
            question.add_button("OK", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            width = 0.0f;
            asked_prompt asked(make, {.scale = scale, .fonts = false});
            CHECK(asked.window().width() == asked.px(WIDTH));
            width = 840.0f;
            asked.draw(3);
            CHECK(asked.window().width() == asked.px(840.0f));
            width = 200.0f;
            asked.draw(3);
            CHECK(asked.window().width() == asked.px(WIDTH));
        }
    }

    TEST_CASE("prompt - a prompt never gets wider than the window, and nothing in it leaves it") {
        const std::string name(150, 'n');
        const auto make = [&] {
            prompt question("A Title That Takes More Than One Line in a Window as Small as This", icons::IMPORTANT);
            question.set_width(840.0f);
            question.add_text_line(string_builder("The file ").append_asset_ref(std::format("assets://{}.png", name)));
            question.add_text_line(string_builder().append_strong(std::string(100, 'W')));
            question.add_label_line("Last Saved", "02:00 pm on December 28th 2026, before the last change was made");
            question.begin_content_box({.columns = 3});
            question.add_asset_lines({std::format("assets://{}.png", name)});
            question.add_text_line("02:00 pm on December 28th 2026");
            question.add_text_line("48.2 KB, 2.1 KB more than the saved file");
            question.end_content_box();
            for (const auto &[label, look] : FOUR_BUTTONS) {
                question.add_button(label, look);
            }
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            const math::vec2 display(380.0f * scale, 900.0f * scale);
            asked_prompt asked(make, {.scale = scale, .display = display});
            const kit::rect window = asked.window();
            CHECK(window.min.x == 0.0f);
            CHECK(window.max.x == display.x);
            const f32 left = window.min.x + asked.px(INSET);
            const f32 right = window.max.x - asked.px(INSET);
            for (const auto &item : asked.widgets().record().items()) {
                CAPTURE(asked.widgets().record().key_of(item));
                CAPTURE(asked.widgets().record().text_of(item));
                CHECK(item.bounds.min.x >= left - 0.01f);
                // The cross itself ends there, the square around it that takes the click a little further.
                const f32 around = asked.widgets().record().key_of(item) == "prompt_close" ? asked.px(6.0f) : 0.0f;
                CHECK(item.bounds.max.x <= right + around + 0.01f);
            }
            for (const auto colour : TEXT_COLOURS) {
                const auto letters = asked.letters(colour, window.inset(-10000.0f));
                REQUIRE(letters.has_value());
                CHECK(letters->min.x >= left - scale);
                CHECK(letters->max.x <= right + scale);
            }
            check_button_row(asked, {"Keep", "Save As...", "Discard", "Later"});
        }
    }

    TEST_CASE("prompt - a prompt taller than the window stays inside it, and its buttons can be reached") {
        presses done = {};
        const auto make = [&] {
            prompt question("Question");
            for (int index = 0; index < 40; ++index) {
                question.add_text_line(std::format("Line {}", index));
            }
            question.add_button("Move", button_look::PRIMARY, [&] { done.emplace_back("Move"); });
            question.add_button("Cancel");
            return question;
        };
        const math::vec2 display(800.0f, 400.0f);
        asked_prompt asked(make, {.display = display, .fonts = false});
        const kit::rect window = asked.window();
        CHECK(window.min.y >= 0.0f);
        CHECK(window.max.y <= display.y);
        asked.scroll_to_end(window.centre());
        CHECK(kit_test::near(asked.window(), window, 0.0f));
        const auto row = asked.buttons();
        REQUIRE(row.size() == 2);
        CHECK(row.front().item.bounds.max.y <= window.max.y);
        asked.click_button("Move");
        CHECK(done == only("Move"));
        CHECK_FALSE(asked.open());
    }

    /*-----------------------------------------------------------------------*/
    // Forms, progress, and steps

    TEST_CASE("prompt - the controls of a form stand in one column beside their quiet labels") {
        const auto make = [] {
            prompt question("New Script");
            question.add_text_field("Name", "Swing", {});
            question.add_dropdown("Template", {{"Empty"}, {"Movement"}}, 1, {});
            question.add_checkbox("Open It", true, {});
            question.add_button("Create", button_look::PRIMARY);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const kit::rect window = asked.window();
            const f32 left = window.min.x + asked.px(INSET);
            const f32 column = left + asked.px(90.0f) + asked.px(14.0f);
            f32 top = asked.text("Name").centre().y;
            for (const auto &[label, key] : {
                   std::pair<std::string_view, std::string_view>{"Name", "##field"}, {"Template", "dropdown"},
                 }) {
                CAPTURE(label);
                const auto controls = asked.items(key);
                REQUIRE(controls.size() == 1);
                const kit::rect place = controls.front().bounds;
                const kit::rect name = asked.text(label);
                CHECK(name.min.x == left);
                CHECK(asked.letters(kit::colour_token::MUTED, name).has_value());
                CHECK(close_to(name.centre().y, place.centre().y));
                CHECK(close_to(place.min.x, column));
                CHECK(place.max.x == window.max.x - asked.px(INSET));
                CHECK(place.height() == asked.widgets().tokens().px(kit::metric::CONTROL_HEIGHT));
                CHECK(close_to(place.centre().y, top));
                top += place.height() + asked.px(LIST_GAP);
            }
            // It has its own name beside it, so it stands under the fields and not under their labels.
            const auto boxes = asked.items("check");
            REQUIRE(boxes.size() == 1);
            CHECK(asked.widgets().record().text_of(boxes.front()) == "Open It");
            CHECK(close_to(boxes.front().bounds.min.x, column));
            CHECK(close_to(boxes.front().bounds.centre().y, top));
        }
    }

    TEST_CASE("prompt - a dropdown shows the choice with its picture, and one that takes something away in red") {
        std::optional<usize> chosen = 1;
        const auto make = [&] {
            prompt question("Delete File");
            question.add_dropdown("Use", {
              {.text = "Harbour", .icon = icons::SCENE},
              {.text = "Crate", .icon = icons::of_asset("crate.png")},
              {.text = "None", .destructive = true},
            }, chosen, [&](usize row) { chosen = row; }, "Choose...");
            question.add_button("Delete", button_look::DESTRUCTIVE);
            return question;
        };
        asked_prompt asked(make);
        const f32 size = asked.widgets().tokens().px(kit::metric::ICON_TINY);
        const auto field = [&] {
            const auto found = asked.items("dropdown");
            REQUIRE(found.size() == 1);
            return found.front();
        };
        const auto shown = [&] { return std::string(asked.widgets().record().text_of(field())); };
        CHECK(shown() == "Crate");
        CHECK(field().text == kit::colour_token::STRONG);
        CHECK(asked.icons("tile.texture", size, kit::colour_token::STRONG).size() == 1);

        asked.click(field().bounds.centre());
        const auto rows = asked.items("row");
        REQUIRE(rows.size() == 3);
        // The list marks the choice it has, and says in red what takes something away.
        CHECK(rows[0].text == kit::colour_token::BODY_TEXT);
        CHECK(rows[1].text == kit::colour_token::ACCENT_TEXT);
        CHECK(rows[2].text == kit::colour_token::ERR);
        asked.click(rows[2].bounds.centre());
        CHECK(chosen == usize{2});
        CHECK(asked.items("row").empty());
        CHECK(asked.open());
        CHECK(shown() == "None");
        CHECK(field().text == kit::colour_token::ERR);

        chosen.reset();
        asked.draw(2);
        CHECK(shown() == "Choose...");
        CHECK(field().text != kit::colour_token::ERR);
        CHECK(asked.icons("tile.texture", size, kit::colour_token::STRONG).empty());
    }

    TEST_CASE("prompt - a checkbox is ticked by a click, and explains itself under the pointer") {
        bool ticked = false;
        const auto make = [&] {
            prompt question("Continue Without Undo");
            question.add_checkbox(
              "Don't Ask Again", ticked, [&](bool checked) { ticked = checked; }, "Deleting still asks."
            );
            question.add_button("Continue", button_look::PRIMARY);
            return question;
        };
        asked_prompt asked(make);
        const auto box = [&] {
            const auto found = asked.items("check");
            REQUIRE(found.size() == 1);
            return found.front();
        };
        const math::vec2 at = box().bounds.centre();
        const auto clear = box().fill;
        asked.rest_pointer(at);
        CHECK(asked.tooltip() == "Deleting still asks.");
        asked.click(at);
        CHECK(ticked);
        CHECK(box().fill != clear);
        asked.click(at);
        CHECK_FALSE(ticked);
        CHECK(asked.open());
    }

    TEST_CASE("prompt - the first text field has the keyboard as the prompt opens, and tells every change") {
        std::string name = {};
        std::string note = {};
        presses done = {};
        const auto make = [&] {
            prompt question("Save Layout");
            question.add_text_field("Name", name, [&](std::string_view text) { name = text; });
            question.add_text_field("Note", note, [&](std::string_view text) { note = text; });
            question.add_button("Save", button_look::PRIMARY, [&] { done.emplace_back("Save"); });
            question.add_button("Cancel");
            return question;
        };
        asked_prompt asked(make, {.fonts = false});
        ImGui::GetIO().AddInputCharactersUTF8("Wide");
        asked.draw(2);
        CHECK(name == "Wide");
        CHECK(note.empty());
        asked.press(ImGuiKey_Enter);
        CHECK(done == only("Save"));
        CHECK_FALSE(asked.open());
    }

    TEST_CASE("prompt - words under a control stand close to it, and the next control further away") {
        const auto make = [] {
            prompt question("Delete Files");
            question.begin_content_box();
            for (const std::string_view name : {"crate", "barrel"}) {
                string_builder label = {};
                label.append_asset_ref(std::format("assets://{}.png", name));
                question.add_dropdown(std::move(label), {{"None"}}, 0, {});
                question.add_text_line(string_builder().append_note(std::format("Used by {}", name)));
            }
            question.end_content_box();
            question.add_button("Delete", button_look::DESTRUCTIVE);
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            const auto controls = asked.items("dropdown");
            REQUIRE(controls.size() == 2);
            const kit::rect first = asked.text("Used by crate");
            CHECK(close_to(first.min.y, controls[0].bounds.max.y + asked.px(1.0f)));
            CHECK(close_to(controls[1].bounds.min.y, first.max.y + asked.px(10.0f)));
            CHECK(close_to(asked.text("Used by barrel").min.y, controls[1].bounds.max.y + asked.px(1.0f)));
            // The names stand at the left, and the controls below each other at the right.
            CHECK(asked.text("crate.png").min.x == asked.text("barrel.png").min.x);
            CHECK(asked.text("crate.png").max.x < controls[0].bounds.min.x);
            CHECK(controls[0].bounds.min.x == controls[1].bounds.min.x);
            CHECK(controls[0].bounds.max.x == asked.box().max.x - asked.px(BOX_SIDE));
        }
    }

    TEST_CASE("prompt - a progress bar is as long as the share that is done, with the count below it") {
        usize done = 2;
        usize total = 8;
        const auto make = [&] {
            prompt question("Importing Assets");
            question.add_progress(done, total);
            question.add_button("Cancel");
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            done = 2;
            total = 8;
            asked_prompt asked(make, {.scale = scale});
            const auto bar = [&] {
                const auto &items = asked.widgets().record().items();
                const auto found = std::ranges::find(items, kit::widget_kind::PROGRESS, &kit::record_item::kind);
                REQUIRE(found != items.end());
                return found->bounds;
            };
            const auto filled = [&] {
                const auto found = asked.shapes(kit::colour_token::ACCENT, bar().inset(-1.0f));
                REQUIRE(found.has_value());
                return *found;
            };
            const kit::rect track = bar();
            CHECK(track.min.x == asked.window().min.x + asked.px(INSET));
            CHECK(track.max.x == asked.window().max.x - asked.px(INSET));
            CHECK(close_to(filled().min.x, track.min.x, 2.0f));
            CHECK(close_to(filled().width(), track.width() * 0.25f, 2.0f));
            const kit::rect count = asked.text("2 of 8");
            CHECK(close_to(count.min.y, track.max.y + asked.px(LIST_GAP)));
            CHECK(asked.letters(kit::colour_token::MUTED, count).has_value());

            done = 8;
            asked.draw(2);
            CHECK(close_to(filled().width(), track.width(), 2.0f));

            // Nobody knows how much there is: a part of the bar moves along it.
            total = 0;
            asked.draw(2);
            CHECK(asked.texts().empty());
            const f32 before = filled().min.x;
            asked.draw(10);
            CHECK(filled().min.x != before);
            CHECK(filled().width() < track.width());
        }
    }

    TEST_CASE("prompt - the step that runs is bold beside a ring that shows how much of it is done") {
        usize done = 1;
        usize total = 4;
        step_state build = step_state::RUNNING;
        const auto make = [&] {
            prompt question("Export");
            question.add_step({.name = "Prepare Assets", .state = step_state::DONE}, {});
            question.add_step({.name = "Build Scripts", .state = build, .done = done, .total = total}, {});
            question.add_step({.name = "Export Files", .state = step_state::WAITING}, {});
            question.add_step({.name = "Final Checks", .state = step_state::FAILED}, {});
            question.add_button("Cancel");
            return question;
        };
        struct step_look {
            std::string_view name = {};
            kit::colour_token colour = kit::colour_token::MUTED;
            kit::type_role role = kit::type_role::BODY;
        };
        const std::array<step_look, 4> looks = {{
            {"Prepare Assets", kit::colour_token::BODY_TEXT},
            {"Build Scripts", kit::colour_token::STRONG, kit::type_role::HEADING},
            {"Export Files"},
            {"Final Checks"},
        }};
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            done = 1;
            total = 4;
            build = step_state::RUNNING;
            asked_prompt asked(make, {.scale = scale});
            const auto width_in = [&](std::string_view name, kit::colour_token colour) {
                CAPTURE(name);
                const auto letters = asked.letters(colour, asked.text(name));
                REQUIRE(letters.has_value());
                return letters->width();
            };
            for (const auto &[name, colour, role] : looks) {
                CAPTURE(name);
                CHECK(close_to(width_in(name, colour), asked.width_of(name, role), 2.0f * LETTER_EDGE * scale));
            }
            const f32 bold = width_in("Build Scripts", kit::colour_token::STRONG);

            const auto rings = asked.items("running");
            REQUIRE(rings.size() == 1);
            const kit::rect ring = rings.front().bounds;
            CHECK(ring.width() == ring.height());
            CHECK(asked.text("Build Scripts").min.x >= ring.max.x + asked.px(4.0f));
            CHECK(close_to(ring.centre().y, asked.text("Build Scripts").centre().y));

            // Its end goes round from the top, like the hand of a clock.
            const auto tip = [&] {
                const auto found = asked.shapes(kit::colour_token::ACCENT, ring.inset(-1.0f));
                REQUIRE(found.has_value());
                return found->centre() - ring.centre();
            };
            const f32 outward = ring.width() * 0.3f;
            const f32 sideways = ring.width() * 0.15f;
            CHECK(tip().x > outward);
            CHECK(std::abs(tip().y) < sideways);
            done = 2;
            asked.draw(2);
            CHECK(tip().y > outward);
            CHECK(std::abs(tip().x) < sideways);
            // Nobody knows how much there is: it keeps turning.
            total = 0;
            asked.draw(2);
            const math::vec2 before = tip();
            asked.draw(10);
            const math::vec2 way = tip() - before;
            CHECK(std::max(std::abs(way.x), std::abs(way.y)) > sideways);

            // Once it is over its name is as thin as the others, and so narrower.
            build = step_state::DONE;
            asked.draw(2);
            CHECK(asked.items("running").empty());
            CHECK(bold > width_in("Build Scripts", kit::colour_token::BODY_TEXT) + 1.0f);
        }
    }

    TEST_CASE("prompt - the triangle beside Output points down over an open output and aside at a closed one") {
        bool open = false;
        const std::vector<string_builder> log = {string_builder("Cooked crate.png")};
        const auto make = [&] {
            prompt question("Export");
            question.add_step(
              {.name = "Prepare Assets", .state = step_state::DONE, .log = log, .open = open},
              [&](bool opens) { open = opens; }
            );
            question.add_button("Close");
            return question;
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            open = false;
            asked_prompt asked(make, {.scale = scale});
            const auto toggle = [&] {
                const auto found = asked.items("log");
                REQUIRE(found.size() == 1);
                return found.front().bounds;
            };
            // The pointer lies on it after a click, which makes it brighter.
            const auto triangle = [&](kit::colour_token colour) {
                const kit::rect all = toggle();
                const auto found = asked.shapes(colour, {all.min, {all.min.x + asked.px(8.0f), all.max.y}});
                REQUIRE(found.has_value());
                return *found;
            };
            const kit::rect closed = triangle(kit::colour_token::MUTED);
            CHECK(closed.height() > closed.width());
            CHECK_FALSE(asked.shows("Cooked crate.png"));
            asked.click(toggle().centre());
            CHECK(open);
            const kit::rect opened = triangle(kit::colour_token::STRONG);
            CHECK(opened.width() > opened.height());
            CHECK(asked.shows("Cooked crate.png"));
            asked.click(toggle().centre());
            CHECK_FALSE(open);
            CHECK_FALSE(asked.shows("Cooked crate.png"));
        }
    }

    /*-----------------------------------------------------------------------*/
    // The ready-made prompts

    TEST_CASE("delete_prompt - one file is asked about in a sentence, and only its red button deletes") {
        int deleted = 0;
        bool works = true;
        const auto make = [&] {
            prompts::deletion request = {};
            request.names = {"assets://textures/door.png"};
            request.confirm = [&] {
                ++deleted;
                return works;
            };
            return prompts::delete_prompt(std::move(request));
        };
        asked_prompt asked(make);
        CHECK(asked.title_text() == "Delete File");
        CHECK(asked.texts() == std::vector<std::string>{"Delete door.png?"});
        (void) asked.asset_icon("tile.texture", asked.text("Delete door.png?"));
        CHECK(asked.items("content").empty());
        // Undo brings it back, so nothing warns.
        CHECK_FALSE(asked.shapes(kit::colour_token::WARNING, asked.window()).has_value());
        check_button_row(asked, {"Delete", "Cancel"});
        const auto row = asked.buttons();
        REQUIRE(row.size() == 2);
        check_button_look(asked, row.front().item.bounds, button_look::DESTRUCTIVE);
        check_button_look(asked, row.back().item.bounds, button_look::PLAIN);
        SUBCASE("Delete") {
            asked.click_button("Delete");
            CHECK(deleted == 1);
            CHECK_FALSE(asked.open());
        }
        SUBCASE("Delete, which does not work the first time") {
            works = false;
            asked.click_button("Delete");
            CHECK(deleted == 1);
            REQUIRE(asked.open());
            works = true;
            asked.click_button("Delete");
            CHECK(deleted == 2);
            CHECK_FALSE(asked.open());
        }
        SUBCASE("Cancel") {
            asked.click_button("Cancel");
            CHECK(deleted == 0);
            CHECK_FALSE(asked.open());
        }
        SUBCASE("Escape") {
            asked.press(ImGuiKey_Escape);
            CHECK(deleted == 0);
            CHECK_FALSE(asked.open());
        }
        SUBCASE("Enter") {
            asked.press(ImGuiKey_Enter);
            CHECK(deleted == 0);
        }
    }

    TEST_CASE("delete_prompt - several files stand in a box, and what Undo can't bring back is said") {
        bool permanent = false;
        SUBCASE("Undo brings them back") {}
        SUBCASE("they are gone for good") {
            permanent = true;
        }
        const auto make = [&] {
            prompts::deletion request = {};
            request.names = {"assets://a/icon.png", "assets://b/icon.png", "assets://scenes/harbour.scene.json"};
            request.permanent = permanent;
            return prompts::delete_prompt(std::move(request));
        };
        asked_prompt asked(make);
        CHECK(asked.title_text() == "Delete Files");
        // Two of one name are told apart by their folders.
        std::vector<std::string> expected = {
            "The following files will be deleted:", "icon.png   a", "icon.png   b", "harbour"
        };
        if (permanent) {
            expected.emplace_back("This can't be undone.");
        }
        CHECK(asked.texts() == expected);
        const kit::rect box = asked.box();
        for (const std::string_view name : {"icon.png   a", "icon.png   b", "harbour"}) {
            CAPTURE(name);
            const kit::rect line = asked.text(name);
            CHECK(line.min.y > box.min.y);
            CHECK(line.max.y < box.max.y);
            (void) asked.asset_icon(name == "harbour" ? "tile.scene" : "tile.texture", line);
            CHECK(asked.letters(kit::colour_token::STRONG, line).has_value());
            CHECK(asked.letters(kit::colour_token::MUTED, line).has_value() == (name != "harbour"));
        }
        CHECK(asked.text(expected.front()).max.y < box.min.y);
        if (permanent) {
            CHECK(asked.text("This can't be undone.").min.y > box.max.y);
        }
        const auto warning = asked.icons("asset.problem", TITLE_ICON, kit::colour_token::WARNING);
        CHECK(warning.size() == (permanent ? usize{1} : usize{0}));
        check_button_row(asked, {"Delete", "Cancel"});
    }

    TEST_CASE("delete_prompt - names what is deleted, and shows it with the icon of its kind") {
        struct subject_look {
            prompt_subject subject = prompt_subject::FILE;
            std::string_view one = {};
            std::string_view many = {};
            std::string_view name = {};
            std::string_view shown = {};
            std::string_view icon = {};
        };
        const std::array<subject_look, 8> looks = {{
            {prompt_subject::FILE, "File", "Files", "assets://notes.txt", "notes.txt", "tile.file"},
            {prompt_subject::FOLDER, "Folder", "Folders", "assets://old.things", "old.things", "asset.folder"},
            {prompt_subject::ASSET, "Asset", "Assets", "assets://wood.cmat", "wood.cmat", "tile.material"},
            {prompt_subject::SCENE, "Scene", "Scenes", "assets://main.scene.json", "main", "tile.scene"},
            {prompt_subject::SCRIPT, "Script", "Scripts", "assets://Swing.cs", "Swing.cs", "tile.script"},
            {prompt_subject::ENTITY, "Entity", "Entities", "Lamp", "Lamp", "component.transform"},
            {prompt_subject::THEME, "Theme", "Themes", "Dusk", "Dusk", "tile.ui"},
            {prompt_subject::LAYOUT, "Layout", "Layouts", "Wide", "Wide", "tile.ui"},
        }};
        for (const auto &look : looks) {
            CAPTURE(look.one);
            std::vector<std::string> names = {std::string(look.name)};
            const auto make = [&] {
                prompts::deletion request = {};
                request.subject = look.subject;
                request.names = names;
                return prompts::delete_prompt(std::move(request));
            };
            asked_prompt asked(make, {.fonts = false});
            const auto sentence = std::format("Delete {}?", look.shown);
            CHECK(asked.title_text() == std::format("Delete {}", look.one));
            CHECK(asked.texts() == std::vector<std::string>{sentence});
            (void) asked.asset_icon(look.icon, asked.text(sentence));

            names.emplace_back("Another");
            asked.draw(3);
            const auto lower = core::str::to_lower(look.many);
            CHECK(asked.title_text() == std::format("Delete {}", look.many));
            const auto texts = asked.texts();
            REQUIRE(texts.size() == 3);
            CHECK(texts[0] == std::format("The following {} will be deleted:", lower));
            CHECK(texts[1] == look.shown);
            (void) asked.asset_icon(look.icon, asked.text(look.shown));
        }
    }

    TEST_CASE("move_prompt - says what is moved and where to, each with its icon") {
        std::vector<std::string> names = {"assets://textures/door.png"};
        std::string folder = "assets://old/";
        const auto make = [&] {
            prompts::moving request = {};
            request.names = names;
            request.folder = folder;
            return prompts::move_prompt(std::move(request));
        };
        asked_prompt asked(make);
        CHECK(asked.title_text() == "Move File");
        CHECK(asked.texts() == std::vector<std::string>{"Move door.png to old?"});
        const kit::rect line = asked.text("Move door.png to old?");
        CHECK(asked.asset_icon("tile.texture", line).max.x < asked.asset_icon("asset.folder", line).min.x);
        CHECK(asked.items("content").empty());

        folder.clear();
        asked.draw(3);
        CHECK(asked.texts() == std::vector<std::string>{"Move door.png to assets?"});

        folder = "assets://old";
        names.emplace_back("assets://scenes/harbour.scene.json");
        asked.draw(3);
        CHECK(asked.title_text() == "Move Files");
        CHECK(asked.texts() == std::vector<std::string>{
          "The following files will be moved to old:", "door.png", "harbour"
        });
        const kit::rect sentence = asked.text("The following files will be moved to old:");
        (void) asked.asset_icon("asset.folder", sentence);
        const kit::rect box = asked.box();
        CHECK(sentence.max.y < box.min.y);
        CHECK(asked.text("door.png").min.y > box.min.y);
        CHECK(asked.text("harbour").max.y < box.max.y);
        (void) asked.asset_icon("tile.scene", asked.text("harbour"));
    }

    TEST_CASE("move_prompt - Move is its blue button and Enter's, and Cancel leaves the files where they are") {
        int moved = 0;
        const auto make = [&] {
            prompts::moving request = {};
            request.names = {"assets://textures/door.png"};
            request.folder = "assets://old";
            request.confirm = count_in(moved);
            return prompts::move_prompt(std::move(request));
        };
        asked_prompt asked(make);
        check_button_row(asked, {"Move", "Cancel"});
        check_button_look(asked, asked.buttons().front().item.bounds, button_look::PRIMARY);
        int expected = 0;
        SUBCASE("Move") {
            asked.click_button("Move");
            expected = 1;
        }
        SUBCASE("Enter") {
            asked.press(ImGuiKey_Enter);
            expected = 1;
        }
        SUBCASE("Cancel") {
            asked.click_button("Cancel");
        }
        SUBCASE("Escape") {
            asked.press(ImGuiKey_Escape);
        }
        CHECK(moved == expected);
        CHECK_FALSE(asked.open());
    }

    TEST_CASE("recovery_prompt - one file shows its name, when it was saved, and its size in a column") {
        constexpr std::string_view SAVED = "02:00pm on December 28th 2026";
        constexpr std::string_view SIZE = "48.2 KB, 2.1 KB more than the saved file";
        std::string size(SIZE);
        const auto make = [&] {
            prompts::recovery request = {};
            request.files.push_back({"assets://scenes/harbour.scene.json", std::string(SAVED), size});
            return prompts::recovery_prompt(std::move(request));
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            size = SIZE;
            asked_prompt asked(make, {.scale = scale});
            constexpr std::string_view INTRO = "The following file was recovered after an unexpected shutdown:";
            CHECK(asked.title_text() == "File Recovery");
            CHECK(asked.icons("asset.problem", TITLE_ICON, kit::colour_token::WARNING).size() == 1);
            CHECK(asked.window().width() == asked.px(WIDTH));
            CHECK(asked.texts() == std::vector<std::string>{
              std::string(INTRO), "File", "harbour", "Last Saved", std::string(SAVED), "Size", std::string(SIZE)
            });
            const kit::rect box = asked.box();
            const f32 left = box.min.x + asked.px(BOX_SIDE);
            const f32 column = left + asked.width_of("Last Saved") + asked.px(16.0f);
            f32 top = box.min.y + asked.px(BOX_TOP);
            const std::array<std::pair<std::string_view, std::string_view>, 3> lines = {{
                {"File", "harbour"}, {"Last Saved", SAVED}, {"Size", SIZE},
            }};
            for (const auto &[label, value] : lines) {
                CAPTURE(label);
                CHECK(asked.text(label).min.x == left);
                CHECK(asked.text(label).min.y == top);
                CHECK(close_to(asked.text(value).min.x, column));
                CHECK(asked.text(value).min.y == top);
                // Each fits in one line.
                CHECK(asked.text(value).height() == asked.px(TEXT_LINE));
                CHECK(asked.letters(kit::colour_token::MUTED, asked.text(label)).has_value());
                top += asked.px(TEXT_LINE) + asked.px(LIST_GAP);
            }
            CHECK(close_to(asked.asset_icon("tile.scene", asked.text("harbour")).min.x, column));
            CHECK(asked.letters(kit::colour_token::BODY_TEXT, asked.text(SAVED)).has_value());
            CHECK_FALSE(asked.letters(kit::colour_token::ERR, box).has_value());

            // Nothing to compare it with: the line is not there at all.
            size.clear();
            asked.draw(3);
            CHECK_FALSE(asked.shows("Size"));
            CHECK(asked.texts().size() == 5);
            CHECK(asked.box().height() == 2.0f * asked.px(TEXT_LINE) + asked.px(LIST_GAP) + 2.0f * asked.px(BOX_TOP));
        }
    }

    TEST_CASE("recovery_prompt - a scene that was never saved has its name, or Untitled, and a scene's icon") {
        std::string name = {};
        std::string shown = {};
        SUBCASE("a name") {
            name = "Harbour";
            shown = "Harbour";
        }
        SUBCASE("none") {
            shown = "Untitled";
        }
        const auto make = [&] {
            prompts::recovery request = {};
            request.files.push_back({name, "02:00pm on December 28th 2026"});
            return prompts::recovery_prompt(std::move(request));
        };
        asked_prompt asked(make);
        const kit::rect line = asked.text(shown);
        const kit::rect icon = asked.asset_icon("tile.scene", line);
        CHECK(asked.letters(kit::colour_token::STRONG, line).has_value());
        // It is nowhere yet, so there is nothing to show or to follow.
        asked.rest_pointer(icon.centre());
        CHECK(asked.tooltip().empty());
        asked.click(icon.centre());
        CHECK(asked.widgets().take_link().empty());
    }

    TEST_CASE("recovery_prompt - several files stand in a wide table, a line for each") {
        const std::array<std::array<std::string, 3>, 2> rows = {{
            {"Harbour", "02:00pm on December 28th 2026", "48.2 KB, 2.1 KB more than the saved file"},
            {"Lighthouse", "01:58pm on December 28th 2026", "12.9 KB, 310 bytes less than the saved file"},
        }};
        const auto make = [&] {
            prompts::recovery request = {};
            for (const auto &row : rows) {
                request.files.push_back({std::format("assets://scenes/{}.scene.json", row[0]), row[1], row[2]});
            }
            return prompts::recovery_prompt(std::move(request));
        };
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            asked_prompt asked(make, {.scale = scale});
            CHECK(asked.window().width() == asked.px(840.0f));
            const auto texts = asked.texts();
            REQUIRE(texts.size() == 7);
            CHECK(texts[0] == "The following files were recovered after an unexpected shutdown:");
            const kit::rect box = asked.box();
            f32 top = box.min.y + asked.px(BOX_TOP);
            for (const auto &row : rows) {
                CAPTURE(row[0]);
                for (usize column = 0; column < row.size(); ++column) {
                    CAPTURE(column);
                    const kit::rect cell = asked.text(row[column]);
                    CHECK(cell.min.y == top);
                    CHECK(cell.height() == asked.px(TEXT_LINE));
                    CHECK(cell.min.x == asked.text(rows[0][column]).min.x);
                    // The time and the size are quiet, only the name stands out.
                    CHECK(asked.letters(kit::colour_token::STRONG, cell).has_value() == (column == 0));
                    const bool quiet = asked.letters(kit::colour_token::MUTED, cell).has_value();
                    CHECK(quiet == (column != 0));
                    if (column != 0) {
                        CHECK(cell.min.x > asked.text(row[column - 1]).max.x);
                    }
                }
                (void) asked.asset_icon("tile.scene", asked.text(row[0]));
                top += asked.px(TEXT_LINE) + asked.px(LIST_GAP);
            }
            check_button_row(asked, {"Keep", "Save As...", "Discard", "Later"});
        }
    }

    TEST_CASE("recovery_prompt - its four buttons keep, save elsewhere, discard, and wait") {
        presses done = {};
        const auto make = [&] {
            const auto note = [&](std::string_view label) {
                return [&done, label] {
                    done.emplace_back(label);
                    return true;
                };
            };
            prompts::recovery request = {};
            request.files.push_back({"assets://main.scene.json", "02:00pm on December 28th 2026"});
            request.keep = note("Keep");
            request.saveAs = note("Save As...");
            request.discard = note("Discard");
            request.later = note("Later");
            return prompts::recovery_prompt(std::move(request));
        };
        for (const auto &kind : FOUR_BUTTONS) {
            CAPTURE(kind.label);
            done.clear();
            asked_prompt asked(make, {.fonts = false});
            asked.click_button(kind.label);
            CHECK(done == only(kind.label));
            CHECK_FALSE(asked.open());
        }
        asked_prompt asked(make);
        done.clear();
        check_button_row(asked, {"Keep", "Save As...", "Discard", "Later"});
        const auto row = asked.buttons();
        REQUIRE(row.size() == FOUR_BUTTONS.size());
        for (usize index = 0; index < row.size(); ++index) {
            CAPTURE(row[index].label);
            check_button_look(asked, row[index].item.bounds, FOUR_BUTTONS[index].look);
        }
        // Escape decides nothing: the copy is offered again.
        asked.press(ImGuiKey_Escape);
        CHECK(done == only("Later"));
        CHECK_FALSE(asked.open());
    }

    TEST_CASE("recovery_prompt - an answer that can't be carried out leaves the prompt up with the reason in red") {
        std::string_view answer = {};
        SUBCASE("Later") {
            answer = "Later";
        }
        SUBCASE("Discard") {
            answer = "Discard";
        }
        constexpr std::string_view REASON = "The scene can't be opened while the game plays.";
        std::string problem = {};
        bool playing = true;
        int answered = 0;
        const auto make = [&] {
            const auto decide = [&] {
                ++answered;
                problem = playing ? std::string(REASON) : std::string();
                return !playing;
            };
            prompts::recovery request = {};
            request.files.push_back({"assets://main.scene.json", "02:00pm on December 28th 2026"});
            request.discard = decide;
            request.later = decide;
            request.problem = problem;
            return prompts::recovery_prompt(std::move(request));
        };
        asked_prompt asked(make);
        CHECK_FALSE(asked.shows(REASON));
        const usize before = asked.texts().size();
        asked.click_button(answer);
        asked.draw(3);
        REQUIRE(asked.open());
        CHECK(answered == 1);
        CHECK(asked.texts().size() == before + 1);
        const kit::rect line = asked.text(REASON);
        CHECK(asked.letters(kit::colour_token::ERR, line).has_value());
        CHECK(line.min.y >= asked.box().max.y);
        CHECK(line.max.y <= asked.buttons().front().item.bounds.min.y);
        check_button_row(asked, {"Keep", "Save As...", "Discard", "Later"});
        // The same answer again, once nothing is in its way.
        playing = false;
        asked.click_button(answer);
        CHECK(answered == 2);
        CHECK_FALSE(asked.open());
    }

    TEST_CASE("broken_reference_prompt - names the missing file and offers what can be done about it") {
        presses done = {};
        bool replaces = true;
        bool removes = true;
        std::vector<std::string> labels = {};
        SUBCASE("another file or no reference") {
            labels = {"Replace...", "Remove References", "Cancel"};
        }
        SUBCASE("only another file") {
            removes = false;
            labels = {"Replace...", "Cancel"};
        }
        SUBCASE("only no reference") {
            replaces = false;
            labels = {"Remove References", "Cancel"};
        }
        SUBCASE("nothing") {
            replaces = false;
            removes = false;
            labels = {"Cancel"};
        }
        const auto make = [&] {
            const auto note = [&](std::string_view label) {
                return [&done, label] {
                    done.emplace_back(label);
                    return true;
                };
            };
            prompts::broken_reference request = {};
            request.missing = "assets://textures/door.png";
            if (replaces) {
                request.replace = note("Replace...");
            }
            if (removes) {
                request.remove = note("Remove References");
            }
            return prompts::broken_reference_prompt(std::move(request));
        };
        {
            asked_prompt asked(make);
            asked.widgets().set_link_check([](std::string_view) { return false; });
            CHECK(asked.title_text() == "Broken Reference");
            CHECK(asked.icons("asset.problem", TITLE_ICON, kit::colour_token::WARNING).size() == 1);
            CHECK(asked.texts() == std::vector<std::string>{"The file door.png is missing."});
            const kit::rect icon = asked.asset_icon("tile.texture", asked.text("The file door.png is missing."));
            asked.rest_pointer(icon.centre());
            CHECK(asked.tooltip() == "Missing: assets/textures/door.png");
            check_button_row(asked, labels);
            for (const auto &shown : asked.buttons()) {
                CAPTURE(shown.label);
                const auto look = shown.label == "Replace..." ? button_look::PRIMARY :
                  shown.label == "Cancel" ? button_look::PLAIN : button_look::DESTRUCTIVE;
                check_button_look(asked, shown.item.bounds, look);
            }
            asked.press(ImGuiKey_Enter);
            CHECK(done == (replaces ? only("Replace...") : presses()));
        }
        for (const auto &label : labels) {
            CAPTURE(label);
            done.clear();
            asked_prompt asked(make, {.fonts = false});
            asked.click_button(label);
            CHECK(done == (label == "Cancel" ? presses() : only(label)));
            CHECK_FALSE(asked.open());
        }
        done.clear();
        asked_prompt asked(make, {.fonts = false});
        asked.press(ImGuiKey_Escape);
        CHECK(done.empty());
        CHECK_FALSE(asked.open());
    }

    TEST_CASE("broken_reference_prompt - Remove Anyway shows the files that keep a dead link") {
        usize dead = 2;
        std::shared_ptr<prompt> users = {};
        int removed = 0;
        const auto list_users = [&] {
            // Made once and kept, as the Assets panel does.
            users = std::make_shared<prompt>();
            users->begin_content_box();
            users->add_subtitle("Used By");
            users->add_asset_lines({"assets://scenes/harbour.scene.json"});
            users->end_content_box();
            users->add_text_line("The following files will keep a dead link:");
            users->begin_content_box();
            users->add_asset_lines(file_paths(dead), dead);
            users->end_content_box();
        };
        list_users();
        const auto make = [&] {
            prompts::broken_reference request = {};
            request.missing = "assets://wood.cmat";
            request.users = users;
            request.replace = [] { return true; };
            request.remove = count_in(removed);
            request.anyway = true;
            return prompts::broken_reference_prompt(std::move(request));
        };
        asked_prompt asked(make);
        CHECK(asked.texts() == std::vector<std::string>{
          "The file wood.cmat is missing.", "Used By", "harbour", "The following files will keep a dead link:",
          "file_0.png", "file_1.png"
        });
        const auto boxes = asked.items("content");
        REQUIRE(boxes.size() == 2);
        const kit::rect harbour = asked.text("harbour");
        const kit::rect sentence = asked.text("The following files will keep a dead link:");
        const kit::rect file = asked.text("file_0.png");
        CHECK(asked.text("The file wood.cmat is missing.").max.y < boxes.front().bounds.min.y);
        CHECK(harbour.max.y < boxes.front().bounds.max.y);
        CHECK(sentence.min.y > boxes.front().bounds.max.y);
        CHECK(sentence.max.y < boxes.back().bounds.min.y);
        CHECK(file.min.y > boxes.back().bounds.min.y);
        CHECK(asked.text("file_1.png").max.y < boxes.back().bounds.max.y);
        (void) asked.asset_icon("tile.scene", harbour);
        (void) asked.asset_icon("tile.texture", file);
        check_button_row(asked, {"Replace...", "Remove Anyway", "Cancel"});
        const auto row = asked.buttons();
        REQUIRE(row.size() == 3);
        check_button_look(asked, row[1].item.bounds, button_look::DESTRUCTIVE);

        // However many there are, all of them can be seen, and the buttons too.
        dead = 700;
        list_users();
        asked.draw(3);
        CHECK(asked.window().max.y <= 1200.0f);
        const auto longer = asked.items("content");
        REQUIRE(longer.size() == 2);
        asked.scroll_to_end(longer.back().bounds.centre());
        CHECK(asked.shows("file_699.png"));
        asked.click_button("Remove Anyway");
        CHECK(removed == 1);
        CHECK_FALSE(asked.open());
    }

    TEST_CASE("message_prompt - says one thing, and OK, Enter, and Escape all close it") {
        prompt_icon icon = icons::NONE;
        const auto make = [&] {
            return prompts::message_prompt("Import Failed", "The file can't be read.", icon);
        };
        asked_prompt asked(make);
        CHECK(asked.title_text() == "Import Failed");
        CHECK(asked.texts() == std::vector<std::string>{"The file can't be read."});
        CHECK_FALSE(asked.shapes(kit::colour_token::ERR, asked.window()).has_value());
        check_button_row(asked, {"OK"});
        check_button_look(asked, asked.buttons().front().item.bounds, button_look::PRIMARY);
        icon = icons::FAILED;
        asked.draw(2);
        CHECK(asked.icons("asset.problem", TITLE_ICON, kit::colour_token::ERR).size() == 1);
        SUBCASE("OK") {
            asked.click_button("OK");
        }
        SUBCASE("Enter") {
            asked.press(ImGuiKey_Enter);
        }
        SUBCASE("Escape") {
            asked.press(ImGuiKey_Escape);
        }
        CHECK_FALSE(asked.open());
    }
}
