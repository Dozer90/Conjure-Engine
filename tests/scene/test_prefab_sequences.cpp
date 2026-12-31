#include "prefab_test_kit.h"
#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"

#include "scene/prefab_capture.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

// Random sequences over connected prefabs (docs/design/13_scene.md): a scene and a few prefabs, files in memory, and
// steps as a person takes them in the editor, in a random order from a fixed seed. After every step the same checks
// run, so a rule that breaks only after an unusual run of steps shows with its seed and its steps.
//
// The steps so far: place a copy, add a part, change a value, set a reference, move (also out of the copy a part
// belongs to), remove, Create, Apply, Revert, Unpack, and a prefab that goes missing and comes back. Duplicate,
// older files and Undo come with the functions that do them.
//
// Every part carries a number that says which real part it is (prefab_kit::truth). The engine never reads it; the
// checks do.

namespace {

    namespace json = core::json;
    using json::document;
    using scene::NO_ENTRY;
    using scene::prefab_path;
    using namespace prefab_kit;

    constexpr u32 SEQUENCES = 24;
    constexpr u32 STEPS = 28;

    [[nodiscard]] std::string part_text(u64 real, std::optional<u32> speedValue = std::nullopt) {
        if (speedValue.has_value()) {
            return std::format(R"({{"test.speed":{{"value":{}.0}},"test.truth":{{"value":{}}}}})", *speedValue, real);
        }
        return std::format(R"({{"test.truth":{{"value":{}}}}})", real);
    }

    // The wheel: a rim that turns, and below it a nut that names the rim.
    [[nodiscard]] scene::prefab_file first_wheel() {
        scene::prefab_file file = new_prefab("wheel");
        file.entities.push_back(own(1, part_text(1)));
        file.entities.push_back(own(2, part_text(2, 2), under({1}, 1024)));
        file.entities.push_back(own(
          3,
          std::format(
            R"({{"test.entity_holder":{{"other":{},"weight":1}},"test.truth":{{"value":3}}}})",
            scene::FIRST_REFERENCE_NUMBER
          ),
          under({2}, 1024)
        ));
        file.references.push_back({scene::FIRST_REFERENCE_NUMBER, at({2})});
        return file;
    }

    // The car: a body, and the wheel as its instance 11.
    [[nodiscard]] scene::prefab_file first_car() {
        scene::prefab_file file = new_prefab("car");
        file.entities.push_back(own(10, part_text(10)));
        file.entities.push_back(own(12, part_text(12, 5), under({10}, 2048)));
        file.instances.push_back(copy_of(11, 1, under({10}, 1024), "front"));
        return file;
    }

    /// <summary>
    /// The parts two looks differ in, each with what it showed and what it shows now, for a failure's message.
    /// </summary>
    [[nodiscard]] std::string difference(
      const std::map<prefab_path, std::string> &before,
      const std::map<prefab_path, std::string> &now
    ) {
        std::string out = {};
        for (const auto &[name, look] : before) {
            const auto found = now.find(name);
            if (found == now.end()) {
                out += std::format("\n  gone: {} was {}", scene::detail::path_text(name), look);
            } else if (found->second != look) {
                const std::string part = scene::detail::path_text(name);
                out += std::format("\n  {}:\n    was {}\n    is  {}", part, look, found->second);
            }
        }
        for (const auto &[name, look] : now) {
            if (!before.contains(name)) {
                out += std::format("\n  new: {} is {}", scene::detail::path_text(name), look);
            }
        }
        return out;
    }

    /// <summary>
    /// The lines around the first one two texts differ in, for a failure's message.
    /// </summary>
    [[nodiscard]] std::string first_difference(std::string_view was, std::string_view is) {
        usize at = 0;
        while (at < was.size() && at < is.size() && was[at] == is[at]) {
            ++at;
        }
        const auto around = [at](std::string_view text) {
            usize from = at < text.size() ? at : text.size();
            usize to = from;
            for (u32 lines = 0; from > 0 && lines < 12; --from) {
                lines += text[from - 1] == '\n' ? 1u : 0u;
            }
            for (u32 lines = 0; to < text.size() && lines < 8; ++to) {
                lines += text[to] == '\n' ? 1u : 0u;
            }
            return std::string(text.substr(from, to - from));
        };
        return std::format("\n--- was\n{}\n--- is\n{}", around(was), around(is));
    }

    /// <summary>
    /// One scene with its prefabs, and the steps over it.
    /// </summary>
    struct world {
        library all = {};
        scene::prefab_file text = new_level("level");      // the scene's text, as it was last written
        stage shown;                                       // the scene as it is shown
        std::vector<prefab_path> went = {};                // what is not shown because its parent was removed
        std::mt19937 chance;
        u64 nextPart = 1000;
        u64 nextPrefab = 100;
        std::vector<u64> prefabs = {1, 2};                 // the numbers of the prefabs there are
        u32 refused = 0;
        std::set<prefab_path> were = {};    // every name of the scene before the last plan, as the plan calls it
        std::string steps = {};

        explicit world(u32 seed) : shown(all.on, all.on.join(new_level("level")).tree), chance(seed) {
            all.publish(1, first_wheel());
            all.publish(2, first_car());
        }

        [[nodiscard]] u32 pick(u32 count) {
            return count == 0 ? 0 : static_cast<u32>(chance() % count);
        }

        void say(std::string_view step) {
            steps += step;
            steps += "; ";
        }

        [[nodiscard]] std::string name_of(u32 entry) const {
            return scene::detail::path_text(shown.table[entry].path);
        }

        /// <summary>
        /// The scene is written, and joined again with the prefabs as they are now.
        /// </summary>
        void follow() {
            all.rebuild();
            const scene::join_result joined = all.on.join(text);
            shown = stage(all.on, joined.tree);
            went = joined.wentWithRemoved;
        }

        /// <summary>
        /// The checks after every step. The scene's text is the written one afterwards.
        /// </summary>
        void check() {
            // The scene: written and joined again it shows the same, and written once more it has the same bytes.
            const scene::joined_tree tree = shown.tree();
            const scene::prefab_file written = capture(all.on, tree, text.kind, &text, went);
            const scene::join_result again = all.on.join(written);
            const std::map<prefab_path, std::string> meant = look_without_waiting(all.on, tree);
            const std::map<prefab_path, std::string> read = look_without_waiting(all.on, again.tree);
            CHECK_MESSAGE(read == meant, "the written scene shows something else:", difference(meant, read));
            const scene::prefab_file twice = capture(all.on, again.tree, text.kind, &written, again.wentWithRemoved);
            const bool settled = bytes_of(twice) == bytes_of(written);
            CHECK_MESSAGE(
              settled,
              "the scene changes when written again:",
              first_difference(bytes_of(written), bytes_of(twice))
            );
            text = written;

            // No guid twice.
            std::set<std::string> guids = {};
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                const json::value guid = shown.parts[entry].root()["conjure.scene.guid"];
                const bool fresh = guids.insert(json::to_string(guid)).second;
                CHECK_MESSAGE(fresh, "the part ", name_of(entry), " has a guid another part has");
            }

            // Each file: a fresh copy shows no changes, and written again it has the same bytes.
            for (const u64 prefab : prefabs) {
                const scene::prefab_file &file = all.files.at(asset(prefab));
                const scene::join_result joined = all.on.join(file);
                const scene::prefab_file same = capture(all.on, joined.tree, file.kind, &file, joined.wentWithRemoved);
                // A file that still names a part by a name it had before is written with today's name once, and
                // stays as it is from then on.
                bool stable = bytes_of(same) == bytes_of(file);
                if (!stable && joined.led) {
                    const scene::join_result led = all.on.join(same);
                    const scene::prefab_file once = capture(all.on, led.tree, same.kind, &same, led.wentWithRemoved);
                    stable = !led.led && bytes_of(once) == bytes_of(same);
                }
                CHECK_MESSAGE(
                  stable,
                  "the prefab '",
                  file.name,
                  "' changes when written again:",
                  first_difference(bytes_of(file), bytes_of(same))
                );
                scene::prefab_file level = new_level("fresh");
                level.instances.push_back(copy_of(1, prefab));
                const scene::join_result placed = all.on.join(level);
                const scene::prefab_file bare = capture(all.on, placed.tree, level.kind, nullptr);
                CHECK_MESSAGE(bare.changes.empty(), "a fresh copy of the prefab '", file.name, "' shows changes");
            }
        }

        /*-------------------------------------------------------------------*/
        // The steps

        void place() {
            const u64 prefab = prefabs[pick(static_cast<u32>(prefabs.size()))];
            const u32 above = shown.count() == 0 || pick(3) == 0 ? NO_ENTRY : pick(shown.count());
            const u64 number = nextPart++;
            const u32 index = pick(4);
            say(std::format("place {} as {}", all.files.at(asset(prefab)).name, number));
            static_cast<void>(shown.place(number, prefab, above, index));
        }

        void add() {
            const u32 above = shown.count() == 0 || pick(3) == 0 ? NO_ENTRY : pick(shown.count());
            const u64 number = nextPart++;
            const u32 value = pick(4);
            const u32 index = pick(4);
            say(std::format("add {}", number));
            static_cast<void>(shown.add(number, part_text(number, value), above, index));
        }

        void edit() {
            if (shown.count() == 0) {
                return;
            }
            const u32 part = pick(shown.count());
            const u32 value = pick(6);
            say(std::format("speed of {} = {}", name_of(part), value));
            shown.set(part, "test.speed", std::format(R"({{"value":{}.0}})", value));
        }

        void refer() {
            if (shown.count() == 0) {
                return;
            }
            const u32 part = pick(shown.count());
            const u32 to = pick(shown.count());
            say(std::format("{} names {}", name_of(part), name_of(to)));
            shown.set(part, "test.entity_holder", std::format(R"({{"other":{},"weight":1}})", to));
        }

        void move() {
            if (shown.count() < 2) {
                return;
            }
            const u32 part = pick(shown.count());
            const u32 above = pick(shown.count());
            if (shown.is_below(above, part)) {
                return;
            }
            say(std::format("move {} onto {}", name_of(part), name_of(above)));
            shown.hang(part, above, pick(4));
            take_out(part);
        }

        void remove() {
            if (shown.count() == 0 || pick(2) == 0) {
                return;
            }
            const u32 part = pick(shown.count());
            say(std::format("remove {}", name_of(part)));
            shown.remove(part);
        }

        /// <summary>
        /// What the parts at and below a path show before a plan, under the names they have after it.
        /// </summary>
        [[nodiscard]] std::map<prefab_path, std::string> look_after(
          const scene::detail::prefab_plan &plan,
          const prefab_path &prefix
        ) {
            std::vector<prefab_path> names = {};
            for (const scene::joined_entry &row : shown.table) {
                names.push_back(row.path);
            }
            for (const scene::detail::renamed_part &renamed : plan.renamed) {
                names[renamed.entry] = renamed.path;
            }
            were = std::set<prefab_path>(names.begin(), names.end());
            std::map<prefab_path, std::string> below = {};
            for (auto &[name, look] : look_of(all.on, shown, names, false)) {
                if (name.starts_with(prefix)) {
                    below.emplace(name, std::move(look));
                }
            }
            return below;
        }

        /// <summary>
        /// After a plan is carried out: the parts at and below 'prefix' show what they showed, and every part
        /// of the scene that is still there is the real part it was.
        /// </summary>
        void check_kept(
          const std::map<prefab_path, std::string> &before,
          const prefab_path &prefix,
          std::string_view step
        ) {
            std::vector<prefab_path> names = {};
            for (const scene::joined_entry &row : shown.table) {
                names.push_back(row.path);
            }
            const std::map<prefab_path, std::string> now = look_of(all.on, shown, names, false);
            // A plan that takes a part out of a prefab takes it out of every other copy too. What hung on such a
            // part, or named it, cannot show what it showed: those parts are left out.
            std::vector<std::string> gone = {};
            for (const prefab_path &name : were) {
                if (!now.contains(name)) {
                    gone.push_back(std::format(":{}", number_of_name(name)));
                }
            }
            for (const auto &[name, look] : before) {
                const auto found = now.find(name);
                const bool lost = std::ranges::any_of(gone, [&look](const std::string &number) {
                    return look.find(number) != std::string::npos;
                });
                if (lost && found != now.end()) {
                    continue;
                }
                const bool same = found != now.end() && found->second == look;
                CHECK_MESSAGE(
                  same,
                  step,
                  " at ",
                  scene::detail::path_text(prefix),
                  " changed what the part ",
                  scene::detail::path_text(name),
                  " shows:\n  was ",
                  look,
                  "\n  is  ",
                  found != now.end() ? found->second : std::string("gone")
                );
            }
        }

        void create() {
            if (shown.count() == 0) {
                return;
            }
            const u32 part = pick(shown.count());
            const prefab_path prefix = shown.table[part].path;
            const u64 number = nextPrefab++;
            say(std::format("create {} from {}", number, name_of(part)));
            const scene::joined_tree tree = shown.tree();
            scene::detail::plan_request asked = all.request(tree, text, part);
            asked.scene.wentWithRemoved = went;
            asked.scene.rows = text.oldIds;
            asked.created = asset(number);
            const std::string made = std::format("made{}", number);
            asked.createdName = made;
            auto plan = scene::detail::plan_create(asked, all.lookup(), all.on.registry);
            CONJURE_REQUIRE_OK(plan);
            const std::map<prefab_path, std::string> before = look_after(*plan, prefix);
            all.files[plan->prefab] = plan->file;
            prefabs.push_back(number);
            text = plan->scene;
            follow();
            // The part itself is an instance now: its marker is new, and nothing else about it.
            std::map<prefab_path, std::string> below = before;
            below.erase(prefix);
            check_kept(below, prefix, "Create");
        }

        void apply() {
            std::vector<u32> copies = {};
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                if (shown.table[entry].owner == entry) {
                    copies.push_back(entry);
                }
            }
            if (copies.empty()) {
                return;
            }
            const u32 copy = copies[pick(static_cast<u32>(copies.size()))];
            const prefab_path prefix = shown.table[copy].path;
            say(std::format("apply {}", name_of(copy)));
            const scene::joined_tree tree = shown.tree();
            scene::detail::plan_request asked = all.request(tree, text, copy);
            asked.scene.wentWithRemoved = went;
            asked.scene.rows = text.oldIds;
            auto plan = scene::detail::plan_apply(asked, all.lookup(), all.on.registry);
            if (!plan.has_value()) {
                // A circle, and an Apply that would change what the copy shows, are refused and change nothing.
                const bool allowed = plan.get_error().is(scene::scene_error::HIERARCHY_CYCLE) ||
                  plan.get_error().is(scene::scene_error::BAD_FORMAT);
                CHECK_MESSAGE(allowed, plan.get_error().message());
                ++refused;
                say("refused");
                return;
            }
            const std::map<prefab_path, std::string> before = look_after(*plan, prefix);
            all.files[plan->prefab] = plan->file;
            text = plan->scene;
            follow();
            check_kept(before, prefix, "Apply");
        }

        /// <summary>
        /// A request about the scene as it is shown.
        /// </summary>
        [[nodiscard]] scene::detail::plan_request ask(const scene::joined_tree &tree, u32 part) {
            scene::detail::plan_request asked = all.request(tree, text, part);
            asked.scene.wentWithRemoved = went;
            asked.scene.rows = text.oldIds;
            return asked;
        }

        /// <summary>
        /// What the parts show before a plan that hands parts to the scene, under their names after it. A prefab
        /// that becomes the scene's own instance is left out: a file says name and transform of an instance's root
        /// in "instances", so a root that had no transform (the parts here have none) has one afterwards, as the
        /// part Create is asked about does.
        /// </summary>
        [[nodiscard]] std::map<prefab_path, std::string> look_handed(const scene::detail::prefab_plan &plan) {
            std::map<prefab_path, std::string> before = look_after(plan, {});
            for (const scene::detail::renamed_part &renamed : plan.renamed) {
                if (renamed.path.size() == 1 && renamed.owner == renamed.entry) {
                    before.erase(renamed.path);
                }
            }
            return before;
        }

        /// <summary>
        /// After a move: a part that hangs outside its copy now is the scene's own, and nothing shows another
        /// look for it.
        /// </summary>
        void take_out(u32 part) {
            const scene::joined_tree tree = shown.tree();
            auto plan = scene::detail::plan_take_out(ask(tree, part), all.lookup(), all.on.registry);
            CONJURE_REQUIRE_OK(plan);
            if (plan->renamed.empty()) {
                return;
            }
            say(std::format("{} left their copy", plan->renamed.size()));
            for (const scene::detail::renamed_part &renamed : plan->renamed) {
                const bool own = renamed.path.size() == 1 || renamed.owner != NO_ENTRY;
                CHECK_MESSAGE(own, "a part that left its copy belongs to no other: ", name_of(renamed.entry));
            }
            const std::map<prefab_path, std::string> before = look_handed(*plan);
            text = plan->scene;
            follow();
            check_kept(before, {}, "Taking a part out");
        }

        /// <summary>
        /// The root of a copy, picked at random, or NO_ENTRY when the scene shows none.
        /// </summary>
        [[nodiscard]] u32 pick_copy() {
            std::vector<u32> copies = {};
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                if (shown.table[entry].owner == entry && !shown.table[entry].placeholder) {
                    copies.push_back(entry);
                }
            }
            return copies.empty() ? NO_ENTRY : copies[pick(static_cast<u32>(copies.size()))];
        }

        void revert() {
            const u32 copy = pick_copy();
            if (copy == NO_ENTRY) {
                return;
            }
            const prefab_path prefix = shown.table[copy].path;
            say(std::format("revert {}", name_of(copy)));
            // The scene's own parts that do not hang below the copy have to be there afterwards.
            std::vector<prefab_path> stay = {};
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                if (shown.table[entry].path.size() == 1 && !shown.is_below(entry, copy)) {
                    stay.push_back(shown.table[entry].path);
                }
            }
            const scene::joined_tree tree = shown.tree();
            auto plan = scene::detail::plan_revert(ask(tree, copy), all.lookup(), all.on.registry);
            CONJURE_REQUIRE_OK(plan);
            text = plan->scene;
            follow();
            for (const prefab_path &name : stay) {
                CHECK_MESSAGE(shown.find(name) != NO_ENTRY, "Revert took a part of the scene: ", number_of_name(name));
            }
            // Written again, the scene says nothing about the copy but its name and where it stands.
            const scene::prefab_file written = capture(all.on, shown.tree(), text.kind, &text, went);
            for (const scene::file_change &change : written.changes) {
                if (!change.part.starts_with(prefix)) {
                    continue;
                }
                bool silent = change.part == prefix && !change.removed;
                for (const auto [component, edit] : change.components.root().members()) {
                    silent = silent && !component.starts_with("test.");
                }
                CHECK_MESSAGE(
                  silent,
                  "after Revert the scene still says something about ",
                  scene::detail::path_text(change.part)
                );
            }
        }

        void unpack() {
            const u32 copy = pick_copy();
            if (copy == NO_ENTRY) {
                return;
            }
            const prefab_path prefix = shown.table[copy].path;
            say(std::format("unpack {}", name_of(copy)));
            const scene::joined_tree tree = shown.tree();
            auto plan = scene::detail::plan_unpack(ask(tree, copy), all.lookup(), all.on.registry);
            CONJURE_REQUIRE_OK(plan);
            const std::map<prefab_path, std::string> before = look_handed(*plan);
            text = plan->scene;
            follow();
            const u32 now = shown.find(prefix);
            REQUIRE_MESSAGE(now != NO_ENTRY, "Unpack took the root of the copy");
            CHECK_MESSAGE(shown.table[now].owner != now, "after Unpack the part is still a copy");
            // The part itself is no instance any more: its marker has gone, and nothing else about it.
            std::map<prefab_path, std::string> rest = before;
            rest.erase(prefix);
            check_kept(rest, {}, "Unpack");
        }

        void vanish() {
            // A prefab goes missing, the scene is written without it, and it comes back: everything as before.
            const assets::asset_id prefab = asset(prefabs[pick(static_cast<u32>(prefabs.size()))]);
            const scene::prefab_file held = all.files.at(prefab);
            say(std::format("{} goes missing and comes back", held.name));
            const std::map<prefab_path, std::string> before = look_without_waiting(all.on, shown.tree());
            all.files.erase(prefab);
            follow();
            const scene::joined_tree without = shown.tree();
            text = capture(all.on, without, text.kind, &text, went);
            all.files[prefab] = held;
            follow();
            const std::map<prefab_path, std::string> back = look_without_waiting(all.on, shown.tree());
            CHECK_MESSAGE(back == before, "after '", held.name, "' was missing:", difference(before, back));
        }

        void step() {
            switch (pick(15)) {
                case 0:
                case 1: place(); break;
                case 2: add(); break;
                case 3:
                case 4: edit(); break;
                case 5: refer(); break;
                case 6:
                case 7: move(); break;
                case 8: remove(); break;
                case 9: create(); break;
                case 10: apply(); break;
                case 11: revert(); break;
                case 12: unpack(); break;
                case 13: vanish(); break;
                default: move(); break;
            }
            // An editor never leaves a tree deeper than a scene may be: such a step is taken back.
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                u32 depth = 0;
                for (u32 above = shown.parent_of(entry); above != NO_ENTRY; above = shown.parent_of(above)) {
                    ++depth;
                }
                if (depth >= scene::MAX_HIERARCHY_DEPTH) {
                    say("too deep, taken back");
                    follow();
                    break;
                }
            }
        }
    };
}

TEST_SUITE("scene/prefab_sequences") {

    TEST_CASE("prefab sequences - random steps keep every file, the scene, and what a plan leaves as it is") {
        u32 refused = 0;
        for (u32 seed = 1; seed <= SEQUENCES; ++seed) {
            world made(seed);
            for (u32 step = 0; step < STEPS; ++step) {
                INFO("seed ", seed, ", steps: ", made.steps);
                made.step();
                made.check();
            }
            refused += made.refused;
        }
        MESSAGE("Applies refused: ", refused);
    }
}
