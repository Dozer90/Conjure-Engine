#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor/ui/own_layouts.h"

#include "conjure/core/vfs/native_file_system.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace conjure::editor::ui {

    namespace {
        [[nodiscard]] layout_snapshot own_layout_sample() {
            layout_snapshot data = {};
            data.dock.children = {
              {.tabs = {{"viewport", true}, {"game", false}}, .front = "viewport"},
              {.tabs = {{"module.notes", true}}},
            };
            data.dock.share = 0.3f;
            data.dock.vertical = true;
            data.floating.push_back({
              .x = 0.4f, .y = 0.3f, .w = 0.2f, .h = 0.5f, .tree = {.tabs = {{"console", true}}}
            });
            return data;
        }
    }

    TEST_SUITE("editor/ui/own_layouts") {
        TEST_CASE("own_layouts - named layouts survive restart and edits keep their identity") {
            const testing::temp_directory directory = {};
            own_layouts first = {};
            CONJURE_REQUIRE_OK(first.load(directory.path()));
            const auto data = own_layout_sample();
            CONJURE_REQUIRE_OK(first.save(" Coding ", data));
            const auto id = first.entries().front().id;
            REQUIRE_FALSE(id.empty());
            CHECK(first.entries().front().name == "Coding");
            CONJURE_REQUIRE_OK(first.save("Animation", data));
            CHECK(first.entries().size() == 2);
            own_layouts second = {};
            CONJURE_REQUIRE_OK(second.load(directory.path()));
            REQUIRE(second.find(id) != nullptr);
            CHECK(second.find(id)->data == data);
            auto changed = data;
            changed.dock.children.front().tabs.back().open = true;
            CONJURE_REQUIRE_OK(second.update(id, changed));
            CONJURE_REQUIRE_OK(second.rename(id, "Scripting"));
            own_layouts third = {};
            CONJURE_REQUIRE_OK(third.load(directory.path()));
            REQUIRE(third.find(id) != nullptr);
            CHECK(third.find(id)->name == "Scripting");
            CHECK(third.find(id)->data == changed);
            CONJURE_REQUIRE_OK(third.remove(id));
            own_layouts fourth = {};
            CONJURE_REQUIRE_OK(fourth.load(directory.path()));
            REQUIRE(fourth.entries().size() == 1);
            CHECK(fourth.entries().front().name == "Animation");
            CHECK(fourth.find(id) == nullptr);
        }

        TEST_CASE("own_layouts - invalid or occupied names never replace an entry") {
            const testing::temp_directory directory = {};
            own_layouts layouts = {};
            CONJURE_REQUIRE_OK(layouts.load(directory.path()));
            const auto data = own_layout_sample();
            CONJURE_REQUIRE_OK(layouts.save("Coding", data));
            CONJURE_REQUIRE_OK(layouts.save("Lighting", data));
            for (const auto *name : {" ", "default", "coDING", "A\nB"}) {
                CAPTURE(name);
                CHECK_FALSE(layouts.save(name, data).has_value());
                CHECK_FALSE(layouts.rename(layouts.entries().back().id, name).has_value());
            }
            CHECK(layouts.entries().size() == 2);
            CHECK(layouts.entries().back().name == "Lighting");
        }

        TEST_CASE("own_layouts - a damaged file stays blocked even after another program removes it") {
            const testing::temp_directory directory = {};
            core::vfs::native_file_system files(directory.path());
            for (const auto *raw : {"", "{", R"({"version":2,"layouts":[]})", R"({"version":1,"layouts":[{}]})"}) {
                CAPTURE(raw);
                CONJURE_REQUIRE_OK(files.write_text_file("layouts.json", raw));
                own_layouts layouts = {};
                CHECK_FALSE(layouts.load(directory.path()).has_value());
                CHECK_FALSE(layouts.save("Coding", own_layout_sample()).has_value());
                const auto retained = files.read_text_file("layouts.json");
                CONJURE_REQUIRE_OK(retained);
                CHECK(retained.value() == raw);
                CONJURE_REQUIRE_OK(files.remove("layouts.json"));
                CHECK_FALSE(layouts.save("Coding", own_layout_sample()).has_value());
                CHECK_FALSE(files.exists("layouts.json"));
            }
        }

        TEST_CASE("own_layouts - an unreadable location never becomes a write target in that session") {
            const testing::temp_directory directory = {};
            core::vfs::native_file_system files(directory.path());
            CONJURE_REQUIRE_OK(files.create_directories("layouts.json"));
            own_layouts layouts = {};
            CHECK_FALSE(layouts.load(directory.path()).has_value());
            CHECK_FALSE(layouts.save("Coding", own_layout_sample()).has_value());
            CONJURE_REQUIRE_OK(files.remove("layouts.json"));
            CHECK_FALSE(layouts.save("Coding", own_layout_sample()).has_value());
            CHECK_FALSE(files.exists("layouts.json"));
        }

        TEST_CASE("regression - own_layouts takes another editor's layouts over after one refused attempt") {
            // Every later change was refused until this editor was restarted.
            const testing::temp_directory directory = {};
            const auto data = own_layout_sample();
            own_layouts first = {};
            own_layouts second = {};
            CONJURE_REQUIRE_OK(first.load(directory.path()));
            CONJURE_REQUIRE_OK(first.save("Coding", data));
            const auto id = first.entries().front().id;
            CONJURE_REQUIRE_OK(second.load(directory.path()));
            CONJURE_REQUIRE_OK(first.save("Lighting", data));

            CHECK_FALSE(second.save("Animation", data).has_value());
            CHECK(second.error().empty());
            CHECK(second.entries().size() == 1);
            SUBCASE("the next press saves beside it") {
                CONJURE_REQUIRE_OK(second.save("Animation", data));
            }
            SUBCASE("a name the other editor took stays taken") {
                CHECK_FALSE(second.save("lighting", data).has_value());
                CONJURE_REQUIRE_OK(second.save("Animation", data));
            }
            SUBCASE("an id taken from the list that gets replaced") {
                CONJURE_REQUIRE_OK(second.rename(second.entries().front().id, "Animation"));
                REQUIRE(second.find(id) != nullptr);
                CHECK(second.find(id)->name == "Animation");
                CONJURE_REQUIRE_OK(second.save("Again", data));
            }
            SUBCASE("a third change in between is refused once more") {
                CONJURE_REQUIRE_OK(first.rename(id, "Scripting"));
                CHECK_FALSE(second.save("Animation", data).has_value());
                CONJURE_REQUIRE_OK(second.save("Animation", data));
                REQUIRE(second.find(id) != nullptr);
                CHECK(second.find(id)->name == "Scripting");
            }
            SUBCASE("a layout the other editor removed is gone") {
                CONJURE_REQUIRE_OK(first.remove(id));
                CHECK_FALSE(second.rename(id, "Animation").has_value());
                CHECK_FALSE(second.rename(id, "Animation").has_value());
                CHECK(second.find(id) == nullptr);
                CHECK(second.error().empty());
                CONJURE_REQUIRE_OK(second.save("Animation", data));
                CONJURE_REQUIRE_OK(second.save("Again", data));
            }
            CHECK(second.entries().size() == 3);
            own_layouts after = {};
            CONJURE_REQUIRE_OK(after.load(directory.path()));
            CHECK(after.entries() == second.entries());
        }

        TEST_CASE("own_layouts - outside replacement deletion or creation refuses a stale save") {
            const testing::temp_directory directory = {};
            own_layouts layouts = {};
            CONJURE_REQUIRE_OK(layouts.load(directory.path()));
            const auto data = own_layout_sample();
            core::vfs::native_file_system files(directory.path());
            SUBCASE("creation") {
                own_layouts other = {};
                CONJURE_REQUIRE_OK(other.load(directory.path()));
                CONJURE_REQUIRE_OK(other.save("Elsewhere", data));
                CHECK_FALSE(layouts.save("Coding", data).has_value());
                CHECK(layouts.entries().empty());
                own_layouts after = {};
                CONJURE_REQUIRE_OK(after.load(directory.path()));
                REQUIRE(after.entries().size() == 1);
                CHECK(after.entries().front().name == "Elsewhere");
            }
            SUBCASE("existing") {
                CONJURE_REQUIRE_OK(layouts.save("Coding", data));
                const auto id = layouts.entries().front().id;
                SUBCASE("change") {
                    CONJURE_REQUIRE_OK(files.write_text_file("layouts.json", "outside"));
                    CHECK_FALSE(layouts.remove(id).has_value());
                    const auto kept = files.read_text_file("layouts.json");
                    CONJURE_REQUIRE_OK(kept);
                    CHECK(kept.value() == "outside");
                }
                SUBCASE("deletion") {
                    CONJURE_REQUIRE_OK(files.remove("layouts.json"));
                    CHECK_FALSE(layouts.rename(id, "Changed").has_value());
                    CHECK_FALSE(files.exists("layouts.json"));
                }
                REQUIRE(layouts.find(id) != nullptr);
                CHECK(layouts.find(id)->name == "Coding");
            }
        }
    }
}
