#include "conjure/testing/doctest.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include <array>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

namespace {

    struct copied_beam {
        i32 samples = 6;
        f32 width = 1.5f;
    };

    struct copied_light {
        copied_beam beam = {};
        i32 power = 0;
        i32 radius = 0;
        ecs::entity target = {};
        std::array<i32, 2> position = {};
    };

    struct copied_actions {
        u32 slot = 0;
    };
}

CONJURE_REFLECT_STRUCT(copied_beam, "beam", CONJURE_FIELD(samples), CONJURE_FIELD(width));
CONJURE_REFLECT_STRUCT(
  copied_light,
  "light",
  CONJURE_FIELD(beam),
  CONJURE_FIELD(power),
  CONJURE_FIELD(radius),
  CONJURE_FIELD(target),
  CONJURE_FIELD(position)
);
CONJURE_COMPONENT(copied_light, "light");
CONJURE_REFLECT_STRUCT(copied_actions, "actions", CONJURE_FIELD(slot));
CONJURE_COMPONENT(copied_actions, "actions");

namespace {

    namespace json = core::json;
    using json::document;

    [[nodiscard]] document text(std::string_view source) {
        auto parsed = document::parse(source);
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed).value();
    }

    // A made-up keyed component with different member names from the script component.
    bool fill_action(const json::value &entry, document &out) {
        if (entry["kind"].as_u64() != 7) {
            return false;
        }
        out = document::from_value(entry);
        auto data = document::from_value(entry["data"]);
        if (!data.root().contains("speed")) {
            data.set("speed", 3);
        }
        data.set("gain", data.root()["gain"].as_f32(1.0f));
        out.set("data", data);
        out.set("links", json::array({"target", "targets"}));
        return true;
    }

    struct parts {
        ecs::component_registry registry = {};
        std::vector<std::string> missed = {};

        explicit parts(bool switchable = true) {
            const auto flags = switchable ? ecs::component_flags::SWITCHABLE : ecs::component_flags::NONE;
            CONJURE_REQUIRE_OK(registry.register_component<copied_light>(flags));
            static constexpr ecs::keyed_list_hook ACTIONS = {"items", "kind", "data", "on", "links", &fill_action};
            auto actions = ecs::describe_component<copied_actions>();
            actions.serializer.keyedList = &ACTIONS;
            CONJURE_REQUIRE_OK(registry.register_described(actions));
        }

        [[nodiscard]] document apply(const document &inner, const document &change) {
            missed.clear();
            auto result = scene::apply_part(inner.root(), change.root(), registry, &missed);
            CONJURE_REQUIRE_OK(result);
            return std::move(result).value();
        }

        [[nodiscard]] document diff(
          const document &now,
          const document &inner,
          const document &old = document::object(),
          std::span<const scene::numbered_reference> references = {}
        ) const {
            auto result = scene::diff_part(now.root(), inner.root(), old.root(), references, registry);
            CONJURE_REQUIRE_OK(result);
            return std::move(result).value();
        }

        // Check the written change independently, and also read it back with this same inner prefab.
        void round_trip(
          std::string_view now,
          std::string_view inner,
          std::string_view expected,
          std::string_view old = "{}"
        ) {
            const auto outer = text(now);
            const auto base = text(inner);
            const auto written = diff(outer, base, text(old));
            CHECK(written.root() == text(expected).root());
            CHECK(apply(base, written).root() == outer.root());
        }
    };

    [[nodiscard]] document actions(std::string_view list) {
        return json::object({{"actions", json::object({{"items", text(list)}})}});
    }

    [[nodiscard]] document changes(std::string_view list) {
        return json::object({{"actions", json::object({{"list", text(list)}})}});
    }

    [[nodiscard]] document reference(u32 number) {
        return json::object({{"light", json::object({{"target", number}})}});
    }

    [[nodiscard]] scene::prefab_reference part_target(u64 id) {
        return {scene::prefab_reference_kind::PART, {{core::uuid(1, id)}}, {}};
    }
}

TEST_SUITE("scene/prefab_values") {

    TEST_CASE("diff_part - a component absent from the wheel is added whole") {
        parts test;
        test.round_trip(
          R"({"light":{"power":3,"radius":7}})", "{}", R"({"light":{"add":{"power":3,"radius":7}}})"
        );
    }

    TEST_CASE("diff_part - a component the car added stays its own after the wheel gains one") {
        parts test;
        const auto old = R"({"light":{"add":{"power":3,"radius":7}}})";
        test.round_trip(
          R"({"light":{"power":4,"radius":7}})", R"({"light":{"power":4,"radius":7}})",
          R"({"light":{"add":{"power":4,"radius":7}}})", old
        );
    }

    TEST_CASE("diff_part - a set names only the changed fields and the old fields that still fit") {
        parts test;
        test.round_trip(
          R"({"light":{"power":4,"radius":2,"position":[2,3]}})",
          R"({"light":{"power":4,"radius":2,"position":[2,1]}})",
          R"({"light":{"set":{"power":4,"position":[2,3]}}})",
          R"({"light":{"set":{"power":4,"radius":7}}})"
        );
    }

    TEST_CASE("diff_part - removing a component replaces its former set") {
        parts test;
        test.round_trip(
          "{}", R"({"light":{"power":1}})", R"({"light":{"removed":true}})", R"({"light":{"set":{"power":5}}})"
        );
    }

    TEST_CASE("diff_part - a set and a removal wait while neither copy holds the component") {
        parts test;
        const auto empty = document::object();
        for (const auto change : {R"({"light":{"set":{"power":9}}})", R"({"light":{"removed":true}})"}) {
            const auto old = text(change);
            CHECK(test.diff(empty, empty, old).root() == old.root());
            CHECK(test.apply(empty, old).root() == empty.root());
            CHECK(test.missed == std::vector<std::string>{"light"});
        }
    }

    TEST_CASE("diff_part - a list is a single value and other fields continue to follow") {
        parts test;
        test.round_trip(
          R"({"light":{"position":[1,9],"power":3}})", R"({"light":{"position":[1,4],"power":3}})",
          R"({"light":{"set":{"position":[1,9]}}})"
        );
    }

    TEST_CASE("diff_part - unchanged old text beats an empty change even after the wheel catches up") {
        parts test;
        const auto inner = text(R"({"light":{"power":1,"radius":2}})");
        const auto old = text(R"({"light":{"set":{"radius":2,"power":1}}})");
        CHECK(test.diff(inner, inner, old).to_string() == old.to_string());
        CHECK(test.diff(inner, inner).root().size() == 0);
    }

    TEST_CASE("apply_part - a missing field waits without preventing a sibling change") {
        parts test;
        const auto inner = text(R"({"light":{"power":1}})");
        const auto old = text(R"({"light":{"set":{"retired":4,"power":3}}})");
        const auto applied = test.apply(inner, old);
        CHECK(test.missed == std::vector<std::string>{"light.retired"});
        CHECK(applied.root() == text(R"({"light":{"power":3}})").root());
        const auto now = text(R"({"light":{"power":5}})");
        CHECK(test.diff(now, inner, old).root() == text(R"({"light":{"set":{"retired":4,"power":5}}})").root());
    }

    TEST_CASE("apply_part - declared fields omitted by an older prefab still accept changes") {
        parts test;
        const auto inner = text(R"({"light":{"power":1}})");
        const auto old = text(R"({"light":{"set":{"radius":4,"beam":{"samples":9}}}})");
        const auto applied = test.apply(inner, old);
        CHECK(test.missed.empty());
        CHECK(applied.root() == text(R"({"light":{"power":1,"radius":4,"beam":{"samples":9}}})").root());
        CHECK(test.diff(applied, inner).root() == old.root());

        const auto partial = text(R"({"light":{"beam":{"width":3}}})");
        const auto edited = test.apply(partial, old);
        CHECK(test.missed.empty());
        CHECK(edited.root()["light"]["beam"] == text(R"({"width":3,"samples":9})").root());
    }

    TEST_CASE("diff_part - an omitted member follows its registered default on either side") {
        parts test;
        const auto brief = text(R"({"light":{}})");
        const auto defaults = text(R"({"light":{"radius":0,"beam":{"width":1.5,"samples":6}}})");
        CHECK(test.diff(defaults, brief).root().size() == 0);
        CHECK(test.diff(brief, defaults).root().size() == 0);
        const auto inner = text(R"({"light":{"beam":{"samples":8}}})");
        const auto reset = test.diff(brief, inner);
        CHECK(reset.root() == text(R"({"light":{"set":{"beam":{"samples":6}}}})").root());
    }

    TEST_CASE("diff_part - the component compares its own precision and retains the chosen spelling") {
        parts test;
        const auto integer = text(R"({"light":{"beam":{"width":1}}})");
        const auto real = text(R"({"light":{"beam":{"width":1.0}}})");
        CHECK(test.diff(real, integer).root().size() == 0);
        const auto inner = text(R"({"light":{"beam":{"width":0.123456789},"power":1}})");
        const auto now = text(R"({"light":{"beam":{"width":0.12345679},"power":2}})");
        CHECK(test.diff(now, inner).root() == text(R"({"light":{"set":{"power":2}}})").root());
        const auto old = text(R"({"light":{"set":{"beam":{"width":0.123456789}}}})");
        const auto kept = test.diff(now, integer, old);
        CHECK(kept.root()["light"]["set"]["beam"] == old.root()["light"]["set"]["beam"]);
        CHECK(kept.root()["light"]["set"]["power"].as_i64() == 2);
        CHECK(test.diff(inner, integer).root()["light"]["set"]["beam"] == inner.root()["light"]["beam"]);
    }

    TEST_CASE("diff_part - unreadable component text compares as a whole") {
        parts test;
        const auto inner = text(R"({"light":{"power":"bad"}})");
        const auto now = text(R"({"light":{"power":7}})");
        CHECK(test.diff(inner, now).root()["light"]["add"] == inner.root()["light"]);
        CHECK(test.diff(now, inner).root()["light"]["add"] == now.root()["light"]);
        CHECK(test.diff(inner, inner).root().size() == 0);
    }

    TEST_CASE("diff_part - a component of unknown type is one value even with apparent entity numbers") {
        parts test;
        const auto now = text(R"({"missing":{"target":3,"radius":2}})");
        const auto inner = text(R"({"missing":{"target":5,"radius":2}})");
        const std::array refs = {
          scene::numbered_reference{3, part_target(4)}, scene::numbered_reference{5, part_target(4)}
        };
        const auto diff = test.diff(now, inner, document::object(), refs);
        CHECK(diff.root()["missing"]["add"] == now.root()["missing"]);
        CHECK(test.apply(inner, diff).root() == now.root());
    }

    TEST_CASE("diff_part - an off entry waits when its component disappears and comes back with it") {
        parts test;
        const auto empty = document::object();
        const auto old = text(R"({"light:off":{"add":{}}})");
        CHECK(test.apply(empty, old).root() == empty.root());
        CHECK(test.missed == std::vector<std::string>{"light:off"});
        const auto kept = test.diff(empty, empty, old);
        CHECK(kept.root() == old.root());
        const auto back = test.apply(text(R"({"light":{}})"), kept);
        CHECK(back.root().contains("light:off"));
        CHECK(test.missed.empty());
    }

    TEST_CASE("diff_part - a component that lost its switch keeps the waiting change") {
        parts test(false);
        const auto light = text(R"({"light":{}})");
        const auto old = text(R"({"light:off":{"add":{}}})");
        CHECK(test.apply(light, old).root() == light.root());
        CHECK(test.missed == std::vector<std::string>{"light:off"});
        CHECK(test.diff(light, light, old).root() == old.root());
    }

    TEST_CASE("diff_part - removing a previously switchable component also removes its off change") {
        parts test;
        test.round_trip("{}", R"({"light":{}})", R"({"light":{"removed":true}})", R"({"light:off":{"add":{}}})");
        test.round_trip("{}", "{}", "{}", R"({"light:off":{"add":{}},"light":{"add":{}}})");
    }

    TEST_CASE("diff_part - the light added to the car after the wheel lost it is on") {
        parts test;
        test.round_trip(R"({"light":{}})", "{}", R"({"light":{"add":{}}})", R"({"light:off":{"add":{}}})");
    }

    TEST_CASE("diff_part - a switch that can apply follows the screen in both directions") {
        parts test;
        const auto on = R"({"light":{}})";
        const auto off = R"({"light":{},"light:off":{}})";
        const auto turnOn = R"({"light:off":{"removed":true}})";
        const auto turnOff = R"({"light:off":{"add":{}}})";
        test.round_trip(on, off, turnOn);
        test.round_trip(off, on, turnOff);
        test.round_trip(on, on, "{}", turnOff);
        test.round_trip(off, off, "{}", turnOn);
        test.round_trip(on, on, turnOn, turnOn);
        test.round_trip(off, off, turnOff, turnOff);
    }

    TEST_CASE("diff_part - an explicit switch on survives a missing component") {
        parts test;
        const auto empty = document::object();
        const auto old = text(R"({"light:off":{"removed":true}})");
        const auto kept = test.diff(empty, empty, old);
        CHECK(kept.root() == old.root());
        const auto back = test.apply(text(R"({"light":{},"light:off":{}})"), kept);
        CHECK_FALSE(back.root().contains("light:off"));
    }

    TEST_CASE("apply_part - an unknown component and its off key travel together in either key order") {
        parts test;
        const auto old = text(R"({"missing:off":{"add":{}},"missing":{"add":{"count":1}}})");
        const auto empty = document::object();
        const auto now = test.apply(empty, old);
        CHECK(now.root() == text(R"({"missing":{"count":1},"missing:off":{}})").root());
        CHECK(test.missed.empty());
        CHECK(test.diff(now, empty).root() == old.root());
        CHECK(test.apply(now, text(R"({"missing":{"removed":true}})")).root().size() == 0);
    }

    TEST_CASE("diff_part - references with distinct numbers name the same part and integers do not") {
        parts test;
        const std::array refs = {
          scene::numbered_reference{0, part_target(5)}, scene::numbered_reference{9, part_target(5)}
        };
        const auto now = text(R"({"light":{"target":9,"power":9}})");
        const auto inner = text(R"({"light":{"target":0,"power":0}})");
        const auto diff = test.diff(now, inner, document::object(), refs);
        CHECK(diff.root() == text(R"({"light":{"set":{"power":9}}})").root());
        const auto old = text(R"({"light":{"set":{"target":0}}})");
        const auto kept = test.diff(now, inner, old, refs);
        CHECK(kept.root()["light"]["set"]["target"].as_u64(100) == 0);
        CHECK(kept.root()["light"]["set"]["power"].as_u64() == 9);
        const auto full = text(R"({"light":{"set":{"power":9,"target":0}}})");
        CHECK(test.diff(now, inner, full, refs).to_string() == full.to_string());
    }

    TEST_CASE("diff_part - a reference to a missing part compares empty and keeps its written number") {
        parts test;
        const std::array refs = {scene::numbered_reference{8, part_target(2), false}};
        const auto none = text(R"({"light":{"target":null}})");
        const auto old = text(R"({"light":{"set":{"target":8}}})");
        CHECK(test.diff(none, reference(8), document::object(), refs).root().size() == 0);
        CHECK(test.diff(none, none, old, refs).root() == old.root());
        const auto now = text(R"({"light":{"power":4,"target":null}})");
        const auto diff = test.diff(now, text(R"({"light":{"power":1,"target":8}})"), old, refs);
        CHECK(diff.root() == text(R"({"light":{"set":{"power":4,"target":8}}})").root());
    }

    TEST_CASE("diff_part - outside references compare by entity and differ from empty and present parts") {
        parts test;
        const scene::prefab_reference outside{scene::prefab_reference_kind::OUTSIDE, {}, ecs::entity{4, 1}};
        const scene::prefab_reference another{scene::prefab_reference_kind::OUTSIDE, {}, ecs::entity{4, 2}};
        const std::array refs = {
          scene::numbered_reference{1, outside}, scene::numbered_reference{2, outside},
          scene::numbered_reference{3, another}, scene::numbered_reference{4, part_target(4)}
        };
        const auto empty = document::object();
        CHECK(test.diff(reference(1), reference(2), empty, refs).root().size() == 0);
        CHECK(test.diff(reference(1), reference(3), empty, refs).root().size() == 1);
        CHECK(test.diff(reference(1), reference(4), empty, refs).root().size() == 1);
        CHECK(test.diff(reference(1), text(R"({"light":{"target":null}})"), empty, refs).root().size() == 1);
    }

    TEST_CASE("apply_part - nth counts equal keys before a removal and not unrelated entries") {
        parts test;
        const auto inner = actions(R"([{"kind":7,"data":{}},{"kind":8,"data":{}},{"kind":7,"data":{}}])");
        const auto old = changes(R"([{"kind":7,"nth":0,"removed":true},{"kind":7,"nth":1,"set":{"speed":6}}])");
        const auto applied = test.apply(inner, old);
        CHECK(applied.root() == actions(R"([{"kind":8,"data":{}},{"kind":7,"data":{"speed":6}}])").root());
        const auto now = actions(R"([{"kind":8,"data":{}},{"kind":7,"data":{"speed":9}}])");
        const auto diff = test.diff(now, inner, old);
        CHECK(diff.root()["actions"]["list"][1]["nth"].as_u64() == 1);
        CHECK(test.apply(inner, diff).root() == now.root());
    }

    TEST_CASE("diff_part - keyed fields missing on either side use the class default") {
        parts test;
        const auto empty = actions(R"([{"kind":7,"data":{}}])");
        const auto filled = actions(R"([{"kind":7,"data":{"speed":3}}])");
        CHECK(test.diff(empty, filled).root().size() == 0);
        CHECK(test.diff(filled, empty).root().size() == 0);
        const auto other = actions(R"([{"kind":8,"data":{}}])");
        const auto written = actions(R"([{"kind":8,"data":{"speed":3}}])");
        CHECK(test.diff(written, other).root().size() == 1);
    }

    TEST_CASE("diff_part - keyed fields compare filled values but write the entered number") {
        parts test;
        const auto inner = actions(R"([{"kind":7,"data":{"gain":3}}])");
        const auto play = actions(R"([{"kind":7,"data":{"gain":3.0,"speed":3}}])");
        CHECK(test.diff(play, inner).root().size() == 0);
        const auto editable = actions(R"([{"kind":7,"data":{"gain":4}}])");
        const auto written = test.diff(editable, inner);
        CHECK(written.root() == changes(R"([{"kind":7,"nth":0,"set":{"gain":4}}])").root());
        const auto next = actions(R"([{"kind":7,"data":{"gain":4.0,"speed":6}}])");
        const auto saved = test.diff(next, inner, written);
        CHECK(saved.root()["actions"]["list"][0]["set"] == text(R"({"gain":4,"speed":6})").root());
    }

    TEST_CASE("diff_part - keyed unsigned numbers never identify targets without a field name") {
        parts test;
        for (const auto kind : {7, 8}) {
            const auto entry = [kind](u64 number) {
                const auto row = json::object({{"kind", kind}, {"data", json::object({{"counter", number}})}});
                return json::object({{"actions", json::object({{"items", json::array({row})}})}});
            };
            const auto limit = std::numeric_limits<u64>::max();
            const auto now = entry(limit);
            for (const auto before : {0u, 5u}) {
                const auto change = test.diff(now, entry(before));
                const auto row = change.root()["actions"]["list"][0];
                CHECK(row["set"]["counter"].as_u64() == limit);
                CHECK_FALSE(row.contains("links"));
            }
        }
    }

    TEST_CASE("diff_part - only set entity fields carry names from the class or an unknown entry") {
        parts test;
        const std::array refs = {scene::numbered_reference{2, part_target(7)}};
        const auto part = [](i32 kind, u64 target) {
            const auto data = json::object({{"target", target}, {"targets", json::array({0})}});
            auto row = json::object({{"kind", kind}, {"data", data}});
            if (kind == 8) {
                row.set("links", json::array({"target", "targets"}));
            }
            return json::object({{"actions", json::object({{"items", json::array({row})}})}});
        };
        for (const auto kind : {7, 8}) {
            const auto inner = part(kind, ecs::entity::archive_local(2).to_u64());
            const auto diff = test.diff(part(kind, 0), inner, document::object(), refs);
            const auto row = diff.root()["actions"]["list"][0];
            CHECK(row["set"] == text(R"({"target":0})").root());
            CHECK(row["links"] == json::array({"target"}).root());
            const auto missing = part(kind, ecs::entity::archive_local(8).to_u64());
            CHECK(test.diff(part(kind, 0), missing).root().size() == 0);
        }
    }

    TEST_CASE("diff_part - clear returns to a class default and drops only that field") {
        parts test;
        const auto inner = actions(R"([{"kind":7,"data":{"speed":8,"size":5}}])");
        const auto now = actions(R"([{"kind":7,"data":{"size":5}}])");
        const auto diff = test.diff(now, inner);
        CHECK(diff.root() == changes(R"([{"kind":7,"nth":0,"clear":["speed"]}])").root());
        CHECK(test.apply(inner, diff).root() == now.root());
        const auto caughtUp = actions(R"([{"kind":7,"data":{"size":5,"speed":3}}])");
        const auto edited = actions(R"([{"kind":7,"data":{"size":6,"speed":3}}])");
        const auto next = test.diff(edited, caughtUp, diff);
        CHECK(next.root() == changes(R"([{"kind":7,"nth":0,"clear":["speed"],"set":{"size":6}}])").root());
    }

    TEST_CASE("diff_part - another change keeps the old set for one entry and writes only changed fields") {
        parts test;
        const auto inner = actions(R"([{"kind":7,"data":{"speed":6,"cost":2}},{"kind":8,"data":{"key":3}}])");
        const auto old = changes(R"([{"kind":7,"nth":0,"set":{"speed":6}},{"kind":8,"nth":0,"set":{"key":3}}])");
        const auto now = actions(R"([{"kind":7,"data":{"speed":6,"cost":2}},{"kind":8,"data":{"key":3,"n":1}}])");
        const auto diff = test.diff(now, inner, old);
        const auto rows = diff.root()["actions"]["list"];
        REQUIRE(rows.size() == 2);
        CHECK(rows[0] == old.root()["actions"]["list"][0]);
        CHECK(rows[1]["set"] == text(R"({"key":3,"n":1})").root());
        CHECK(test.apply(inner, diff).root() == now.root());

        // A field the prefab gives, and that nothing changed, is not written beside the one that differs.
        const auto wide = actions(R"([{"kind":7,"data":{"speed":6,"cost":2}},{"kind":8,"data":{"key":3,"m":5}}])");
        const auto wider = actions(
          R"([{"kind":7,"data":{"speed":6,"cost":2}},{"kind":8,"data":{"key":3,"m":5,"n":1}}])"
        );
        const auto second = test.diff(wider, wide, old);
        CHECK(second.root()["actions"]["list"][1]["set"] == text(R"({"key":3,"n":1})").root());
        CHECK(test.apply(wide, second).root() == wider.root());
    }

    TEST_CASE("diff_part - a keyed entry waiting for its occurrence survives another edit") {
        parts test;
        const auto inner = actions(R"([{"kind":7,"data":{}}])");
        const auto old = changes(R"([{"kind":7,"nth":1,"set":{"speed":6}}])");
        CHECK(test.apply(inner, old).root() == inner.root());
        CHECK(test.missed == std::vector<std::string>{"actions[7,1]"});
        const auto now = actions(R"([{"kind":7,"data":{"speed":8}}])");
        const auto next = test.diff(now, inner, old);
        const auto back = actions(R"([{"kind":7,"data":{}},{"kind":7,"data":{}}])");
        const auto expected = actions(R"([{"kind":7,"data":{"speed":8}},{"kind":7,"data":{"speed":6}}])");
        CHECK(test.apply(back, next).root() == expected.root());
    }

    TEST_CASE("diff_part - enabled true keeps a script on through later prefab changes") {
        parts test;
        const auto on = actions(R"([{"kind":8,"data":{}}])");
        const auto off = actions(R"([{"kind":8,"data":{},"on":false}])");
        const auto next = test.diff(on, off);
        CHECK(next.root() == changes(R"([{"kind":8,"nth":0,"on":true}])").root());
        CHECK(test.apply(off, next).root() == on.root());
        const auto kept = test.diff(on, on, next);
        CHECK(kept.root() == next.root());
        const auto changed = actions(R"([{"kind":8,"data":{"v":1}}])");
        const auto again = test.diff(changed, on, kept);
        CHECK(again.root()["actions"]["list"][0]["on"].as_bool());
        CHECK(test.apply(off, again).root() == changed.root());
    }

    TEST_CASE("diff_part - an omitted switch means on even for an unknown class") {
        parts test;
        const auto omitted = actions(R"([{"kind":9,"data":{}}])");
        const auto on = actions(R"([{"kind":9,"data":{},"on":true}])");
        const auto off = actions(R"([{"kind":9,"data":{},"on":false}])");
        CHECK(test.diff(on, omitted).root().size() == 0);
        const auto change = test.diff(off, omitted);
        CHECK(change.root() == changes(R"([{"kind":9,"nth":0,"on":false}])").root());
        CHECK(test.apply(omitted, change).root() == off.root());
    }

    TEST_CASE("diff_part - new entries omit on and session flags but keep off") {
        parts test;
        const auto inner = actions("[]");
        const auto now = actions(
          R"([{"kind":7,"data":{},"on":true,"started":true},{"kind":7,"data":{},"on":false,"created":true}])"
        );
        const auto diff = test.diff(now, inner);
        const auto clean = actions(R"([{"kind":7,"data":{}},{"kind":7,"data":{},"on":false}])");
        CHECK(test.apply(inner, diff).root() == clean.root());
        CHECK(test.diff(now, clean).root().size() == 0);
        CHECK(test.diff(now, document::object()).root()["actions"]["add"] == clean.root()["actions"]);
    }

    TEST_CASE("diff_part - nested objects name only the changed member") {
        parts test;
        test.round_trip(
          R"({"light":{"falloff":{"near":1,"far":4}}})",
          R"({"light":{"falloff":{"near":1,"far":2}}})",
          R"({"light":{"set":{"falloff":{"far":4}}}})"
        );
    }

    TEST_CASE("diff_part - a keyed addition keeps its text when another entry changes") {
        parts test;
        const auto inner = actions(R"([{"kind":8,"data":{"x":1}}])");
        const auto old = changes(R"([{"add":{"kind":7,"data":{}}}])");
        const auto current = actions(R"([{"kind":8,"data":{"x":2}},{"kind":7,"data":{"speed":3}}])");
        const auto diff = test.diff(current, inner, old);
        const auto rows = diff.root()["actions"]["list"];
        REQUIRE(rows.size() == 2);
        CHECK(rows[0]["set"] == text(R"({"x":2})").root());
        CHECK(rows[1] == old.root()["actions"]["list"][0]);
    }

    TEST_CASE("diff_part - an added row retains its missing link through a sibling edit") {
        parts test;
        const auto target = ecs::entity::archive_local(8).to_u64();
        const std::array refs = {scene::numbered_reference{8, part_target(4), false}};
        const auto data = json::object({{"target", target}, {"gain", 2}, {"speed", 4}});
        const auto row = json::object({{"kind", 7}, {"data", data}, {"links", json::array({"target"})}});
        const auto list = json::array({json::object({{"add", row}})});
        const auto old = json::object({{"actions", json::object({{"list", list}})}});
        const auto now = actions(R"([{"kind":7,"data":{"target":0,"gain":2.0,"speed":6}}])");
        const auto inner = actions("[]");
        const auto diff = test.diff(now, inner, old, refs);
        const auto added = diff.root()["actions"]["list"][0]["add"];
        CHECK(added["data"] == json::object({{"target", target}, {"gain", 2}, {"speed", 6}}).root());
        CHECK(added["links"] == row.root()["links"]);
        CHECK(test.apply(inner, diff).root()["actions"]["items"][0]["data"]["target"].as_u64() == target);
        const std::array back = {scene::numbered_reference{8, part_target(4)}};
        const auto cleared = test.diff(now, inner, old, back);
        const auto changed = cleared.root()["actions"]["list"][0]["add"];
        CHECK(changed["data"]["target"].as_u64(9) == 0);
    }

    TEST_CASE("diff_part - a whole added list keeps missing targets by occurrence") {
        parts test;
        const auto entry = [](u32 index) {
            const auto data = json::object({{"target", ecs::entity::archive_local(index).to_u64()}, {"speed", 1}});
            return json::object({{"kind", 7}, {"data", data}});
        };
        const auto list = json::array({entry(2), entry(3)});
        const auto add = json::object({{"add", json::object({{"items", list}})}});
        const auto old = json::object({{"actions", add}});
        const auto now = actions(R"([{"kind":7,"data":{"target":0,"speed":2}},{"kind":7,"data":{"target":0}}])");
        const auto diff = test.diff(now, document::object(), old);
        const auto rows = diff.root()["actions"]["add"]["items"];
        REQUIRE(rows.size() == 2);
        CHECK(rows[0]["data"]["target"] == list.root()[0]["data"]["target"]);
        CHECK(rows[0]["data"]["speed"].as_i64() == 2);
        CHECK(rows[1]["data"]["target"] == list.root()[1]["data"]["target"]);
        CHECK_FALSE(rows[1]["data"].contains("speed"));
    }

    TEST_CASE("diff_part - a script removed here is identified by its original occurrence") {
        parts test;
        const auto inner = actions(R"([{"kind":7,"data":{}},{"kind":7,"data":{"speed":4}}])");
        const auto now = actions(R"([{"kind":7,"data":{}}])");
        const auto diff = test.diff(now, inner);
        CHECK(diff.root() == changes(R"([{"kind":7,"nth":1,"removed":true}])").root());
        CHECK(test.apply(inner, diff).root() == now.root());
    }

    TEST_CASE("apply_part - off keys reject a field change") {
        parts test;
        const auto inner = text(R"({"light":{}})");
        const auto bad = text(R"({"light:off":{"set":{"power":3}}})");
        CONJURE_CHECK_ERROR(scene::apply_part(inner.root(), bad.root(), test.registry), scene::scene_error::BAD_FORMAT);
    }

    TEST_CASE("diff_part - packed entity lists compare by path and clear removes the reference name") {
        parts test;
        const std::array refs = {
          scene::numbered_reference{1, part_target(4)}, scene::numbered_reference{2, part_target(4)},
          scene::numbered_reference{3, part_target(5), false}
        };
        const auto links = [](u32 first, u64 last) {
            const auto list = json::array({ecs::entity::archive_local(first).to_u64(), last});
            const auto entry = json::object({{"kind", 7}, {"data", json::object({{"targets", list}})}});
            return json::object({{"actions", json::object({{"items", json::array({entry})}})}});
        };
        const auto inner = links(1, ecs::entity::archive_local(3).to_u64());
        const auto now = links(2, 0);
        CHECK(test.diff(now, inner, document::object(), refs).root().size() == 0);
        const auto empty = actions(R"([{"kind":7,"data":{}}])");
        const auto diff = test.diff(inner, empty, document::object(), refs);
        CHECK(diff.root()["actions"]["list"][0]["links"] == json::array({"targets"}).root());
        const auto applied = test.apply(empty, diff);
        CHECK(applied.root()["actions"]["items"][0]["links"] == json::array({"targets"}).root());
        const auto clear = test.diff(empty, applied, document::object(), refs);
        CHECK(test.apply(applied, clear).root() == empty.root());
    }
}
