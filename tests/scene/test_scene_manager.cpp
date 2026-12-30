#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "scene_test_fixture.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace conjure;
using namespace scene_test;
using scene::scene_error;

namespace {
    struct scene_reload_label {
        std::string text = {};
    };
}

CONJURE_REFLECT_STRUCT(scene_reload_label, "test.scene_reload_label", CONJURE_FIELD(text));
CONJURE_COMPONENT(scene_reload_label, "test.scene_reload_label");

namespace {

    /// <summary>
    /// A scene file text with 'count' roots named "<prefix><i>", each with one child, asset references
    /// to the given blob and the given settings; guids are deterministic from 'guidBase'.
    /// </summary>
    [[nodiscard]] std::string make_scene_text(
      std::string_view name,
      std::string_view prefix,
      u32 count,
      u64 guidBase,
      const assets::asset_id &blob,
      std::string_view settings
    ) {
        std::string roots = {};
        std::string entities = {};
        for (u32 index = 0; index < count; ++index) {
            const std::string rootGuid = test_uuid(guidBase + index * 2).to_string();
            const std::string childGuid = test_uuid(guidBase + index * 2 + 1).to_string();
            if (index > 0) {
                roots += ",";
                entities += ",";
            }
            roots += "\"" + rootGuid + "\"";
            entities += "{\"components\":{\"conjure.scene.name\":{\"value\":\"" + std::string(prefix)
              + std::to_string(index) + "\"},\"conjure.scene.guid\":{\"value\":\"" + rootGuid + "\"},"
              + "\"test.asset_holder\":{\"asset\":\"" + blob.to_string() + "\"}}},";
            entities += "{\"components\":{\"conjure.scene.parent\":{\"value\":" + std::to_string(index * 2)
              + ",\"siblingIndex\":0},\"conjure.scene.name\":{\"value\":\"child\"},\"conjure.scene.guid\":{\"value\":\""
              + childGuid + "\"}}}";
        }
        return "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"" + std::string(name) + "\",\"settings\":"
          + std::string(settings) + ",\"roots\":[" + roots + "],\"archive\":{\"entities\":[" + entities + "]}}";
    }

    /// <summary>
    /// Adds a cooked scene blob to the fixture's source.
    /// </summary>
    void add_scene_blob(
      scene_fixture &fixture,
      const assets::asset_id &id,
      const std::string &text,
      std::vector<assets::asset_id> dependencies
    ) {
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<scene::scene_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = id;
        const std::byte *begin = reinterpret_cast<const std::byte *>(text.data());
        std::vector<std::byte> payload(begin, begin + text.size());
        fixture.source->add(assets::make_cooked_blob(header, std::move(dependencies), std::move(payload)));
    }

    struct manager_fixture {
        scene_fixture base = {};
        assets::importer_registry importers = {};
        assets::asset_id blob = test_uuid(900);
        assets::asset_id sceneA = test_uuid(901);
        assets::asset_id sceneB = test_uuid(902);

        manager_fixture() {
            REQUIRE(scene::register_asset_types(base.assets.types(), importers, base.registry).has_value());
            base.add_binary_blob(blob, "mesh");
            add_scene_blob(base, sceneA, make_scene_text("alpha", "a", 2, 10, blob, "{\"ambient\":0.5}"), {blob});
            add_scene_blob(base, sceneB, make_scene_text("beta", "b", 3, 20, blob, "{\"ambient\":0.9}"), {blob});
        }

        [[nodiscard]] scene::scene_manager &manager() noexcept {
            return base.manager;
        }

        [[nodiscard]] scene::scene &scene() noexcept {
            return base.active();
        }
    };
}

TEST_SUITE("scene/scene_manager") {

    TEST_CASE("scene_manager - keep protects the live tree and its assets through explicit unload") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(loaded);
        const ecs::entity root = fixture.scene().find_guid(test_uuid(10));
        const ecs::entity child = fixture.scene().find_guid(test_uuid(11));
        CHECK_FALSE(manager.keep(child));
        REQUIRE(manager.keep(root));
        REQUIRE(manager.keep(root));
        std::vector<ecs::entity> removed = {};
        const core::event_subscription subscription =
          manager.on_before_unload().subscribe([&](scene::scene_id id, std::span<const ecs::entity> roots) {
              CHECK_FALSE(manager.unload_leaves_nothing_alive(id, roots, removed));
          });
        const ecs::entity other = fixture.scene().find_guid(test_uuid(12));
        const ecs::entity sibling = fixture.scene().find_guid(test_uuid(13));
        CONJURE_REQUIRE_OK(manager.unload(loaded.value()));
        CHECK(removed == std::vector<ecs::entity>{other, sibling});
        CHECK(manager.loaded_scenes().empty());
        CHECK(fixture.scene().root_owner(root) == scene::SCENE_ID_AUTHORED);
        CHECK(fixture.scene().tree().parent_of(child) == root);
        CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::UNLOADED);
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::LOADED);
        CONJURE_REQUIRE_OK(fixture.scene().destroy_now(root));
        CHECK_FALSE(manager.keep(root));
        CHECK_FALSE(fixture.scene().contains(child));
        (void) fixture.base.assets.collect();
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("scene_manager - a survivor keeps its own assets after unmarking parenting or detaching") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        const auto loaded = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(loaded);
        const auto root = fixture.scene().find_guid(test_uuid(10));
        const auto child = fixture.scene().find_guid(test_uuid(11));
        const auto holder = CONJURE_REQUIRE_NOT_NULL(fixture.base.world.get<test_asset_holder>(root));
        CONJURE_REQUIRE_OK(fixture.base.world.add<test_asset_holder>(child, holder));
        REQUIRE(manager.keep(root));
        CONJURE_REQUIRE_OK(manager.unload(*loaded));
        ecs::entity survivor = root;
        SUBCASE("unmarked") {
            REQUIRE(manager.keep(root, false));
        }
        SUBCASE("parented") {
            const auto hand = fixture.base.create("hand");
            CONJURE_REQUIRE_OK(fixture.scene().set_parent(root, hand));
        }
        SUBCASE("detached child") {
            CONJURE_REQUIRE_OK(fixture.scene().set_parent(child, ecs::NULL_ENTITY));
            CONJURE_REQUIRE_OK(fixture.scene().destroy_now(root));
            survivor = child;
        }
        const auto room = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(room);
        CONJURE_REQUIRE_OK(manager.unload(*room));
        (void)fixture.base.assets.collect();
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::LOADED);
        const auto *live = fixture.base.world.get<test_asset_holder>(survivor);
        REQUIRE(live != nullptr);
        CHECK(live->asset.get() != nullptr);
        CONJURE_REQUIRE_OK(fixture.scene().destroy_now(survivor));
        (void)fixture.base.assets.collect();
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("scene_manager - clearing Keep during a same-level reload leaves both copies for this change") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneA));
        const auto music = fixture.scene().find_guid(test_uuid(10));
        REQUIRE(manager.keep(music));
        bool cleared = false;
        const auto before = manager.on_before_unload().subscribe(
          [&](scene::scene_id, std::span<const ecs::entity>) {
              if (!cleared) {
                  cleared = manager.keep(music, false);
              }
          });
        testing::log_capture logs = {};
        const auto again = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(again);
        REQUIRE(cleared);
        CHECK(logs.contains(core::log_level::WARN, "2 guid collision(s)"));
        CHECK(fixture.scene().find_guid(test_uuid(10)) == music);
        const auto incoming = manager.info(*again);
        REQUIRE(incoming.has_value());
        REQUIRE(incoming->roots.size() == 2);
        CHECK(incoming->roots[0] != music);
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneB));
        CHECK_FALSE(fixture.scene().contains(music));
    }

    TEST_CASE("scene_manager - unload callbacks can unmark but cannot promise a new survivor") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneA));
        const auto kept = fixture.scene().find_guid(test_uuid(10));
        const auto other = fixture.scene().find_guid(test_uuid(12));
        const auto child = fixture.scene().find_guid(test_uuid(13));
        REQUIRE(manager.keep(kept));
        bool called = false;
        const auto before = manager.on_before_unload().subscribe(
          [&](scene::scene_id, std::span<const ecs::entity>) {
              if (!called) {
                  called = true;
                  CHECK_FALSE(manager.keep(other));
                  CHECK(manager.keep(child, false));
                  CHECK(manager.keep(kept, false));
              }
          });
        SUBCASE("shutdown") {
            manager.unload_all();
            CHECK_FALSE(fixture.scene().contains(kept));
        }
        SUBCASE("replace") {
            CONJURE_REQUIRE_OK(manager.load(fixture.sceneB));
            CHECK(fixture.scene().contains(kept));
            CONJURE_REQUIRE_OK(manager.load(fixture.sceneA));
            CHECK_FALSE(fixture.scene().contains(kept));
        }
        CHECK(called);
        CHECK_FALSE(fixture.scene().contains(other));
    }

    TEST_CASE("scene_manager - a failed replacement preserves marks and a reload remaps the incoming tree") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneA));
        const ecs::entity root = fixture.scene().find_guid(test_uuid(10));
        const ecs::entity child = fixture.scene().find_guid(test_uuid(11));
        const ecs::entity authored = fixture.base.create("discard");
        const core::result<ecs::entity> raw = fixture.base.world.create_entity();
        CONJURE_REQUIRE_OK(raw);
        REQUIRE(manager.keep(root));
        core::vfs::memory_file_system files = {};
        CHECK_FALSE(manager.load_file(files, "absent.scene.json").has_value());
        CHECK(fixture.scene().contains(authored));
        CHECK(fixture.scene().contains(root));
        testing::log_capture logs = {};
        const core::result<scene::scene_id> again = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(again);
        CHECK(logs.contains(core::log_level::WARN, "2 guid collision(s)"));
        CHECK_FALSE(fixture.scene().contains(authored));
        CHECK_FALSE(fixture.scene().contains(raw.value()));
        CHECK(fixture.scene().find_guid(test_uuid(10)) == root);
        CHECK(fixture.scene().tree().parent_of(child) == root);
        const std::optional<scene::loaded_scene_info> incoming = manager.info(again.value());
        REQUIRE(incoming.has_value());
        REQUIRE(incoming->roots.size() == 2);
        const ecs::entity copy = incoming->roots[0];
        CHECK(copy != root);
        REQUIRE(fixture.scene().tree().children_of(copy).size() == 1);
        const ecs::entity copyChild = fixture.scene().tree().children_of(copy)[0];
        CHECK(copyChild != child);
        CHECK(fixture.scene().tree().parent_of(copyChild) == copy);
        CONJURE_CHECK_OK(fixture.scene().validate());
        REQUIRE(manager.keep(root, false));
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneB));
        CHECK_FALSE(fixture.scene().contains(root));
        CHECK_FALSE(fixture.scene().contains(child));
    }

    TEST_CASE("scene_manager - parenting and ending a Play session forget kept roots") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity root = fixture.base.create("kept");
        REQUIRE(manager.keep(root));
        SUBCASE("parenting then detaching does not reinstate the mark") {
            const ecs::entity parent = fixture.base.create("parent");
            CONJURE_REQUIRE_OK(fixture.scene().set_parent(root, parent));
            CONJURE_REQUIRE_OK(fixture.scene().set_parent(root, ecs::NULL_ENTITY));
        }
        SUBCASE("restoring edit records cancels the Play mark") {
            manager.restore_records(manager.capture_records());
        }
        SUBCASE("shutdown clears even a kept root") {
            manager.unload_all();
            CHECK_FALSE(fixture.scene().contains(root));
        }
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneB));
        CHECK_FALSE(fixture.scene().contains(root));
    }

    TEST_CASE("scene_manager - load replace sets settings and roots") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity authored = fixture.base.create("authored");
        std::vector<scene::scene_id> loadedEvents = {};
        const core::event_subscription subscription = manager.on_loaded().subscribe([&](scene::scene_id id) {
            loadedEvents.push_back(id);
        });

        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        const scene::scene_id id = loaded.value();
        CHECK(id.is_valid());
        CHECK_FALSE(id == scene::SCENE_ID_AUTHORED);
        CHECK(manager.is_loaded(id));
        CHECK(manager.find_loaded(fixture.sceneA) == std::optional<scene::scene_id>(id));
        CHECK(loadedEvents == std::vector<scene::scene_id>{id});
        // Replace drops the authored entity, takes the settings and the name.
        CHECK_FALSE(fixture.scene().contains(authored));
        CHECK(fixture.scene().name() == "alpha");
        CHECK(fixture.scene().settings().root()["ambient"].as_f64() == doctest::Approx(0.5));
        REQUIRE(fixture.scene().roots().size() == 2);
        CHECK(fixture.scene().name_of(fixture.scene().roots()[0].entity).view() == "a0");
        CHECK(fixture.scene().roots()[0].owner == id);
        CHECK(fixture.scene().roots()[1].owner == id);
        CHECK(fixture.scene().guid_of(fixture.scene().roots()[0].entity).value() == test_uuid(10));
        const std::optional<scene::loaded_scene_info> info = manager.info(id);
        REQUIRE(info.has_value());
        CHECK(info->asset == fixture.sceneA);
        CHECK(info->name == "alpha");
        CHECK(info->roots.size() == 2);
        CHECK(manager.loaded_scenes().size() == 1);
        // The blob the scene references is resident (dependency of the scene asset) and bound.
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::LOADED);
        const test_asset_holder *holder = fixture.base.world.get<test_asset_holder>(fixture.scene().roots()[0].entity);
        REQUIRE(holder != nullptr);
        CHECK(holder->asset.is_bound());
        CHECK(CONJURE_REQUIRE_NOT_NULL(holder->asset.get()).bytes.size() == 4);

        // A second REPLACE unloads the first.
        const core::result<scene::scene_id> replaced = manager.load(fixture.sceneB, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(replaced);
        CHECK_FALSE(manager.is_loaded(id));
        CHECK(manager.is_loaded(replaced.value()));
        CHECK(fixture.scene().name() == "beta");
        CHECK(fixture.scene().roots().size() == 3);
        CHECK(fixture.base.world.entity_count() == 6);
        CHECK(manager.loaded_scenes().size() == 1);
        CONJURE_CHECK_ERROR(manager.load(test_uuid(999)), scene_error::LOAD_FAILED);
        CONJURE_CHECK_ERROR(manager.load(fixture.blob), scene_error::LOAD_FAILED);
        fixture.base.step();
    }

    TEST_CASE("scene_manager - additive load keeps existing entities") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity authored = fixture.base.create("authored");
        fixture.scene().set_name("hand made");
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);
        CHECK(fixture.scene().contains(authored));
        CHECK(fixture.scene().name() == "hand made");
        CHECK(fixture.scene().settings().root().size() == 0);
        REQUIRE(fixture.scene().roots().size() == 6);
        CHECK(fixture.scene().roots()[0].owner == scene::SCENE_ID_AUTHORED);
        CHECK(fixture.scene().roots()[1].owner == first.value());
        CHECK(fixture.scene().roots()[3].owner == second.value());
        CHECK(manager.loaded_scenes().size() == 2);
        CHECK(manager.loaded_scenes()[0].id == first.value());
        CHECK(manager.loaded_scenes()[1].id == second.value());
        CHECK(fixture.base.world.entity_count() == 11);
        fixture.base.step();
    }

    TEST_CASE("scene_manager - additive guid conflict regenerates with one WARN") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(first);
        testing::log_capture logs = {};
        const core::result<scene::scene_id> again = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(again);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "4 guid collision(s)"));
        CHECK(fixture.scene().roots().size() == 4);
        CHECK(fixture.scene().guids().size() == 8);
        CHECK(fixture.scene().find_guid(test_uuid(10)).is_null() == false);
        CHECK(manager.find_loaded(fixture.sceneA) == std::optional<scene::scene_id>(first.value()));
        CHECK(manager.loaded_scenes().size() == 2);
        fixture.base.step();
    }

    TEST_CASE("scene_manager - request_load applies at apply_pending_loads when complete [parallel]") {
        for (const u32 workers : {0u, 4u}) {
            CAPTURE(workers);
            core::jobs::job_system jobs = {};
            core::jobs::job_system_desc desc = {};
            desc.workerCount = workers;
            REQUIRE(jobs.start(desc).has_value());
            {
                manager_fixture fixture = {};
                scene::scene_manager &manager = fixture.manager();
                const scene::load_request_id request = manager.request_load(fixture.sceneA, scene::load_mode::ADDITIVE);
                CHECK(request.is_valid());
                CHECK(manager.pending_count() == 1);
                CHECK(manager.is_load_pending(fixture.sceneA));
                CHECK_FALSE(manager.is_load_pending(fixture.sceneB));
                // Nothing is applied before the asset is resident.
                manager.apply_pending_loads();
                CHECK(manager.pending_count() == 1);
                CHECK(fixture.scene().roots().empty());
                fixture.base.assets.flush();
                // The FRAME_BEGIN system applies it.
                fixture.base.step();
                CHECK(manager.pending_count() == 0);
                CHECK_FALSE(manager.is_load_pending(fixture.sceneA));
                CHECK(fixture.scene().roots().size() == 2);
                CHECK(manager.find_loaded(fixture.sceneA).has_value());
                CHECK(fixture.scene().name().empty());
            }
            jobs.stop();
        }
    }

    TEST_CASE("scene_manager - a tracked retry can only answer for its own generation") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        const auto old = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(old);
        const auto retry = manager.request_tracked_load(fixture.sceneA);
        CHECK(manager.is_loaded(*old));
        CHECK_FALSE(manager.load_result(retry).has_value());
        manager.apply_pending_loads();
        const auto answer = manager.load_result(retry);
        REQUIRE(answer.has_value());
        CONJURE_REQUIRE_OK(*answer);
        CHECK(answer->value().index == old->index);
        CHECK(answer->value().generation != old->generation);
        CHECK(manager.is_loaded(answer->value()));
        CHECK_FALSE(manager.is_loaded(*old));
        manager.forget_load_result(retry);
        const auto released = manager.load_result(retry);
        REQUIRE(released.has_value());
        CONJURE_CHECK_ERROR(*released, scene_error::SCENE_NOT_LOADED);
        CHECK(manager.is_loaded(answer->value()));
    }

    TEST_CASE("scene_manager - tracked requests distinguish waiting, replacement and additive unload") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        const auto first = manager.request_tracked_load(fixture.sceneA);
        const auto second = manager.request_tracked_load(fixture.sceneB);
        const auto extra = manager.request_tracked_load(fixture.sceneA, scene::load_mode::ADDITIVE);
        manager.apply_pending_loads();
        CHECK_FALSE(manager.load_result(first).has_value());
        CHECK_FALSE(manager.load_result(second).has_value());
        fixture.base.assets.flush();
        CHECK_FALSE(manager.load_result(first).has_value());
        manager.apply_pending_loads();
        const auto replaced = manager.load_result(first);
        const auto current = manager.load_result(second);
        const auto added = manager.load_result(extra);
        REQUIRE(replaced.has_value());
        REQUIRE(current.has_value());
        REQUIRE(added.has_value());
        CONJURE_CHECK_ERROR(*replaced, scene_error::SCENE_NOT_LOADED);
        CONJURE_REQUIRE_OK(*current);
        CONJURE_REQUIRE_OK(*added);
        const auto loaded = manager.loaded_scenes();
        REQUIRE(loaded.size() == 2);
        CHECK(loaded[0].id == current->value());
        CHECK(loaded[0].asset == fixture.sceneB);
        CHECK(loaded[1].id == added->value());
        CHECK(loaded[1].asset == fixture.sceneA);
        manager.request_unload(added->value());
        manager.apply_pending_loads();
        const auto retired = manager.load_result(extra);
        REQUIRE(retired.has_value());
        CONJURE_CHECK_ERROR(*retired, scene_error::SCENE_NOT_LOADED);
        CHECK(manager.is_loaded(current->value()));
    }

    TEST_CASE("scene_manager - load messages name the scene when known and never display a bare asset id") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        testing::log_capture logs = {};
        logs.allow_errors();
        const auto next = manager.request_tracked_load(fixture.sceneB);
        CHECK(manager.load_error_text(next).empty());
        const auto missing = test_uuid(995);
        const auto unnamed = manager.request_tracked_load(missing);
        const auto byId = manager.request_tracked_load(missing, scene::load_mode::ADDITIVE, missing.to_string());
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        const auto loaded = manager.load_result(next);
        REQUIRE(loaded.has_value());
        CONJURE_REQUIRE_OK(*loaded);
        CHECK(manager.load_error_text(next).empty());
        CONJURE_REQUIRE_OK(manager.unload(loaded->value()));
        CHECK(manager.load_error_text(next) == "The game closed 'beta' before it was ready. Try loading it again.");
        CHECK(manager.load_error_text(unnamed) == "Could not open the level. Check the scene file and try again.");
        CHECK(manager.load_error_text(byId) == manager.load_error_text(unnamed));
        CHECK(logs.contains(core::log_level::ERR, "scene asset " + missing.to_string() + " failed to load:"));
    }

    TEST_CASE("scene_manager - tracked failures keep separate reasons and preserve the current level") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        const auto active = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(active);
        testing::log_capture logs = {};
        logs.allow_errors();
        add_scene_blob(fixture.base, fixture.sceneB, "{", {});
        const auto missing = manager.request_tracked_load(test_uuid(993));
        const auto broken = manager.request_tracked_load(fixture.sceneB);
        const auto other = manager.request_tracked_load(fixture.blob);
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        const auto check = [&](scene::load_request_id id, const assets::asset_id &asset) {
            const auto result = manager.load_result(id);
            REQUIRE(result.has_value());
            REQUIRE_FALSE(result->has_value());
            CHECK(result->get_error().is(scene_error::LOAD_FAILED));
            CHECK(result->get_error().message().find(asset.to_string()) != std::string::npos);
        };
        check(other, fixture.blob);
        check(missing, test_uuid(993));
        check(broken, fixture.sceneB);
        CHECK(manager.is_loaded(*active));
        CHECK(fixture.scene().name() == "alpha");
        CHECK(fixture.scene().roots().size() == 2);
    }

    TEST_CASE("scene_manager - a tracked load reports an unload during application to the failure listener") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        testing::log_capture logs = {};
        logs.allow_errors();
        const auto request = manager.request_tracked_load(fixture.sceneA, scene::load_mode::ADDITIVE);
        bool dropped = false;
        const auto change = fixture.scene().on_structure_changed().subscribe([&]() {
            if (!dropped) {
                dropped = true;
                manager.unload_all();
            }
        });
        bool notified = false;
        const auto failed = manager.on_load_failed().subscribe([&](auto id, const core::error &error) {
            notified = true;
            CHECK(id == request);
            const auto answer = manager.load_result(id);
            REQUIRE(answer.has_value());
            REQUIRE_FALSE(answer->has_value());
            CHECK(answer->get_error().is(scene_error::SCENE_NOT_LOADED));
            CHECK(answer->get_error().message() == error.message());
        });
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        CHECK(notified);
    }

    TEST_CASE("scene_manager - a missing prefab does not hide a tracked scene's saved objects") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        const auto missing = test_uuid(994);
        const auto root = fixture.base.create("door");
        const scene::prefab_instance instance{assets::asset_ref<scene::prefab_asset>(missing)};
        CONJURE_REQUIRE_OK(fixture.base.world.add<scene::prefab_instance>(root, instance));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(fixture.scene(), out));
        add_scene_blob(fixture.base, fixture.sceneB, out.finish(), {missing});
        testing::log_capture logs = {};
        logs.allow_errors();
        const auto request = manager.request_tracked_load(fixture.sceneB);
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        const auto answer = manager.load_result(request);
        REQUIRE(answer.has_value());
        CONJURE_REQUIRE_OK(*answer);
        CHECK(logs.contains(core::log_level::WARN, missing.to_string()));
        REQUIRE(fixture.scene().roots().size() == 1);
        const auto door = fixture.scene().roots().front().entity;
        CHECK(door != root);
        CHECK(fixture.scene().name_of(door).view() == "door");
        CHECK(fixture.scene().root_owner(door) == answer->value());
    }

    TEST_CASE("scene_manager - restoring Play discards both outstanding and uncollected answers") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        const auto arrived = manager.request_tracked_load(fixture.sceneA);
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        const auto waiting = manager.request_tracked_load(fixture.sceneB);
        manager.restore_records(manager.capture_records());
        for (const auto id : {arrived, waiting}) {
            const auto answer = manager.load_result(id);
            REQUIRE(answer.has_value());
            CONJURE_CHECK_ERROR(*answer, scene_error::SCENE_NOT_LOADED);
        }
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        CHECK(fixture.scene().name() == "alpha");
    }

    TEST_CASE("scene_manager - requests apply in order") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        std::vector<scene::scene_id> loadedEvents = {};
        const core::event_subscription subscription = manager.on_loaded().subscribe([&](scene::scene_id id) {
            loadedEvents.push_back(id);
        });
        const scene::load_request_id firstRequest = manager.request_load(fixture.sceneB, scene::load_mode::ADDITIVE);
        const scene::load_request_id secondRequest = manager.request_load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CHECK_FALSE(firstRequest == secondRequest);
        CHECK(manager.pending_count() == 2);
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        CHECK(manager.pending_count() == 0);
        REQUIRE(loadedEvents.size() == 2);
        const std::vector<scene::loaded_scene_info> scenes = manager.loaded_scenes();
        REQUIRE(scenes.size() == 2);
        CHECK(scenes[0].asset == fixture.sceneB);
        CHECK(scenes[1].asset == fixture.sceneA);
        CHECK(scenes[0].id == loadedEvents[0]);
        REQUIRE(fixture.scene().roots().size() == 5);
        CHECK(fixture.scene().name_of(fixture.scene().roots()[0].entity).view() == "b0");
        CHECK(fixture.scene().name_of(fixture.scene().roots()[3].entity).view() == "a0");
        fixture.base.step();
    }

    TEST_CASE("regression - #268 a scene load requested inside a frame applies at a later frame begin without a "
              "hitch WARN") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        testing::log_capture logs = {};
        // C# Scene.Load reaches request_load; the load runs on the asynchronous pipeline, never load_blocking.
        fixture.base.assets.begin_frame(1);
        const scene::load_request_id request = manager.request_load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CHECK(request.is_valid());
        fixture.base.assets.end_frame();
        fixture.base.assets.begin_frame(2);
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        CHECK(manager.pending_count() == 0);
        CHECK(manager.loaded_scenes().size() == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
        // The frame does report a blocking load, so the silence above is the request path's.
        CONJURE_REQUIRE_OK(fixture.base.assets.load_blocking(fixture.blob));
        CHECK(logs.count(core::log_level::WARN) == 1);
        fixture.base.assets.end_frame();
    }

    TEST_CASE("scene_manager - failed asset drops request and fires on_load_failed") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        std::vector<scene::load_request_id> failures = {};
        std::vector<std::string> messages = {};
        const core::event_subscription subscription =
          manager.on_load_failed().subscribe([&](scene::load_request_id id, const core::error &failure) {
              failures.push_back(id);
              messages.push_back(failure.to_string());
          });
        testing::log_capture logs = {};
        logs.allow_errors();
        const scene::load_request_id missing = manager.request_load(test_uuid(998), scene::load_mode::ADDITIVE);
        const scene::load_request_id good = manager.request_load(fixture.sceneA, scene::load_mode::ADDITIVE);
        // An asset of the wrong type is not a scene either.
        const scene::load_request_id wrongType = manager.request_load(fixture.blob, scene::load_mode::ADDITIVE);
        fixture.base.assets.flush();
        manager.apply_pending_loads();
        CHECK(manager.pending_count() == 0);
        REQUIRE(failures.size() == 2);
        CHECK(failures[0] == missing);
        CHECK(failures[1] == wrongType);
        CHECK(messages[0].find("LOAD_FAILED") != std::string::npos);
        // Two failures of ours plus the assets module's own type-mismatch report.
        CHECK(logs.count(core::log_level::ERR) >= 2);
        CHECK(manager.find_loaded(fixture.sceneA).has_value());
        CHECK(fixture.scene().roots().size() == 2);
        CONJURE_UNUSED(good);
        fixture.base.step();
    }

    TEST_CASE("regression - #376 a scene stripped by a module change cannot replace or join the open scene") {
        manager_fixture fixture = {};
        auto &manager = fixture.manager();
        auto &assetManager = fixture.base.assets;
        const auto label = fixture.base.registry.register_component<scene_reload_label>();
        CONJURE_REQUIRE_OK(label);
        const ecs::entity source = fixture.base.create("source");
        CONJURE_REQUIRE_OK(fixture.base.world.add<scene_reload_label>(source, {"saved by the module"}));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(fixture.scene(), out));
        const std::string original = out.finish();
        add_scene_blob(fixture.base, fixture.sceneB, original, {});

        const auto active = manager.load(fixture.sceneA);
        CONJURE_REQUIRE_OK(active);
        const ecs::entity authored = fixture.base.create("unsaved");
        const auto held = assetManager.load_blocking(fixture.sceneB);
        CONJURE_REQUIRE_OK(held);
        const std::array<u16, 1> ids = {label.value().value};
        CHECK(assetManager.release_component_values(ids, assets::component_release_reason::MODULE_CHANGE) == 1);
        add_scene_blob(fixture.base, fixture.sceneB, "{", {});

        const auto checkFailure = [&](const core::error &failure) {
            CHECK(failure.is(scene_error::LOAD_FAILED));
            CHECK(failure.message().find(fixture.sceneB.to_string()) != std::string::npos);
            CHECK(failure.message().find("code module changed") != std::string::npos);
            CHECK(failure.message().find("Repair or rebuild the module, then open the scene again.") !=
              std::string::npos);
        };
        const auto checkQueued = [&](scene::load_mode mode) {
            testing::log_capture logs = {};
            logs.allow_errors();
            const auto request = manager.request_load(fixture.sceneB, mode);
            u32 failures = 0;
            const core::event_subscription subscription =
              manager.on_load_failed().subscribe([&](scene::load_request_id id, const core::error &failure) {
                  ++failures;
                  CHECK(id == request);
                  CHECK_FALSE(manager.is_load_pending(fixture.sceneB));
                  checkFailure(failure);
              });
            manager.apply_pending_loads();
            CHECK(manager.is_load_pending(fixture.sceneB));
            CHECK(failures == 0);
            assetManager.flush();
            manager.apply_pending_loads();
            manager.apply_pending_loads();
            CHECK(failures == 1);
            CHECK(logs.contains(core::log_level::ERR, fixture.sceneB.to_string()));
            CHECK_FALSE(manager.is_load_pending(fixture.sceneB));
        };
        SUBCASE("blocking load at startup or after the reread failed") {
            const auto first = manager.load(fixture.sceneB);
            REQUIRE_FALSE(first.has_value());
            checkFailure(first.get_error());
            // The failed reread leaves the previous, incomplete payload resident and reports LOADED.
            const auto retry = manager.load(fixture.sceneB);
            REQUIRE_FALSE(retry.has_value());
            checkFailure(retry.get_error());
        }
        SUBCASE("queued replacement") {
            checkQueued(scene::load_mode::REPLACE);
        }
        SUBCASE("queued addition") {
            checkQueued(scene::load_mode::ADDITIVE);
        }
        CHECK(held.value().state() == assets::asset_state::LOADED);
        CHECK(manager.is_loaded(active.value()));
        CHECK_FALSE(manager.find_loaded(fixture.sceneB).has_value());
        CHECK(fixture.scene().contains(authored));
        CHECK(fixture.scene().name() == "alpha");
        CHECK(fixture.scene().settings().root()["ambient"].as_f64() == doctest::Approx(0.5));
        CHECK(fixture.scene().roots().size() == 3);

        add_scene_blob(fixture.base, fixture.sceneB, original, {});
        assetManager.reload(fixture.sceneB);
        assetManager.flush();
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneB));
        REQUIRE(fixture.scene().roots().size() == 1);
        const ecs::entity restored = fixture.scene().roots().front().entity;
        const auto &loaded = CONJURE_REQUIRE_NOT_NULL(fixture.base.world.get<scene_reload_label>(restored));
        CHECK(loaded.text == "saved by the module");
    }

    TEST_CASE("regression - code sweep F627 request_load replaces by default, as load and load_file do") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity authored = fixture.base.create("authored");
        const core::result<scene::scene_id> earlier = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(earlier);
        REQUIRE(fixture.scene().roots().size() == 3);
        std::optional<scene::scene_id> loaded = std::nullopt;

        SUBCASE("request_load") {
            const scene::load_request_id request = manager.request_load(fixture.sceneB);
            REQUIRE(request.is_valid());
            fixture.base.assets.flush();
            manager.apply_pending_loads();
            CHECK(manager.pending_count() == 0);
            loaded = manager.find_loaded(fixture.sceneB);
        }
        SUBCASE("load") {
            const core::result<scene::scene_id> result = manager.load(fixture.sceneB);
            CONJURE_REQUIRE_OK(result);
            loaded = result.value();
        }
        SUBCASE("load_file") {
            core::vfs::memory_file_system fs = {};
            const std::string text = make_scene_text("beta", "b", 3, 20, fixture.blob, "{\"ambient\":0.9}");
            CONJURE_REQUIRE_OK(fs.write_text_file("scenes/beta.scene.json", text));
            const core::result<scene::scene_id> result = manager.load_file(fs, "scenes/beta.scene.json");
            CONJURE_REQUIRE_OK(result);
            loaded = result.value();
        }

        // The earlier scene and the authored entity are gone; the new scene's name and settings apply.
        REQUIRE(loaded.has_value());
        CHECK(manager.is_loaded(*loaded));
        CHECK_FALSE(manager.is_loaded(earlier.value()));
        CHECK(manager.loaded_scenes().size() == 1);
        CHECK_FALSE(fixture.scene().contains(authored));
        CHECK(fixture.scene().name() == "beta");
        CHECK(fixture.scene().settings().root()["ambient"].as_f64() == doctest::Approx(0.9));
        CHECK(fixture.scene().roots().size() == 3);
        CHECK(fixture.base.world.entity_count() == 6);
        fixture.base.step();
    }

    TEST_CASE("scene_manager - request_load with ADDITIVE keeps the loaded scenes and the authored entities") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> earlier = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(earlier);
        // Made after the REPLACE load, which would have dropped it.
        const ecs::entity authored = fixture.base.create("authored");

        const scene::load_request_id request = manager.request_load(fixture.sceneB, scene::load_mode::ADDITIVE);
        REQUIRE(request.is_valid());
        fixture.base.assets.flush();
        manager.apply_pending_loads();

        CHECK(manager.pending_count() == 0);
        CHECK(manager.is_loaded(earlier.value()));
        REQUIRE(manager.find_loaded(fixture.sceneB).has_value());
        CHECK(manager.loaded_scenes().size() == 2);
        CHECK(fixture.scene().contains(authored));
        CHECK(fixture.scene().name() == "alpha");
        CHECK(fixture.scene().settings().root()["ambient"].as_f64() == doctest::Approx(0.5));
        CHECK(fixture.scene().roots().size() == 6);
        fixture.base.step();
    }

    TEST_CASE("scene_manager - unload destroys only that scene") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity authored = fixture.base.create("authored");
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);
        CHECK(fixture.base.world.entity_count() == 11);
        CONJURE_REQUIRE_OK(manager.unload(first.value()));
        CHECK_FALSE(manager.is_loaded(first.value()));
        CHECK(manager.is_loaded(second.value()));
        CHECK(fixture.base.world.entity_count() == 7);
        CHECK(fixture.scene().contains(authored));
        REQUIRE(fixture.scene().roots().size() == 4);
        CHECK(fixture.scene().name_of(fixture.scene().roots()[1].entity).view() == "b0");
        CHECK(manager.loaded_scenes().size() == 1);
        CONJURE_CHECK_ERROR(manager.unload(first.value()), scene_error::SCENE_NOT_LOADED);
        CONJURE_CHECK_ERROR(manager.unload(scene::scene_id{}), scene_error::SCENE_NOT_LOADED);
        // request_unload applies at the next FRAME_BEGIN; unknown ids are ignored.
        manager.request_unload(second.value());
        manager.request_unload(first.value());
        CHECK(manager.is_loaded(second.value()));
        fixture.base.step();
        CHECK_FALSE(manager.is_loaded(second.value()));
        CHECK(fixture.base.world.entity_count() == 1);
        CHECK(manager.loaded_scenes().empty());
    }

    TEST_CASE("scene_manager - on_before_unload fires before entities die with roots span") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneB, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        std::vector<std::string> order = {};
        std::vector<ecs::entity> seenRoots = {};
        const core::event_subscription before =
          manager.on_before_unload().subscribe([&](scene::scene_id id, std::span<const ecs::entity> roots) {
              CHECK(id == loaded.value());
              order.push_back("before_unload");
              for (const ecs::entity root : roots) {
                  CHECK(fixture.scene().contains(root));
                  seenRoots.push_back(root);
              }
          });
        const ecs::observer_id destroyed = fixture.base.world.observe_destroyed(
          [&](ecs::world &, ecs::entity, ecs::command_buffer &) {
              if (order.empty() || order.back() != "destroyed") {
                  order.push_back("destroyed");
              }
          });
        const u32 residentBefore = fixture.base.assets.stats().loaded;
        CHECK(residentBefore == 2);
        CONJURE_REQUIRE_OK(manager.unload(loaded.value()));
        fixture.base.world.unobserve(destroyed);
        REQUIRE(order.size() == 2);
        CHECK(order[0] == "before_unload");
        CHECK(order[1] == "destroyed");
        CHECK(seenRoots.size() == 3);
        CHECK(fixture.base.world.entity_count() == 0);
        // collect() ran after the handles dropped: the scene asset and its dependency are gone.
        CHECK(fixture.base.assets.stats().loaded == 0);
        CHECK(fixture.base.assets.state_of(fixture.sceneB) == assets::asset_state::UNLOADED);
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("scene_manager - unload_all reverse order then clear") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity authored = fixture.base.create("authored");
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);
        std::vector<scene::scene_id> order = {};
        const core::event_subscription subscription =
          manager.on_before_unload().subscribe([&](scene::scene_id id, std::span<const ecs::entity>) {
              order.push_back(id);
          });
        manager.unload_all();
        // The authored entity left over after the records gets the event too, as SCENE_ID_AUTHORED.
        CHECK(order == std::vector<scene::scene_id>{second.value(), first.value(), scene::SCENE_ID_AUTHORED});
        CHECK(manager.loaded_scenes().empty());
        CHECK_FALSE(fixture.scene().contains(authored));
        CHECK(fixture.base.world.entity_count() == 0);
        CHECK(fixture.scene().roots().empty());
        CHECK(fixture.base.assets.stats().loaded == 0);
        // The manager keeps working afterwards.
        CONJURE_REQUIRE_OK(manager.load(fixture.sceneA));
        CHECK(fixture.scene().roots().size() == 2);
    }

    TEST_CASE("scene_manager - unload_all fires on_before_unload for authored entities") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const ecs::entity authored = fixture.base.create("authored");
        const ecs::entity child = fixture.base.create("child", authored);
        std::vector<scene::scene_id> ids = {};
        std::vector<ecs::entity> seenRoots = {};
        const core::event_subscription subscription =
          manager.on_before_unload().subscribe([&](scene::scene_id id, std::span<const ecs::entity> roots) {
              ids.push_back(id);
              for (const ecs::entity root : roots) {
                  // Still alive: handlers (scripting's destroy_all) run before the clear.
                  CHECK(fixture.scene().contains(root));
                  seenRoots.push_back(root);
              }
          });

        // No record is loaded: the authored content alone gets the event before it dies.
        manager.unload_all();
        CHECK(ids == std::vector<scene::scene_id>{scene::SCENE_ID_AUTHORED});
        CHECK(seenRoots == std::vector<ecs::entity>{authored});
        CHECK_FALSE(fixture.scene().contains(authored));
        CHECK_FALSE(fixture.scene().contains(child));
        CHECK(fixture.base.world.entity_count() == 0);

        // An empty world has nothing to announce.
        manager.unload_all();
        CHECK(ids.size() == 1);
    }

    TEST_CASE("scene_manager - unload_leaves_nothing_alive counts the whole world, not the loaded records") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        std::vector<scene::scene_id> ids = {};
        std::vector<bool> answers = {};
        std::vector<std::vector<ecs::entity>> collected = {};
        std::vector<std::vector<ecs::entity>> told = {};
        const core::event_subscription subscription =
          manager.on_before_unload().subscribe([&](scene::scene_id id, std::span<const ecs::entity> roots) {
              // A stale entry shows that the query clears the list before it collects.
              std::vector<ecs::entity> unloading = {ecs::NULL_ENTITY};
              ids.push_back(id);
              answers.push_back(manager.unload_leaves_nothing_alive(id, roots, unloading));
              collected.push_back(unloading);
              told.emplace_back(roots.begin(), roots.end());
          });
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);

        SUBCASE("an additive unload leaves the other scene alive; the last one leaves nothing") {
            CONJURE_REQUIRE_OK(manager.unload(first.value()));
            CONJURE_REQUIRE_OK(manager.unload(second.value()));
            REQUIRE(answers.size() == 2);
            CHECK_FALSE(answers[0]);
            CHECK(answers[1]);
            // Each root, then its child: the subtrees of exactly the roots the event named.
            REQUIRE(told[0].size() == 2);
            REQUIRE(collected[0].size() == 4);
            CHECK(collected[0][0] == told[0][0]);
            CHECK(collected[0][2] == told[0][1]);
            CHECK(collected[1].size() == 6);
        }
        SUBCASE("an entity that belongs to no record survives the last record's unload") {
            const ecs::entity spawned = fixture.base.create("spawned");
            CONJURE_REQUIRE_OK(manager.unload(first.value()));
            CONJURE_REQUIRE_OK(manager.unload(second.value()));
            REQUIRE(answers.size() == 2);
            CHECK_FALSE(answers[0]);
            CHECK_FALSE(answers[1]);
            CHECK(collected[1].size() == 6);
            CHECK(fixture.scene().contains(spawned));
            // unload_all's final pass over what is left is SCENE_ID_AUTHORED: nothing survives its clear(), and
            // nothing is collected.
            manager.unload_all();
            REQUIRE(answers.size() == 3);
            CHECK(ids[2] == scene::SCENE_ID_AUTHORED);
            CHECK(told[2] == std::vector<ecs::entity>{spawned});
            CHECK(answers[2]);
            CHECK(collected[2].empty());
        }
    }

    TEST_CASE("regression - unload survives an on_before_unload handler that loads a scene") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        // A one-shot handler loading another scene: the record list grows (and moves) under unload.
        std::optional<scene::scene_id> second = std::nullopt;
        bool fired = false;
        const core::event_subscription subscription =
          manager.on_before_unload().subscribe([&](scene::scene_id, std::span<const ecs::entity>) {
              if (fired) {
                  return;
              }
              fired = true;
              const core::result<scene::scene_id> loaded = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
              CHECK(loaded.has_value());
              if (loaded.has_value()) {
                  second = loaded.value();
              }
          });

        CONJURE_REQUIRE_OK(manager.unload(first.value()));
        REQUIRE(second.has_value());
        CHECK_FALSE(manager.is_loaded(first.value()));
        CHECK(manager.is_loaded(*second));
        CHECK(manager.loaded_scenes().size() == 1);
        // Scene a's two roots and their children are gone; scene b's three pairs remain.
        CHECK(fixture.base.world.entity_count() == 6);
        CHECK(fixture.scene().roots().size() == 3);
    }

    TEST_CASE("regression - a load survives an on_structure_changed handler that loads a scene") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        core::vfs::memory_file_system fs = {};
        const std::string text = make_scene_text("filed", "f", 2, 30, fixture.blob, "{}");
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/filed.scene.json", text));
        // A one-shot handler loading another scene while the file's entities are being linked in.
        std::optional<scene::scene_id> nested = std::nullopt;
        bool fired = false;
        const core::event_subscription subscription = fixture.scene().on_structure_changed().subscribe([&]() {
            if (fired) {
                return;
            }
            fired = true;
            const core::result<scene::scene_id> loaded = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
            CHECK(loaded.has_value());
            if (loaded.has_value()) {
                nested = loaded.value();
            }
        });

        const core::result<scene::scene_id> filed =
          manager.load_file(fs, "scenes/filed.scene.json", scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(filed);
        REQUIRE(nested.has_value());
        CHECK(manager.is_loaded(filed.value()));
        CHECK(manager.is_loaded(*nested));
        const std::optional<scene::loaded_scene_info> info = manager.info(filed.value());
        REQUIRE(info.has_value());
        CHECK(info->path == "scenes/filed.scene.json");
        CHECK(info->roots.size() == 2);
        CHECK(manager.loaded_scenes().size() == 2);
        // Unloading the file's scene leaves scene b's three pairs alone.
        CONJURE_REQUIRE_OK(manager.unload(filed.value()));
        CHECK(manager.is_loaded(*nested));
        CHECK(fixture.base.world.entity_count() == 6);
    }

    TEST_CASE("regression - a load unloaded by an on_structure_changed handler spares the slot's new scene") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        core::vfs::memory_file_system fs = {};
        const std::string text = make_scene_text("filed", "f", 2, 30, fixture.blob, "{}");
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/filed.scene.json", text));
        std::vector<scene::scene_id> loadedEvents = {};
        const core::event_subscription loadedSubscription = manager.on_loaded().subscribe([&](scene::scene_id id) {
            loadedEvents.push_back(id);
        });
        // A one-shot handler that unloads everything, the file's scene in flight included, then loads scene b,
        // which takes over the file scene's freed record slot.
        std::optional<scene::scene_id> nested = std::nullopt;
        bool fired = false;
        const core::event_subscription subscription = fixture.scene().on_structure_changed().subscribe([&]() {
            if (fired) {
                return;
            }
            fired = true;
            manager.unload_all();
            const core::result<scene::scene_id> loaded = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
            CHECK(loaded.has_value());
            if (loaded.has_value()) {
                nested = loaded.value();
            }
        });

        CONJURE_CHECK_ERROR(
          manager.load_file(fs, "scenes/filed.scene.json", scene::load_mode::ADDITIVE),
          scene_error::SCENE_NOT_LOADED
        );
        REQUIRE(nested.has_value());
        CHECK(nested->index == 0);
        CHECK(manager.is_loaded(*nested));
        // The file's load neither announced itself nor took over scene b's record.
        CHECK(loadedEvents == std::vector<scene::scene_id>{*nested});
        const std::vector<scene::loaded_scene_info> scenes = manager.loaded_scenes();
        REQUIRE(scenes.size() == 1);
        CHECK(scenes.front().id == *nested);
        CHECK(scenes.front().path.empty());
        CHECK(scenes.front().roots.size() == 3);
        CHECK(fixture.base.world.entity_count() == 6);
        CONJURE_REQUIRE_OK(manager.unload(*nested));
        CHECK(manager.loaded_scenes().empty());
        CHECK(fixture.base.world.entity_count() == 0);
    }

    TEST_CASE("regression - unload_all retires a scene an on_before_unload handler loads") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        // Loads scene b once, from the first event that names 'trigger'.
        scene::scene_id trigger = {};
        std::optional<scene::scene_id> late = std::nullopt;
        const core::event_subscription subscription =
          manager.on_before_unload().subscribe([&](scene::scene_id id, std::span<const ecs::entity>) {
              if (late.has_value() || !(id == trigger)) {
                  return;
              }
              const core::result<scene::scene_id> loaded = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
              CHECK(loaded.has_value());
              if (loaded.has_value()) {
                  late = loaded.value();
              }
          });

        SUBCASE("loaded while a record unloads") {
            const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
            CONJURE_REQUIRE_OK(first);
            trigger = first.value();
        }
        SUBCASE("loaded while the authored content unloads") {
            const ecs::entity authored = fixture.base.create("authored");
            REQUIRE(fixture.scene().contains(authored));
            trigger = scene::SCENE_ID_AUTHORED;
        }

        manager.unload_all();
        REQUIRE(late.has_value());
        CHECK_FALSE(manager.is_loaded(*late));
        CHECK(manager.loaded_scenes().empty());
        CHECK_FALSE(manager.find_loaded(fixture.sceneB).has_value());
        CHECK(fixture.scene().roots().empty());
        CHECK(fixture.base.world.entity_count() == 0);

        // The manager stays usable: scene b loads again into a fresh record.
        const core::result<scene::scene_id> again = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(again);
        CHECK(manager.loaded_scenes().size() == 1);
        CHECK(fixture.base.world.entity_count() == 6);
    }

    TEST_CASE("scene_manager - load_file from memory vfs") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        core::vfs::memory_file_system fs = {};
        const std::string text = make_scene_text("filed", "f", 2, 30, fixture.blob, "{\"gravity\":-1}");
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/filed.scene.json", text));
        const core::result<scene::scene_id> loaded = manager.load_file(fs, "scenes/filed.scene.json");
        CONJURE_REQUIRE_OK(loaded);
        CHECK(fixture.scene().name() == "filed");
        CHECK(fixture.scene().settings().root()["gravity"].as_f64() == doctest::Approx(-1.0));
        CHECK(fixture.scene().roots().size() == 2);
        const std::optional<scene::loaded_scene_info> info = manager.info(loaded.value());
        REQUIRE(info.has_value());
        CHECK(info->path == "scenes/filed.scene.json");
        CHECK(info->asset.is_null());
        CHECK_FALSE(manager.find_loaded(assets::asset_id()).has_value());
        // The referenced blob was requested as a batch and is resident once the manager has updated.
        fixture.base.assets.flush();
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::LOADED);
        CONJURE_REQUIRE_OK(manager.unload(loaded.value()));
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::UNLOADED);
        CONJURE_CHECK_ERROR(manager.load_file(fs, "scenes/missing.scene.json"), core::error_code::NOT_FOUND);
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/bad.scene.json", "{\"format\":\"wrong\",\"version\":1}"));
        CONJURE_CHECK_ERROR(manager.load_file(fs, "scenes/bad.scene.json"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("scene_manager - collect called after unload") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(fixture.base.assets.stats().loaded == 2);
        // A handle somebody else holds keeps its asset across the unload.
        assets::asset_handle keep = fixture.base.assets.make_handle(fixture.blob);
        CONJURE_REQUIRE_OK(manager.unload(loaded.value()));
        CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::UNLOADED);
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::LOADED);
        keep.reset();
        CHECK(fixture.base.assets.collect() == 1);
        CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("scene_manager - capture_records copies the loaded scenes in load order without their roots") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        CHECK(manager.capture_records().scenes.empty());
        const core::result<scene::scene_id> first = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);
        const scene::scene_records records = manager.capture_records();
        REQUIRE(records.scenes.size() == 2);
        CHECK(records.scenes[0].info.id == first.value());
        CHECK(records.scenes[0].info.asset == fixture.sceneB);
        CHECK(records.scenes[0].info.name == "beta");
        CHECK(records.scenes[0].info.roots.empty());
        CHECK(records.scenes[1].info.id == second.value());
        CHECK(records.scenes[1].info.asset == fixture.sceneA);
        // The batch copy keeps the scene asset resident after its scene unloads.
        CONJURE_REQUIRE_OK(manager.unload(second.value()));
        CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::LOADED);
    }

    TEST_CASE("regression - code sweep F043 restore_records reinstalls each scene under its slot and generation") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        const scene::scene_id edited = loaded.value();
        core::result<scene::scene_snapshot> snapshot = scene::capture(fixture.scene());
        CONJURE_REQUIRE_OK(snapshot);
        const scene::scene_records records = manager.capture_records();

        // What a play session may do: an additive load, an unload, a replace.
        scene::scene_id added = {};
        scene::scene_id replacing = {};
        SUBCASE("an additive load and an unload") {
            const core::result<scene::scene_id> additive = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
            CONJURE_REQUIRE_OK(additive);
            added = additive.value();
            CONJURE_REQUIRE_OK(manager.unload(edited));
            // The copy still holds the unloaded scene's assets.
            CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::LOADED);
        }
        SUBCASE("a replace") {
            const core::result<scene::scene_id> replaced = manager.load(fixture.sceneB, scene::load_mode::REPLACE);
            CONJURE_REQUIRE_OK(replaced);
            replacing = replaced.value();
            CHECK_FALSE(manager.is_loaded(edited));
        }

        CONJURE_REQUIRE_OK(scene::restore(fixture.scene(), snapshot.value()));
        manager.restore_records(records);
        CHECK(manager.is_loaded(edited));
        CHECK(manager.find_loaded(fixture.sceneA) == std::optional<scene::scene_id>(edited));
        CHECK_FALSE(manager.find_loaded(fixture.sceneB).has_value());
        const std::vector<scene::loaded_scene_info> scenes = manager.loaded_scenes();
        REQUIRE(scenes.size() == 1);
        CHECK(scenes[0].id == edited);
        CHECK(scenes[0].name == "alpha");
        CHECK(scenes[0].roots.size() == 2);
        // Ids handed out since the capture stay retired, and a new load gets an id of its own.
        const bool addedLoaded = added.is_valid() && manager.is_loaded(added);
        const bool replacingLoaded = replacing.is_valid() && manager.is_loaded(replacing);
        CHECK_FALSE(addedLoaded);
        CHECK_FALSE(replacingLoaded);
        const core::result<scene::scene_id> later = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(later);
        CHECK_FALSE(later.value() == edited);
        CHECK_FALSE(later.value() == added);
        CHECK_FALSE(later.value() == replacing);
        // The play session's scene B went with collect(); the restored record unloads as any loaded scene does.
        CONJURE_REQUIRE_OK(manager.unload(later.value()));
        CHECK(fixture.base.assets.state_of(fixture.sceneB) == assets::asset_state::UNLOADED);
        CHECK(fixture.base.world.entity_count() == 4);
        CONJURE_REQUIRE_OK(manager.unload(edited));
        CHECK(fixture.base.world.entity_count() == 0);
        CHECK(manager.loaded_scenes().empty());
        CONJURE_CHECK_OK(fixture.scene().validate());
    }

    TEST_CASE("regression - code sweep F043 restore_records drops the loads and unloads requested since the "
              "capture") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        const scene::scene_records records = manager.capture_records();
        const scene::load_request_id request = manager.request_load(fixture.sceneB, scene::load_mode::REPLACE);
        CHECK(request.is_valid());
        manager.request_unload(loaded.value());
        REQUIRE(manager.pending_count() == 1);

        manager.restore_records(records);
        CHECK(manager.pending_count() == 0);
        CHECK_FALSE(manager.is_load_pending(fixture.sceneB));
        fixture.base.assets.flush();
        fixture.base.step();
        // Neither request reached the scene: it is the one of the capture.
        CHECK(manager.is_loaded(loaded.value()));
        CHECK_FALSE(manager.find_loaded(fixture.sceneB).has_value());
        CHECK(fixture.scene().name() == "alpha");
        REQUIRE(fixture.scene().roots().size() == 2);
        CHECK(fixture.scene().roots()[0].owner == loaded.value());
    }

    TEST_CASE("scene_manager - restore_records with an empty set retires every scene and keeps the entities") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        bool unloadEvent = false;
        const core::event_subscription subscription = manager.on_before_unload().subscribe(
          [&unloadEvent](scene::scene_id, std::span<const ecs::entity>) {
              unloadEvent = true;
          }
        );
        manager.restore_records(scene::scene_records{});
        CHECK_FALSE(manager.is_loaded(loaded.value()));
        CHECK(manager.loaded_scenes().empty());
        CHECK_FALSE(unloadEvent);
        CHECK(fixture.base.world.entity_count() == 4);
        // The retired record's batch is released; its assets go at the next collect, which the restore does not run.
        CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::LOADED);
        (void) fixture.base.assets.collect();
        CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::UNLOADED);
        CONJURE_CHECK_ERROR(manager.unload(loaded.value()), scene_error::SCENE_NOT_LOADED);
    }

    TEST_CASE("regression - code sweep F043 restore_records collects nothing, so an asset no record holds stays") {
        // An asset no record holds (one an editor command loaded, such as a prefab its instances read through a weak
        // reference) stays resident across a restore, also one that drops a scene loaded since the capture; the
        // dropped scene's batch is released, so the next collect() lets its assets go.
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const assets::asset_id loose = test_uuid(903);
        fixture.base.add_binary_blob(loose, "loose");
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        {
            const core::result<assets::asset_handle> held = fixture.base.assets.load_blocking(loose);
            CONJURE_REQUIRE_OK(held);
        }
        REQUIRE(fixture.base.assets.state_of(loose) == assets::asset_state::LOADED);
        const scene::scene_records records = manager.capture_records();

        SUBCASE("every record comes back") {
            manager.restore_records(records);
            CHECK(manager.is_loaded(loaded.value()));
            CHECK(fixture.base.assets.state_of(loose) == assets::asset_state::LOADED);
            CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::LOADED);
        }
        SUBCASE("a scene loaded since the capture stays retired") {
            const core::result<scene::scene_id> added = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
            CONJURE_REQUIRE_OK(added);
            manager.restore_records(records);
            CHECK_FALSE(manager.is_loaded(added.value()));
            CHECK(fixture.base.assets.state_of(loose) == assets::asset_state::LOADED);
            CHECK(fixture.base.assets.state_of(fixture.sceneB) == assets::asset_state::LOADED);
            // The retired record no longer holds its scene: a later collect releases it with the loose asset.
            (void) fixture.base.assets.collect();
            CHECK(fixture.base.assets.state_of(fixture.sceneB) == assets::asset_state::UNLOADED);
            CHECK(fixture.base.assets.state_of(loose) == assets::asset_state::UNLOADED);
            CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::LOADED);
            CHECK(fixture.base.assets.state_of(fixture.blob) == assets::asset_state::LOADED);
        }
    }

    TEST_CASE("scene_manager - reparented root changes owner") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> first = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = manager.load(fixture.sceneB, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);
        const ecs::entity rootA = fixture.scene().roots()[0].entity;
        const ecs::entity rootB = fixture.scene().roots()[2].entity;
        CHECK(fixture.scene().root_owner(rootA) == std::optional<scene::scene_id>(first.value()));
        CHECK(fixture.scene().root_owner(rootB) == std::optional<scene::scene_id>(second.value()));

        // Moving b's root under a's root makes it part of scene a; unloading b leaves it alive. The
        // records report the roots as they are now, not as the load left them.
        CONJURE_REQUIRE_OK(fixture.scene().set_parent(rootB, rootA));
        CHECK_FALSE(fixture.scene().root_owner(rootB).has_value());
        REQUIRE(manager.info(second.value()).has_value());
        CHECK(manager.info(second.value())->roots.size() == 2);
        CHECK(manager.loaded_scenes()[1].roots.size() == 2);
        CONJURE_REQUIRE_OK(manager.unload(second.value()));
        CHECK_FALSE(manager.info(second.value()).has_value());
        CHECK(fixture.scene().contains(rootB));
        CHECK(fixture.scene().tree().parent_of(rootB) == rootA);
        CHECK(fixture.base.world.entity_count() == 4 + 2);

        // Detaching it again makes it a root of scene a (the tree it came from).
        CONJURE_REQUIRE_OK(fixture.scene().set_parent(rootB, ecs::NULL_ENTITY));
        CHECK(fixture.scene().root_owner(rootB) == std::optional<scene::scene_id>(first.value()));
        CONJURE_REQUIRE_OK(manager.unload(first.value()));
        CHECK_FALSE(fixture.scene().contains(rootB));
        CHECK(fixture.base.world.entity_count() == 0);
    }

    TEST_CASE("regression - raw remove parent keeps the loaded scene owner") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(loaded);
        const ecs::entity rootA = fixture.scene().roots()[0].entity;
        REQUIRE(fixture.scene().tree().children_of(rootA).size() == 1);
        const ecs::entity child = fixture.scene().tree().children_of(rootA)[0];

        // A script detaching the child through the raw ECS: it becomes a root of the same scene.
        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.base.world.remove<scene::parent>(child));
        fixture.base.step();
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(fixture.scene().root_owner(child) == std::optional<scene::scene_id>(loaded.value()));
        REQUIRE(manager.info(loaded.value()).has_value());
        CHECK(manager.info(loaded.value())->roots.size() == 3);
        CONJURE_CHECK_OK(fixture.scene().validate());

        CONJURE_REQUIRE_OK(manager.unload(loaded.value()));
        CHECK_FALSE(fixture.scene().contains(child));
        CHECK(fixture.base.world.entity_count() == 0);
    }

    TEST_CASE("regression - bad file under REPLACE keeps the current scene") {
        manager_fixture fixture = {};
        scene::scene_manager &manager = fixture.manager();
        const core::result<scene::scene_id> loaded = manager.load(fixture.sceneA, scene::load_mode::REPLACE);
        CONJURE_REQUIRE_OK(loaded);
        const ecs::entity authored = fixture.base.create("authored");
        core::vfs::memory_file_system fs = {};

        SUBCASE("a guid listed twice") {
            const std::string duplicate = "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"dup\","
              "\"settings\":{},\"roots\":[],\"archive\":{\"entities\":["
              "{\"components\":{\"conjure.scene.guid\":{\"value\":\"" + test_uuid(500).to_string() + "\"}}},"
              "{\"components\":{\"conjure.scene.guid\":{\"value\":\"" + test_uuid(500).to_string() + "\"}}}]}}";
            CONJURE_REQUIRE_OK(fs.write_text_file("scenes/dup.scene.json", duplicate));
            CONJURE_CHECK_ERROR(manager.load_file(fs, "scenes/dup.scene.json"), scene_error::DUPLICATE_GUID);
        }
        SUBCASE("a parent loop") {
            const std::string loop = "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"loop\",\"settings\":{},"
              "\"roots\":[],\"archive\":{\"entities\":["
              "{\"components\":{\"conjure.scene.parent\":{\"value\":1,\"siblingIndex\":0}}},"
              "{\"components\":{\"conjure.scene.parent\":{\"value\":0,\"siblingIndex\":0}}}]}}";
            CONJURE_REQUIRE_OK(fs.write_text_file("scenes/loop.scene.json", loop));
            CONJURE_CHECK_ERROR(manager.load_file(fs, "scenes/loop.scene.json"), scene_error::HIERARCHY_CYCLE);
        }
        SUBCASE("a layer outside 0..31") {
            const std::string layered = "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"layered\","
              "\"settings\":{},\"roots\":[],\"archive\":{\"entities\":["
              "{\"components\":{\"conjure.scene.layer\":{\"index\":32}}}]}}";
            CONJURE_REQUIRE_OK(fs.write_text_file("scenes/layered.scene.json", layered));
            CONJURE_CHECK_ERROR(manager.load_file(fs, "scenes/layered.scene.json"), scene_error::BAD_FORMAT);
        }

        // Nothing was unloaded or created: the loaded scene, its settings and the authored entity stay.
        CHECK(manager.is_loaded(loaded.value()));
        CHECK(manager.loaded_scenes().size() == 1);
        CHECK(fixture.scene().name() == "alpha");
        CHECK(fixture.scene().settings().root()["ambient"].as_f64() == doctest::Approx(0.5));
        CHECK(fixture.scene().contains(authored));
        CHECK(fixture.scene().roots().size() == 3);
        CHECK(fixture.base.world.entity_count() == 5);
        CHECK(fixture.base.assets.state_of(fixture.sceneA) == assets::asset_state::LOADED);
        CONJURE_CHECK_OK(fixture.scene().validate());
    }
}
