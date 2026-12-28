#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"

#include "editor/ui/settings_window.h"

#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// settings_window.h: the search and the page list Project Settings and Preferences share.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::array<settings_page, 3> PAGES = {{
        {"first", "Window"},
        {"second", "Audio", "Modules"},
        {"third", "Physics", "Modules"},
    }};

    /// <summary>
    /// A settings window over three pages, one of which has a row called "Gravity" unless 'matches' says otherwise.
    /// </summary>
    struct window_view {
        // Without fonts a text has no height of its own, and a page of labels would never be too long for its window.
        kit::fixed_text_metrics metrics{};
        kit_test::kit_test_frame frame{math::vec2(1000.0f, 700.0f)};
        kit::panel_chrome chrome{"Settings", "settings"};
        settings_window window = {};
        std::string shown = "";
        bool gravity = false;
        int rows = 0;       // lines of text on every page
        std::function<settings_match(const settings_page &page)> matches = [this](const settings_page &page) {
            return page.key == "third" ? window.match_row({"Gravity"}, {}) : settings_match::NONE;
        };

        window_view() {
            frame.kit().set_metrics(&metrics);
        }

        void draw(int count = 3) {
            for (int index = 0; index < count; ++index) {
                (void) frame.frame([this] {
                    kit::panel_shell shell(chrome);
                    shell.set_window(settings_window::SIZE);
                    if (!shell.begin()) {
                        return;
                    }
                    const settings_page *page = window.begin(shell, PAGES, matches);
                    shown = page != nullptr ? std::string(page->key) : std::string();
                    gravity = page != nullptr && window.shows({"Gravity"});
                    for (int row = 0; page != nullptr && row < rows; ++row) {
                        kit::label({.text = "Row", .role = kit::type_role::BODY});
                    }
                });
            }
        }

        [[nodiscard]] std::vector<std::string> pages() const {
            std::vector<std::string> keys = {};
            const kit::frame_record &record = kit::current()->record();
            for (const kit::record_item &item : record.items()) {
                if (item.kind == kit::widget_kind::NAV_ROW) {
                    keys.emplace_back(record.key_of(item));
                }
            }
            return keys;
        }

        void click(std::string_view page) {
            const kit::record_item *row = kit::current()->record().find(page);
            REQUIRE(row != nullptr);
            const math::vec2 at = row->bounds.centre();
            frame.set_mouse(at, false);
            draw();
            frame.set_mouse(at, true);
            draw(1);
            frame.set_mouse(at, false);
            draw();
        }

        /// <summary>
        /// The scrolling area the pages are drawn into.
        /// </summary>
        [[nodiscard]] static ImGuiWindow *content() {
            for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
                if (std::string_view(candidate->Name).find("##panel_content") != std::string_view::npos) {
                    return candidate;
                }
            }
            return nullptr;
        }

        /// <summary>
        /// Scrolls the page shown to its end.
        /// </summary>
        void scroll_down() {
            ImGuiWindow *page = content();
            REQUIRE(page != nullptr);
            REQUIRE(page->ScrollMax.y > 0.0f);
            ImGui::SetScrollY(page, page->ScrollMax.y);
            draw();
            // It stays there while the page does.
            REQUIRE(page->Scroll.y == doctest::Approx(page->ScrollMax.y));
        }
    };
}

TEST_SUITE("editor/ui/settings_window") {

    TEST_CASE("settings_window - it starts on the first page, and a click on a row shows another") {
        window_view view = {};
        view.draw();
        CHECK(view.shown == "first");
        CHECK(view.gravity);
        CHECK(view.pages() == std::vector<std::string>{"first", "second", "third"});
        view.click("second");
        CHECK(view.shown == "second");
        CHECK(view.window.selected() == "second");
    }

    TEST_CASE("settings_window - another page starts at its top, however far the one before was scrolled down") {
        window_view view = {};
        view.rows = 120;
        view.draw();
        view.scroll_down();
        SUBCASE("chosen in the list") {
            view.window.select("second");
            view.draw();
            CHECK(view.shown == "second");
        }
        SUBCASE("brought by a search") {
            view.window.set_query("GRAV");
            view.draw();
            CHECK(view.shown == "third");
        }
        REQUIRE(view.content() != nullptr);
        CHECK(view.content()->ScrollMax.y > 0.0f);
        CHECK(view.content()->Scroll.y == doctest::Approx(0.0f));
        // It scrolls as before.
        view.scroll_down();
    }

    TEST_CASE("settings_window - a search keeps matching pages and rows, and says when nothing matches") {
        window_view view = {};
        view.window.select("second");
        view.draw();
        SUBCASE("a page's title shows the whole page") {
            view.window.set_query("  phys ");
            view.draw();
            CHECK(view.pages() == std::vector<std::string>{"third"});
            CHECK(view.shown == "third");
            CHECK(view.gravity);
        }
        SUBCASE("a row brings its page") {
            view.window.set_query("GRAV");
            view.draw();
            CHECK(view.pages() == std::vector<std::string>{"third"});
            CHECK(view.gravity);
        }
        SUBCASE("a page found by its title keeps the chosen one when both match") {
            view.window.set_query("i");
            view.draw();
            CHECK(view.pages() == std::vector<std::string>{"first", "second", "third"});
            CHECK(view.shown == "second");
        }
        SUBCASE("nothing matches") {
            view.window.set_query("nothing of the kind");
            view.draw();
            CHECK(view.pages().empty());
            CHECK(view.shown.empty());
            CHECK(kit::current()->record().find(settings_window::NO_MATCH_KEY) != nullptr);
        }
        // Without the search the chosen page is back.
        view.window.set_query({});
        view.draw();
        CHECK(view.shown == "second");
        CHECK(view.pages().size() == PAGES.size());
    }

    TEST_CASE("settings_window - a search opens the page with that name, then one with such a row, and last a help") {
        using keys = std::vector<std::string>;
        window_view view = {};
        view.matches = [&view](const settings_page &page) {
            if (page.key == "first") {
                return view.window.match_row({"Speed"}, "How fast the physics go. The mixer keeps this rate.");
            }
            if (page.key == "second") {
                return std::max(view.window.match_section({"Mixer"}), view.window.match_row({"Physics rate"}, {}));
            }
            return settings_match::NONE;
        };
        // The page chosen before has only a help that says it.
        view.window.select("first");
        view.draw();
        const auto search = [&view](std::string_view text) {
            view.window.set_query(text);
            view.draw();
            return view.shown;
        };
        // The list keeps its order.
        CHECK(search("physics") == "third");
        CHECK(view.pages() == keys{"first", "second", "third"});
        CHECK(search("rate") == "second");
        CHECK(view.pages() == keys{"first", "second"});
        CHECK(search("mixer") == "second");
        CHECK(search("how fast") == "first");
        // A page chosen in the list of what was found stays, until something else is searched for.
        CHECK(search("physics") == "third");
        view.click("first");
        CHECK(view.shown == "first");
        CHECK(search("physics") == "first");
        CHECK(search("physics r") == "second");
        CHECK(search({}) == "first");
    }
}
