#include "prefab_loading_kit.h"
#include "prefab_test_kit.h"
#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

// The text of an open scene (docs/design/13_scene.md): a scene that holds prefabs is opened by one function, which
// joins it with them and keeps beside the entities what its text says and no entity shows, and written by one, which
// says what the entities show and what was kept. Every case opens a file through the scene manager, as the editor
// does, and writes the scene again with what the manager kept.
//
// The ids are the ones of the join's tests: a wheel (root 1) with a rim (2) and a nut (3) below the rim, a car
// (root 10) with the wheel as its instance 11, and a level with the car as its instance 20, a wheel of its own as 50
// and an own part 30. The wheel is the asset 1, the car the asset 2.

namespace prefab_scene_text_test {
    /// <summary>
    /// A component whose serializer owns its value and leads its links itself, as a script's set does, and that an
    /// entity can hold switched off.
    /// </summary>
    struct switched_orders {
        u64 count = 0;
    };

    /// <summary>
    /// A plain value that an entity can hold switched off. test_speed cannot be.
    /// </summary>
    struct switched_speed {
        f32 value = 1.0f;
    };
}

CONJURE_COMPONENT(prefab_scene_text_test::switched_orders, "test.switched_orders");
CONJURE_REFLECT_STRUCT(prefab_scene_text_test::switched_speed, "test.switched_speed", CONJURE_FIELD(value));
CONJURE_COMPONENT(prefab_scene_text_test::switched_speed, "test.switched_speed");

namespace {

    using scene_test::scene_fixture;
    using scene_test::test_speed;
    using namespace prefab_kit;
    using namespace prefab_loading_kit;

    using prefab_scene_text_test::switched_orders;
    using prefab_scene_text_test::switched_speed;

    constexpr std::string_view LEVEL = "scenes/level.scene.json";

    core::result<void> write_orders(const void *component, core::json::writer &out) {
        out.begin_object();
        out.key("count");
        out.value(static_cast<const switched_orders *>(component)->count);
        out.end_object();
        return core::result<void>::success();
    }

    core::result<void> read_orders(void *component, const core::json::value &in) {
        static_cast<switched_orders *>(component)->count = in["count"].as_u64();
        return core::result<void>::success();
    }

    void lead_orders(void *, const ecs::entity_remap &) {}

    // The level: an own part 30 named "box", the car as its instance 20 and a wheel of its own as 50.
    [[nodiscard]] scene::prefab_file level_file() {
        scene::prefab_file file = new_level("level");
        file.entities.push_back(own(30, named("box"), under({}, 1024)));
        file.instances.push_back(copy_of(20, 2, under({}, 2048), "car"));
        file.instances.push_back(copy_of(50, 1, under({}, 3072), "spare"));
        return file;
    }

    // The wheel with its rim at another speed: the file as it is after an edit.
    [[nodiscard]] scene::prefab_file faster_wheel(f32 value) {
        scene::prefab_file file = wheel();
        file.entities[1].components =
          text(std::format(R"({{"conjure.scene.name":{{"value":"rim"}},"test.speed":{{"value":{:.1f}}}}})", value));
        return file;
    }

    // The wheel with a hub (41) below its root.
    [[nodiscard]] scene::prefab_file wheel_with_hub() {
        scene::prefab_file file = wheel();
        file.entities.push_back(own(41, named("hub"), under({1}, 4096)));
        return file;
    }

    /// <summary>
    /// Puts 'file' at LEVEL and returns its text.
    /// </summary>
    [[nodiscard]] std::string put(core::vfs::memory_file_system &fs, const scene::prefab_file &file) {
        const core::result<std::string> written = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(written);
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, written.value()));
        return written.value();
    }

    /// <summary>
    /// Opens LEVEL in place of what is open, and returns what the manager kept of its text.
    /// </summary>
    [[nodiscard]] std::shared_ptr<const scene::scene_text> open_level(
      scene_fixture &fixture,
      core::vfs::memory_file_system &fs
    ) {
        const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, LEVEL);
        CONJURE_REQUIRE_OK(loaded);
        std::shared_ptr<const scene::scene_text> kept = fixture.manager.text_of(loaded.value());
        REQUIRE(kept != nullptr);
        return kept;
    }

    [[nodiscard]] scene::written_scene write(scene_fixture &fixture, const scene::scene_text &kept) {
        core::result<scene::written_scene> written =
          scene::write_scene_text(fixture.active(), kept, scene::published_prefabs(&fixture.assets));
        CONJURE_REQUIRE_OK(written);
        return std::move(written).value();
    }

    [[nodiscard]] scene::prefab_file read(std::string_view written) {
        const auto parsed = core::json::document::parse(written);
        CONJURE_REQUIRE_OK(parsed);
        core::result<scene::prefab_file> file = scene::read_prefab_file(parsed.value().root(), LEVEL);
        CONJURE_REQUIRE_OK(file);
        return std::move(file).value();
    }

    [[nodiscard]] const scene::file_change *change_at(const scene::prefab_file &file, const prefab_path &part) {
        for (const scene::file_change &change : file.changes) {
            if (change.part == part) {
                return &change;
            }
        }
        return nullptr;
    }

    [[nodiscard]] prefab_path below(const core::uuid &copy, std::initializer_list<u64> rest) {
        prefab_path path = {};
        path.ids.push_back(copy);
        for (const u64 number : rest) {
            path.ids.push_back(id(number));
        }
        return path;
    }

    [[nodiscard]] core::uuid guid_of(scene_fixture &fixture, ecs::entity entity) {
        const std::optional<core::uuid> guid = fixture.active().guid_of(entity);
        REQUIRE(guid.has_value());
        return *guid;
    }

    /// <summary>
    /// Every rim of the fixture's scene hangs on a part called "hub".
    /// </summary>
    void check_rims_on_hubs(scene_fixture &fixture, usize count) {
        const std::vector<ecs::entity> rims = all_named(fixture, "rim");
        REQUIRE(rims.size() == count);
        for (const ecs::entity rim : rims) {
            CHECK(name_of(fixture, fixture.active().tree().parent_of(rim)) == "hub");
        }
    }

    /// <summary>
    /// Moves 'entity' onto 'parent' as the editor's move does: what leaves its copy by the move loses its tie.
    /// </summary>
    void drag(scene_fixture &fixture, ecs::entity entity, ecs::entity parent) {
        scene::scene &open = fixture.active();
        std::vector<ecs::entity> leaving = {};
        open.tree().for_each_in_subtree(entity, [&](ecs::entity member) {
            const ecs::entity owner = scene::prefab::link_owner(open, member);
            if (!owner.is_null() && owner != entity && !open.tree().is_ancestor_of(entity, owner) &&
              owner != parent && !open.tree().is_ancestor_of(owner, parent)) {
                leaving.push_back(member);
            }
        });
        CONJURE_REQUIRE_OK(open.set_parent(entity, parent));
        for (const ecs::entity member : leaving) {
            (void) fixture.world.remove<scene::prefab_link>(member);
        }
    }

    /// <summary>
    /// Brings the fixture's scene to 'text', with the prefabs as they are published.
    /// </summary>
    [[nodiscard]] scene::brought_scene bring(
      scene_fixture &fixture,
      const scene::scene_text &kept,
      const scene::prefab_file &text
    ) {
        core::result<scene::brought_scene> brought = scene::bring_scene_to_text(
          fixture.active(),
          kept,
          text,
          scene::published_prefabs(&fixture.assets),
          &fixture.assets
        );
        CONJURE_REQUIRE_OK(brought);
        return std::move(brought).value();
    }

    [[nodiscard]] std::string text_of(const scene::prefab_file &file) {
        const core::result<std::string> written = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(written);
        return written.value();
    }

    [[nodiscard]] std::vector<ecs::entity> entities_of(scene_fixture &fixture) {
        std::vector<ecs::entity> entities = {};
        scene::scene_serializer::collect_hierarchy_order(fixture.active(), entities);
        return entities;
    }

    [[nodiscard]] std::vector<std::string> root_names(scene_fixture &fixture) {
        std::vector<std::string> names = {};
        for (const scene::root_entry &root : fixture.active().roots()) {
            names.push_back(name_of(fixture, root.entity));
        }
        return names;
    }

    [[nodiscard]] f32 speed_of(scene_fixture &fixture, ecs::entity entity) {
        const test_speed *speed = fixture.world.get<const test_speed>(entity);
        REQUIRE(speed != nullptr);
        return speed->value;
    }

    /// <summary>
    /// The texts of the prefabs' files, for a step that is planned on them.
    /// </summary>
    struct text_shelf {
        std::vector<std::pair<assets::asset_id, scene::prefab_file>> files = {};

        void add(const assets::asset_id &prefab, scene::prefab_file file) {
            files.emplace_back(prefab, std::move(file));
        }

        [[nodiscard]] static const scene::prefab_file *find(void *user, const assets::asset_id &prefab) {
            for (const auto &[id, file] : static_cast<text_shelf *>(user)->files) {
                if (id == prefab) {
                    return &file;
                }
            }
            return nullptr;
        }

        [[nodiscard]] scene::prefab_texts lookup() noexcept {
            return {.find = &text_shelf::find, .user = this};
        }
    };

    // The components of a part with a name and a reference by number.
    [[nodiscard]] std::string named_link(std::string_view name, u32 number) {
        return std::format(
          R"({{"conjure.scene.name":{{"value":"{}"}},"test.entity_holder":{{"other":{},"weight":1}}}})",
          name,
          number
        );
    }

    [[nodiscard]] scene_test::test_entity_holder holder_of(scene_fixture &fixture, ecs::entity entity) {
        const scene_test::test_entity_holder *holder = fixture.world.get<const scene_test::test_entity_holder>(entity);
        REQUIRE(holder != nullptr);
        return *holder;
    }

    /// <summary>
    /// Cooks 'file' as the prefab again and lets the asset manager publish it.
    /// </summary>
    void publish(scene_fixture &fixture, u64 prefab, const scene::prefab_file &file) {
        cook(fixture, asset(prefab), file);
        fixture.assets.reload(asset(prefab));
        fixture.assets.flush();
    }

    /// <summary>
    /// Lets the copies of the fixture's scene follow the prefabs as they are published.
    /// </summary>
    [[nodiscard]] scene::brought_scene follow(scene_fixture &fixture, const scene::scene_text &kept) {
        core::result<scene::brought_scene> followed = scene::follow_scene(
          fixture.active(),
          kept,
          scene::published_prefabs(&fixture.assets),
          &fixture.assets
        );
        CONJURE_REQUIRE_OK(followed);
        return std::move(followed).value();
    }

    // The car after the wheel in it was unpacked and applied: the wheel's root and rim are the car's own parts 61
    // and 62, and its file says which names they had.
    [[nodiscard]] scene::prefab_file car_with_own_wheel() {
        scene::prefab_file file = new_prefab("car");
        file.entities.push_back(own(10, named("car")));
        file.entities.push_back(own(61, named("front"), under({10})));
        file.entities.push_back(
          own(62, R"({"conjure.scene.name":{"value":"rim"},"test.speed":{"value":2.0}})", under({61}))
        );
        file.oldIds.push_back({at({11}), at({61})});
        file.oldIds.push_back({at({11, 2}), at({62})});
        return file;
    }

    // The kit's nut has no name: it is the part that holds a reference to its rim.
    [[nodiscard]] usize nuts(scene_fixture &fixture) {
        usize count = 0;
        for (const ecs::entity entity : entities_of(fixture)) {
            count += fixture.world.has<scene_test::test_entity_holder>(entity) ? 1u : 0u;
        }
        return count;
    }
}

TEST_SUITE("scene/prefab_scene_text") {

    TEST_CASE("prefab draft - save keeps the original root, nested ownership, waiting changes and references") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        const auto loaded = fixture.assets.load_blocking(asset(1));
        CONJURE_REQUIRE_OK(loaded);
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        auto file = car();
        file.entities.front().components = text(named_link("body", FIRST));
        file.entities.front().components.set("Game.Unknown", text(R"({"key":42})"));
        file.references.push_back({FIRST, at({11, 2})});
        file.oldIds.push_back({at({97}), at({11, 2})});
        file.changes.push_back(moved({11, 3}, under({11, 41})));
        file.changes.push_back(values({11, 2}, R"({"test.speed:off":{"add":{}}})"));
        const std::string original = "\xEF\xBB\xBF  " + text_of(file);
        const auto opened = scene::read_prefab_draft(asset(2), original, "Car", prefabs, fixture.registry);
        CONJURE_REQUIRE_OK(opened);
        const auto &draft = opened.value();
        CHECK(draft.id == asset(2));
        CHECK(draft.bytes == original);
        REQUIRE(draft.tree != nullptr);
        REQUIRE(draft.tree->waiting.size() == 1);
        REQUIRE(draft.kept.switches.size() == 1);
        REQUIRE(draft.kept.joinedWith.size() == 1);
        auto &source = fixture.active();
        ecs::entity root = {};
        CONJURE_REQUIRE_OK(source.instantiate_archive(
          draft.tree->archive, 1, {.guids = scene::guid_policy::KEEP}, std::span(&root, 1)
        ));
        CHECK(guid_of(fixture, root) == id(10));
        CHECK_FALSE(fixture.world.has<scene::prefab_instance>(root));
        const auto front = only_child(fixture, root);
        const auto rim = child_named(fixture, front, "rim");
        REQUIRE_FALSE(rim.is_null());
        CHECK(holder_of(fixture, root).other == rim);
        CHECK(scene::prefab::link_owner(source, rim) == front);
        const auto first = scene::write_prefab_draft(source, draft, prefabs);
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value().bytes == original);
        REQUIRE(first.value().kept.file.guids.size() == 2);
        CHECK(first.value().kept.file.guids.front().part == at({11, 2}));
        CHECK(first.value().kept.file.guids.front().guid == guid_of(fixture, rim));
        auto interrupted = draft;
        interrupted.kept.released.push_back("test.speed");
        CONJURE_CHECK_ERROR(
          scene::write_prefab_draft(source, interrupted, prefabs), scene::scene_error::PREFAB_NOT_LOADED
        );

        // The wheel on disk has since changed. Compare against what was opened, never against the new wheel.
        publish(fixture, 1, faster_wheel(4.0f));
        CONJURE_REQUIRE_OK(source.set_name(root, core::string_id("chassis")));
        const auto saved = scene::write_prefab_draft(source, draft, prefabs);
        CONJURE_REQUIRE_OK(saved);
        const auto changed = read(saved.value().bytes);
        CHECK(changed.kind == scene::prefab_file_kind::PREFAB);
        CHECK(changed.name == file.name);
        CHECK(changed.guids.empty());
        REQUIRE(changed.entities.size() == 1);
        CHECK(changed.entities.front().guid == id(10));
        const auto components = changed.entities.front().components.root();
        CHECK(components["conjure.scene.name"]["value"].as_string() == "chassis");
        CHECK(components["Game.Unknown"]["key"].as_u64() == 42);
        REQUIRE(changed.instances.size() == 1);
        CHECK(changed.instances.front().guid == id(11));
        CHECK(changed.instances.front().prefab == asset(1));
        REQUIRE(changed.oldIds.size() == 1);
        CHECK(changed.oldIds.front().was == at({97}));
        CHECK(changed.oldIds.front().now == at({11, 2}));
        REQUIRE(changed.references.size() == 1);
        CHECK(changed.references.front().number == FIRST);
        CHECK(changed.references.front().part == at({11, 2}));
        const auto &edit = CONJURE_REQUIRE_NOT_NULL(change_at(changed, at({11, 2})));
        CHECK(edit.components.root().contains("test.speed:off"));
        CHECK_FALSE(edit.components.root().contains("test.speed"));
        const auto &waiting = CONJURE_REQUIRE_NOT_NULL(change_at(changed, at({11, 3})));
        REQUIRE(waiting.place.has_value());
        CHECK(waiting.place->parent == at({11, 41}));
        CHECK(draft.bytes == original);
        CHECK(speed_of(fixture, rim) == 2.0f);

        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value = 8.0f;
        const auto second = scene::write_prefab_draft(source, saved.value(), prefabs);
        CONJURE_REQUIRE_OK(second);
        const auto edited = read(second.value().bytes);
        const auto &speed = CONJURE_REQUIRE_NOT_NULL(change_at(edited, at({11, 2})));
        CHECK(speed.components.root()["test.speed"]["set"]["value"].as_f64() == 8.0);
        const auto reopened =
          scene::read_prefab_draft(asset(2), second.value().bytes, "Car", prefabs, fixture.registry);
        CONJURE_REQUIRE_OK(reopened);
        CHECK(reopened.value().tree->table.size() == draft.tree->table.size());
    }

    TEST_CASE("prefab draft - an older source stays byte exact until a real edit") {
        scene_fixture fixture = {};
        const auto components = core::json::object({
          {"conjure.scene.guid", core::json::object({{"value", id(10).to_string()}})},
          {"conjure.scene.name", core::json::object({{"value", "body"}})}
        });
        const auto entries = core::json::array({core::json::object({{"components", components}})});
        const auto file = core::json::object({
          {"format", "conjure.prefab"}, {"version", 1}, {"name", "Car"},
          {"archive", core::json::object({{"entities", entries}})}
        });
        const auto opened = scene::read_prefab_draft(asset(2), file.to_string(), "Car", {}, fixture.registry);
        CONJURE_REQUIRE_OK(opened);
        auto &source = fixture.active();
        ecs::entity root = {};
        CONJURE_REQUIRE_OK(source.instantiate_archive(
          opened.value().tree->archive, 1, {.guids = scene::guid_policy::KEEP}, std::span(&root, 1)
        ));
        const auto unchanged = scene::write_prefab_draft(source, opened.value(), {});
        CONJURE_REQUIRE_OK(unchanged);
        CHECK(unchanged.value().bytes == file.to_string());
        const auto child = fixture.create("seat", root);
        const auto saved = scene::write_prefab_draft(source, opened.value(), {});
        CONJURE_REQUIRE_OK(saved);
        const auto written = read(saved.value().bytes);
        REQUIRE(written.entities.size() == 2);
        CHECK(written.entities[0].guid == id(10));
        CHECK(written.entities[1].guid == guid_of(fixture, child));
        CHECK(written.entities[1].place.parent == at({10}));
    }

    TEST_CASE("prefab draft - a level, missing copy, cycle or replacement root cannot become the source") {
        scene_fixture fixture = {};
        register_types(fixture);
        CONJURE_CHECK_ERROR(
          scene::read_prefab_draft(asset(2), text_of(level_file()), "Car", {}, fixture.registry),
          scene::scene_error::BAD_FORMAT
        );
        CONJURE_CHECK_ERROR(
          scene::read_prefab_draft(asset(2), text_of(car()), "Car", {}, fixture.registry),
          scene::scene_error::PREFAB_NOT_LOADED
        );
        cook(fixture, asset(1), wheel());
        const auto loaded = fixture.assets.load_blocking(asset(1));
        CONJURE_REQUIRE_OK(loaded);
        CONJURE_CHECK_ERROR(
          scene::read_prefab_draft(
            asset(1), text_of(car()), "Loop", scene::published_prefabs(&fixture.assets), fixture.registry
          ),
          scene::scene_error::HIERARCHY_CYCLE
        );
        const auto opened = scene::read_prefab_draft(asset(1), text_of(wheel()), "Wheel", {}, fixture.registry);
        CONJURE_REQUIRE_OK(opened);
        auto &source = fixture.active();
        const auto other = fixture.create("wheel");
        CONJURE_CHECK_ERROR(
          scene::write_prefab_draft(source, opened.value(), {}), scene::scene_error::BAD_FORMAT
        );
        CONJURE_REQUIRE_OK(source.set_guid(other, id(1)));
        (void) fixture.create("second root");
        CONJURE_CHECK_ERROR(
          scene::write_prefab_draft(source, opened.value(), {}), scene::scene_error::BAD_FORMAT
        );
        CHECK(opened.value().bytes == text_of(wheel()));
    }

    TEST_CASE("scene text - a scene that nobody changed is written with the bytes it was opened from") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({50, 3}));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);

        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        CHECK(kept->file.version == scene::NESTED_FORMAT_VERSION);
        // The car and the wheel, each in the version the copies show.
        REQUIRE(kept->joinedWith.size() == 2);
        CHECK(kept->joinedWith[0].prefab == asset(1));
        CHECK(kept->joinedWith[1].prefab == asset(2));

        const scene::written_scene first = write(fixture, *kept);
        CHECK(first.text == opened);
        // What a save keeps is what the next one is written from.
        const scene::written_scene second = write(fixture, first.kept);
        CHECK(second.text == opened);
    }

    TEST_CASE("scene text - what a scene says about a copy whose prefab is missing is in the next text too") {
        // The level is opened while the car's file is not there. Nothing shows the rim's speed, so only the kept
        // text can say it again.
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        std::string saved = {};
        {
            scene_fixture fixture = {};
            register_types(fixture);
            cook(fixture, asset(1), wheel());
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level);
            testing::log_capture logs = {};
            logs.allow_errors();
            const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
            REQUIRE(all_named(fixture, "rim").size() == 1);         // the spare wheel's

            CONJURE_REQUIRE_OK(fixture.active().create_entity(core::string_id("lamp")));
            const scene::written_scene written = write(fixture, *kept);
            const scene::prefab_file file = read(written.text);
            CHECK(file.version == scene::NESTED_FORMAT_VERSION);
            CHECK(file.entities.size() == 2);
            REQUIRE(file.instances.size() == 2);
            const scene::file_change &change = CONJURE_REQUIRE_NOT_NULL(change_at(file, at({20, 11, 2})));
            CHECK(change.components == text(set_speed(9.0f)));
            // And in the one after that.
            CHECK(write(fixture, written.kept).text == written.text);
            saved = written.text;
        }

        // With the car back, the text that was written brings the speed back.
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, saved));
        (void) open_level(fixture, fs);
        const ecs::entity rim = only_child(fixture, only_child(fixture, root_named(fixture, "car")));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 9.0f);
        CHECK_FALSE(root_named(fixture, "lamp").is_null());
    }

    TEST_CASE("scene text - a wheel that changed outside is not written as the scene's own change") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);

        // The wheel's file gets another speed. The copies in the scene still show the wheel they were joined with.
        cook(fixture, asset(1), faster_wheel(4.0f));
        fixture.assets.reload(asset(1));
        fixture.assets.flush();
        const scene::prefab_asset &published =
          CONJURE_REQUIRE_NOT_NULL(fixture.assets.make_handle(asset(1)).get<scene::prefab_asset>());
        REQUIRE(published.tree != kept->joinedWith[0].tree);
        for (const ecs::entity rim : all_named(fixture, "rim")) {
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 2.0f);
        }

        // Taken against today's wheel, every rim would say "speed 2" as a change of the scene.
        const scene::written_scene written = write(fixture, *kept);
        CHECK(written.text == opened);
        // A save keeps the versions too: the copies still show them.
        REQUIRE(written.kept.joinedWith.size() == 2);
        CHECK(written.kept.joinedWith[0].tree == kept->joinedWith[0].tree);
        CHECK(write(fixture, written.kept).text == opened);
    }

    TEST_CASE("scene text - a scene from before version 2 is written as it always was") {
        scene_fixture fixture = {};
        register_types(fixture);
        const core::result<ecs::entity> box = fixture.active().create_entity(core::string_id("box"));
        CONJURE_REQUIRE_OK(box);
        CONJURE_REQUIRE_OK(fixture.active().create_entity(core::string_id("lid"), box.value()));
        fixture.active().set_name("level");
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(fixture.active(), out));
        const std::string opened = out.finish();
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, opened));

        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        CHECK(kept->file.version == scene::SCENE_FORMAT_VERSION);
        CHECK(kept->file.changes.empty());
        CHECK(kept->joinedWith.empty());
        const scene::written_scene written = write(fixture, *kept);
        CHECK(written.text == opened);
        CHECK(written.kept.file.version == scene::SCENE_FORMAT_VERSION);
    }

    TEST_CASE("scene text - the manager keeps a file's text with the scene, and no longer than the scene") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        cook(fixture, asset(7), level);
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);

        const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, LEVEL);
        CONJURE_REQUIRE_OK(loaded);
        const std::shared_ptr<const scene::scene_text> kept = fixture.manager.text_of(loaded.value());
        REQUIRE(kept != nullptr);
        CHECK(kept->file.changes.size() == 1);

        SUBCASE("a text read without loading keeps the same") {
            const core::result<scene::scene_text> read = fixture.manager.read_text(fs, LEVEL);
            CONJURE_REQUIRE_OK(read);
            CHECK(read.value().file.changes.size() == 1);
            CHECK(read.value().joinedWith.size() == kept->joinedWith.size());
            CHECK(read.value().unapplied == kept->unapplied);
            // Nothing was loaded for it.
            CHECK(fixture.manager.loaded_scenes().size() == 1);
        }
        SUBCASE("it comes back with the records of a play session") {
            const scene::scene_records records = fixture.manager.capture_records();
            fixture.manager.unload_all();
            CHECK(fixture.manager.text_of(loaded.value()) == nullptr);
            fixture.manager.restore_records(records);
            CHECK(fixture.manager.text_of(loaded.value()) == kept);
        }
        SUBCASE("it goes with the scene") {
            CONJURE_REQUIRE_OK(fixture.manager.unload(loaded.value()));
            CHECK(fixture.manager.text_of(loaded.value()) == nullptr);
        }
        SUBCASE("a scene loaded from its asset keeps none") {
            const core::result<scene::scene_id> again = fixture.manager.load(asset(7));
            CONJURE_REQUIRE_OK(again);
            CHECK(fixture.manager.text_of(again.value()) == nullptr);
            CHECK(fixture.manager.text_of(loaded.value()) == nullptr);
        }
    }

    TEST_CASE("scene text - a duplicate waits where the scene's text says its original waits") {
        // The level says that the rim of the car's wheel is to hang on a hub, which the wheel does not have: the rim
        // waits where the wheel has it. Nothing but the scene's text says that, and the text does not know the
        // duplicate yet.
        scene::prefab_file level = new_level("level");
        level.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        level.changes.push_back(moved({20, 11, 2}, under({20, 11, 41})));
        std::string saved = {};
        usize rims = 0;
        {
            scene_fixture fixture = {};
            register_types(fixture);
            cook(fixture, asset(1), wheel());
            cook(fixture, asset(2), car());
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level);
            scene::scene_text kept = *open_level(fixture, fs);
            scene::scene &open = fixture.active();
            const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
            const ecs::entity body = root_named(fixture, "car");
            const ecs::entity front = only_child(fixture, body);
            const ecs::entity rim = child_named(fixture, front, "rim");
            REQUIRE_FALSE(rim.is_null());

            SUBCASE("the whole car") {
                const core::result<ecs::entity> copied = open.duplicate_subtree(body);
                CONJURE_REQUIRE_OK(copied);
                const ecs::entity twin = copied.value();
                const ecs::entity twinRim = child_named(fixture, only_child(fixture, twin), "rim");
                REQUIRE_FALSE(twinRim.is_null());
                CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, body, twin, prefabs));
                // The same place, under the duplicate's name.
                const core::uuid name = guid_of(fixture, twin);
                REQUIRE(kept.waiting.size() == 1);
                CHECK(kept.waiting[0].part == guid_of(fixture, twinRim));
                CHECK(kept.waiting[0].above == guid_of(fixture, only_child(fixture, twin)));
                CHECK(kept.waiting[0].place == below(name, {11, 41}));

                const scene::written_scene written = write(fixture, kept);
                const scene::prefab_file file = read(written.text);
                REQUIRE(file.instances.size() == 2);
                const scene::file_change &mine = CONJURE_REQUIRE_NOT_NULL(change_at(file, below(name, {11, 2})));
                REQUIRE(mine.place.has_value());
                CHECK(mine.place->parent == below(name, {11, 41}));
                const scene::file_change &first = CONJURE_REQUIRE_NOT_NULL(change_at(file, at({20, 11, 2})));
                REQUIRE(first.place.has_value());
                CHECK(first.place->parent == at({20, 11, 41}));
                // Every part has its name in the text now: nothing is kept beside it.
                CHECK(written.kept.waiting.empty());
                CHECK(write(fixture, written.kept).text == written.text);
                saved = written.text;
                rims = 2;
            }
            SUBCASE("only the wheel") {
                // Beside the car, the duplicate is a wheel the level holds itself, so the place is named through it.
                const core::result<ecs::entity> copied = open.duplicate_subtree(front);
                CONJURE_REQUIRE_OK(copied);
                const ecs::entity twin = copied.value();
                CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, front, twin, prefabs));
                const core::uuid name = guid_of(fixture, twin);
                REQUIRE(kept.waiting.size() == 1);
                CHECK(kept.waiting[0].part == guid_of(fixture, child_named(fixture, twin, "rim")));
                CHECK(kept.waiting[0].place == below(name, {41}));

                const scene::written_scene written = write(fixture, kept);
                const scene::prefab_file file = read(written.text);
                REQUIRE(file.instances.size() == 2);
                const scene::file_change &mine = CONJURE_REQUIRE_NOT_NULL(change_at(file, below(name, {2})));
                REQUIRE(mine.place.has_value());
                CHECK(mine.place->parent == below(name, {41}));
                saved = written.text;
                rims = 2;
            }
            SUBCASE("a rim that somebody moved since waits no longer") {
                const core::result<ecs::entity> copied = open.duplicate_subtree(body);
                CONJURE_REQUIRE_OK(copied);
                const ecs::entity twin = copied.value();
                const ecs::entity twinRim = child_named(fixture, only_child(fixture, twin), "rim");
                CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, body, twin, prefabs));
                CONJURE_REQUIRE_OK(open.set_parent(twinRim, twin));
                const scene::prefab_file file = read(write(fixture, kept).text);
                const core::uuid name = guid_of(fixture, twin);
                const scene::file_change &mine = CONJURE_REQUIRE_NOT_NULL(change_at(file, below(name, {11, 2})));
                REQUIRE(mine.place.has_value());
                CHECK(mine.place->parent == below(name, {}));
            }
        }
        if (saved.empty()) {
            return;
        }

        // A wheel with a hub comes: every rim goes where the text says, the duplicate's too.
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel_with_hub());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, saved));
        (void) open_level(fixture, fs);
        check_rims_on_hubs(fixture, rims);
    }

    TEST_CASE("scene text - a duplicate that leaves the prefab whose file gave a place has it from the scene") {
        // Here the car's file says that its wheel's rim is to hang on a hub, and the level says nothing.
        scene::prefab_file waitingCar = car();
        waitingCar.changes.push_back(moved({11, 2}, under({11, 41})));
        scene::prefab_file level = new_level("level");
        level.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        std::string saved = {};
        {
            scene_fixture fixture = {};
            register_types(fixture);
            cook(fixture, asset(1), wheel());
            cook(fixture, asset(2), waitingCar);
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level);
            scene::scene_text kept = *open_level(fixture, fs);
            scene::scene &open = fixture.active();
            const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
            const ecs::entity body = root_named(fixture, "car");
            const ecs::entity front = only_child(fixture, body);

            SUBCASE("the whole car: its duplicate is a copy of that car, and the car's file says it there too") {
                const core::result<ecs::entity> copied = open.duplicate_subtree(body);
                CONJURE_REQUIRE_OK(copied);
                CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, body, copied.value(), prefabs));
                // The same place under the duplicate's name, by the word of the duplicate's own car.
                const core::uuid name = guid_of(fixture, copied.value());
                REQUIRE(kept.waiting.size() == 1);
                CHECK(kept.waiting[0].place == below(name, {11, 41}));
                CHECK(kept.waiting[0].frame == 1);
                const scene::written_scene written = write(fixture, kept);
                CHECK(read(written.text).changes.empty());
                // The text names the duplicate's parts now, so the next save finds the wait in the text's own join.
                CHECK(write(fixture, written.kept).text == written.text);
                saved = written.text;
            }
            SUBCASE("only the wheel: no car is around the duplicate, so the level says it") {
                const core::result<ecs::entity> copied = open.duplicate_subtree(front);
                CONJURE_REQUIRE_OK(copied);
                const ecs::entity twin = copied.value();
                CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, front, twin, prefabs));
                const core::uuid name = guid_of(fixture, twin);
                REQUIRE(kept.waiting.size() == 1);
                CHECK(kept.waiting[0].place == below(name, {41}));
                CHECK(kept.waiting[0].frame == 0);
                const scene::written_scene written = write(fixture, kept);
                const scene::prefab_file file = read(written.text);
                const scene::file_change &mine = CONJURE_REQUIRE_NOT_NULL(change_at(file, below(name, {2})));
                REQUIRE(mine.place.has_value());
                CHECK(mine.place->parent == below(name, {41}));
                saved = written.text;
            }
        }

        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel_with_hub());
        cook(fixture, asset(2), waitingCar);
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, saved));
        (void) open_level(fixture, fs);
        check_rims_on_hubs(fixture, 2);
    }

    TEST_CASE("scene text - the objects a game created are named before the text is written (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &level = fixture.active();
        std::map<core::uuid, ecs::entity> before = {};
        for (const ecs::entity entity : entities_of(fixture)) {
            before.emplace(level.guid_of(entity).value(), entity);
        }
        // Three at the top, and one below a part.
        const ecs::entity car = root_named(fixture, "car");
        std::array<ecs::entity, 4> made = {};
        for (usize index = 0; index < made.size(); ++index) {
            // The way an object comes that a script creates in its update: placed in the scene without a guid.
            made[index] = fixture.world.create_entity().value();
            CONJURE_REQUIRE_OK(fixture.world.add<scene::local_transform>(made[index], scene::local_transform{}));
            CONJURE_REQUIRE_OK(level.set_parent(
              made[index], index == 3 ? car : ecs::NULL_ENTITY, scene::reparent_mode::KEEP_LOCAL
            ));
            REQUIRE_FALSE(level.guid_of(made[index]).has_value());
        }
        const scene::prefab_lookup published = scene::published_prefabs(&fixture.assets);
        CHECK_FALSE(scene::write_scene_text(level, *kept, published).has_value());

        CONJURE_REQUIRE_OK(scene::name_entities(level));

        std::set<core::uuid> names = {};
        for (const ecs::entity entity : entities_of(fixture)) {
            const std::optional<core::uuid> id = level.guid_of(entity);
            REQUIRE(id.has_value());
            CHECK(names.insert(*id).second);
            CHECK(level.find_guid(*id) == entity);
        }
        CHECK(names.size() == before.size() + made.size());
        for (const auto &[id, entity] : before) {
            CHECK(level.guid_of(entity) == id);
        }
        const std::string text = write(fixture, *kept).text;
        for (const ecs::entity entity : made) {
            CHECK(text.find(level.guid_of(entity).value().to_string()) != std::string::npos);
        }
        // A second time nothing is left to name.
        CONJURE_REQUIRE_OK(scene::name_entities(level));
        CHECK(write(fixture, *kept).text == text);

        // Two objects with one guid are not told apart by a new one: the text refuses them, as it did.
        const core::uuid own = level.guid_of(made[0]).value();
        const core::uuid other = level.guid_of(car).value();
        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::guid>(made[0])).value = other;
        CONJURE_REQUIRE_OK(scene::name_entities(level));
        CHECK(level.guid_of(made[0]) == other);
        CHECK(level.guid_of(car) == other);
        CHECK_FALSE(scene::write_scene_text(level, *kept, published).has_value());
        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::guid>(made[0])).value = own;
        CHECK(write(fixture, *kept).text == text);
    }

    TEST_CASE("bring - an object without a guid does not stop it, and goes, since the text does not name it (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        const scene::prefab_file level = level_file();
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const std::vector<ecs::entity> before = entities_of(fixture);
        const ecs::entity made = fixture.world.create_entity().value();
        CONJURE_REQUIRE_OK(fixture.world.add<scene::local_transform>(made, scene::local_transform{}));
        CONJURE_REQUIRE_OK(fixture.active().set_parent(made, ecs::NULL_ENTITY, scene::reparent_mode::KEEP_LOCAL));
        REQUIRE(entities_of(fixture).size() == before.size() + 1);

        const scene::brought_scene brought = bring(fixture, *kept, level);

        CHECK(brought.gone == std::vector<ecs::entity>{made});
        CHECK(brought.destroyed.size() == 1);
        CHECK_FALSE(fixture.world.is_alive(made));
        CHECK(entities_of(fixture) == before);
    }

    TEST_CASE("bring - a scene brought to the text it shows keeps every entity, and its next text is that text") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({50, 3}));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const std::vector<ecs::entity> before = entities_of(fixture);
        const ecs::entity rim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");
        const u64 since = fixture.world.bump_version();
        (void) fixture.world.bump_version();

        const scene::brought_scene brought = bring(fixture, *kept, level);

        CHECK(brought.created.empty());
        CHECK(brought.destroyed.empty());
        CHECK(brought.entities.size() == before.size());
        CHECK(entities_of(fixture) == before);
        CHECK(write(fixture, brought.kept).text == opened);
        // A value that is as the text says is not written again: nothing looks changed to whoever asks.
        const u64 speed = column_version(fixture.world, rim, fixture.registry.id_of<test_speed>());
        CHECK(speed != 0);
        CHECK(speed <= since);
    }

    TEST_CASE("bring - a part the text still names stays the same entity, with what the text says about it now") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity rim = child_named(fixture, only_child(fixture, body), "rim");
        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity spare = root_named(fixture, "spare");
        REQUIRE(speed_of(fixture, rim) == doctest::Approx(2.0f));

        // The text now: another speed for the car's rim, the spare wheel without its nut, the box gone, and a
        // crate in its place.
        scene::prefab_file next = new_level("level");
        next.entities.push_back(own(31, named("crate"), under({}, 1024)));
        next.instances.push_back(copy_of(20, 2, under({}, 2048), "car"));
        next.instances.push_back(copy_of(50, 1, under({}, 3072), "spare"));
        next.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        next.changes.push_back(removed({50, 3}));
        const scene::brought_scene brought = bring(fixture, *kept, next);

        REQUIRE(fixture.world.is_alive(rim));
        CHECK(child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim") == rim);
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
        CHECK(root_named(fixture, "car") == body);
        CHECK(root_named(fixture, "spare") == spare);
        CHECK(nuts(fixture) == 1);
        CHECK_FALSE(fixture.world.is_alive(box));
        CHECK(brought.destroyed.size() == 2);
        CHECK(std::find(brought.destroyed.begin(), brought.destroyed.end(), id(30)) != brought.destroyed.end());
        REQUIRE(brought.created.size() == 1);
        CHECK(brought.created.front() == root_named(fixture, "crate"));
        CHECK(fixture.active().find_guid(id(31)) == brought.created.front());
        CHECK(root_names(fixture) == std::vector<std::string>{"crate", "car", "spare"});
        // The scene shows the text now: written again, it says the same.
        CHECK(write(fixture, brought.kept).text == text_of(next));

        // And back, as an Undo would bring it: the box is a new entity with its old guid, the rim the same one.
        const scene::brought_scene back = bring(fixture, brought.kept, level_file());
        CHECK(speed_of(fixture, rim) == doctest::Approx(2.0f));
        CHECK(nuts(fixture) == 2);
        CHECK(fixture.active().find_guid(id(30)) == root_named(fixture, "box"));
        CHECK(fixture.active().find_guid(id(31)).is_null());
        CHECK(root_names(fixture) == std::vector<std::string>{"box", "car", "spare"});
        CHECK(write(fixture, back.kept).text == text_of(level_file()));
    }

    TEST_CASE("bring - a part hangs where the text puts it, and stays when what it hung on goes") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        // A shelf with a jar on it beside the level's three.
        scene::prefab_file level = level_file();
        level.entities.push_back(own(32, named("shelf"), under({}, 4096)));
        level.entities.push_back(own(33, named("jar"), under({32}, 1024)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity shelf = root_named(fixture, "shelf");
        const ecs::entity jar = only_child(fixture, shelf);
        const ecs::entity rim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");

        // The text now: the spare wheel first, the box on the car's rim, no shelf, and the jar a root.
        scene::prefab_file next = new_level("level");
        next.instances.push_back(copy_of(50, 1, under({}, 1024), "spare"));
        next.instances.push_back(copy_of(20, 2, under({}, 2048), "car"));
        next.entities.push_back(own(30, named("box"), under({20, 11, 2}, 1024)));
        next.entities.push_back(own(33, named("jar"), under({}, 3072)));
        const scene::brought_scene brought = bring(fixture, *kept, next);

        CHECK_FALSE(fixture.world.is_alive(shelf));
        REQUIRE(fixture.world.is_alive(jar));
        REQUIRE(fixture.world.is_alive(box));
        CHECK(fixture.active().tree().parent_of(jar).is_null());
        CHECK(fixture.active().tree().parent_of(box) == rim);
        CHECK(root_names(fixture) == std::vector<std::string>{"spare", "car", "jar"});
        CHECK(brought.created.empty());
        REQUIRE(brought.destroyed.size() == 1);
        CHECK(brought.destroyed.front() == id(32));
        CHECK(write(fixture, brought.kept).text == text_of(next));

        const scene::brought_scene back = bring(fixture, brought.kept, level);
        CHECK(fixture.active().tree().parent_of(box).is_null());
        CHECK(fixture.active().tree().parent_of(jar) == root_named(fixture, "shelf"));
        CHECK(root_names(fixture) == std::vector<std::string>{"box", "car", "spare", "shelf"});
        CHECK(write(fixture, back.kept).text == text_of(level));
    }

    TEST_CASE("bring - parts that left their copies since the text was kept go back into them (#543)") {
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity front = only_child(fixture, root_named(fixture, "car"));
        const ecs::entity rim = child_named(fixture, front, "rim");

        // To the very text the scene keeps: the rim and its nut are taken out first, as their values are compared.
        drag(fixture, rim, box);
        const scene::brought_scene same = bring(fixture, *kept, kept->file);
        CHECK(same.created.empty());
        CHECK(same.destroyed.empty());
        REQUIRE(fixture.world.is_alive(rim));
        CHECK(fixture.active().tree().parent_of(rim) == front);
        CHECK(write(fixture, same.kept).text == opened);

        // To another text, which gives the rim the speed its prefab has.
        drag(fixture, rim, box);
        const scene::prefab_file plain = level_file();
        const scene::brought_scene other = bring(fixture, same.kept, plain);
        CHECK(other.created.empty());
        CHECK(other.destroyed.empty());
        REQUIRE(fixture.world.is_alive(rim));
        CHECK(fixture.active().tree().parent_of(rim) == front);
        CHECK(write(fixture, other.kept).text == text_of(plain));
    }

    TEST_CASE("bring - the parts below one parent stand in the text's order") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.entities.push_back(own(32, named("shelf"), under({}, 4096)));
        level.entities.push_back(own(33, named("jar"), under({32}, 1024)));
        level.entities.push_back(own(34, named("lid"), under({32}, 2048)));
        level.entities.push_back(own(35, named("cup"), under({32}, 3072)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity shelf = root_named(fixture, "shelf");
        const std::vector<ecs::entity> before(
          fixture.active().tree().children_of(shelf).begin(),
          fixture.active().tree().children_of(shelf).end()
        );
        REQUIRE(before.size() == 3);

        // The cup first, then the jar, then the lid.
        scene::prefab_file next = level;
        next.entities[next.entities.size() - 1].place = under({32}, 512);
        (void) bring(fixture, *kept, next);

        const std::span<const ecs::entity> after = fixture.active().tree().children_of(shelf);
        REQUIRE(after.size() == 3);
        CHECK(after[0] == before[2]);
        CHECK(after[1] == before[0]);
        CHECK(after[2] == before[1]);
    }

    TEST_CASE("bring - the copies stay on the prefabs they were joined with, until they are asked to follow") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity spareRim = only_child(fixture, root_named(fixture, "spare"));

        // The wheel's file gets another speed.
        cook(fixture, asset(1), faster_wheel(4.0f));
        fixture.assets.reload(asset(1));
        fixture.assets.flush();

        // A step of the scene's own (a Revert, its Undo) is brought with the wheel the copies show.
        const scene::brought_scene same = bring(fixture, *kept, kept->file);
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(2.0f));
        REQUIRE(same.kept.joinedWith.size() == 2);
        CHECK(same.kept.joinedWith[0].tree == kept->joinedWith[0].tree);

        // Without the versions the same text is joined with today's wheel: the copy follows, and is the same entity.
        scene::scene_text follows = same.kept;
        follows.joinedWith.clear();
        const scene::brought_scene followed = bring(fixture, follows, kept->file);
        REQUIRE(fixture.world.is_alive(spareRim));
        CHECK(only_child(fixture, root_named(fixture, "spare")) == spareRim);
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(4.0f));
        CHECK(followed.created.empty());
        CHECK(followed.destroyed.empty());
    }

    TEST_CASE("bring - a reference leads to the entity of the part the text names") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        // The box refers to the car's rim.
        scene::prefab_file level = level_file();
        level.entities[0].components = text(named_link("box", FIRST));
        level.references.push_back({FIRST, at({20, 11, 2})});
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity rim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");
        const ecs::entity spareRim = only_child(fixture, root_named(fixture, "spare"));
        REQUIRE(holder_of(fixture, box).other == rim);

        // The text now: the box refers to the spare wheel's rim, and a new crate refers to the box.
        scene::prefab_file next = level;
        next.references.clear();
        next.references.push_back({FIRST, at({20, 11, 2})});
        next.references.push_back({FIRST + 1, at({50, 2})});
        next.references.push_back({FIRST + 2, at({30})});
        next.entities[0].components = text(named_link("box", FIRST + 1));
        next.entities.push_back(own(31, named_link("crate", FIRST + 2), under({}, 4096)));
        const scene::brought_scene brought = bring(fixture, *kept, next);

        CHECK(root_named(fixture, "box") == box);
        CHECK(holder_of(fixture, box).other == spareRim);
        REQUIRE(brought.created.size() == 1);
        CHECK(holder_of(fixture, brought.created.front()).other == box);
    }

    TEST_CASE("bring - only a version 2 scene text is taken, and a refused one changes nothing") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const std::vector<ecs::entity> before = entities_of(fixture);
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);

        scene::prefab_file old = level_file();
        old.version = scene::SCENE_FORMAT_VERSION;
        CONJURE_CHECK_ERROR(
          scene::bring_scene_to_text(fixture.active(), *kept, old, prefabs),
          scene::scene_error::BAD_FORMAT
        );
        CONJURE_CHECK_ERROR(
          scene::bring_scene_to_text(fixture.active(), *kept, wheel(), prefabs),
          scene::scene_error::BAD_FORMAT
        );
        // A text the join refuses: two parts with one id.
        scene::prefab_file twice = level_file();
        twice.entities.push_back(own(30, named("box again"), under({}, 512)));
        CHECK_FALSE(scene::bring_scene_to_text(fixture.active(), *kept, twice, prefabs).has_value());

        CHECK(entities_of(fixture) == before);
        CHECK(write(fixture, *kept).text == opened);
    }

    TEST_CASE("scene text - what stands for a missing prefab inside a copy is taken out like any part (#395)") {
        // The wheel's file is missing: in the car an entity stands for the wheel. The level says one thing about
        // the rim of that wheel, which nothing shows.
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        std::string saved = {};
        core::uuid name = {};
        bool carGone = false;
        {
            scene_fixture fixture = {};
            register_types(fixture);
            cook(fixture, asset(2), car());
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level);
            const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
            scene::scene &open = fixture.active();
            const ecs::entity carRoot = root_named(fixture, "car");
            const ecs::entity stand = only_child(fixture, carRoot);
            REQUIRE(open.tree().children_of(stand).empty());
            name = guid_of(fixture, stand);
            // Somebody drags it onto the box.
            CONJURE_REQUIRE_OK(open.set_parent(stand, root_named(fixture, "box")));
            SUBCASE("dragged out of the car") {
            }
            SUBCASE("and the car is deleted after that") {
                CONJURE_REQUIRE_OK(open.destroy_now(carRoot));
                carGone = true;
            }

            const scene::written_scene written = write(fixture, *kept);
            const scene::prefab_file file = read(written.text);
            // A copy of the scene's own on the box, under the guid the entity has.
            const auto copy = std::find_if(
              file.instances.begin(),
              file.instances.end(),
              [&](const scene::file_instance &instance) {
                  return instance.guid == name;
              }
            );
            REQUIRE(copy != file.instances.end());
            CHECK(copy->prefab == asset(1));
            CHECK(copy->place.parent == at({30}));
            CHECK(file.instances.size() == (carGone ? 2 : 3));
            if (!carGone) {
                // The car shows it as removed, and what the level said about its rim went with it.
                CHECK(CONJURE_REQUIRE_NOT_NULL(change_at(file, at({20, 11}))).removed);
                CHECK(change_at(file, at({20, 11, 2})) == nullptr);
                const scene::file_change &rim = CONJURE_REQUIRE_NOT_NULL(change_at(file, below(name, {2})));
                CHECK(rim.components == text(set_speed(9.0f)));
            }
            CHECK(write(fixture, written.kept).text == written.text);
            saved = written.text;
        }

        // With the wheel's file there, the level opens with a wheel on the box, and the car has none.
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, saved));
        (void) open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const ecs::entity onBox = open.find_guid(name);
        REQUIRE(open.world().is_alive(onBox));
        CHECK(open.tree().parent_of(onBox) == root_named(fixture, "box"));
        REQUIRE(open.tree().children_of(onBox).size() == 1);
        if (!carGone) {
            CHECK(open.tree().children_of(root_named(fixture, "car")).empty());
            const ecs::entity rim = open.tree().children_of(onBox).front();
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 9.0f);
        }
    }

    TEST_CASE("bring_scene_to_text - a component that leads its own links ends switched as the text says (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        auto orders = ecs::describe_component<switched_orders>(ecs::component_flags::SWITCHABLE);
        orders.serializer.writeJson = &write_orders;
        orders.serializer.readJson = &read_orders;
        orders.serializer.remapEntities = &lead_orders;
        CONJURE_REQUIRE_OK(fixture.registry.register_described(orders));
        const ecs::component_id id = fixture.registry.id_of<switched_orders>();
        REQUIRE(fixture.registry.info(id).reflection == nullptr);
        REQUIRE(fixture.registry.info(id).is_switchable());
        const auto level = [](u64 count, bool off) {
            scene::prefab_file file = new_level("level");
            file.entities.push_back(own(30, named("box"), under({}, 1024)));
            file.entities.at(0).components.set("test.switched_orders", text(std::format(R"({{"count":{}}})", count)));
            if (off) {
                file.entities.at(0).components.set("test.switched_orders:off", text("{}"));
            }
            return file;
        };
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level(1, true));
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity box = root_named(fixture, "box");
        const auto count = [&] {
            const void *held = std::as_const(fixture.world).get_raw(box, id);
            REQUIRE(held != nullptr);
            return static_cast<const switched_orders *>(held)->count;
        };
        const auto on = [&] {
            return fixture.world.is_component_enabled(box, id);
        };
        REQUIRE(count() == 1);
        REQUIRE_FALSE(on());

        // Another value, and off as before: the component comes as a new one, and is still off.
        scene::brought_scene brought = bring(fixture, *kept, level(2, true));
        CHECK(count() == 2);
        CHECK_FALSE(on());
        // Another value, and on.
        brought = bring(fixture, brought.kept, level(3, false));
        CHECK(count() == 3);
        CHECK(on());
        // Another value, and off in the same step.
        brought = bring(fixture, brought.kept, level(4, true));
        CHECK(count() == 4);
        CHECK_FALSE(on());
        // The same value, and on: nothing but the switch.
        brought = bring(fixture, brought.kept, level(4, false));
        CHECK(count() == 4);
        CHECK(on());
        CHECK(brought.created.empty());
        CHECK(brought.destroyed.empty());
        CHECK(root_named(fixture, "box") == box);
    }

    TEST_CASE("bring_scene_to_text - a part goes deeper while what hung on it goes elsewhere (#395)") {
        // A chain of 15 parts (100 to 114), a part 200 with a chain of 20 below it (300 to 319), and a part 400.
        const auto level = [](bool moved) {
            scene::prefab_file file = new_level("level");
            file.entities.push_back(own(100, named("a"), under({}, 1024)));
            for (u64 part = 101; part < 115; ++part) {
                file.entities.push_back(own(part, named("a"), under({part - 1}, 1024)));
            }
            // Moved: the part hangs at the end of the first chain, and its own chain below the part 400, which
            // comes after it in the tree. Both trees are less than 32 levels deep.
            file.entities.push_back(own(200, named("p"), moved ? under({114}, 1024) : under({}, 2048)));
            file.entities.push_back(own(300, named("s"), under({moved ? u64{400} : u64{200}}, 1024)));
            for (u64 part = 301; part < 320; ++part) {
                file.entities.push_back(own(part, named("s"), under({part - 1}, 1024)));
            }
            file.entities.push_back(own(400, named("z"), under({}, 3072)));
            return file;
        };
        scene_fixture fixture = {};
        register_types(fixture);
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level(false));
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const std::vector<ecs::entity> before = entities_of(fixture);
        const ecs::entity part = root_named(fixture, "p");
        const ecs::entity chain = only_child(fixture, part);

        // On the way there the part would stand 15 levels deep with 20 levels below it.
        const scene::brought_scene brought = bring(fixture, *kept, level(true));
        CHECK(brought.created.empty());
        CHECK(brought.gone.empty());
        CHECK(entities_of(fixture).size() == before.size());
        CHECK(open.tree().depth_of(part) == 15);
        CHECK(open.tree().children_of(part).empty());
        CHECK(open.tree().parent_of(chain) == root_named(fixture, "z"));
        CHECK(open.tree().depth_of(chain) == 1);
        CHECK(write(fixture, brought.kept).text == text_of(level(true)));
        // And back.
        const scene::brought_scene back = bring(fixture, brought.kept, level(false));
        CHECK(open.tree().parent_of(part).is_null());
        CHECK(open.tree().parent_of(chain) == part);
        CHECK(write(fixture, back.kept).text == text_of(level(false)));
    }

    TEST_CASE("scene text - parts that left their copies are taken out in one go, as one after another (#395)") {
        // A car, a van, and a spare wheel. The level says something about parts of each.
        scene::prefab_file level = level_file();
        level.instances.push_back(copy_of(21, 2, under({}, 4096), "van"));
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(values({21, 11, 2}, set_speed(3.0f)));
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity carRoot = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, carRoot);
        const ecs::entity rim = child_named(fixture, front, "rim");
        const ecs::entity nut = only_child(fixture, rim);
        const ecs::entity spareNut = only_child(fixture, child_named(fixture, root_named(fixture, "spare"), "rim"));
        const ecs::entity vanRim = child_named(fixture, only_child(fixture, root_named(fixture, "van")), "rim");
        const core::uuid frontId = guid_of(fixture, front);
        const core::uuid rimId = guid_of(fixture, rim);
        const core::uuid nutId = guid_of(fixture, nut);
        const core::uuid spareNutId = guid_of(fixture, spareNut);
        const core::uuid vanRimId = guid_of(fixture, vanRim);

        // The text is read after every move, and each read goes on from the one before.
        scene::scene_text read_each_time = *kept;
        const auto moved = [&](ecs::entity entity, ecs::entity parent) {
            drag(fixture, entity, parent);
            read_each_time = write(fixture, read_each_time).kept;
        };
        moved(front, box);                                 // the wheel out of the car
        moved(rim, ecs::NULL_ENTITY);                      // the rim out of that wheel, with its nut
        moved(spareNut, box);                              // the nut out of the spare wheel
        moved(vanRim, carRoot);                            // the van's rim onto the car, with its nut
        const std::string stepwise = write(fixture, read_each_time).text;

        // The same scene read once, from the text of before all four moves. It says the same. Only the rows of
        // old names may differ, which lead to a part directly here and over the name it had in between there.
        const scene::written_scene once = write(fixture, *kept);
        const auto without_rows = [](std::string_view written) {
            scene::prefab_file read_back = read(written);
            read_back.oldIds.clear();
            return text_of(read_back);
        };
        CHECK(without_rows(once.text) == without_rows(stepwise));
        CHECK(write(fixture, once.kept).text == once.text);

        const scene::prefab_file file = read(once.text);
        const auto led_to = [&](const prefab_path &was) {
            for (const scene::old_name &row : file.oldIds) {
                if (row.was == was) {
                    return row.now;
                }
            }
            return prefab_path{};
        };
        CHECK(led_to(at({20, 11})) == prefab_path{{frontId}});
        CHECK(led_to(at({20, 11, 2})) == prefab_path{{rimId}});
        CHECK(led_to(at({20, 11, 3})) == prefab_path{{nutId}});
        CHECK(led_to(at({50, 3})) == prefab_path{{spareNutId}});
        CHECK(led_to(at({21, 11, 2})) == prefab_path{{vanRimId}});
        const auto entity_at = [&](const core::uuid &guid) {
            const auto found = std::find_if(
              file.entities.begin(),
              file.entities.end(),
              [&](const scene::file_entity &entity) {
                  return entity.guid == guid;
              }
            );
            REQUIRE(found != file.entities.end());
            return *found;
        };
        // The wheel is a copy the scene holds, on the box. The car and the wheel show what left them as removed.
        const auto wheelNow = std::find_if(
          file.instances.begin(),
          file.instances.end(),
          [&](const scene::file_instance &instance) {
              return instance.guid == frontId;
          }
        );
        REQUIRE(wheelNow != file.instances.end());
        CHECK(wheelNow->prefab == asset(1));
        CHECK(wheelNow->place.parent == at({30}));
        CHECK(file.instances.size() == 4);
        CHECK(CONJURE_REQUIRE_NOT_NULL(change_at(file, at({20, 11}))).removed);
        CHECK(CONJURE_REQUIRE_NOT_NULL(change_at(file, below(frontId, {2}))).removed);
        CHECK(CONJURE_REQUIRE_NOT_NULL(change_at(file, at({50, 3}))).removed);
        CHECK(CONJURE_REQUIRE_NOT_NULL(change_at(file, at({21, 11, 2}))).removed);
        // The rim and the nuts are the scene's own, under the guids their entities have, with what the level said.
        CHECK(entity_at(rimId).place.parent.ids.empty());
        CHECK(entity_at(nutId).place.parent == prefab_path{{rimId}});
        CHECK(entity_at(spareNutId).place.parent == at({30}));
        CHECK(entity_at(vanRimId).place.parent == at({20}));
        CHECK(
          entity_at(rimId).components == text(R"({"conjure.scene.name":{"value":"rim"},"test.speed":{"value":9.0}})")
        );
        CHECK(
          entity_at(vanRimId).components == text(R"({"conjure.scene.name":{"value":"rim"},"test.speed":{"value":3.0}})")
        );

        // Opened again, the scene looks the same.
        scene_fixture again = {};
        register_types(again);
        cook(again, asset(1), wheel());
        cook(again, asset(2), car());
        core::vfs::memory_file_system saved = {};
        CONJURE_REQUIRE_OK(saved.write_text_file(LEVEL, once.text));
        const std::shared_ptr<const scene::scene_text> opened = open_level(again, saved);
        CHECK(root_names(again) == root_names(fixture));
        CHECK(entities_of(again).size() == entities_of(fixture).size());
        CHECK(name_of(again, again.active().tree().parent_of(again.active().find_guid(frontId))) == "box");
        CHECK(speed_of(again, again.active().find_guid(rimId)) == 9.0f);
        CHECK(speed_of(again, again.active().find_guid(vanRimId)) == 3.0f);
        CHECK(write(again, *opened).text == once.text);
    }

    TEST_CASE("scene text - a row from before follows the nearest of two parts that left in the same read (#395)") {
        // A depot holds a car, which holds a wheel. The scene holds a row from before: the rim of that wheel was
        // an entity of the scene's once, and has its guid.
        scene::prefab_file depot = new_prefab("depot");
        depot.entities.push_back(own(40, named("depot")));
        depot.instances.push_back(copy_of(41, 2, under({40}, 1024), "car"));
        scene::prefab_file level = new_level("level");
        level.entities.push_back(own(30, named("box"), under({}, 1024)));
        level.instances.push_back(copy_of(70, 3, under({}, 2048), "depot"));
        level.oldIds.push_back({at({77}), at({70, 41, 11, 2})});
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        cook(fixture, asset(3), depot);
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity carRoot = only_child(fixture, root_named(fixture, "depot"));
        const ecs::entity front = only_child(fixture, carRoot);
        const ecs::entity rim = child_named(fixture, front, "rim");
        REQUIRE(guid_of(fixture, rim) == id(77));
        const core::uuid frontId = guid_of(fixture, front);

        // The car leaves the depot, and the wheel leaves the car, before the text is read once.
        drag(fixture, carRoot, root_named(fixture, "box"));
        drag(fixture, front, ecs::NULL_ENTITY);
        const scene::written_scene written = write(fixture, *kept);
        const scene::prefab_file file = read(written.text);
        const auto led_to = [&](const prefab_path &was) {
            for (const scene::old_name &row : file.oldIds) {
                if (row.was == was) {
                    return row.now;
                }
            }
            return prefab_path{};
        };
        // The rim is a part of the wheel, which the scene holds now: the row leads there, and not into the car.
        CHECK(led_to(at({77})) == below(frontId, {2}));
        CHECK(led_to(at({70, 41, 11})) == prefab_path{{frontId}});
        CHECK(write(fixture, written.kept).text == written.text);

        // Opened again, the rim is the entity it was, in the wheel.
        scene_fixture again = {};
        register_types(again);
        cook(again, asset(1), wheel());
        cook(again, asset(2), car());
        cook(again, asset(3), depot);
        core::vfs::memory_file_system saved = {};
        CONJURE_REQUIRE_OK(saved.write_text_file(LEVEL, written.text));
        const std::shared_ptr<const scene::scene_text> opened = open_level(again, saved);
        const ecs::entity rimAgain = again.active().find_guid(id(77));
        REQUIRE(again.world.is_alive(rimAgain));
        CHECK(again.active().tree().parent_of(rimAgain) == again.active().find_guid(frontId));
        CHECK(root_names(again) == root_names(fixture));
        CHECK(write(again, *opened).text == written.text);
    }

    TEST_CASE("scene text - what waits below two nested parts that left in the same read is named below them (#395)") {
        // A depot holds a car, which holds a wheel, whose rim holds a lamp. The scene says two things about that
        // wheel that can't be done yet: its nut is to hang on a hub, which the wheel does not have, and the lamp is
        // off, while its struct can't be switched.
        const auto set_up = [](scene_fixture &fixture) {
            register_types(fixture);
            const std::array<ecs::dynamic_field_desc, 1> fields = {
                ecs::dynamic_field_desc{core::string_id::intern("watts"), core::reflect::type_id_of<f32>(), 0},
            };
            ecs::dynamic_component_desc lamp = {};
            lamp.name = core::string_id("Game.Lamp");
            lamp.size = sizeof(f32);
            lamp.alignment = alignof(f32);
            lamp.fields = fields;
            lamp.flags = ecs::component_flags::NONE;
            CONJURE_REQUIRE_OK(fixture.registry.register_dynamic(lamp));
            scene::prefab_file lit = wheel();
            lit.entities[1].components.set("Game.Lamp", text(R"({"watts":40.0})"));
            scene::prefab_file depot = new_prefab("depot");
            depot.entities.push_back(own(40, named("depot")));
            depot.instances.push_back(copy_of(41, 2, under({40}, 1024), "car"));
            cook(fixture, asset(1), lit);
            cook(fixture, asset(2), car());
            cook(fixture, asset(3), depot);
        };
        scene::prefab_file level = new_level("level");
        level.entities.push_back(own(30, named("box"), under({}, 1024)));
        level.instances.push_back(copy_of(70, 3, under({}, 2048), "depot"));
        level.changes.push_back(moved({70, 41, 11, 3}, under({70, 41, 11, 41})));
        level.changes.push_back(values({70, 41, 11, 2}, R"({"Game.Lamp:off":{"add":{}}})"));
        scene_fixture fixture = {};
        set_up(fixture);
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        REQUIRE(kept->switches.size() == 1);
        CHECK(kept->switches[0].part == at({70, 41, 11, 2}));
        const ecs::entity carRoot = only_child(fixture, root_named(fixture, "depot"));
        const ecs::entity front = only_child(fixture, carRoot);
        const core::uuid frontId = guid_of(fixture, front);

        // The car leaves the depot, and the wheel leaves the car, before the text is read once.
        drag(fixture, carRoot, root_named(fixture, "box"));
        drag(fixture, front, ecs::NULL_ENTITY);
        const scene::written_scene written = write(fixture, *kept);
        const scene::prefab_file file = read(written.text);
        const auto about = [&](const prefab_path &part) {
            const auto found = std::find_if(file.changes.begin(), file.changes.end(), [&](const auto &change) {
                return change.part == part;
            });
            REQUIRE(found != file.changes.end());
            return found;
        };
        // Both are said about the wheel the scene holds now, and still wait.
        CHECK(about(below(frontId, {2}))->components.root().contains("Game.Lamp:off"));
        const auto nut = about(below(frontId, {3}));
        REQUIRE(nut->place.has_value());
        CHECK(nut->place->parent == below(frontId, {41}));
        REQUIRE(written.kept.switches.size() == 1);
        CHECK(written.kept.switches[0].part == below(frontId, {2}));
        CHECK(written.kept.switches[0].key == "Game.Lamp:off");
        CHECK(write(fixture, written.kept).text == written.text);

        // Opened again, they wait as before, and the text is the same.
        scene_fixture again = {};
        set_up(again);
        core::vfs::memory_file_system saved = {};
        CONJURE_REQUIRE_OK(saved.write_text_file(LEVEL, written.text));
        const std::shared_ptr<const scene::scene_text> opened = open_level(again, saved);
        REQUIRE(opened->switches.size() == 1);
        CHECK(opened->switches[0].part == below(frontId, {2}));
        CHECK(root_names(again) == root_names(fixture));
        CHECK(write(again, *opened).text == written.text);
    }

    TEST_CASE("scene text - an off key that waits goes with a part that becomes the scene's own (#395)") {
        // The rim of the car's wheel holds a lamp, which the level switches off while its struct can't be switched.
        scene_fixture fixture = {};
        register_types(fixture);
        const std::array<ecs::dynamic_field_desc, 1> fields = {
            ecs::dynamic_field_desc{core::string_id::intern("watts"), core::reflect::type_id_of<f32>(), 0},
        };
        ecs::dynamic_component_desc lamp = {};
        lamp.name = core::string_id("Game.Lamp");
        lamp.size = sizeof(f32);
        lamp.alignment = alignof(f32);
        lamp.fields = fields;
        lamp.flags = ecs::component_flags::NONE;
        CONJURE_REQUIRE_OK(fixture.registry.register_dynamic(lamp));
        scene::prefab_file lit = wheel();
        lit.entities[1].components.set("Game.Lamp", text(R"({"watts":40.0})"));
        cook(fixture, asset(1), lit);
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, R"({"Game.Lamp:off":{"add":{}}})"));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        REQUIRE(kept->switches.size() == 1);
        const ecs::entity rim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");
        const core::uuid rimId = guid_of(fixture, rim);

        // The rim leaves its wheel: it is the scene's own entity now, and its lamp is still to be off.
        drag(fixture, rim, ecs::NULL_ENTITY);
        const scene::written_scene written = write(fixture, *kept);
        const scene::prefab_file file = read(written.text);
        const auto own = std::find_if(file.entities.begin(), file.entities.end(), [&](const auto &entity) {
            return entity.guid == rimId;
        });
        REQUIRE(own != file.entities.end());
        CHECK(own->components.root().contains("Game.Lamp"));
        CHECK(own->components.root().contains("Game.Lamp:off"));
        REQUIRE(written.kept.switches.size() == 1);
        CHECK(written.kept.switches[0].part == prefab_path{{rimId}});
        CHECK(write(fixture, written.kept).text == written.text);
    }

    TEST_CASE("scene text - the duplicate of a copy whose prefab is missing is a copy of it too") {
        // The wheel's file is missing. The level holds a wheel (50) and a car (20) with a wheel inside (11).
        std::string saved = {};
        {
            scene_fixture fixture = {};
            register_types(fixture);
            cook(fixture, asset(2), car());
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level_file());
            const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
            scene::scene &open = fixture.active();
            const ecs::entity spare = root_named(fixture, "spare");
            REQUIRE(open.tree().children_of(spare).empty());
            const core::result<ecs::entity> secondCar = open.duplicate_subtree(root_named(fixture, "car"));
            CONJURE_REQUIRE_OK(secondCar);
            const core::result<ecs::entity> secondSpare = open.duplicate_subtree(spare);
            CONJURE_REQUIRE_OK(secondSpare);
            const core::uuid spareName = guid_of(fixture, secondSpare.value());

            const scene::written_scene written = write(fixture, *kept);
            const scene::prefab_file file = read(written.text);
            // Four copies and the box: no duplicate became a plain entity, and none lost the wheel inside it.
            CHECK(file.entities.size() == 1);
            REQUIRE(file.instances.size() == 4);
            const auto twin = std::find_if(
              file.instances.begin(),
              file.instances.end(),
              [&](const scene::file_instance &copy) {
                  return copy.guid == spareName;
              }
            );
            REQUIRE(twin != file.instances.end());
            CHECK(twin->prefab == asset(1));
            CHECK(std::none_of(file.changes.begin(), file.changes.end(), [](const scene::file_change &change) {
                return change.removed;
            }));
            CHECK(write(fixture, written.kept).text == written.text);
            saved = written.text;
        }

        // The file is put back, and the level opened: every copy has its wheel.
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, read(saved));
        (void) open_level(fixture, fs);
        usize rims = 0;
        for (const ecs::entity entity : entities_of(fixture)) {
            rims += name_of(fixture, entity) == "rim" ? 1u : 0u;
        }
        CHECK(rims == 4);
    }

    TEST_CASE("scene text - the duplicate of a copy with only a root, inside another copy, is the scene's copy") {
        scene::prefab_file lamp = new_prefab("lamp");
        lamp.entities.push_back(own(1, named("lamp")));
        scene::prefab_file post = new_prefab("post");
        post.entities.push_back(own(70, named("post")));
        post.instances.push_back(copy_of(15, 6, under({70}), "light"));
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(6), lamp);
        cook(fixture, asset(7), post);
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(60, 7, under({}, 1024), "post"));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);

        const ecs::entity light = only_child(fixture, root_named(fixture, "post"));
        const core::result<ecs::entity> copied = open.duplicate_subtree(light);
        CONJURE_REQUIRE_OK(copied);
        const core::uuid name = guid_of(fixture, copied.value());
        const scene::written_scene written = write(fixture, *kept);
        const scene::prefab_file file = read(written.text);
        CHECK(file.entities.empty());
        REQUIRE(file.instances.size() == 2);
        const scene::file_instance &twin = file.instances[0].guid == name ? file.instances[0] : file.instances[1];
        CHECK(twin.guid == name);
        CHECK(twin.prefab == asset(6));
        // It is a copy for the editor too: its changes can be counted.
        const core::result<u32> counted = scene::count_scene_changes(open, *kept, copied.value(), prefabs);
        CONJURE_REQUIRE_OK(counted);
        CHECK(counted.value() == 0);
    }

    TEST_CASE("scene text - a module that closes takes its values out of the versions an open scene keeps") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({50, 2}, set_speed(7.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, LEVEL);
        CONJURE_REQUIRE_OK(loaded);
        const std::shared_ptr<const scene::scene_text> kept = fixture.manager.text_of(loaded.value());
        REQUIRE(kept != nullptr);
        const ecs::component_id speed = fixture.world.registry().id_of<test_speed>();
        const auto holds_speed = [&](const scene::scene_text &text) {
            usize parts = 0;
            for (const scene::joined_version &version : text.joinedWith) {
                REQUIRE(version.tree != nullptr);
                for (const ecs::archive_entry &entry : version.tree->archive->entries()) {
                    parts += entry.mask.test(speed) ? 1u : 0u;
                }
            }
            return parts;
        };
        REQUIRE(holds_speed(*kept) != 0);
        const std::string before = write(fixture, *kept).text;
        const ecs::entity spareRim = only_child(fixture, root_named(fixture, "spare"));

        // The module with the speed is about to close. The scene manager hears it from the asset manager, and
        // the text it keeps for the level lets go of every such value. A component nobody holds changes nothing.
        const std::array<ecs::component_id, 1> closing = {speed};
        const std::array<ecs::component_id, 1> other = {
          fixture.world.registry().id_of<scene_test::test_asset_holder>()
        };
        fixture.manager.release_component_values(other);
        CHECK(fixture.manager.text_of(loaded.value()) == kept);
        fixture.manager.release_component_values(closing);
        const std::shared_ptr<const scene::scene_text> bare = fixture.manager.text_of(loaded.value());
        REQUIRE(bare != kept);
        CHECK(holds_speed(*bare) == 0);
        REQUIRE(bare->released.size() == 1);
        CHECK(bare->released[0] == "test.speed");

        // Until the scene follows versions that hold the values again, the text says about a speed what it
        // said: no part of a copy gets one of its own because its prefab shows none at the moment.
        const scene::written_scene meanwhile = write(fixture, *bare);
        CHECK(meanwhile.text == before);
        CHECK(meanwhile.kept.released == bare->released);

        // The prefabs are read again with the module back, and the scene follows them.
        const scene::brought_scene followed = follow(fixture, meanwhile.kept);
        CHECK(followed.kept.released.empty());
        CHECK(holds_speed(followed.kept) != 0);
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(7.0f));
        CHECK(write(fixture, followed.kept).text == before);
    }

    TEST_CASE("scene text - a prefab that is read again after a module closed says what changed in its copies") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, LEVEL);
        CONJURE_REQUIRE_OK(loaded);
        const std::array<ecs::component_id, 1> closing = {fixture.world.registry().id_of<test_speed>()};
        fixture.manager.release_component_values(closing);
        const std::shared_ptr<const scene::scene_text> bare = fixture.manager.text_of(loaded.value());
        REQUIRE(bare->released.size() == 1);

        // The wheel is read again, the car is not yet: the copy of the wheel follows a whole version, and the
        // copy of the car keeps the one that let go of the speeds.
        struct only_the_wheel {
            scene::prefab_lookup all = {};

            [[nodiscard]] static std::shared_ptr<const scene::joined_tree> find(
              void *user,
              const assets::asset_id &prefab
            ) {
                const only_the_wheel &self = *static_cast<const only_the_wheel *>(user);
                return prefab == asset(2) ? nullptr : self.all.find(self.all.user, prefab);
            }
        };
        only_the_wheel published = {.all = scene::published_prefabs(&fixture.assets)};
        const scene::prefab_lookup wheelOnly = {.find = &only_the_wheel::find, .user = &published};
        core::result<scene::brought_scene> followed =
          scene::follow_scene(fixture.active(), *bare, wheelOnly, &fixture.assets);
        CONJURE_REQUIRE_OK(followed);
        const scene::scene_text &kept = followed.value().kept;
        CHECK(kept.released == bare->released);
        for (const scene::joined_version &version : kept.joinedWith) {
            CHECK(version.bare == (version.prefab == asset(2)));
        }

        // Both rims get another speed. The spare's is a change of the scene. The car's is compared with nothing,
        // so the text says about it what it said: nothing.
        const ecs::entity spareRim = only_child(fixture, root_named(fixture, "spare"));
        const ecs::entity carRim = only_child(fixture, only_child(fixture, root_named(fixture, "car")));
        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(spareRim)).value = 31.0f;
        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(carRim)).value = 32.0f;
        core::result<scene::written_scene> written = scene::write_scene_text(fixture.active(), kept, wheelOnly);
        CONJURE_REQUIRE_OK(written);
        const scene::prefab_file text = read(written.value().text);
        bool spareSaid = false;
        for (const scene::file_change &change : text.changes) {
            if (change.part == at({50, 2})) {
                spareSaid = change.components.root().contains("test.speed");
            }
            CHECK_FALSE(change.part == at({20, 11, 2}));
        }
        CHECK(spareSaid);
        CHECK(speed_of(fixture, carRim) == doctest::Approx(32.0f));
        CHECK(written.value().kept.released == bare->released);

        // The car is read again too: now nothing is held back.
        const scene::brought_scene whole = follow(fixture, written.value().kept);
        CHECK(whole.kept.released.empty());
        for (const scene::joined_version &version : whole.kept.joinedWith) {
            CHECK_FALSE(version.bare);
        }
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(31.0f));
    }

    TEST_CASE("scene text - the asset manager's release reaches the texts the scene manager keeps") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, LEVEL);
        CONJURE_REQUIRE_OK(loaded);
        REQUIRE(fixture.manager.text_of(loaded.value())->released.empty());
        const std::array<u16, 1> closing = {fixture.world.registry().id_of<test_speed>().value};
        (void) fixture.assets.release_component_values(closing, assets::component_release_reason::SHUTDOWN);
        CHECK(fixture.manager.text_of(loaded.value())->released.size() == 1);
    }

    TEST_CASE("plan_scene_step - Revert takes a copy back to its prefab, and the two texts bring it there and back") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        // The scene says of the car: its rim turns faster, has a bolt on it, and has lost its nut.
        scene::prefab_file level = level_file();
        level.entities.push_back(own(31, named("bolt"), under({20, 11, 2}, 1024)));
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({20, 11, 3}));
        level.changes.push_back(values({50, 2}, set_speed(7.0f)));
        // And of the spare wheel something for a part that is not there: only the text holds that.
        level.changes.push_back(values({50, 77}, set_speed(3.0f)));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity rim = child_named(fixture, only_child(fixture, body), "rim");
        const ecs::entity spareRim = only_child(fixture, root_named(fixture, "spare"));
        REQUIRE(name_of(fixture, only_child(fixture, rim)) == "bolt");

        const core::result<scene::prefab_file> reverted =
          scene::plan_scene_step(fixture.active(), *kept, body, scene::scene_step::REVERT, texts.lookup(), prefabs);
        CONJURE_REQUIRE_OK(reverted);
        // Planning changes nothing.
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
        // What the text keeps for the other copy stays in it.
        CHECK(std::any_of(reverted->changes.begin(), reverted->changes.end(), [](const scene::file_change &change) {
            return change.part == at({50, 77});
        }));

        const scene::brought_scene brought = bring(fixture, *kept, reverted.value());
        REQUIRE(fixture.world.is_alive(rim));
        CHECK(root_named(fixture, "car") == body);
        CHECK(child_named(fixture, only_child(fixture, body), "rim") == rim);
        CHECK(speed_of(fixture, rim) == doctest::Approx(2.0f));
        // The nut is back, a new entity, and what it holds leads to its rim.
        CHECK(holder_of(fixture, only_child(fixture, rim)).other == rim);
        CHECK(fixture.active().find_guid(id(31)).is_null());
        // The other copy keeps what the scene says about it.
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(7.0f));
        CHECK(write(fixture, brought.kept).text == text_of(reverted.value()));

        // Undo: the text of before. The rim is the same entity still, and the bolt is back under its guid.
        const scene::brought_scene undone = bring(fixture, brought.kept, kept->file);
        REQUIRE(fixture.world.is_alive(rim));
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
        CHECK(only_child(fixture, rim) == fixture.active().find_guid(id(31)));
        CHECK(name_of(fixture, only_child(fixture, rim)) == "bolt");
        CHECK(write(fixture, undone.kept).text == opened);

        // Redo.
        const scene::brought_scene redone = bring(fixture, undone.kept, reverted.value());
        CHECK(speed_of(fixture, rim) == doctest::Approx(2.0f));
        CHECK(holder_of(fixture, only_child(fixture, rim)).other == rim);
        CHECK(write(fixture, redone.kept).text == text_of(reverted.value()));
    }

    TEST_CASE("plan_scene_step - Revert: a wheel the scene added to the car stands in for the car's own that is back") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        // In the car the scene put a second wheel and took the car's own away. The box names the second one's rim.
        scene::prefab_file level = level_file();
        level.entities[0].components = text(std::format(
          R"({{"conjure.scene.name":{{"value":"box"}},"test.entity_holder":{{"other":{},"weight":1}}}})", FIRST
        ));
        level.references.push_back({FIRST, at({60, 2})});
        level.instances.push_back(copy_of(60, 1, under({20}, 512), "second"));
        level.changes.push_back(removed({20, 11}));
        const auto has_copy = [](const scene::prefab_file &file, u64 number) {
            return std::any_of(file.instances.begin(), file.instances.end(), [&](const scene::file_instance &copy) {
                return copy.guid == id(number);
            });
        };
        const auto leads_to = [](const scene::prefab_file &file, const scene::prefab_path &part) {
            return file.references.size() == 1 && file.references[0].part == part;
        };

        SUBCASE("one added and one that comes back are the same wheel") {
            core::vfs::memory_file_system fs = {};
            const std::string opened = put(fs, level);
            const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
            const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
            const ecs::entity body = root_named(fixture, "car");
            const ecs::entity box = root_named(fixture, "box");
            const ecs::entity second = only_child(fixture, body);
            const ecs::entity rim = only_child(fixture, second);
            const ecs::entity nut = only_child(fixture, rim);
            REQUIRE(fixture.active().find_guid(id(60)) == second);
            REQUIRE(holder_of(fixture, box).other == rim);

            const core::result<scene::prefab_file> reverted = scene::plan_scene_step(
              fixture.active(), *kept, body, scene::scene_step::REVERT, texts.lookup(), prefabs
            );
            CONJURE_REQUIRE_OK(reverted);
            // The text leads the box to the rim of the car's own wheel.
            CHECK_FALSE(has_copy(reverted.value(), 60));
            CHECK(leads_to(reverted.value(), at({20, 11, 2})));

            // And the entities are the same: nothing goes, nothing is made.
            const scene::brought_scene brought = bring(fixture, *kept, reverted.value());
            CHECK(brought.destroyed.empty());
            CHECK(brought.created.empty());
            REQUIRE(fixture.world.is_alive(rim));
            CHECK(only_child(fixture, body) == second);
            CHECK(only_child(fixture, second) == rim);
            CHECK(only_child(fixture, rim) == nut);
            CHECK(fixture.active().find_guid(id(60)).is_null());
            CHECK(name_of(fixture, second) == "front");
            CHECK(holder_of(fixture, box).other == rim);
            CHECK(holder_of(fixture, nut).other == rim);
            CHECK(write(fixture, brought.kept).text == text_of(reverted.value()));

            // Undo: the wheel is the scene's second one again.
            const scene::brought_scene undone = bring(fixture, brought.kept, kept->file);
            CHECK(undone.destroyed.empty());
            CHECK(undone.created.empty());
            CHECK(fixture.active().find_guid(id(60)) == second);
            CHECK(name_of(fixture, second) == "second");
            CHECK(holder_of(fixture, box).other == rim);
            CHECK(write(fixture, undone.kept).text == opened);

            // Redo.
            const scene::brought_scene redone = bring(fixture, undone.kept, reverted.value());
            CHECK(redone.destroyed.empty());
            CHECK(only_child(fixture, body) == second);
            CHECK(holder_of(fixture, box).other == rim);
            CHECK(write(fixture, redone.kept).text == text_of(reverted.value()));
        }
        SUBCASE("with two added wheels none stands in") {
            level.instances.push_back(copy_of(61, 1, under({20}, 768), "third"));
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level);
            const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
            const ecs::entity body = root_named(fixture, "car");
            const ecs::entity second = fixture.active().find_guid(id(60));
            const core::result<scene::prefab_file> reverted = scene::plan_scene_step(
              fixture.active(), *kept, body, scene::scene_step::REVERT, texts.lookup(),
              scene::published_prefabs(&fixture.assets)
            );
            CONJURE_REQUIRE_OK(reverted);
            CHECK(leads_to(reverted.value(), at({60, 2})));
            const scene::brought_scene brought = bring(fixture, *kept, reverted.value());
            CHECK_FALSE(fixture.world.is_alive(second));
            CHECK(brought.created.size() == 3);
            CHECK(holder_of(fixture, root_named(fixture, "box")).other.is_null());
        }
    }

    TEST_CASE("plan_scene_step - Unpack makes a copy's parts the scene's own, and every entity stays through Undo") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity rim = child_named(fixture, front, "rim");
        const std::vector<ecs::entity> before = entities_of(fixture);
        REQUIRE(fixture.world.has<scene::prefab_instance>(body));
        REQUIRE(fixture.world.has<scene::prefab_link>(front));

        const core::result<scene::prefab_file> unpacked =
          scene::plan_scene_step(fixture.active(), *kept, body, scene::scene_step::UNPACK, texts.lookup(), prefabs);
        CONJURE_REQUIRE_OK(unpacked);
        // The car is an own part now, and the wheel inside it a copy the scene holds.
        REQUIRE(unpacked->instances.size() == 2);

        const scene::brought_scene brought = bring(fixture, *kept, unpacked.value());
        CHECK(brought.created.empty());
        CHECK(brought.destroyed.empty());
        CHECK(entities_of(fixture) == before);
        CHECK_FALSE(fixture.world.has<scene::prefab_instance>(body));
        CHECK(scene::prefab::link_owner(fixture.active(), front) == front);
        CHECK(scene::prefab::link_owner(fixture.active(), rim) == front);
        CHECK(write(fixture, brought.kept).text == text_of(unpacked.value()));

        // Undo: the car is a copy again, with the same entities.
        const scene::brought_scene undone = bring(fixture, brought.kept, kept->file);
        CHECK(undone.created.empty());
        CHECK(undone.destroyed.empty());
        CHECK(entities_of(fixture) == before);
        const scene::prefab_instance &marker =
          CONJURE_REQUIRE_NOT_NULL(fixture.world.get<const scene::prefab_instance>(body));
        // The marker is bound to the car's asset again, as after loading.
        CHECK(marker.prefab.get() != nullptr);
        CHECK(scene::prefab::link_owner(fixture.active(), front) == body);
        CHECK(write(fixture, undone.kept).text == opened);
    }

    TEST_CASE("plan_scene_step - Unpack with all that is in a copy is one plan, and leaves what copy after copy "
      "leaves (#395)") {
        // The car's wheel has a rim at another speed, and a bolt of the scene's own on the rim. A second wheel of
        // the scene's hangs on the car's wheel, with a rim at another speed too. The spare wheel stands beside.
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.entities.push_back(own(31, named("bolt"), under({20, 11, 2}, 2048)));
        level.instances.push_back(copy_of(60, 1, under({20, 11}, 4096), "extra"));
        level.changes.push_back(values({60, 2}, set_speed(4.0f)));
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        const auto opened_level = [&](scene_fixture &fixture, core::vfs::memory_file_system &fs) {
            register_types(fixture);
            cook(fixture, asset(1), wheel());
            cook(fixture, asset(2), car());
            (void) put(fs, level);
            return open_level(fixture, fs);
        };
        const auto unpack = [&](scene_fixture &fixture, const scene::scene_text &kept, ecs::entity root, bool all) {
            core::result<scene::prefab_file> planned = scene::plan_scene_step(
              fixture.active(),
              kept,
              root,
              all ? scene::scene_step::UNPACK_ALL : scene::scene_step::UNPACK,
              texts.lookup(),
              scene::published_prefabs(&fixture.assets)
            );
            CONJURE_REQUIRE_OK(planned);
            return std::move(planned).value();
        };

        // Copy after copy: the car, the wheel in it, and the wheel that hangs on that one.
        std::string stepwise = {};
        {
            scene_fixture fixture = {};
            core::vfs::memory_file_system fs = {};
            const std::shared_ptr<const scene::scene_text> kept = opened_level(fixture, fs);
            const ecs::entity body = root_named(fixture, "car");
            const ecs::entity front = child_named(fixture, body, "front");
            const ecs::entity extra = child_named(fixture, front, "extra");
            scene::scene_text now = *kept;
            for (const ecs::entity root : {body, front, extra}) {
                now = bring(fixture, now, unpack(fixture, now, root, false)).kept;
            }
            stepwise = write(fixture, now).text;
        }

        scene_fixture fixture = {};
        core::vfs::memory_file_system fs = {};
        const std::shared_ptr<const scene::scene_text> kept = opened_level(fixture, fs);
        const std::string opened = write(fixture, *kept).text;
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = child_named(fixture, body, "front");
        const ecs::entity extra = child_named(fixture, front, "extra");
        const std::vector<ecs::entity> before = entities_of(fixture);
        const scene::prefab_file planned = unpack(fixture, *kept, body, true);
        // Only the spare wheel is a copy still, and nothing is said about a part of a copy.
        REQUIRE(planned.instances.size() == 1);
        CHECK(planned.instances[0].guid == id(50));
        CHECK(planned.changes.empty());
        CHECK(planned.entities.size() == 9);               // the box, the bolt, the car, and three of each wheel

        const scene::brought_scene brought = bring(fixture, *kept, planned);
        CHECK(brought.created.empty());
        CHECK(brought.destroyed.empty());
        CHECK(entities_of(fixture) == before);
        fixture.active().tree().for_each_in_subtree(body, [&](ecs::entity member) {
            CHECK_FALSE(fixture.world.has<scene::prefab_instance>(member));
            CHECK(scene::prefab::link_owner(fixture.active(), member).is_null());
        });
        CHECK(speed_of(fixture, child_named(fixture, front, "rim")) == 9.0f);
        CHECK(speed_of(fixture, child_named(fixture, extra, "rim")) == 4.0f);
        const std::vector<ecs::entity> bolts = all_named(fixture, "bolt");
        REQUIRE(bolts.size() == 1);
        CHECK(fixture.active().tree().parent_of(bolts[0]) == child_named(fixture, front, "rim"));
        const std::string written = write(fixture, brought.kept).text;
        CHECK(written == text_of(planned));
        const auto without_rows = [](std::string_view text) {
            scene::prefab_file read_back = read(text);
            read_back.oldIds.clear();
            return text_of(read_back);
        };
        CHECK(without_rows(written) == without_rows(stepwise));
        // Each old name leads to its entity directly.
        const auto led_to = [&](const prefab_path &was) {
            for (const scene::old_name &row : planned.oldIds) {
                if (row.was == was) {
                    return row.now;
                }
            }
            return prefab_path{};
        };
        CHECK(led_to(at({20, 11})) == prefab_path{{guid_of(fixture, front)}});
        CHECK(led_to(at({20, 11, 2})) == prefab_path{{guid_of(fixture, child_named(fixture, front, "rim"))}});
        CHECK(led_to(at({60, 2})) == prefab_path{{guid_of(fixture, child_named(fixture, extra, "rim"))}});

        // Undo: the three are copies again, with the same entities, and the text is the one that was opened.
        const scene::brought_scene undone = bring(fixture, brought.kept, kept->file);
        CHECK(undone.created.empty());
        CHECK(undone.destroyed.empty());
        CHECK(entities_of(fixture) == before);
        CHECK(fixture.world.has<scene::prefab_instance>(body));
        CHECK(scene::prefab::link_owner(fixture.active(), front) == body);
        CHECK(scene::prefab::link_owner(fixture.active(), child_named(fixture, extra, "rim")) == extra);
        CHECK(write(fixture, undone.kept).text == opened);
    }

    TEST_CASE("plan_scene_step - Unpack with all that is in a copy needs the prefab of every copy in it (#395)") {
        // The wheel's file is missing: in the car an entity stands for it.
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        testing::log_capture logs = {};
        logs.allow_errors();
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity body = root_named(fixture, "car");
        const std::string before = write(fixture, *kept).text;
        const auto unpack = [&](scene::scene_step step, assets::asset_id &stoppedBy) {
            return scene::plan_scene_step(
              fixture.active(), *kept, body, step, texts.lookup(), scene::published_prefabs(&fixture.assets), &stoppedBy
            );
        };
        // The car alone can be unpacked: what stands for the wheel stays connected.
        assets::asset_id stoppedBy = {};
        CONJURE_REQUIRE_OK(unpack(scene::scene_step::UNPACK, stoppedBy));
        // With all that is in it, nobody can say which parts the wheel has.
        const core::result<scene::prefab_file> all = unpack(scene::scene_step::UNPACK_ALL, stoppedBy);
        REQUIRE_FALSE(all.has_value());
        CHECK(all.get_error().is(scene::scene_error::PREFAB_NOT_LOADED));
        CHECK(stoppedBy == asset(1));
        CHECK(write(fixture, *kept).text == before);
    }

    TEST_CASE("plan_scene_step - a prefab's file that changed, or went, says nothing about the copies of it") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({50, 2}, set_speed(7.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        const ecs::entity spare = root_named(fixture, "spare");
        const auto about_the_car = [](const scene::prefab_file &text) {
            return std::count_if(text.changes.begin(), text.changes.end(), [](const scene::file_change &change) {
                return change.part.starts_with(at({20}));
            });
        };

        // Since the scene was opened, the wheel's file got a faster rim and a hub. Nobody has read it yet: every
        // copy shows the wheel of before. The car's file is gone.
        scene::prefab_file changed = faster_wheel(5.0f);
        changed.entities.push_back(own(4, named("hub"), under({1}, 2048)));
        text_shelf texts = {};
        texts.add(asset(1), changed);
        text_shelf none = {};

        for (const scene::scene_step step : {scene::scene_step::REVERT, scene::scene_step::UNPACK}) {
            CAPTURE(static_cast<int>(step));
            for (text_shelf *files : {&texts, &none}) {
                const core::result<scene::prefab_file> planned =
                  scene::plan_scene_step(fixture.active(), *kept, spare, step, files->lookup(), prefabs);
                CONJURE_REQUIRE_OK(planned);
                // The spare wheel is what the step was asked for. The wheel in the car was not touched, and the
                // text says nothing about it: no hub that it lacks, no speed that it keeps.
                CHECK(about_the_car(planned.value()) == 0);
                CHECK(std::none_of(
                  planned->changes.begin(),
                  planned->changes.end(),
                  [](const scene::file_change &change) {
                      return change.removed;
                  }
                ));
            }
        }

        // The car can be reverted too, although no file of it can be read: the scene shows it.
        const core::result<scene::prefab_file> car_reverted = scene::plan_scene_step(
          fixture.active(), *kept, root_named(fixture, "car"), scene::scene_step::REVERT, none.lookup(), prefabs
        );
        CONJURE_REQUIRE_OK(car_reverted);
        REQUIRE(car_reverted->changes.size() == 1);
        CHECK(car_reverted->changes[0].part == at({50, 2}));

        // The changed wheel is published, and no copy has followed yet (#395). A step is planned against what the
        // scene shows, so it still says nothing about the wheel in the car.
        publish(fixture, 1, changed);
        for (const scene::scene_step step : {scene::scene_step::REVERT, scene::scene_step::UNPACK}) {
            CAPTURE(static_cast<int>(step));
            const core::result<scene::prefab_file> planned =
              scene::plan_scene_step(fixture.active(), *kept, spare, step, texts.lookup(), prefabs);
            CONJURE_REQUIRE_OK(planned);
            CHECK(about_the_car(planned.value()) == 0);
            CHECK(std::none_of(planned->changes.begin(), planned->changes.end(), [](const scene::file_change &change) {
                return change.removed;
            }));
        }
    }

    TEST_CASE("plan_scene_step - an Unpack that a missing prefab stops names the prefab that stops it") {
        // A pair holds two prefabs that are both missing: a wheel (11) and, after it, a tyre (12).
        scene::prefab_file pair = new_prefab("pair");
        pair.entities.push_back(own(1, named("pair")));
        pair.instances.push_back(copy_of(11, 1, under({1}, 1024), "first"));
        pair.instances.push_back(copy_of(12, 5, under({1}, 2048), "second"));
        struct asked {
            bool sceneChangesTheTyre = false;
            bool pairCanBeRead = false;
            assets::asset_id stoppedBy = {};
            bool refused = false;
        };
        const auto unpack = [&](asked what) {
            scene_fixture fixture = {};
            register_types(fixture);
            cook(fixture, asset(3), pair);
            scene::prefab_file level = new_level();
            level.instances.push_back(copy_of(60, 3, under({}, 1024), "pair"));
            if (what.sceneChangesTheTyre) {
                level.changes.push_back(values({60, 12, 2}, set_speed(9.0f)));
            }
            core::vfs::memory_file_system fs = {};
            (void) put(fs, level);
            const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
            text_shelf texts = {};
            if (what.pairCanBeRead) {
                texts.add(asset(3), pair);
            }
            const core::result<scene::prefab_file> planned = scene::plan_scene_step(
              fixture.active(),
              *kept,
              root_named(fixture, "pair"),
              scene::scene_step::UNPACK,
              texts.lookup(),
              scene::published_prefabs(&fixture.assets),
              &what.stoppedBy
            );
            what.refused = !planned.has_value();
            if (what.refused) {
                CHECK(planned.get_error().is(scene::scene_error::PREFAB_NOT_LOADED));
            }
            return what;
        };

        // The scene says something about a part of the tyre: nobody can make that the scene's own while the tyre
        // is missing. The wheel is missing too, and comes first, but nothing is said about it.
        const asked changed = unpack({.sceneChangesTheTyre = true, .pairCanBeRead = true});
        CHECK(changed.refused);
        CHECK(changed.stoppedBy == asset(5));
        // Nobody says anything about either: the pair is unpacked, and both stay connected.
        const asked untouched = unpack({.sceneChangesTheTyre = false, .pairCanBeRead = true});
        CHECK_FALSE(untouched.refused);
        // The pair's own file cannot be read: nobody knows whether it says something about them.
        const asked unread = unpack({.sceneChangesTheTyre = false, .pairCanBeRead = false});
        CHECK(unread.refused);
        CHECK(unread.stoppedBy == asset(3));
    }

    TEST_CASE("plan_scene_step - what the step cannot be asked for") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        scene::scene &level = fixture.active();
        const ecs::entity body = root_named(fixture, "car");

        // The box is no copy, the car is missing (the scene shows a placeholder for it), and a scene from before
        // version 2 names no parts.
        CONJURE_CHECK_ERROR(
          scene::plan_scene_step(level, *kept, root_named(fixture, "box"), scene::scene_step::REVERT, texts.lookup(),
            prefabs),
          scene::scene_error::NOT_A_PREFAB_INSTANCE
        );
        for (const scene::scene_step step : {scene::scene_step::REVERT, scene::scene_step::UNPACK}) {
            assets::asset_id stoppedBy = {};
            CONJURE_CHECK_ERROR(
              scene::plan_scene_step(level, *kept, body, step, texts.lookup(), prefabs, &stoppedBy),
              scene::scene_error::PREFAB_NOT_LOADED
            );
            CHECK(stoppedBy == asset(2));
        }
        CONJURE_CHECK_ERROR(
          scene::plan_scene_step(level, *kept, ecs::entity{}, scene::scene_step::REVERT, texts.lookup(), prefabs),
          scene::scene_error::INVALID_ENTITY
        );
        scene::scene_text older = *kept;
        older.file.version = scene::SCENE_FORMAT_VERSION;
        CONJURE_CHECK_ERROR(
          scene::plan_scene_step(level, older, body, scene::scene_step::REVERT, texts.lookup(), prefabs),
          scene::scene_error::BAD_FORMAT
        );
    }

    TEST_CASE("count_scene_changes - the banner counts what the scene says about a copy, part by part") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        core::vfs::memory_file_system fs = {};
        std::shared_ptr<const scene::scene_text> kept = nullptr;
        const auto open = [&](const scene::prefab_file &level) {
            (void) put(fs, level);
            kept = open_level(fixture, fs);
        };
        const auto count_of = [&](ecs::entity root) {
            const core::result<u32> counted = scene::count_scene_changes(fixture.active(), *kept, root, prefabs);
            CONJURE_REQUIRE_OK(counted);
            return counted.value();
        };
        const auto count = [&](std::string_view root) {
            return count_of(root_named(fixture, root));
        };

        SUBCASE("a copy the scene says nothing about has none") {
            open(level_file());
            CHECK(count("car") == 0);
        }
        SUBCASE("a value, an added part, and a removed part count once each") {
            scene::prefab_file level = level_file();
            level.entities.push_back(own(31, named("bolt"), under({20, 11, 2}, 1024)));
            level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
            level.changes.push_back(removed({20, 11, 3}));
            // What the scene says about the other copy is not the car's.
            level.changes.push_back(values({50, 2}, set_speed(7.0f)));
            open(level);
            CHECK(count("car") == 3);
            CHECK(count("spare") == 1);
        }
        SUBCASE("a part counts once with everything that came or went with it") {
            scene::prefab_file level = level_file();
            // A bolt with a cap, and a whole wheel.
            level.entities.push_back(own(31, named("bolt"), under({50, 2}, 1024)));
            level.entities.push_back(own(32, named("cap"), under({31}, 1024)));
            level.instances.push_back(copy_of(70, 1, under({50, 3}, 1024), "added"));
            level.changes.push_back(removed({20, 11, 2}));
            level.changes.push_back(removed({20, 11, 3}));
            open(level);
            CHECK(count("car") == 1);
            CHECK(count("spare") == 2);
        }
        SUBCASE("a part that was moved counts once") {
            scene::prefab_file level = level_file();
            level.changes.push_back(moved({20, 11, 3}, under({20}, 4096)));
            open(level);
            CHECK(count("car") == 1);
        }
        SUBCASE("a component that is off and has another value is one change") {
            scene::prefab_file level = level_file();
            level.changes.push_back(
              values({20, 11, 2}, R"({"test.speed":{"set":{"value":9.0}},"test.speed:off":{"add":{}}})")
            );
            open(level);
            CHECK(count("car") == 1);
        }
        SUBCASE("the name of a copy's own root is no change of that copy") {
            // The wheel inside the car: the scene gives it a name. That is a change of the car, not of the wheel.
            scene::prefab_file level = level_file();
            level.changes.push_back(values({20, 11}, R"({"conjure.scene.name":{"set":{"value":"front left"}}})"));
            open(level);
            CHECK(count("car") == 1);
            CHECK(count_of(only_child(fixture, root_named(fixture, "car"))) == 0);
        }
        SUBCASE("what the text keeps for a part that is not there is not counted") {
            scene::prefab_file level = level_file();
            level.changes.push_back(values({20, 11, 77}, set_speed(9.0f)));
            // Nor is the removal of a part the prefab does not have.
            level.changes.push_back(removed({20, 11, 78}));
            open(level);
            CHECK(count("car") == 0);
        }
        SUBCASE("a value and a switch for a component the part no longer has are not counted") {
            // The wheel's rim lost its speed in the wheel's file. The level still keeps what it said about it.
            scene::prefab_file plain = wheel();
            plain.entities[1].components = text(R"({"conjure.scene.name":{"value":"rim"}})");
            cook(fixture, asset(1), plain);
            cook(fixture, asset(2), car());
            scene::prefab_file level = level_file();
            level.changes.push_back(
              values({20, 11, 2}, R"({"test.speed":{"set":{"value":9.0}},"test.speed:off":{"add":{}}})")
            );
            level.changes.push_back(values({50, 2}, R"({"test.speed:off":{"add":{}}})"));
            open(level);
            CHECK(count("car") == 0);
            CHECK(count("spare") == 0);
            // Both are still in the text, for the day the rim has a speed again.
            CHECK(read(write(fixture, *kept).text).changes.size() == 2);
        }
        SUBCASE("a component that was taken away counts while the prefab has it") {
            scene::prefab_file level = level_file();
            level.changes.push_back(values({50, 2}, R"({"test.speed":{"removed":true}})"));
            open(level);
            CHECK(count("spare") == 1);
        }
        SUBCASE("a copy whose prefab is missing has none") {
            scene::prefab_file level = level_file();
            level.instances.push_back(copy_of(70, 9, under({}, 4096), "lost"));
            level.changes.push_back(values({70, 2}, set_speed(9.0f)));
            level.changes.push_back(removed({70, 3}));
            // Nor does what the scene hung on it count: there is nothing to take it back to.
            level.entities.push_back(own(71, named("bolt"), under({70}, 1024)));
            open(level);
            CHECK(count("lost") == 0);
            CHECK(read(write(fixture, *kept).text).changes.size() == 2);
        }
    }

    TEST_CASE("compare_scene_copy - two wheels use their own joined values and leave the text alone") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        scene::prefab_file enclosing = car();
        enclosing.changes.push_back(values({11, 2}, set_speed(4.0f)));
        cook(fixture, asset(2), enclosing);
        scene::prefab_file level = level_file();
        level.changes.push_back(
          values({20, 11, 2}, R"({"test.speed":{"set":{"value":9.0}},"test.speed:off":{"add":{}}})")
        );
        level.changes.push_back(values({50, 2}, set_speed(7.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto saved = write(fixture, *kept).text;
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const auto check = [&](ecs::entity root, const prefab_path &target, f64 inherited, f64 current, bool off) {
            const auto result = scene::compare_scene_copy(fixture.active(), *kept, root, prefabs);
            CONJURE_REQUIRE_OK(result);
            CHECK(result.value().count == 1);
            usize found = 0;
            for (const auto &item : result.value().parts) {
                if (item.edit.part == target) {
                    ++found;
                    REQUIRE(item.inherited.has_value());
                    REQUIRE(item.current.has_value());
                    CHECK(item.inherited->components.root()["test.speed"]["value"].as_f64() == inherited);
                    CHECK(item.current->components.root()["test.speed"]["value"].as_f64() == current);
                    CHECK(item.edit.components.root().contains("test.speed:off") == off);
                }
            }
            CHECK(found == 1);
        };
        const auto owner = root_named(fixture, "car");
        check(owner, at({20, 11, 2}), 4.0, 9.0, true);
        check(only_child(fixture, owner), at({20, 11, 2}), 4.0, 9.0, true);
        check(root_named(fixture, "spare"), at({50, 2}), 2.0, 7.0, false);
        CHECK(write(fixture, *kept).text == saved);
    }

    TEST_CASE("compare_scene_copy - part identities survive additions, removals, moves and missing paths") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.entities.push_back(own(31, named("bolt"), under({20, 11, 2}, 1024)));
        level.changes.push_back(values({20, 11, 77}, set_speed(9.0f)));
        SUBCASE("removed") {
            level.changes.push_back(removed({20, 11, 3}));
        }
        SUBCASE("moved") {
            // Below the wheel's root, after the rim. A place outside the wheel is none that a text can give its parts.
            level.changes.push_back(moved({20, 11, 3}, under({20, 11}, 4096, {20, 11, 2})));
        }
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto result = scene::compare_scene_copy(
          fixture.active(), *kept, root_named(fixture, "car"), scene::published_prefabs(&fixture.assets)
        );
        CONJURE_REQUIRE_OK(result);
        CHECK(result.value().count == 2);
        usize matched = 0;
        for (const auto &item : result.value().parts) {
            if (item.edit.part == at({31})) {
                REQUIRE(item.current.has_value());
                CHECK(item.current->hierarchy == "car / front / rim / bolt");
                CHECK_FALSE(item.inherited.has_value());
                ++matched;
            } else if (item.edit.part == at({20, 11, 3})) {
                REQUIRE(item.inherited.has_value());
                CHECK(item.inherited->parentName == "rim");
                if (level.changes.back().removed) {
                    CHECK_FALSE(item.current.has_value());
                } else {
                    REQUIRE(item.current.has_value());
                    CHECK(item.current->parentName == "front");
                    CHECK(item.current->position == 2);
                }
                ++matched;
            } else if (item.edit.part == at({20, 11, 77})) {
                CHECK_FALSE(item.current.has_value());
                CHECK_FALSE(item.inherited.has_value());
                ++matched;
            }
        }
        CHECK(matched == 3);
    }

    TEST_CASE("compare_scene_copy - a move out retains the original part and shows the new parent") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const auto kept = open_level(fixture, fs);
        const auto root = root_named(fixture, "car");
        drag(fixture, only_child(fixture, root), root_named(fixture, "box"));
        const auto result = scene::compare_scene_copy(
          fixture.active(), *kept, root, scene::published_prefabs(&fixture.assets)
        );
        CONJURE_REQUIRE_OK(result);
        usize movedCount = 0;
        for (const auto &row : result.value().parts) {
            if (row.edit.part == at({20, 11})) {
                REQUIRE(row.inherited.has_value());
                REQUIRE(row.current.has_value());
                CHECK(row.movedOut);
                CHECK(row.inherited->parentName == "car");
                CHECK(row.current->parentName == "box");
                ++movedCount;
            }
        }
        CHECK(movedCount == 1);
    }

    TEST_CASE("compare_scene_copy - missing source refuses comparison and keeps the text") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.instances.push_back(copy_of(70, 9, under({}, 4096), "lost"));
        level.changes.push_back(values({70, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto result = scene::compare_scene_copy(
          fixture.active(), *kept, root_named(fixture, "lost"), scene::published_prefabs(&fixture.assets)
        );
        CONJURE_CHECK_ERROR(result, scene::scene_error::PREFAB_NOT_LOADED);
        CHECK(read(write(fixture, *kept).text).changes.size() == 1);
    }

    TEST_CASE("count_scene_changes - only the root of a copy has a count") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        CONJURE_CHECK_ERROR(
          scene::count_scene_changes(fixture.active(), *kept, root_named(fixture, "box"), prefabs),
          scene::scene_error::NOT_A_PREFAB_INSTANCE
        );
        CONJURE_CHECK_ERROR(
          scene::count_scene_changes(fixture.active(), *kept, ecs::entity{}, prefabs),
          scene::scene_error::INVALID_ENTITY
        );
    }

    TEST_CASE("scene text - an entity of the scene that became a copy without a step is written as the copy (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const ecs::entity box = root_named(fixture, "box");
        REQUIRE_FALSE(box.is_null());
        CONJURE_REQUIRE_OK(scene::prefab::mark_instance(open, box, assets::asset_ref<scene::prefab_asset>(asset(1))));

        // The text named the box as an entity of the scene.
        const scene::prefab_file now = read(write(fixture, *kept).text);
        CHECK(now.entities.empty());
        CHECK(now.instances.size() == 3);
        CHECK(std::ranges::any_of(now.instances, [](const scene::file_instance &instance) {
            return instance.guid == id(30) && instance.prefab == asset(1);
        }));
    }

    TEST_CASE("scene text - a copy that was taken apart without a step is written as the scene's own (#395)") {
        // The spare's rim has a guid of its own, which the level lists under the rim's name in the copy.
        scene::prefab_file level = level_file();
        level.guids.push_back({at({50, 2}), id(777)});
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        REQUIRE(read(write(fixture, *kept).text).guids.size() == 1);
        const ecs::entity spare = root_named(fixture, "spare");
        REQUIRE_FALSE(spare.is_null());
        CONJURE_REQUIRE_OK(scene::prefab::unpack(fixture.active(), spare));

        const scene::prefab_file now = read(write(fixture, *kept).text);
        REQUIRE(now.instances.size() == 1);
        CHECK(now.instances[0].guid == id(20));
        const auto holds = [&now](const core::uuid &guid) {
            return std::ranges::any_of(now.entities, [&guid](const scene::file_entity &entity) {
                return entity.guid == guid;
            });
        };
        CHECK(holds(id(50)));
        // The rim is an entity with that guid now, so no row may give it to a part of a copy as well.
        CHECK(holds(id(777)));
        CHECK(now.guids.empty());
    }

    TEST_CASE("follow - every copy shows its prefab as it is now, with the scene's own changes, as the same entities") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const std::vector<ecs::entity> before = entities_of(fixture);
        const ecs::entity carRim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");
        const ecs::entity spareRim = child_named(fixture, root_named(fixture, "spare"), "rim");
        REQUIRE(speed_of(fixture, spareRim) == doctest::Approx(2.0f));
        REQUIRE(speed_of(fixture, carRim) == doctest::Approx(9.0f));

        // The wheel's file gets another speed, and the car is published again with that wheel in it.
        publish(fixture, 1, faster_wheel(4.0f));
        publish(fixture, 2, car());
        const scene::brought_scene followed = follow(fixture, *kept);

        CHECK(followed.created.empty());
        CHECK(followed.destroyed.empty());
        CHECK(entities_of(fixture) == before);
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(4.0f));
        // What the scene set itself stays: the wheel's new value is not the scene's to lose.
        CHECK(speed_of(fixture, carRim) == doctest::Approx(9.0f));
        // Following is no change of the scene: its text says what it said.
        CHECK(write(fixture, followed.kept).text == opened);
        // The copies show today's versions from now on.
        const scene::prefab_asset &published =
          CONJURE_REQUIRE_NOT_NULL(fixture.assets.make_handle(asset(1)).get<scene::prefab_asset>());
        REQUIRE(followed.kept.joinedWith.size() == 2);
        CHECK(followed.kept.joinedWith[0].prefab == asset(1));
        CHECK(followed.kept.joinedWith[0].tree == published.tree);
        CHECK(followed.kept.joinedWith[0].tree != kept->joinedWith[0].tree);

        // Asked again, nothing is left to follow, and no value is written a second time.
        const u64 since = fixture.world.bump_version();
        (void) fixture.world.bump_version();
        const scene::brought_scene again = follow(fixture, followed.kept);
        CHECK(entities_of(fixture) == before);
        const u64 speed = column_version(fixture.world, spareRim, fixture.registry.id_of<test_speed>());
        CHECK(speed != 0);
        CHECK(speed <= since);
        CHECK(write(fixture, again.kept).text == opened);
    }

    TEST_CASE("follow - a part a prefab got is made in every copy, and one it lost goes, but no part of the scene") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        // The scene hangs a tag on the spare wheel's nut.
        scene::prefab_file level = level_file();
        level.entities.push_back(own(31, named("tag"), under({50, 3}, 1024)));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity tag = fixture.active().find_guid(id(31));
        REQUIRE(fixture.world.is_alive(tag));
        REQUIRE(fixture.world.has<scene_test::test_entity_holder>(fixture.active().tree().parent_of(tag)));
        const ecs::entity spare = root_named(fixture, "spare");
        const ecs::entity spareRim = child_named(fixture, spare, "rim");

        // The wheel gets a hub.
        publish(fixture, 1, wheel_with_hub());
        publish(fixture, 2, car());
        const scene::brought_scene hubs = follow(fixture, *kept);
        REQUIRE(all_named(fixture, "hub").size() == 2);
        CHECK(hubs.created.size() == 2);
        CHECK(hubs.destroyed.empty());
        CHECK(child_named(fixture, spare, "hub") != ecs::NULL_ENTITY);
        CHECK(child_named(fixture, spare, "rim") == spareRim);

        // It loses the hub again, and the nut with it.
        scene::prefab_file bare = wheel();
        bare.entities.pop_back();
        bare.references.clear();
        publish(fixture, 1, bare);
        publish(fixture, 2, car());
        const scene::brought_scene lost = follow(fixture, hubs.kept);
        CHECK(all_named(fixture, "hub").empty());
        CHECK(nuts(fixture) == 0);
        CHECK(lost.destroyed.size() == 4);
        CHECK(lost.created.empty());
        REQUIRE(fixture.world.is_alive(spareRim));
        // A file that changes never takes a part of the scene's own away: the tag is there, and waits for its nut.
        REQUIRE(fixture.world.is_alive(tag));
        CHECK(fixture.active().find_guid(id(31)) == tag);

        // With the nut back, the tag hangs on it again, and the scene's text is the one it was opened from.
        publish(fixture, 1, wheel());
        publish(fixture, 2, car());
        const scene::brought_scene back = follow(fixture, lost.kept);
        CHECK(nuts(fixture) == 2);
        REQUIRE(fixture.world.is_alive(tag));
        CHECK(fixture.world.has<scene_test::test_entity_holder>(fixture.active().tree().parent_of(tag)));
        CHECK(fixture.active().tree().parent_of(fixture.active().tree().parent_of(tag)) == spareRim);
        CHECK(write(fixture, back.kept).text == opened);
    }

    TEST_CASE("follow - a prefab that publishes nothing at the moment leaves its copies as they are") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const std::vector<ecs::entity> before = entities_of(fixture);

        // Nobody finds the wheel or the car: their files are away, or do not read.
        const scene::prefab_lookup nothing = {
            .find = [](void *, const assets::asset_id &) -> std::shared_ptr<const scene::joined_tree> {
                return nullptr;
            },
            .user = nullptr,
        };
        const core::result<scene::brought_scene> followed = scene::follow_scene(fixture.active(), *kept, nothing);
        CONJURE_REQUIRE_OK(followed);
        CHECK(entities_of(fixture) == before);
        CHECK(followed.value().created.empty());
        CHECK(followed.value().destroyed.empty());
        CHECK(followed.value().missing.empty());
        REQUIRE(followed.value().kept.joinedWith.size() == 2);
        CHECK(followed.value().kept.joinedWith[0].tree == kept->joinedWith[0].tree);
        CHECK(followed.value().kept.joinedWith[1].tree == kept->joinedWith[1].tree);
        CHECK(write(fixture, followed.value().kept).text == opened);
    }

    TEST_CASE("scene text - a prefab that is found again changes nothing until the copies follow") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        testing::log_capture logs = {};
        logs.allow_errors();
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity placeholder = root_named(fixture, "car");
        const std::vector<ecs::entity> before = entities_of(fixture);
        // The car was asked for and not found: that is the version its copy was joined with.
        REQUIRE(kept->joinedWith.size() == 2);
        CHECK(kept->joinedWith[1].prefab == asset(2));
        CHECK(kept->joinedWith[1].tree == nullptr);

        // The car's file is put back and loads. Nothing has followed yet, so the copy shows no part of it: the text
        // must not say that somebody took them out.
        cook(fixture, asset(2), car());
        fixture.assets.retry_failed(asset(2));
        const core::result<assets::asset_handle> car2 = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(car2);
        const scene::written_scene written = write(fixture, *kept);
        CHECK(written.text == opened);
        CHECK(written.kept.joinedWith.size() == 2);
        // A step by text leaves the copy as it is too.
        const scene::brought_scene same = bring(fixture, written.kept, written.kept.file);
        CHECK(entities_of(fixture) == before);
        CHECK(fixture.active().tree().children_of(placeholder).empty());
        CHECK(write(fixture, same.kept).text == opened);
    }

    TEST_CASE("follow - a copy whose prefab was missing gets its parts when the file is there") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        testing::log_capture logs = {};
        logs.allow_errors();
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity placeholder = root_named(fixture, "car");
        REQUIRE(fixture.world.is_alive(placeholder));
        REQUIRE(fixture.active().tree().children_of(placeholder).empty());

        // The car's file is put back and loads.
        cook(fixture, asset(2), car());
        fixture.assets.retry_failed(asset(2));
        const core::result<assets::asset_handle> car2 = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(car2);
        const scene::brought_scene followed = follow(fixture, *kept);

        CHECK(followed.missing.empty());
        CHECK(followed.destroyed.empty());
        CHECK(followed.created.size() == 3);
        // The entity that stood for the copy is its root now, and what the scene said about its rim applies.
        CHECK(root_named(fixture, "car") == placeholder);
        const ecs::entity rim = child_named(fixture, only_child(fixture, placeholder), "rim");
        REQUIRE(fixture.world.is_alive(rim));
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
        CHECK(followed.kept.unapplied.empty());
        CHECK(write(fixture, followed.kept).text == opened);
    }

    TEST_CASE("follow - a part that got a new name in its prefab stays the same entity, and the scene's text is led") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity rim = child_named(fixture, front, "rim");
        const core::uuid rimGuid = guid_of(fixture, rim);

        // Somebody unpacked the wheel in the car and applied the car: the rim is the car's own part 62 now.
        publish(fixture, 2, car_with_own_wheel());
        const scene::brought_scene followed = follow(fixture, *kept);

        // The same entities, under their new names, and the speed the scene gave the rim is still its speed.
        REQUIRE(fixture.world.is_alive(front));
        REQUIRE(fixture.world.is_alive(rim));
        CHECK(only_child(fixture, body) == front);
        CHECK(child_named(fixture, front, "rim") == rim);
        CHECK(guid_of(fixture, rim) == rimGuid);
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
        // The nut was not taken along by the car, so it went.
        CHECK(nuts(fixture) == 1);
        CHECK(followed.created.empty());
        CHECK(followed.destroyed.size() == 1);
        // The text names the rim as the car does now, and the next file is written with that name.
        CHECK(change_at(followed.kept.file, at({20, 11, 2})) == nullptr);
        const scene::file_change &change = CONJURE_REQUIRE_NOT_NULL(change_at(followed.kept.file, at({20, 62})));
        CHECK(change.components == text(set_speed(9.0f)));
        const scene::written_scene written = write(fixture, followed.kept);
        const scene::prefab_file file = read(written.text);
        CHECK(change_at(file, at({20, 11, 2})) == nullptr);
        CHECK(change_at(file, at({20, 62})) != nullptr);
        CHECK(write(fixture, written.kept).text == written.text);
    }

    TEST_CASE("follow - the rows the scene holds are led when a prefab arrives with rows of its own") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        // A while ago the scene took the rim out of its car's wheel: it is the scene's own part 70 since, the copy
        // has none, and the scene holds the row that says so until an Apply writes it into a file.
        scene::prefab_file level = level_file();
        level.entities.push_back(own(70, named("rim"), under({}, 4096)));
        level.changes.push_back(removed({20, 11, 2}));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene_text held = *kept;
        held.pendingNames.push_back({at({20, 11, 2}), at({70})});
        const ecs::entity taken = fixture.active().find_guid(id(70));
        REQUIRE(fixture.world.is_alive(taken));
        REQUIRE(all_named(fixture, "rim").size() == 2);         // the scene's own, and the spare wheel's

        // Meanwhile somebody unpacked the wheel in the car's file and applied it: the car arrives with rows.
        publish(fixture, 2, car_with_own_wheel());
        const scene::brought_scene followed = follow(fixture, held);

        // The scene's row names the rim as the car does now, and what the scene said about it goes by that name.
        REQUIRE(followed.kept.pendingNames.size() == 1);
        CHECK(followed.kept.pendingNames[0].was == at({20, 62}));
        CHECK(followed.kept.pendingNames[0].now == at({70}));
        CHECK(change_at(followed.kept.file, at({20, 11, 2})) == nullptr);
        const scene::file_change &gone = CONJURE_REQUIRE_NOT_NULL(change_at(followed.kept.file, at({20, 62})));
        CHECK(gone.removed);
        CHECK(fixture.active().find_guid(id(70)) == taken);
        CHECK(all_named(fixture, "rim").size() == 2);

        // It stands: asked again, nothing changes, and the text is written the same twice.
        const std::vector<ecs::entity> after = entities_of(fixture);
        const scene::brought_scene again = follow(fixture, followed.kept);
        CHECK(entities_of(fixture) == after);
        CHECK(again.created.empty());
        CHECK(again.destroyed.empty());
        REQUIRE(again.kept.pendingNames.size() == 1);
        CHECK(again.kept.pendingNames[0].was == at({20, 62}));
        const scene::written_scene written = write(fixture, again.kept);
        CHECK(write(fixture, written.kept).text == written.text);
    }

    TEST_CASE("follow - a struct that cannot be switched for a while keeps its switch in the scene's text") {
        scene_fixture fixture = {};
        register_types(fixture);
        // A struct of the game's scripts, as a script build registers it.
        const std::array<ecs::dynamic_field_desc, 1> fields = {
            ecs::dynamic_field_desc{core::string_id::intern("watts"), core::reflect::type_id_of<f32>(), 0},
        };
        ecs::dynamic_component_desc lamp = {};
        lamp.name = core::string_id("Game.Lamp");
        lamp.size = sizeof(f32);
        lamp.alignment = alignof(f32);
        lamp.fields = fields;
        lamp.flags = ecs::component_flags::SWITCHABLE;
        const core::result<ecs::component_id> registered = fixture.registry.register_dynamic(lamp);
        CONJURE_REQUIRE_OK(registered);
        const ecs::component_id id = registered.value();

        // Every rim holds a lamp. The level switches the one in its car off, and says nothing about the spare's.
        // Its own box holds one too, switched off.
        scene::prefab_file lit = wheel();
        lit.entities[1].components.set("Game.Lamp", text(R"({"watts":40.0})"));
        cook(fixture, asset(1), lit);
        cook(fixture, asset(2), car());
        scene::prefab_file level = level_file();
        level.entities[0].components.set("Game.Lamp", text(R"({"watts":40.0})"));
        level.entities[0].components.set("Game.Lamp:off", text("{}"));
        level.changes.push_back(values({20, 11, 2}, R"({"Game.Lamp:off":{"add":{}}})"));
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const ecs::entity carRim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");
        const ecs::entity spareRim = child_named(fixture, root_named(fixture, "spare"), "rim");
        const ecs::entity box = root_named(fixture, "box");
        REQUIRE(fixture.world.has_raw(carRim, id));
        REQUIRE_FALSE(fixture.world.is_component_enabled(carRim, id));
        REQUIRE(fixture.world.is_component_enabled(spareRim, id));
        REQUIRE_FALSE(fixture.world.is_component_enabled(box, id));
        CHECK(kept->switches.empty());

        // A script build gives the struct again, as a reload does: the values leave the world, the type changes, and
        // the values come back. Then the prefabs that hold it are read again, and the scene follows.
        const auto build = [&](ecs::component_flags flags) {
            const f32 watts = 40.0f;
            CONJURE_REQUIRE_OK(fixture.world.remove_from_all(id));
            lamp.flags = flags;
            CONJURE_REQUIRE_OK(fixture.registry.redefine_dynamic(id, lamp));
            for (const ecs::entity holder : {carRim, spareRim, box}) {
                CONJURE_REQUIRE_OK(fixture.world.add_raw(holder, id, std::as_bytes(std::span<const f32>(&watts, 1))));
            }
            publish(fixture, 1, lit);
            publish(fixture, 2, car());
        };

        // The struct cannot be switched: no entity holds it off. The text still says that the car's is off.
        build(ecs::component_flags::NONE);
        REQUIRE_FALSE(fixture.registry.info(id).is_switchable());
        const scene::brought_scene on = follow(fixture, *kept);
        CHECK(fixture.world.has_raw(carRim, id));
        CHECK(fixture.world.is_component_enabled(carRim, id));
        CHECK(fixture.world.is_component_enabled(box, id));
        CHECK(on.created.empty());
        CHECK(on.destroyed.empty());
        // Both switches wait, and the text says them as before.
        REQUIRE(on.kept.switches.size() == 2);
        CHECK(on.kept.switches[0].part == at({20, 11, 2}));
        CHECK(on.kept.switches[0].key == "Game.Lamp:off");
        CHECK(on.kept.switches[1].part == at({30}));
        CHECK(write(fixture, on.kept).text == opened);

        // It can be switched again. The scene is saved before it follows: nothing shows the two switches yet, and
        // the text keeps them, as does the text after it.
        build(ecs::component_flags::SWITCHABLE);
        REQUIRE(fixture.registry.info(id).is_switchable());
        const scene::written_scene saved = write(fixture, on.kept);
        // A step on another copy is planned on the same text meanwhile, and keeps the two switches as well.
        text_shelf texts = {};
        texts.add(asset(1), lit);
        texts.add(asset(2), car());
        const core::result<scene::prefab_file> stepped = scene::plan_scene_step(
          fixture.active(), on.kept, root_named(fixture, "spare"), scene::scene_step::REVERT, texts.lookup(),
          scene::published_prefabs(&fixture.assets)
        );
        CONJURE_REQUIRE_OK(stepped);
        CHECK(text_of(stepped.value()) == opened);
        CHECK(saved.text == opened);
        CHECK(saved.kept.switches.size() == 2);
        CHECK(write(fixture, saved.kept).text == opened);

        // Then it follows: the car's lamp and the box's are off as the text says. The spare's was never off.
        const scene::brought_scene off = follow(fixture, saved.kept);
        CHECK(fixture.world.has_raw(carRim, id));
        CHECK_FALSE(fixture.world.is_component_enabled(carRim, id));
        CHECK_FALSE(fixture.world.is_component_enabled(box, id));
        CHECK(fixture.world.is_component_enabled(spareRim, id));
        CHECK(off.kept.switches.empty());
        CHECK(write(fixture, off.kept).text == opened);

        // From here the screen counts again: the lamp of the box is switched on by hand, and its key goes.
        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(box, id, true));
        CHECK(write(fixture, off.kept).text != opened);
    }

    TEST_CASE("follow - a scene from before version 2 is not asked to follow") {
        scene_fixture fixture = {};
        register_types(fixture);
        CONJURE_REQUIRE_OK(fixture.active().create_entity(core::string_id("box")));
        fixture.active().set_name("level");
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(fixture.active(), out));
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL, out.finish()));
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        const std::vector<ecs::entity> before = entities_of(fixture);
        CONJURE_CHECK_ERROR(
          scene::follow_scene(fixture.active(), *kept, scene::published_prefabs(&fixture.assets)),
          scene::scene_error::BAD_FORMAT
        );
        CHECK(entities_of(fixture) == before);
    }

    /*=======================================================================*/
    // Entities That Come Into an Open Scene, or Come Back (#395)

    TEST_CASE("scene text - a part tied to a name its prefab no longer has is the scene's own, and the scene is "
      "written (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const ecs::entity spare = root_named(fixture, "spare");
        const ecs::entity spareRim = child_named(fixture, spare, "rim");
        REQUIRE(open.tree().children_of(spareRim).size() == 1);
        const ecs::entity nut = open.tree().children_of(spareRim).front();
        const core::uuid nutGuid = guid_of(fixture, nut);
        const scene::prefab_link tie = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(nut));

        // Somebody deletes the nut of the spare wheel. Then the wheel's file loses its nut, and the copies follow.
        CONJURE_REQUIRE_OK(open.destroy_now(nut));
        scene::prefab_file bare = wheel();
        bare.entities.pop_back();
        bare.references.clear();
        publish(fixture, 1, bare);
        publish(fixture, 2, car());
        const scene::brought_scene followed = follow(fixture, *kept);
        REQUIRE(nuts(fixture) == 0);

        // The Undo of the delete: the entity is back, tied to the name it had.
        const core::result<ecs::entity> again = open.create_entity(core::string_id("nut"));
        CONJURE_REQUIRE_OK(again);
        CONJURE_REQUIRE_OK(open.set_guid(again.value(), nutGuid));
        CONJURE_REQUIRE_OK(open.set_parent(again.value(), spareRim));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::prefab_link>(again.value(), tie));

        // The wheel has no such part: the entity is the scene's own, where it hangs.
        const scene::written_scene written = write(fixture, followed.kept);
        const scene::prefab_file file = read(written.text);
        const auto own = std::find_if(file.entities.begin(), file.entities.end(), [&](const scene::file_entity &part) {
            return part.guid == nutGuid;
        });
        REQUIRE(own != file.entities.end());
        CHECK(own->place.parent == below(guid_of(fixture, spare), {2}));
        // Its tie stays in memory, and the next text is the same one.
        CHECK(fixture.world.has<scene::prefab_link>(again.value()));
        CHECK(write(fixture, written.kept).text == written.text);

        // The same for an entity that is tied to something that is no copy.
        const ecs::entity box = root_named(fixture, "box");
        const core::result<ecs::entity> lamp = open.create_entity(core::string_id("lamp"));
        CONJURE_REQUIRE_OK(lamp);
        CONJURE_REQUIRE_OK(open.set_parent(lamp.value(), box));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::prefab_link>(lamp.value(), scene::prefab_link{id(3), box}));
        const scene::prefab_file with = read(write(fixture, written.kept).text);
        const core::uuid lampGuid = guid_of(fixture, lamp.value());
        const auto lit = std::find_if(with.entities.begin(), with.entities.end(), [&](const scene::file_entity &part) {
            return part.guid == lampGuid;
        });
        REQUIRE(lit != with.entities.end());
        CHECK(lit->place.parent == at({30}));
    }

    TEST_CASE("scene text - what the text says about a copy goes with it when it is taken out, and is said again "
      "when it is back (#395)") {
        // The car's file is missing: nothing shows the speed the level gives the rim in it.
        scene::prefab_file level = level_file();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        testing::log_capture logs = {};
        logs.allow_errors();
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const ecs::entity car = root_named(fixture, "car");
        REQUIRE_FALSE(car.is_null());
        const core::uuid carGuid = guid_of(fixture, car);
        const scene::prefab_instance marker = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(car));

        // What goes with the car: its entry, the change below it, and the version of its prefab (none was found).
        const scene::scene_text said = scene::said_about(open, *kept, std::span(&car, 1));
        REQUIRE(said.file.instances.size() == 1);
        CHECK(said.file.instances[0].guid == carGuid);
        REQUIRE(said.file.changes.size() == 1);
        CHECK(said.file.changes[0].part == at({20, 11, 2}));
        CHECK(said.file.entities.empty());
        REQUIRE(said.joinedWith.size() == 1);
        CHECK(said.joinedWith[0].prefab == asset(2));
        CHECK(said.joinedWith[0].tree == nullptr);

        // The car is deleted and the scene is written: its text holds nothing about the car any more.
        CONJURE_REQUIRE_OK(open.destroy_now(car));
        const scene::written_scene without = write(fixture, *kept);
        CHECK(change_at(read(without.text), at({20, 11, 2})) == nullptr);
        CHECK(read(without.text).instances.size() == 1);

        // The Undo puts the entity back. The text that was kept since knows nothing about the rim's speed.
        const core::result<ecs::entity> again = open.create_entity(core::string_id("car"));
        CONJURE_REQUIRE_OK(again);
        CONJURE_REQUIRE_OK(open.set_guid(again.value(), carGuid));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::prefab_instance>(again.value(), marker));
        CHECK(change_at(read(write(fixture, without.kept).text), at({20, 11, 2})) == nullptr);

        // With what was said about the car, the next text says it again.
        scene::scene_text now = without.kept;
        scene::say_again(now, said);
        const scene::prefab_file back = read(write(fixture, now).text);
        const scene::file_change &change = CONJURE_REQUIRE_NOT_NULL(change_at(back, at({20, 11, 2})));
        CHECK(change.components == text(set_speed(9.0f)));
        CHECK(back.instances.size() == 2);
        // Said twice, it is there once.
        scene::say_again(now, said);
        CHECK(now.file.changes.size() == 1);
        CHECK(now.file.instances.size() == 2);
        // And so is an entity of the scene that went with it.
        scene::scene_text lamp = {};
        lamp.file.entities.push_back(own(77, named("lamp")));
        const usize entities = now.file.entities.size();
        scene::say_again(now, lamp);
        scene::say_again(now, lamp);
        CHECK(now.file.entities.size() == entities + 1);
    }

    TEST_CASE("say_again - first waiting place wins and extra paths keep encounter order across repeated restores") {
        scene::scene_text kept = {};
        kept.unapplied = {at({90})};
        kept.waiting.push_back({id(90), id(1), at({2}), 0});
        kept.switches.push_back({at({90}), "speed:off"});
        scene::scene_text said = {};
        said.unapplied = {at({40}), at({90}), at({20}), at({40})};
        said.waiting.push_back({id(40), id(1), at({3}), 0});
        said.waiting.push_back({id(90), id(1), at({4}), 0});
        said.waiting.push_back({id(40), id(1), at({5}), 0});
        said.switches = {{at({40}), "speed:off"}, {at({90}), "speed:off"}, {at({90}), "link:off"}};
        scene::say_again(kept, said);
        scene::say_again(kept, said);
        const std::vector<prefab_path> expected = {at({90}), at({40}), at({20})};
        CHECK(kept.unapplied == expected);
        REQUIRE(kept.waiting.size() == 2);
        CHECK(kept.waiting[0].place == at({2}));
        CHECK(kept.waiting[1].place == at({3}));
        REQUIRE(kept.switches.size() == 3);
        CHECK(kept.switches[0] == said.switches[1]);
        CHECK(kept.switches[1] == said.switches[0]);
        CHECK(kept.switches[2] == said.switches[2]);
    }

    TEST_CASE("follow - a scene is led to the versions that entities which come back were made from, and all "
      "follow from there (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        const std::string opened = put(fs, level_file());
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const ecs::entity spare = root_named(fixture, "spare");
        const ecs::entity spareRim = child_named(fixture, spare, "rim");
        const ecs::entity carRim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");

        // What goes with the spare wheel when it is deleted: the version of the wheel it shows.
        const scene::scene_text said = scene::said_about(open, *kept, std::span(&spare, 1));
        REQUIRE(said.joinedWith.size() == 1);
        CHECK(said.joinedWith[0].prefab == asset(1));
        CHECK_FALSE(scene::shows_other_versions(*kept, said));

        // The wheel gets another speed, and the copies follow.
        publish(fixture, 1, faster_wheel(4.0f));
        publish(fixture, 2, car());
        const scene::brought_scene followed = follow(fixture, *kept);
        REQUIRE(speed_of(fixture, spareRim) == doctest::Approx(4.0f));
        CHECK(scene::shows_other_versions(followed.kept, said));

        // Led to the wheel of then, the copies of the wheel show it again, as the same entities. The car is no
        // prefab 'said' speaks about: it stays on the version it shows.
        core::result<scene::brought_scene> led = scene::show_versions_of(
          open, followed.kept, said, scene::published_prefabs(&fixture.assets), &fixture.assets
        );
        CONJURE_REQUIRE_OK(led);
        CHECK(child_named(fixture, spare, "rim") == spareRim);
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(2.0f));
        CHECK(speed_of(fixture, carRim) == doctest::Approx(4.0f));
        CHECK_FALSE(scene::shows_other_versions(led.value().kept, said));

        // From there all follow to the prefabs of today, and the text is the one the level was opened from.
        const scene::brought_scene today = follow(fixture, led.value().kept);
        CHECK(speed_of(fixture, spareRim) == doctest::Approx(4.0f));
        CHECK(child_named(fixture, spare, "rim") == spareRim);
        CHECK(write(fixture, today.kept).text == opened);
    }

    TEST_CASE("scene text - a copy that comes in is noted with the version it shows, once for each prefab (#395)") {
        scene::scene_text kept = {};
        const std::shared_ptr<const scene::joined_tree> first = std::make_shared<const scene::joined_tree>();
        const std::shared_ptr<const scene::joined_tree> second = std::make_shared<const scene::joined_tree>();
        CHECK(scene::note_version(kept, asset(2), first));
        CHECK(scene::note_version(kept, asset(1), second));
        REQUIRE(kept.joinedWith.size() == 2);
        CHECK(kept.joinedWith[0].prefab < kept.joinedWith[1].prefab);
        // Another copy of the same version changes nothing, and one of another version is told apart.
        CHECK(scene::note_version(kept, asset(2), first));
        CHECK_FALSE(scene::note_version(kept, asset(2), second));
        REQUIRE(kept.joinedWith.size() == 2);
        for (const scene::joined_version &version : kept.joinedWith) {
            CHECK(version.tree == (version.prefab == asset(2) ? first : second));
        }
    }

    // The text a scene has once a planned file is published: the plan's, joined with the prefabs of now.
    [[nodiscard]] scene::scene_text with_todays_prefabs(
      scene_fixture &fixture,
      const scene::scene_text &kept,
      const scene::prefab_file &text
    ) {
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        scene::scene_text today = kept;
        today.file = text;
        for (scene::joined_version &version : today.joinedWith) {
            version.tree = prefabs.find(prefabs.user, version.prefab);
            REQUIRE(version.tree != nullptr);
        }
        return today;
    }

    TEST_CASE("plan_scene_apply - switching a nested rim never promotes the enclosing prefab's speed") {
        scene_fixture fixture = {};
        register_types(fixture);
        CONJURE_REQUIRE_OK(fixture.registry.register_component<switched_speed>(ecs::component_flags::SWITCHABLE));
        auto turning = wheel();
        turning.entities[1].components.set("test.switched_speed", text(R"({"value":2.0})"));
        cook(fixture, asset(1), turning);
        auto enclosing = car();
        enclosing.changes.push_back(values({11, 2}, R"({"test.switched_speed":{"set":{"value":4.0}}})"));
        cook(fixture, asset(2), enclosing);
        text_shelf texts = {};
        texts.add(asset(1), turning);
        texts.add(asset(2), enclosing);
        auto level = level_file();
        level.changes.push_back(values({20, 11, 2}, R"({"test.switched_speed:off":{"add":{}}})"));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto owner = root_named(fixture, "car");
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const scene::copy_change one = {
          at({20, 11, 2}), scene::copy_change::operation::ENABLED, "test.switched_speed"
        };
        SUBCASE("Wheel") {
            const auto applied = scene::plan_scene_apply(
              fixture.active(), *kept, only_child(fixture, owner), texts.lookup(), prefabs, &one
            );
            CONJURE_REQUIRE_OK(applied);
            CHECK(applied->prefab == asset(1));
            REQUIRE(applied->file.entities.size() == 3);
            CHECK(applied->file.entities[0].components.root()["conjure.scene.name"]["value"].as_string() == "wheel");
            CHECK(applied->file.entities[1].components.root()["test.switched_speed"]["value"].as_f64() == 2.0);
            CHECK(applied->file.entities[1].components.root().contains("test.switched_speed:off"));
        }
        SUBCASE("Car") {
            const auto applied = scene::plan_scene_apply(fixture.active(), *kept, owner, texts.lookup(), prefabs, &one);
            CONJURE_REQUIRE_OK(applied);
            CHECK(applied->prefab == asset(2));
            REQUIRE(applied->file.changes.size() == 1);
            const auto edit = applied->file.changes[0].components.root();
            CHECK(edit["test.switched_speed"]["set"]["value"].as_f64() == 4.0);
            CHECK(edit.contains("test.switched_speed:off"));
        }
    }

    TEST_CASE("plan_scene_apply - a prefab keeps the waiting switch it says of a part of the prefab inside it") {
        constexpr std::string_view OFF = "test.switched_speed:off";
        scene_fixture fixture = {};
        register_types(fixture);
        CONJURE_REQUIRE_OK(fixture.registry.register_component<switched_speed>());
        auto turning = wheel();
        turning.entities[1].components.set("test.switched_speed", text(R"({"value":2.0})"));
        auto holding = car();
        holding.changes.push_back(values({11, 2}, R"({"test.switched_speed:off":{"add":{}}})"));
        cook(fixture, asset(1), turning);
        cook(fixture, asset(2), holding);
        text_shelf texts = {};
        texts.add(asset(1), turning);
        texts.add(asset(2), holding);
        auto level = level_file();
        level.changes.push_back(values({20, 11, 2}, R"({"test.speed":{"set":{"value":9.0}}})"));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const auto applied = scene::plan_scene_apply(
          fixture.active(), *kept, root_named(fixture, "car"), texts.lookup(), prefabs
        );
        CONJURE_REQUIRE_OK(applied);
        const auto row = std::ranges::find(applied->file.changes, at({11, 2}), &scene::file_change::part);
        REQUIRE(row != applied->file.changes.end());
        CHECK(row->components.root()["test.speed"]["set"]["value"].as_f64() == 9.0);
        CHECK(row->components.root()[OFF].contains("add"));
    }

    TEST_CASE("plan_scene_apply - a switch that waits for its type stays in the text that says it") {
        constexpr std::string_view OFF = "test.switched_speed:off";
        scene_fixture fixture = {};
        register_types(fixture);
        // Nothing can hold this value switched off at the moment, as after a script build that changed its type.
        CONJURE_REQUIRE_OK(fixture.registry.register_component<switched_speed>());
        auto turning = wheel();
        turning.entities[1].components.set("test.switched_speed", text(R"({"value":2.0})"));
        turning.entities[2].components.set("test.switched_speed", text(R"({"value":3.0})"));
        turning.entities[2].components.set(OFF, text("{}"));
        cook(fixture, asset(1), turning);
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), turning);
        texts.add(asset(2), car());
        auto level = level_file();
        level.entities[0].components.set("test.switched_speed", text(R"({"value":5.0})"));
        level.entities[0].components.set(OFF, text("{}"));
        level.changes.push_back(values(
          {50, 2}, R"({"test.speed":{"set":{"value":9.0}},"test.switched_speed:off":{"add":{}}})"
        ));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        REQUIRE(kept->switches.size() == 2);
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const auto spare = root_named(fixture, "spare");
        const auto box = root_named(fixture, "box");

        SUBCASE("Apply") {
            const scene::copy_change field = {
              at({50, 2}), scene::copy_change::operation::FIELD, "test.speed", "value"
            };
            const scene::copy_change *only = nullptr;
            SUBCASE("of everything") {}
            SUBCASE("of a field on the same part") {
                only = &field;
            }
            const auto applied = scene::plan_scene_apply(
              fixture.active(), *kept, spare, texts.lookup(), prefabs, only
            );
            CONJURE_REQUIRE_OK(applied);
            // The prefab keeps the switch it had, and takes none that the scene does not show.
            REQUIRE(applied->file.entities.size() == 3);
            CHECK(applied->file.entities[1].components.root()["test.speed"]["value"].as_f64() == 9.0);
            CHECK_FALSE(applied->file.entities[1].components.root().contains(OFF));
            CHECK(applied->file.entities[2].components.root().contains(OFF));
            REQUIRE(applied->scene.changes.size() == 1);
            CHECK(applied->scene.changes[0].part == at({50, 2}));
            CHECK(applied->scene.changes[0].components.root().size() == 1);
            CHECK(applied->scene.changes[0].components.root()[OFF].contains("add"));
            CHECK(applied->scene.entities[0].components.root().contains(OFF));
        }
        SUBCASE("Apply of the switch alone is refused") {
            const scene::copy_change one = {
              at({50, 2}), scene::copy_change::operation::ENABLED, "test.switched_speed"
            };
            CONJURE_CHECK_ERROR(
              scene::plan_scene_apply(fixture.active(), *kept, spare, texts.lookup(), prefabs, &one),
              scene::scene_error::BAD_FORMAT
            );
        }
        SUBCASE("a new prefab") {
            const auto made = scene::plan_scene_create(
              fixture.active(), *kept, box, asset(3), "box", texts.lookup(), prefabs
            );
            CONJURE_REQUIRE_OK(made);
            REQUIRE(made->file.entities.size() == 1);
            CHECK(made->file.entities[0].components.root()["test.switched_speed"]["value"].as_f64() == 5.0);
            CHECK_FALSE(made->file.entities[0].components.root().contains(OFF));
            REQUIRE(made->scene.changes.size() == 2);
            CHECK(made->scene.changes[0].part == at({30}));
            CHECK(made->scene.changes[0].components.root()[OFF].contains("add"));
            CHECK(made->scene.changes[1].part == at({50, 2}));
        }
    }

    TEST_CASE("plan_scene_apply - publish one field without transferring placement or the other overrides") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        auto level = level_file();
        level.entities.push_back(own(31, named("bolt"), under({50, 2}, 1024)));
        level.changes.push_back(values({50, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({50, 3}));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto root = root_named(fixture, "spare");
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        using action = scene::copy_change::operation;
        scene::copy_change one = {at({50, 2}), action::FIELD, "test.speed", "value"};
        const auto apply = [&] {
            return scene::plan_scene_apply(fixture.active(), *kept, root, texts.lookup(), prefabs, &one);
        };
        SUBCASE("field") {
            const auto result = apply();
            CONJURE_REQUIRE_OK(result);
            CHECK(result->handed.empty());
            REQUIRE(result->file.entities.size() == 3);
            CHECK(result->file.entities[0].components.root()["conjure.scene.name"]["value"].as_string() == "wheel");
            CHECK(result->file.entities[1].components.root()["test.speed"]["value"].as_f64() == 9.0);
            REQUIRE(result->scene.changes.size() == 1);
            CHECK(result->scene.changes[0].removed);
            CHECK(result->scene.entities.size() == 2);
            publish(fixture, 1, result->file);
            const auto brought = bring(fixture, with_todays_prefabs(fixture, *kept, result->scene), result->scene);
            CHECK(root_named(fixture, "spare") == root);
            CHECK(speed_of(fixture, only_child(fixture, root)) == doctest::Approx(9.0f));
            CHECK(read(write(fixture, brought.kept).text).changes.size() == 1);
        }
        SUBCASE("added part") {
            one = {at({31}), action::ADD_PART};
            const auto result = apply();
            CONJURE_REQUIRE_OK(result);
            CHECK(result->handed.size() == 1);
            CHECK(result->file.entities.size() == 4);
            CHECK(result->scene.entities.size() == 1);
            CHECK(result->scene.changes.size() == 2);
        }
        SUBCASE("removed part") {
            one = {at({50, 3}), action::REMOVE_PART};
            const auto result = apply();
            CONJURE_REQUIRE_OK(result);
            CHECK(result->file.entities.size() == 2);
            CHECK(result->scene.entities.size() == 2);
            REQUIRE(result->scene.changes.size() == 1);
            CHECK(result->scene.changes[0].part == at({50, 2}));
        }
        SUBCASE("name") {
            one = {at({50}), action::FIELD, "conjure.scene.name", "value"};
            const auto result = apply();
            CONJURE_REQUIRE_OK(result);
            REQUIRE_FALSE(result->file.entities.empty());
            CHECK(result->file.entities[0].components.root()["conjure.scene.name"]["value"].as_string() == "spare");
            CHECK(result->scene.changes.size() == 2);
        }
        SUBCASE("stale") {
            one.field = "retired";
            CONJURE_CHECK_ERROR(apply(), scene::scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("plan_scene_apply - one move changes the parent without publishing a value on the moved part") {
        scene_fixture fixture = {};
        register_types(fixture);
        const auto source = wheel_with_hub();
        cook(fixture, asset(1), source);
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), source);
        texts.add(asset(2), car());
        auto level = level_file();
        level.changes.push_back(values({50, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto root = root_named(fixture, "spare");
        const auto rim = child_named(fixture, root, "rim");
        const auto hub = child_named(fixture, root, "hub");
        drag(fixture, rim, hub);
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const scene::copy_change one = {at({50, 2}), scene::copy_change::operation::MOVE};
        const auto applied = scene::plan_scene_apply(fixture.active(), *kept, root, texts.lookup(), prefabs, &one);
        CONJURE_REQUIRE_OK(applied);
        const auto &parts = applied->file.entities;
        const auto moved = std::ranges::find(parts, id(2), &scene::file_entity::guid);
        REQUIRE(moved != parts.end());
        CHECK(moved->place.parent == at({41}));
        CHECK(moved->components.root()["test.speed"]["value"].as_f64() == 2.0);
        const auto reverted = scene::plan_scene_step(
          fixture.active(), *kept, root, scene::scene_step::REVERT, {}, prefabs, nullptr, &one
        );
        CONJURE_REQUIRE_OK(reverted);
        (void) bring(fixture, *kept, *reverted);
        CHECK(fixture.active().tree().parent_of(rim) == root);
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
    }

    TEST_CASE("plan_scene_apply - a list field owns every element but not its switch or neighbouring field") {
        scene_fixture fixture = {};
        register_types(fixture);
        // A file is read here, and it knows one set of names for a list's entries: the scripts'.
        constexpr auto fill = [](const core::json::value &, core::json::document &) {
            return false;
        };
        static constexpr ecs::keyed_list_hook ACTIONS = {
          "items", "hash", "fields", "enabled", "entityFields", fill
        };
        auto actions = ecs::describe_component<join_actions>();
        actions.serializer.writeJson = &write_actions;
        actions.serializer.readJson = &read_actions;
        actions.serializer.keyedList = &ACTIONS;
        CONJURE_REQUIRE_OK(fixture.registry.register_described(actions));
        auto source = wheel();
        source.entities[1].components.set("test.join_actions", text(
          R"({"items":[{"hash":9,"fields":{"points":[1,2],"weight":7}}]})"
        ));
        cook(fixture, asset(1), source);
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), source);
        texts.add(asset(2), car());
        auto level = level_file();
        level.changes.push_back(values(
          {50, 2},
          R"({"test.join_actions":{"list":[
            {"hash":9,"nth":0,"enabled":false,"set":{"points":[3,4,5],"weight":8}}
          ]}})"
        ));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto root = root_named(fixture, "spare");
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const scene::copy_change one = {
          at({50, 2}), scene::copy_change::operation::FIELD, "test.join_actions", "points", 0
        };
        const auto check = [](const scene::prefab_file &result) {
            REQUIRE(result.changes.size() == 1);
            const auto row = result.changes[0].components.root()["test.join_actions"]["list"][0];
            REQUIRE(row.contains("enabled"));
            CHECK_FALSE(row["enabled"].as_bool());
            CHECK(row["set"]["weight"].as_i64() == 8);
            CHECK_FALSE(row["set"].contains("points"));
        };
        const auto applied = scene::plan_scene_apply(fixture.active(), *kept, root, texts.lookup(), prefabs, &one);
        CONJURE_REQUIRE_OK(applied);
        check(applied->scene);
        REQUIRE(applied->file.entities.size() == 3);
        const auto item = applied->file.entities[1].components.root()["test.join_actions"]["items"][0];
        CHECK(item["enabled"].as_bool(true));
        CHECK(item["fields"]["weight"].as_i64() == 7);
        CHECK(core::json::document::from_value(item["fields"]["points"]) == text("[3,4,5]"));
        const auto reverted = scene::plan_scene_step(
          fixture.active(), *kept, root, scene::scene_step::REVERT, {}, prefabs, nullptr, &one
        );
        CONJURE_REQUIRE_OK(reverted);
        check(*reverted);
    }

    TEST_CASE("plan_scene_step - one reverted field follows later edits and leaves its neighbours alone") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        auto level = level_file();
        level.changes.push_back(values({50, 2}, set_speed(8.0f)));
        level.changes.push_back(removed({50, 3}));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto root = root_named(fixture, "spare");
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const scene::copy_change one = {at({50, 2}), scene::copy_change::operation::FIELD, "test.speed", "value"};
        const auto reverted = scene::plan_scene_step(
          fixture.active(), *kept, root, scene::scene_step::REVERT, {}, prefabs, nullptr, &one
        );
        CONJURE_REQUIRE_OK(reverted);
        REQUIRE(reverted->changes.size() == 1);
        CHECK(reverted->changes.front().removed);
        const auto brought = bring(fixture, *kept, *reverted);
        CHECK(speed_of(fixture, only_child(fixture, root)) == doctest::Approx(2.0f));
        publish(fixture, 1, faster_wheel(7.0f));
        (void) bring(fixture, with_todays_prefabs(fixture, brought.kept, *reverted), *reverted);
        CHECK(speed_of(fixture, only_child(fixture, root)) == doctest::Approx(7.0f));
    }

    TEST_CASE("plan_scene_apply - an added part with another new child needs both changes") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        auto level = level_file();
        level.entities.push_back(own(31, named("bolt"), under({50, 2}, 1024)));
        level.entities.push_back(own(32, named("cap"), under({31}, 1024)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const auto kept = open_level(fixture, fs);
        const auto root = root_named(fixture, "spare");
        const auto prefabs = scene::published_prefabs(&fixture.assets);
        const scene::copy_change one = {at({31}), scene::copy_change::operation::ADD_PART};
        const auto before = write(fixture, *kept).text;
        CONJURE_CHECK_ERROR(
          scene::plan_scene_apply(fixture.active(), *kept, root, texts.lookup(), prefabs, &one),
          scene::scene_error::BAD_FORMAT
        );
        CONJURE_CHECK_ERROR(
          scene::plan_scene_step(fixture.active(), *kept, root, scene::scene_step::REVERT, {}, prefabs, nullptr, &one),
          scene::scene_error::BAD_FORMAT
        );
        CHECK(write(fixture, *kept).text == before);
    }

    TEST_CASE("plan_scene_apply - what the scene says about a copy goes into its prefab, entity by entity (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        // The scene says of its spare wheel: the rim turns faster, and has a bolt on it.
        scene::prefab_file level = level_file();
        level.entities.push_back(own(31, named("bolt"), under({50, 2}, 1024)));
        level.changes.push_back(values({50, 2}, set_speed(9.0f)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        const ecs::entity spare = root_named(fixture, "spare");
        const ecs::entity rim = only_child(fixture, spare);
        const ecs::entity bolt = open.find_guid(id(31));
        REQUIRE(open.world().is_alive(bolt));
        const ecs::entity carRim = child_named(fixture, only_child(fixture, root_named(fixture, "car")), "rim");
        REQUIRE(speed_of(fixture, carRim) == doctest::Approx(2.0f));
        const u32 before = open.world().entity_count();

        const core::result<scene::planned_prefab> plan =
          scene::plan_scene_apply(open, *kept, spare, texts.lookup(), prefabs);
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(1));
        // The wheel's file has the speed and the bolt, under a new id.
        REQUIRE(plan->file.entities.size() == 4);
        const auto in_file = [&](const core::uuid &part) -> const scene::file_entity & {
            const std::vector<scene::file_entity> &rows = plan->file.entities;
            const auto found = std::find_if(rows.begin(), rows.end(), [&](const scene::file_entity &row) {
                return row.guid == part;
            });
            REQUIRE(found != rows.end());
            return *found;
        };
        CHECK(in_file(id(2)).components.root()["test.speed"]["value"].as_f64() == 9.0);
        const std::vector<scene::file_entity> &parts = plan->file.entities;
        const auto fresh = std::find_if(parts.begin(), parts.end(), [](const scene::file_entity &row) {
            return row.guid != id(1) && row.guid != id(2) && row.guid != id(3);
        });
        REQUIRE(fresh != parts.end());
        const scene::file_entity &added = *fresh;
        CHECK(added.guid != id(31));
        CHECK(added.place.parent == at({2}));
        // The scene says nothing about the copy any more, but the guid its bolt keeps.
        CHECK(plan->scene.changes.empty());
        CHECK(plan->scene.entities.size() == 1);
        REQUIRE(plan->scene.guids.size() == 1);
        REQUIRE(plan->scene.guids[0].part.ids.size() == 2);
        CHECK(plan->scene.guids[0].part.ids[0] == id(50));
        CHECK(plan->scene.guids[0].part.ids[1] == added.guid);
        CHECK(plan->scene.guids[0].guid == id(31));
        REQUIRE(plan->handed.size() == 1);
        CHECK(plan->handed[0] == bolt);
        // Nothing has changed so far.
        CHECK(open.world().entity_count() == before);

        // The file is published, and the scene is brought to its text: what one saw is the same entities, and the
        // car's wheel has followed.
        cook(fixture, asset(1), plan->file);
        fixture.assets.reload(asset(1));
        fixture.assets.reload(asset(2));
        fixture.assets.flush();
        const scene::brought_scene brought =
          bring(fixture, with_todays_prefabs(fixture, *kept, plan->scene), plan->scene);
        CHECK(root_named(fixture, "spare") == spare);
        CHECK(only_child(fixture, spare) == rim);
        CHECK(open.find_guid(id(31)) == bolt);
        CHECK(scene::prefab::link_owner(open, bolt) == spare);
        CHECK(speed_of(fixture, rim) == doctest::Approx(9.0f));
        CHECK(speed_of(fixture, carRim) == doctest::Approx(9.0f));
        CHECK(open.world().entity_count() == before + 1);
        CHECK(child_named(fixture, carRim, "bolt") != bolt);
        CHECK_FALSE(child_named(fixture, carRim, "bolt").is_null());
        // And the scene's text is the plan's.
        const scene::prefab_file file = read(write(fixture, brought.kept).text);
        CHECK(file.changes.empty());
        CHECK(file.entities.size() == 1);
        CHECK(file.guids.size() == 1);

        // No root of a copy, and a scene from before version 2, are refused.
        CONJURE_CHECK_ERROR(
          scene::plan_scene_apply(open, brought.kept, rim, texts.lookup(), prefabs),
          scene::scene_error::NOT_A_PREFAB_INSTANCE
        );
        scene::scene_text older = brought.kept;
        older.file.version = scene::SCENE_FORMAT_VERSION;
        CONJURE_CHECK_ERROR(
          scene::plan_scene_apply(open, older, spare, texts.lookup(), prefabs), scene::scene_error::BAD_FORMAT
        );
    }

    TEST_CASE("plan_scene_create - a part of the scene becomes a prefab's first copy, as the same entity (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        // A box with a lid on it.
        scene::prefab_file level = level_file();
        level.entities.push_back(own(31, named("lid"), under({30}, 1024)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity lid = only_child(fixture, box);
        const u32 before = open.world().entity_count();

        const core::result<scene::planned_prefab> plan =
          scene::plan_scene_create(open, *kept, box, asset(3), "crate", texts.lookup(), prefabs);
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(3));
        CHECK(plan->file.kind == scene::prefab_file_kind::PREFAB);
        CHECK(plan->file.name == "crate");
        REQUIRE(plan->file.entities.size() == 2);
        // The scene holds the box as a copy from now on, under the guid the box has.
        CHECK(plan->scene.entities.empty());
        REQUIRE(plan->scene.instances.size() == 3);
        const std::vector<scene::file_instance> &copies = plan->scene.instances;
        const auto made = std::find_if(copies.begin(), copies.end(), [](const scene::file_instance &copy) {
            return copy.prefab == asset(3);
        });
        REQUIRE(made != copies.end());
        CHECK(made->guid == id(30));
        CHECK(open.world().entity_count() == before);

        cook(fixture, asset(3), plan->file);
        const core::result<assets::asset_handle> crate = fixture.assets.load_blocking(asset(3));
        CONJURE_REQUIRE_OK(crate);
        // Planned again once the file is there, the plan is the same: the ids of the parts come from the prefab's.
        texts.add(asset(3), plan->file);
        const core::result<scene::planned_prefab> again =
          scene::plan_scene_create(open, *kept, box, asset(3), "crate", texts.lookup(), prefabs);
        CONJURE_REQUIRE_OK(again);
        CHECK(scene::write_prefab_file(again->file).value() == scene::write_prefab_file(plan->file).value());
        CHECK(scene::write_prefab_file(again->scene).value() == scene::write_prefab_file(plan->scene).value());
        const scene::brought_scene brought =
          bring(fixture, with_todays_prefabs(fixture, *kept, plan->scene), plan->scene);
        CHECK(root_named(fixture, "box") == box);
        CHECK(only_child(fixture, box) == lid);
        CHECK(open.world().entity_count() == before);
        const auto *marker = open.world().get<const scene::prefab_instance>(box);
        REQUIRE(marker != nullptr);
        CHECK(marker->prefab.id() == asset(3));
        CHECK(scene::prefab::link_owner(open, lid) == box);
        // Saved and read again, the lid has the guid it had.
        const scene::prefab_file file = read(write(fixture, brought.kept).text);
        CHECK(file.entities.empty());
        CHECK(file.instances.size() == 3);
        CHECK(open.find_guid(id(31)) == lid);
        REQUIRE(file.guids.size() == 1);
        CHECK(file.guids[0].guid == id(31));
    }

    TEST_CASE("plan_scene_apply - a part its prefab lost goes back into it under the id it had (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        text_shelf texts = {};
        texts.add(asset(1), wheel());
        texts.add(asset(2), car());
        scene::prefab_file level = level_file();
        level.entities.push_back(own(31, named("hub"), under({50}, 1024)));
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level);
        const std::shared_ptr<const scene::scene_text> kept = open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const ecs::entity spare = root_named(fixture, "spare");
        const ecs::entity hub = open.find_guid(id(31));
        REQUIRE(open.world().is_alive(hub));
        // The hub was the wheel's part 41 until the wheel's file lost it: the scene kept the entity, and its tie.
        CONJURE_REQUIRE_OK(fixture.world.add<scene::prefab_link>(hub, scene::prefab_link{id(41), spare}));

        const core::result<scene::planned_prefab> plan =
          scene::plan_scene_apply(open, *kept, spare, texts.lookup(), scene::published_prefabs(&fixture.assets));
        CONJURE_REQUIRE_OK(plan);
        REQUIRE(plan->file.entities.size() == 4);
        CHECK(std::any_of(plan->file.entities.begin(), plan->file.entities.end(), [](const scene::file_entity &row) {
            return row.guid == id(41) && row.place.parent == at({1});
        }));
        REQUIRE(plan->handed.size() == 1);
        CHECK(plan->handed[0] == hub);
    }

    TEST_CASE("scene::duplicate_subtree - the parts of a copied copy get the guids its guid derives (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        scene::scene_text kept = *open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, body);

        SUBCASE("the whole car") {
            const core::result<ecs::entity> copied = open.duplicate_subtree(body);
            CONJURE_REQUIRE_OK(copied);
            const ecs::entity twin = copied.value();
            const core::uuid name = guid_of(fixture, twin);
            CHECK(name != guid_of(fixture, body));
            const ecs::entity twinFront = only_child(fixture, twin);
            CHECK(guid_of(fixture, twinFront) == scene::derived_member_guid(name, at({11})));
            const ecs::entity twinRim = child_named(fixture, twinFront, "rim");
            REQUIRE_FALSE(twinRim.is_null());
            CHECK(guid_of(fixture, twinRim) == scene::derived_member_guid(name, at({11, 2})));
            CHECK(guid_of(fixture, only_child(fixture, twinRim)) == scene::derived_member_guid(name, at({11, 3})));
            CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, body, twin, prefabs));
            // So the scene's text holds the duplicate as one entry, and lists no guid for it.
            const scene::prefab_file file = read(write(fixture, kept).text);
            CHECK(file.instances.size() == 3);
            CHECK(file.entities.size() == 1);
            CHECK(file.guids.empty());
        }
        SUBCASE("the wheel in it alone") {
            // The wheel leaves the car's prefab with the copy: it is a copy of the wheel of its own, and its parts
            // go by its guid.
            const core::result<ecs::entity> copied = open.duplicate_subtree(front);
            CONJURE_REQUIRE_OK(copied);
            const ecs::entity twin = copied.value();
            const core::uuid name = guid_of(fixture, twin);
            const ecs::entity twinRim = child_named(fixture, twin, "rim");
            REQUIRE_FALSE(twinRim.is_null());
            CHECK(guid_of(fixture, twinRim) == scene::derived_member_guid(name, at({2})));
            CHECK(guid_of(fixture, only_child(fixture, twinRim)) == scene::derived_member_guid(name, at({3})));
            CONJURE_REQUIRE_OK(scene::note_duplicate(kept, open, front, twin, prefabs));
            const scene::prefab_file file = read(write(fixture, kept).text);
            CHECK(file.instances.size() == 3);
            CHECK(file.guids.empty());
        }
        SUBCASE("an own part keeps a fresh guid") {
            const ecs::entity box = root_named(fixture, "box");
            const core::result<ecs::entity> copied = open.duplicate_subtree(box);
            CONJURE_REQUIRE_OK(copied);
            CHECK(guid_of(fixture, copied.value()) != guid_of(fixture, box));
            CHECK_FALSE(guid_of(fixture, copied.value()).is_null());
        }
    }

    TEST_CASE("prefab::place_copies - check the whole batch before joining and index roots in request order") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, new_level());
        (void) open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const auto loaded = fixture.assets.load_blocking(asset(1));
        CONJURE_REQUIRE_OK(loaded);
        const auto &wheelAsset = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        const u32 before = open.world().entity_count();
        SUBCASE("five billion parts must fail before reading even the first copy") {
            // Supply just the declared table size. If the preflight is lost the join safely refuses the
            // short archive instead of actually attempting to allocate five billion nodes.
            auto table = std::make_shared<scene::joined_tree>(*wheelAsset.tree);
            table->table.resize(50000);
            scene::prefab_asset enormous = wheelAsset;
            enormous.tree = std::move(table);
            std::vector<core::uuid> guids = {};
            for (u32 n = 0; n < 100000; ++n) {
                guids.push_back(id(100 + n));
            }
            std::vector<ecs::entity> roots(guids.size());
            const auto result = scene::prefab::place_copies(open, enormous, guids, {}, roots);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().is(scene::scene_error::PREFAB_TOO_LARGE));
            CHECK(result.get_error().message().find("50000") != std::string_view::npos);
            CHECK(result.get_error().message().find("100000") != std::string_view::npos);
            CHECK(open.world().entity_count() == before);
        }
        SUBCASE("unsorted names and duplicate refusal") {
            const std::array<core::uuid, 3> same = {id(81), id(80), id(81)};
            std::array<ecs::entity, 3> roots = {};
            CONJURE_CHECK_ERROR(
              scene::prefab::place_copies(open, wheelAsset, same, {}, roots), scene::scene_error::DUPLICATE_GUID
            );
            CHECK(open.world().entity_count() == before);
            const std::array<core::uuid, 3> guids = {id(81), id(82), id(80)};
            CONJURE_REQUIRE_OK(scene::prefab::place_copies(open, wheelAsset, guids, {}, roots));
            for (usize index = 0; index < roots.size(); ++index) {
                CHECK(guid_of(fixture, roots[index]) == guids[index]);
            }
        }
    }

    TEST_CASE("prefab::place_copies - a fresh copy inherits a wait until its first save") {
        scene::prefab_file waitingCar = car();
        waitingCar.changes.push_back(moved({11, 2}, under({11, 41})));
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), waitingCar);
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const auto kept = open_level(fixture, fs);
        const auto &body = CONJURE_REQUIRE_NOT_NULL(fixture.assets.make_handle(asset(2)).get<scene::prefab_asset>());
        std::array<ecs::entity, 1> roots = {};
        const std::array<core::uuid, 1> guids = {id(70)};
        CONJURE_REQUIRE_OK(scene::prefab::place_copies(fixture.active(), body, guids, {}, roots));
        const auto saved = write(fixture, *kept);
        const auto file = read(saved.text);
        CHECK(file.instances.size() == 3);
        CHECK(change_at(file, at({70, 11, 2})) == nullptr);
        CHECK(write(fixture, saved.kept).text == saved.text);
    }

    TEST_CASE("prefab::place_copies - a copy is placed as a file that names its prefab holds it (#395)") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        core::vfs::memory_file_system fs = {};
        (void) put(fs, level_file());
        const scene::scene_text kept = *open_level(fixture, fs);
        scene::scene &open = fixture.active();
        const scene::prefab_asset &body =
          CONJURE_REQUIRE_NOT_NULL(fixture.assets.make_handle(asset(2)).get<scene::prefab_asset>());
        const u32 entitiesBefore = open.world().entity_count();

        const std::array<core::uuid, 2> guids = {id(70), id(71)};
        std::array<ecs::entity, 2> roots = {};
        scene::instantiate_options options = {};
        options.rootName = core::string_id("parked");
        CONJURE_REQUIRE_OK(scene::prefab::place_copies(open, body, guids, options, roots));
        for (usize index = 0; index < guids.size(); ++index) {
            CAPTURE(index);
            const ecs::entity root = roots[index];
            REQUIRE(open.world().is_alive(root));
            CHECK(guid_of(fixture, root) == guids[index]);
            CHECK(open.name_of(root).to_string() == "parked");
            const auto *marker = open.world().get<const scene::prefab_instance>(root);
            REQUIRE(marker != nullptr);
            CHECK(marker->prefab.id() == asset(2));
            // The wheel in it is a copy of the wheel that belongs to the car, and its parts belong to it. Each
            // has the guid the root's guid gives it.
            const ecs::entity front = only_child(fixture, root);
            const auto *inner = open.world().get<const scene::prefab_instance>(front);
            REQUIRE(inner != nullptr);
            CHECK(inner->prefab.id() == asset(1));
            CHECK(guid_of(fixture, front) == scene::derived_member_guid(guids[index], at({11})));
            CHECK(scene::prefab::link_owner(open, front) == root);
            const ecs::entity rim = child_named(fixture, front, "rim");
            REQUIRE_FALSE(rim.is_null());
            CHECK(guid_of(fixture, rim) == scene::derived_member_guid(guids[index], at({11, 2})));
            CHECK(scene::prefab::link_owner(open, rim) == front);
        }
        // The scene's text holds each as one entry, and says nothing else about it.
        const scene::prefab_file file = read(write(fixture, kept).text);
        CHECK(file.entities.size() == 1);
        CHECK(file.instances.size() == 4);
        CHECK(file.changes.empty());
        for (const core::uuid &guid : guids) {
            const auto placed = std::find_if(file.instances.begin(), file.instances.end(), [&](const auto &copy) {
                return copy.guid == guid;
            });
            REQUIRE(placed != file.instances.end());
            CHECK(placed->prefab == asset(2));
            CHECK(placed->name == "parked");
        }

        // A root's guid that is in use: nothing is made.
        const u32 entitiesAfter = open.world().entity_count();
        REQUIRE(entitiesAfter > entitiesBefore);
        std::array<ecs::entity, 1> one = {};
        const std::array<core::uuid, 1> again = {id(70)};
        CONJURE_CHECK_ERROR(
          scene::prefab::place_copies(open, body, again, {}, one), scene::scene_error::DUPLICATE_GUID
        );
        CHECK(open.world().entity_count() == entitiesAfter);
        // A prefab without the table of its parts cannot be placed so.
        scene::prefab_asset bare = body;
        bare.tree = nullptr;
        const std::array<core::uuid, 1> fresh = {id(72)};
        CONJURE_CHECK_ERROR(
          scene::prefab::place_copies(open, bare, fresh, {}, one), scene::scene_error::PREFAB_NOT_LOADED
        );
        CHECK(open.world().entity_count() == entitiesAfter);
        // And no copy is none.
        CONJURE_REQUIRE_OK(scene::prefab::place_copies(open, body, {}, {}, {}));
        CHECK(open.world().entity_count() == entitiesAfter);
    }
}
