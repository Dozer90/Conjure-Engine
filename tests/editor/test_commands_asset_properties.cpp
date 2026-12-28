#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "editor_test_support.h"

#include "editor/core/import_facts.h"
#include "editor/core/import_help.h"
#include "editor/core/commands/material_edit.h"
#include "editor/core/property_help_texts.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/material_asset.h"
    #include "gltf_test_builder.h"
#endif

#include <atomic>
#include <filesystem>
#include <initializer_list>
#include <semaphore>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::editor;

namespace {
    [[nodiscard]] core::json::value named_row(
      const core::json::value &rows,
      std::string_view member,
      std::string_view name
    ) {
        for (const auto row : rows) {
            if (row[member].as_string() == name) {
                return row;
            }
        }
        return {};
    }
}

TEST_SUITE("editor/commands_asset_properties") {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset.importers - both import summaries explain the sprite sheet keys") {
        editor_test::headless_editor editor = {};
        for (const auto *name : {"asset.import", "asset.importers"}) {
            CAPTURE(name);
            const auto &command = CONJURE_REQUIRE_NOT_NULL(editor.context().registry().find(name));
            const std::string_view summary = command.summary;
            for (const auto *part : {"spriteSheet", "mode", "grid", "cell", "x and y", "margin", "spacing",
                   "names", "clips", "name,", "first", "last", "fps"}) {
                CAPTURE(part);
                CHECK(summary.find(part) != std::string_view::npos);
            }
        }
    }

    TEST_CASE("asset.importers - Exact help explains why a double-sided sheet needs thickness, and names the default") {
        const auto help = import_setting_help("conjure.renderer.gltf", "collision");
        CHECK(help.find("front") != std::string_view::npos);
        CHECK(help.find("thickness") != std::string_view::npos);
        CHECK(help.find("New models start with Exact, and Use default sets it again.") != std::string_view::npos);
    }
#endif

    TEST_CASE("read_import_facts - a main-thread call stops before opening the missing file") {
        core::vfs::memory_file_system files = {};
        const assets::asset_cache cache(files, "cache", "platform");
        const assets::cooked_fact_reader reader = [](core::vfs::file &, u64, u64) {
            return std::vector<assets::import_fact>{};
        };
        // open_read on this cache would give NOT_FOUND.
        const auto id = core::uuid::generate();
        CONJURE_CHECK_ERROR(read_import_facts(cache, reader, id, 1), core::error_code::INVALID_STATE);
    }

    TEST_CASE("asset.importers - every described key has editor help and every help text has a setting") {
        editor_test::headless_editor editor = {};
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto catalogue = editor.ok("asset.importers");
        const auto list = catalogue.root()["importers"];
        CHECK(list.is_array());
        CHECK(catalogue.root()["count"].as_u64() == database.importers().importers().size());
        CHECK(list.size() == database.importers().importers().size());
        std::set<std::pair<std::string_view, std::string_view>> described = {};
        for (const auto *entry : database.importers().importers()) {
            const auto &importer = CONJURE_REQUIRE_NOT_NULL(entry);
            const auto id = importer.id();
            CAPTURE(id);
            const auto row = named_row(list, "id", id);
            CHECK(row["version"].as_u64() == importer.version());
            REQUIRE(row["extensions"].size() == importer.extensions().size());
            usize index = 0;
            for (const auto extension : importer.extensions()) {
                CHECK(row["extensions"][index].as_string() == extension);
                ++index;
            }
            const auto defaults = importer.default_settings();
            CHECK(row["defaults"] == defaults.root());
            const auto fields = importer.describe_settings();
            CHECK(row["settings"].is_array());
            CHECK(row["settings"].size() == fields.root().size());
            if (fields.root().size() == 0) {
                continue;
            }
            for (const auto member : defaults.root().members()) {
                CHECK(named_row(row["settings"], "key", member.key).is_valid());
            }
            for (const auto setting : row["settings"]) {
                const auto key = setting["key"].as_string();
                CAPTURE(key);
                CHECK(described.emplace(id, key).second);
                const bool optional = id == "conjure.audio.clip" && key == "kind";
                CHECK((optional || defaults.root().contains(key)));
                const auto original = named_row(fields.root(), "key", key);
                CHECK_FALSE(setting["label"].as_string().empty());
                CHECK_FALSE(setting["tooltip"].as_string().empty());
                CHECK(setting["tooltip"].as_string() == import_setting_help(id, key));
                CHECK_FALSE(original.contains("tooltip"));
                for (const auto name : {"label", "kind", "min", "max", "unit", "step", "choices"}) {
                    CHECK(setting[name] == original[name]);
                }
                if (original.contains("onlyWhile")) {
                    CHECK_FALSE(original["onlyWhile"].contains("text"));
                    CHECK_FALSE(setting["onlyWhile"]["text"].as_string().empty());
                    CHECK(setting["onlyWhile"]["values"] == original["onlyWhile"]["values"]);
                    CHECK(setting["onlyWhile"]["key"] == original["onlyWhile"]["key"]);
                }
            }
        }
        for (const auto &text : help::IMPORT_SETTING_TEXTS) {
            CAPTURE(text.owner);
            CAPTURE(text.key);
#if !defined(CONJURE_WITH_AUDIO) || !CONJURE_WITH_AUDIO
            if (text.owner == "conjure.audio.clip") {
                continue;
            }
#endif
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
            if (text.owner == "conjure.renderer.texture") {
                continue;
            }
#endif
            CHECK(described.erase({text.owner, text.key}) == 1);
        }
        CHECK(described.empty());
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("asset.import - the first in-place registration protects a sidecar that arrived before the scan") {
        editor_test::headless_editor editor = {};
        const auto path = editor.project_directory() / "assets/tone.wav.meta";
        auto &context = editor.context();
        auto &files = context.filesystem();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto &clip = CONJURE_REQUIRE_NOT_NULL(database.importers().find("conjure.audio.clip"));
        assets::asset_meta meta = {};
        meta.id = core::uuid::generate();
        meta.importerId = clip.id();
        meta.importerVersion = clip.version();
        meta.settings = core::json::object({{"normalize", true}, {"futureOption", 7}});
        const auto before = "  " + assets::serialize_asset_meta(meta) + " \n";
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets/tone.wav", 0.1);
        CONJURE_REQUIRE_OK(files.write_text_file("assets://tone.wav.meta", before));
        REQUIRE_FALSE(database.find_by_path("assets://tone.wav").has_value());
        const auto args = core::json::object({
          {"source", "tone.wav"}, {"options", core::json::object({{"futureOption", nullptr}})}
        });
        (void) editor.ok("history.clear");
        editor.clear_events();
        SUBCASE("even when the broken file cannot be cooked again") {
            editor.log().allow_errors();
            CONJURE_REQUIRE_OK(files.write_text_file("assets://tone.wav", "broken wave"));
            CHECK(editor.fail("asset.import", args) == protocol_error_code::INVALID_ARGS);
            CHECK(editor_test::read_text_file(path) == before);
            CHECK_FALSE(editor.saw_event("asset.imported"));
            CHECK(context.undo().size() == 0);
        }
        SUBCASE("a successful edit has one undo step") {
            (void) editor.ok("asset.import", args);
            REQUIRE(context.undo().size() == 1);
            auto current = database.read_meta(meta.id);
            CONJURE_REQUIRE_OK(current);
            CHECK_FALSE(current.value().settings.root().contains("futureOption"));
            CHECK(current.value().settings.root()["normalize"].as_bool());
            SUBCASE("restore the exact sidecar") {
                (void) editor.ok("history.undo");
                CHECK(editor_test::read_text_file(path) == before);
                CHECK(files.exists("assets://tone.wav"));
            }
            SUBCASE("the usual settings Undo warns about an intervening checkout") {
                current.value().settings.set("normalize", false);
                const auto outside = assets::serialize_asset_meta(current.value());
                CONJURE_REQUIRE_OK(files.write_text_file("assets://tone.wav.meta", outside));
                const testing::log_capture logs = {};
                (void) editor.ok("history.undo");
                CHECK(logs.contains(core::log_level::WARN, "tone.wav.meta"));
                CHECK(editor_test::read_text_file(path) == before);
            }
        }
    }

    TEST_CASE("asset.import - switching importers counts an obsolete key removed by the new defaults") {
        editor_test::headless_editor editor = {};
        const auto path = editor.project_directory() / "assets/tone.wav.meta";
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets/tone.wav", 0.1);
        // An unassigned source has its own settings but no old importer required to cook it on Undo.
        assets::asset_meta meta = {};
        meta.id = core::uuid::generate();
        meta.settings = core::json::object({{"futureOption", 7}});
        const auto before = "  " + assets::serialize_asset_meta(meta) + " \n";
        CONJURE_REQUIRE_OK(editor.context().filesystem().write_text_file("assets://tone.wav.meta", before));
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.add_file("assets://tone.wav"));
        const auto revision = database.revision();
        (void) editor.ok("history.clear");
        const auto args = [](std::string_view key) {
            return core::json::object({
              {"source", "tone.wav"}, {"importer", "conjure.audio.clip"},
              {"options", core::json::object({{key, nullptr}, {"normalize", true}})}
            });
        };
        CHECK(editor.fail("asset.import", args("futureTypo")) == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(path) == before);
        CHECK(database.revision() == revision);
        CHECK(editor.context().undo().size() == 0);
        (void) editor.ok("asset.import", args("futureOption"));
        const auto after = database.read_meta(meta.id);
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value().importerId == "conjure.audio.clip");
        CHECK_FALSE(after.value().settings.root().contains("futureOption"));
        CHECK(after.value().settings.root()["normalize"].as_bool());
        REQUIRE(editor.context().undo().size() == 1);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(path) == before);
    }

    TEST_CASE("asset.import - accepts the rate limits and refuses bad options by name before any edit") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_silent_wav(editor.project_directory() / "assets/tone.wav", 0.1);
        const auto meta = file.parent_path() / "tone.wav.meta";
        const auto args = [](const core::json::document &options) {
            return core::json::object({{"source", "tone.wav"}, {"options", options}});
        };
        const auto refused = [&](const core::json::document &options, std::string_view key) {
            const auto reply = editor.send("asset.import", args(options));
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find(key) != std::string::npos);
        };
        refused(core::json::object({{"sampleRat", 44100}}), "sampleRat");
        CHECK_FALSE(editor.context().filesystem().exists("assets://tone.wav.meta"));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK_FALSE(database.find_by_path("assets://tone.wav").has_value());

        for (const auto rate : {8000, 192000, 12345, 0}) {
            CAPTURE(rate);
            (void) editor.ok("asset.import", args(core::json::object({{"sampleRate", rate}})));
            const auto info = editor.ok("asset.info", core::json::object({{"asset", "tone.wav"}}));
            CHECK(info.root()["settings"]["sampleRate"].as_i64(-1) == rate);
        }
        const auto before = editor_test::read_text_file(meta);
        const auto steps = editor.context().undo().size();
        const auto revision = database.revision();
        editor.clear_events();
        refused(core::json::object({{"sampleRate", 7999}}), "sampleRate");
        refused(core::json::object({{"sampleRate", 192001}}), "sampleRate");
        refused(core::json::object({{"sampleRate", 44100.5}}), "sampleRate");
        refused(core::json::object({{"streamThresholdSeconds", -1}}), "streamThresholdSeconds");
        refused(core::json::object({{"forceMono", 1}}), "forceMono");
        refused(core::json::object({{"kind", "Song"}}), "kind");
        refused(core::json::object({{"forceMono", true}, {"unknown", nullptr}}), "unknown");
        CHECK(editor_test::read_text_file(meta) == before);
        CHECK(database.revision() == revision);
        CHECK(editor.context().undo().size() == steps);
        CHECK_FALSE(editor.saw_event("asset.imported"));
    }

    TEST_CASE("asset.import - guarded settings use the current sidecar, preserve unknown keys and undo exact bytes") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets/tone.wav", 0.1);
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "tone.wav"}}));
        const auto path = editor.project_directory() / "assets/tone.wav.meta";
        auto meta = assets::parse_asset_meta(editor_test::read_text_file(path));
        CONJURE_REQUIRE_OK(meta);
        meta.value().settings.set("normalize", true);
        meta.value().settings.set("futureOption", 7);
        const auto before = "\xEF\xBB\xBF \n" + assets::serialize_asset_meta(meta.value()) + " \n";
        auto &files = editor.context().filesystem();
        CONJURE_REQUIRE_OK(files.write_text_file("assets://tone.wav.meta", before));
        const auto options = core::json::object({{"kind", "music"}});
        const auto args = core::json::object({
          {"source", "assets://tone.wav"}, {"expectedUuid", imported.root()["uuid"]},
          {"expectedImporter", "conjure.audio.clip"}, {"options", options}
        });
        (void) editor.ok("history.clear");
        SUBCASE("Apply after a checkout") {
            (void) editor.ok("asset.import", args);
            const auto info = editor.ok("asset.info", core::json::object({{"asset", "tone.wav"}}));
            CHECK(info.root()["settings"]["kind"].as_string() == "music");
            CHECK(info.root()["settings"]["normalize"].as_bool());
            CHECK(info.root()["settings"]["futureOption"].as_i64() == 7);
            CHECK(info.root()["warnings"][0].as_string().find("futureOption") != std::string_view::npos);
            const auto &undo = editor.context().undo();
            REQUIRE(undo.size() == 1);
            CHECK(undo.entries().back()->label == "Change import settings of 'tone.wav'");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(path) == before);
            (void) editor.ok("history.redo");
            (void) editor.ok("history.undo");
        }
        SUBCASE("an obsolete key can be removed but cannot be changed") {
            auto edit = args;
            edit.set("options", core::json::object({{"futureOption", 8}}));
            CHECK(editor.fail("asset.import", edit) == protocol_error_code::INVALID_ARGS);
            CHECK(editor_test::read_text_file(path) == before);
            edit.set("options", core::json::object({{"futureOption", nullptr}}));
            (void) editor.ok("asset.import", edit);
            const auto info = editor.ok("asset.info", core::json::object({{"asset", "tone.wav"}}));
            CHECK_FALSE(info.root()["settings"].contains("futureOption"));
            CHECK(info.root()["settings"]["normalize"].as_bool());
            CHECK(info.root()["warnings"].size() == 0);
            REQUIRE(editor.context().undo().size() == 1);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(path) == before);
        }
        SUBCASE("an invalid source makes Apply fail") {
            editor.log().allow_errors();
            CONJURE_REQUIRE_OK(files.write_text_file("assets://tone.wav", "not a wave"));
            CHECK(editor.fail("asset.import", args) == protocol_error_code::INVALID_ARGS);
            CHECK(editor.context().undo().size() == 0);
        }
        SUBCASE("the file vanished before dispatch") {
            CONJURE_REQUIRE_OK(files.remove("assets://tone.wav"));
            CHECK(editor.fail("asset.import", args) == protocol_error_code::PATH_NOT_FOUND);
            (void) editor_test::write_silent_wav(editor.project_directory() / "tone.wav", 0.1);
            auto relative = args;
            relative.set("source", "tone.wav");
            CHECK(editor.fail("asset.import", relative) == protocol_error_code::PATH_NOT_FOUND);
            CHECK_FALSE(files.exists("assets://tone.wav"));
        }
        SUBCASE("the asset at the path changed") {
            auto stale = args;
            stale.set("expectedUuid", core::uuid::generate().to_string());
            CHECK(editor.fail("asset.import", stale) == protocol_error_code::INVALID_ARGS);
        }
        SUBCASE("the importer on disk changed before the database saw it") {
            meta.value().importerId = "module.new";
            const auto changed = assets::serialize_asset_meta(meta.value());
            CONJURE_REQUIRE_OK(files.write_text_file("assets://tone.wav.meta", changed));
            const auto reply = editor.send("asset.import", args);
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorMessage.find("expectedImporter") != std::string::npos);
            CHECK(editor_test::read_text_file(path) == changed);
            return;
        }
        CHECK(editor_test::read_text_file(path) == before);
    }

    TEST_CASE("asset.info - warnings belong to the last import of the sound") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets/tone.wav", 0.1);
        const auto options = core::json::object({{"storage", "streamed"}, {"forceMono", true}});
        (void) editor.ok("asset.import", core::json::object({{"source", "tone.wav"}, {"options", options}}));
        const auto asset = core::json::object({{"asset", "tone.wav"}});
        const auto info = editor.ok("asset.info", asset);
        CHECK(info.root()["warnings"][0].as_string().find("forceMono") != std::string_view::npos);
        CHECK(named_row(info.root()["facts"], "key", "storage")["text"].as_string() == "streamed");
        const auto reset = core::json::object({{"forceMono", nullptr}});
        (void) editor.ok("asset.import", core::json::object({{"source", "tone.wav"}, {"options", reset}}));
        CHECK(editor.ok("asset.info", asset).root()["warnings"].size() == 0);
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset.create_material - a model copy keeps the full descriptor and its own identity") {
        using testing::gltf_builder::gltf_test_builder;
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &files = context.filesystem();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        gltf_test_builder builder = {};
        const auto texture = builder.add_solid_texture(2, 2, 90, 40, 12);
        const auto paint = builder.add_material({
          .name = "Paint", .metallic = 0.75f, .baseColourTexture = texture, .normalTexture = texture,
          .emissive = math::vec3(0.25f), .alphaMode = "MASK", .alphaCutoff = 0.4f, .doubleSided = true
        });
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::quad(1.0f, paint))});
        auto source = core::json::document::parse(builder.build_embedded());
        CONJURE_REQUIRE_OK(source);
        REQUIRE(source->set_pointer("/materials/0/pbrMetallicRoughness/baseColorTexture/texCoord", 1));
        REQUIRE(source->set_pointer("/materials/0/normalTexture/scale", 0.6));
        const auto original = source->to_string();
        CONJURE_REQUIRE_OK(files.write_text_file("assets://vase.gltf", original));
        (void) editor.ok("asset.import", core::json::object({{"source", "vase.gltf"}}));
        const auto id = database.find_by_path("assets://vase.gltf#material/0");
        REQUIRE(id.has_value());
        const auto part = database.find(*id);
        REQUIRE(part.has_value());
        auto copy = core::json::object({
          {"uuid", id->to_string()}, {"parent", part->parentId.to_string()},
          {"model", "assets://vase.gltf"}, {"payload", std::to_string(part->payloadHash)}
        });
        const auto folder = editor.project_directory() / "assets";
        const auto meta = editor_test::read_text_file(folder / "vase.gltf.meta");
        const auto entity = editor.create_entity("Vase");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({entity})}}));
        (void) editor.ok("history.clear");
        bool refused = true;
        SUBCASE("copy then undo and redo") {
            refused = false;
        }
        SUBCASE("different parent") {
            copy.set("parent", id->to_string());
        }
        SUBCASE("source replaced before the watcher saw it") {
            CONJURE_REQUIRE_OK(files.write_text_file("assets://vase.gltf", original + " "));
        }
        SUBCASE("different sub-asset in metadata") {
            auto edited = assets::parse_asset_meta(meta);
            CONJURE_REQUIRE_OK(edited);
            for (auto &entry : edited->subAssets) {
                if (entry.id == *id) {
                    entry.id = core::uuid::generate();
                }
            }
            CONJURE_REQUIRE_OK(assets::write_asset_meta(files, "assets://vase.gltf.meta", *edited));
        }
        SUBCASE("re-exported part still has the same UUID") {
            REQUIRE(source->set_pointer("/materials/0/alphaCutoff", 0.7));
            CONJURE_REQUIRE_OK(files.write_text_file("assets://vase.gltf", source->to_string()));
            (void) editor.ok("asset.reimport", core::json::object({{"asset", "vase.gltf"}}));
            REQUIRE(database.find_by_path("assets://vase.gltf#material/0") == id);
            (void) editor.ok("history.clear");
        }
        const auto args = core::json::object({{"path", "Ink.cmat"}, {"copyFrom", copy}});
        if (refused) {
            editor.log().allow_errors();
            CHECK_FALSE(editor.send("asset.create_material", args).ok);
            CHECK_FALSE(files.exists("assets://Ink.cmat"));
            CHECK_FALSE(files.exists("assets://Ink.cmat.meta"));
            CHECK(context.undo().size() == 0);
            return;
        }
        const auto made = editor.ok("asset.create_material", args);
        const auto newId = core::uuid::parse(made.root()["uuid"].as_string());
        REQUIRE(newId.has_value());
        CHECK(newId != id);
        CHECK(context.undo().size() == 1);
        const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        const auto blob = cache.read(*id);
        CONJURE_REQUIRE_OK(blob);
        const auto material = renderer::material_asset::parse_blob(blob->payload);
        CONJURE_REQUIRE_OK(material);
        REQUIRE(material->texture_flags() != 0);
        REQUIRE(material->desc().textureUvSets[0] == 1);
        const renderer::material_asset expected(material->desc(), "Ink");
        CHECK(editor_test::read_text_file(folder / "Ink.cmat") == expected.to_json());
        CHECK(editor.ok("selection.get").root()["primary"].as_string() == entity);
        (void) editor.ok("history.undo");
        CHECK_FALSE(files.exists("assets://Ink.cmat"));
        CHECK_FALSE(files.exists("assets://Ink.cmat.meta"));
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path("assets://Ink.cmat") == newId);
        CHECK(editor_test::read_text_file(folder / "Ink.cmat") == expected.to_json());
        CHECK(editor_test::read_text_file(folder / "vase.gltf") == original);
        CHECK(editor_test::read_text_file(folder / "vase.gltf.meta") == meta);
    }

    TEST_CASE("asset.set - guarded paint edits splice one value and replay exact bytes") {
        editor_test::headless_editor editor = {};
        auto &files = editor.context().filesystem();
        const auto file = editor.project_directory() / "assets/paint.cmat";
        const std::string head = R"({ "extra": [ {"a":"\"},\\","b":3e02} ], "metal\u006cicFactor" : )";
        const std::string tail = ", \"roughnessFactor\": 0.5000 }\r\n";
        const std::string before = head + "0.000" + tail;
        CONJURE_REQUIRE_OK(files.write_text_file("assets://paint.cmat", before));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        (void) editor.ok("history.clear");
        const auto change = [&](std::string_view path, core::json::init_value value) {
            const auto guard = support::material_guard(
              "assets://paint.cmat", editor_test::read_text_file(file),
              editor_test::read_text_file(file.parent_path() / "paint.cmat.meta")
            );
            return editor.ok("asset.set", core::json::object({
              {"asset", imported.root()["uuid"]}, {"path", path}, {"value", std::move(value)}, {"materialEdit", guard}
            }));
        };
        bool play = false;
        SUBCASE("two gestures in Edit") {
            CHECK(editor.context().undo().size() == 0);
        }
        SUBCASE("one group after Stop") {
            play = true;
            (void) editor.ok("play.start");
        }
        CHECK(change("metallicFactor", 0.25).root()["previous"].as_f32(-1.0f) == 0.0f);
        const auto first = head + "0.25" + tail;
        CHECK(editor_test::read_text_file(file) == first);
        CHECK(change("textures.normal", nullptr).root()["previous"].is_null());
        const auto second = first.substr(0, first.size() - 3) + ",\"textures\":{\"normal\":null}}\r\n";
        CHECK(editor_test::read_text_file(file) == second);
        if (play) {
            CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 2);
        }
        CHECK(editor.context().undo().size() == (play ? 1u : 2u));
        (void) editor.ok("history.undo");
        if (!play) {
            CHECK(editor_test::read_text_file(file) == first);
            (void) editor.ok("history.undo");
        }
        CHECK(editor_test::read_text_file(file) == before);
        (void) editor.ok("history.redo");
        if (!play) {
            CHECK(editor_test::read_text_file(file) == first);
            (void) editor.ok("history.redo");
        }
        CHECK(editor_test::read_text_file(file) == second);
        (void) change("textures.occlusion", nullptr);
        CHECK(editor_test::read_text_file(file).find(R"("normal":null,"occlusion":null)") != std::string::npos);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == second);
        (void) change("doubleSided", true);
        CHECK(editor_test::read_text_file(file).ends_with(",\"doubleSided\":true}\r\n"));
    }

    TEST_CASE("asset.set - the baseColor alias keeps the material stamp check and byte-for-byte Undo") {
        editor_test::headless_editor editor = {};
        const auto made = editor.ok("asset.create_material", core::json::object({{"path", "paint"}}));
        const auto path = made.root()["path"].as_string();
        auto &files = editor.context().filesystem();
        const auto source = files.read_text_file(path);
        const auto sidecar = files.read_text_file(assets::meta_path_of(path));
        CONJURE_REQUIRE_OK(source);
        CONJURE_REQUIRE_OK(sidecar);
        const auto edit = core::json::object({
          {"asset", made.root()["uuid"]}, {"path", "baseColor"}, {"value", core::json::array({0, 1, 0, 1})},
          {"materialEdit", support::material_guard(path, *source, *sidecar)},
        });
        const auto result = editor.ok("asset.set", edit);
        CHECK(result.root()["previous"].size() == 4);
        CHECK(editor.fail("asset.set", edit) == protocol_error_code::INVALID_ARGS);
        const auto saved = files.read_text_file(path);
        CONJURE_REQUIRE_OK(saved);
        const auto material = core::json::document::parse(*saved);
        CONJURE_REQUIRE_OK(material);
        CHECK(material->root()["baseColourFactor"][0].as_f32(-1.0f) == 0.0f);
        (void) editor.ok("history.undo");
        const auto restored = files.read_text_file(path);
        CONJURE_REQUIRE_OK(restored);
        CHECK(*restored == *source);
    }

    TEST_CASE("asset.set - guarded paint in a deep folder stays under the short project root") {
        editor_test::headless_editor editor = {};
        auto &files = editor.context().filesystem();
        // Both files cross the Windows extended path threshold while their mount keeps its ordinary spelling.
        const std::string folder = "assets://" + std::string(120, 'a') + "/" + std::string(120, 'b');
        CONJURE_REQUIRE_OK(files.create_directories(folder));
        const auto path = folder + "/paint.cmat";
        const auto made = editor.ok("asset.create_material", core::json::object({{"path", path}}));
        const auto source = files.read_text_file(path);
        const auto sidecar = files.read_text_file(assets::meta_path_of(path));
        CONJURE_REQUIRE_OK(source);
        CONJURE_REQUIRE_OK(sidecar);
        const auto guard = support::material_guard(path, *source, *sidecar);
        (void) editor.ok("asset.set", core::json::object({
          {"asset", made.root()["uuid"]}, {"path", "metallicFactor"}, {"value", 0.75}, {"materialEdit", guard}
        }));
        const auto saved = files.read_text_file(path);
        CONJURE_REQUIRE_OK(saved);
        const auto material = core::json::document::parse(*saved);
        CONJURE_REQUIRE_OK(material);
        CHECK(material->root()["metallicFactor"].as_f32() == 0.75f);
        (void) editor.ok("history.undo");
        const auto restored = files.read_text_file(path);
        CONJURE_REQUIRE_OK(restored);
        CHECK(*restored == *source);
    }

    TEST_CASE("asset.set - guarded paint refuses a changed file, identity or invalid member before writing") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets/paint.cmat";
        const auto sidecar = file.parent_path() / "paint.cmat.meta";
        auto &files = editor.context().filesystem();
        const auto created = editor.ok("asset.create_material", core::json::object({{"path", "paint"}}));
        (void) editor.ok("history.clear");
        auto source = editor_test::read_text_file(file);
        auto meta = editor_test::read_text_file(sidecar);
        auto guard = support::material_guard("assets://paint.cmat", source, meta);
        auto args = core::json::object({
          {"asset", created.root()["uuid"]}, {"path", "metallicFactor"}, {"value", 0.75}
        });
        SUBCASE("same timestamp and size") {
            const auto time = std::filesystem::last_write_time(file);
            const auto at = source.find("paint");
            REQUIRE(at != std::string::npos);
            source[at] = 'P';
            CONJURE_REQUIRE_OK(files.write_text_file("assets://paint.cmat", source));
            std::filesystem::last_write_time(file, time);
        }
        SUBCASE("outside sidecar edit") {
            meta += "\n";
            CONJURE_REQUIRE_OK(files.write_text_file("assets://paint.cmat.meta", meta));
        }
        SUBCASE("even a fresh stamp cannot authorize another uuid or importer") {
            auto changed = assets::parse_asset_meta(meta);
            CONJURE_REQUIRE_OK(changed);
            SUBCASE("uuid") {
                changed.value().id = core::uuid::generate();
            }
            SUBCASE("importer") {
                changed.value().importerId = "elsewhere";
            }
            meta = assets::serialize_asset_meta(changed.value());
            CONJURE_REQUIRE_OK(files.write_text_file("assets://paint.cmat.meta", meta));
            guard = support::material_guard("assets://paint.cmat", source, meta);
        }
        SUBCASE("wrong path") {
            guard.set("path", "assets://old.cmat");
        }
        SUBCASE("missing file") {
            std::filesystem::remove(file);
        }
        SUBCASE("renamed file") {
            std::filesystem::rename(file, file.parent_path() / "other.cmat");
        }
        std::string_view reason = {};
        SUBCASE("read only") {
            std::filesystem::permissions(file, std::filesystem::perms::owner_read);
            reason = "'assets/paint.cmat' is read-only";
        }
        SUBCASE("no repair or ambiguous member") {
            SUBCASE("duplicate") {
                source = R"({"metallicFactor":0,"metal\u006cicFactor":1})";
            }
            SUBCASE("invalid original") {
                source = R"({"metallicFactor":"broken"})";
            }
            CONJURE_REQUIRE_OK(files.write_text_file("assets://paint.cmat", source));
            guard = support::material_guard("assets://paint.cmat", source, meta);
        }
        SUBCASE("unknown field") {
            args.set("path", "name");
            args.set("value", "replacement");
        }
        SUBCASE("not a number") {
            args.set("value", "bad");
        }
        SUBCASE("not a texture") {
            args.set("path", "textures.normal");
            args.set("value", created.root()["uuid"]);
        }
        args.set("materialEdit", guard);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto revision = database.revision();
        const bool present = std::filesystem::exists(file);
        const auto reply = editor.send("asset.set", args);
        if (present) {
            std::filesystem::permissions(file, std::filesystem::perms::owner_all);
            CHECK(editor_test::read_text_file(file) == source);
        } else {
            CHECK_FALSE(std::filesystem::exists(file));
        }
        CHECK_FALSE(reply.ok);
        CHECK_MESSAGE(reply.errorMessage.find(reason) != std::string::npos, reply.errorMessage);
        CHECK(database.revision() == revision);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor_test::read_text_file(sidecar) == meta);
    }

    TEST_CASE("asset.set - guarded paint keeps source and history on write or cook failure") {
        editor_test::headless_editor editor = {};
        const auto created = editor.ok("asset.create_material", core::json::object({{"path", "paint"}}));
        const auto file = editor.project_directory() / "assets/paint.cmat";
        const auto sidecar = file.parent_path() / "paint.cmat.meta";
        const auto source = editor_test::read_text_file(file);
        const auto meta = editor_test::read_text_file(sidecar);
        const auto args = core::json::object({
          {"asset", created.root()["uuid"]}, {"path", "metallicFactor"}, {"value", 0.75},
          {"materialEdit", support::material_guard("assets://paint.cmat", source, meta)}
        });
        editor.log().allow_errors();
        SUBCASE("atomic replace fails") {
            const editor_test::replace_blocker blocker(file);
            if (blocker.active()) {
                CHECK_FALSE(editor.send("asset.set", args).ok);
            }
        }
        SUBCASE("cache write fails after replacement") {
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
            const auto id = database.find_by_path("assets://paint.cmat");
            REQUIRE(id.has_value());
            const auto path = cache.blob_path(*id);
            CONJURE_REQUIRE_OK(cache.vfs().remove(path));
            CONJURE_REQUIRE_OK(cache.vfs().create_directories(path));
            CHECK_FALSE(editor.send("asset.set", args).ok);
        }
        CHECK(editor.context().undo().size() == 1);
        CHECK(editor_test::read_text_file(file) == source);
        CHECK(editor_test::read_text_file(sidecar) == meta);
    }

    TEST_CASE("asset.import - sheets merge in place and invalid names never replace the sidecar") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/leaf.png");
        const auto asset = core::json::object({{"asset", "leaf.png"}});
        (void) editor.ok("asset.import", core::json::object({{"source", "leaf.png"}}));
        const auto original = editor.ok("asset.info", asset);
        const auto id = original.root()["uuid"].as_string();
        REQUIRE_FALSE(id.empty());
        const auto change = [&](const core::json::document &options) {
            return core::json::object({
              {"source", "assets://leaf.png"}, {"options", options}, {"expectedUuid", id},
              {"expectedImporter", "conjure.renderer.texture"}
            });
        };
        const auto names = core::json::array({"Summer"});
        const auto grid = core::json::object({{"mode", "grid"}, {"names", names}});
        const auto options = core::json::object({{"spriteSheet", grid}, {"pixelsPerUnit", 8}});
        (void) editor.ok("asset.import", change(options));
        const auto sidecar = file.string() + ".meta";
        const auto saved = editor_test::read_text_file(sidecar);
        const auto steps = editor.context().undo().size();
        const auto invalid = core::json::object({{"spriteSheet", core::json::object({{"x", 2}})}});
        CHECK(editor.fail("asset.import", change(invalid)) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor_test::read_text_file(sidecar) == saved);
        const auto info = editor.ok("asset.info", asset);
        CHECK(info.root()["uuid"].as_string() == id);
        CHECK(info.root()["settings"]["spriteSheet"]["names"][0].as_string() == "Summer");
        CHECK(info.root()["settings"]["pixelsPerUnit"].as_f64() == 8.0);
        (void) editor.ok("history.undo");
        CHECK(editor.ok("asset.info", asset).root()["settings"] == original.root()["settings"]);
        (void) editor.ok("history.redo");
        CHECK(editor.ok("asset.info", asset).root()["settings"] == info.root()["settings"]);
    }

    TEST_CASE("asset.import - a copied texture with a misspelt option never reaches its destination") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "incoming/brick.png");
        const auto options = core::json::object({{"colourSpace", "sRGB"}});
        const auto args = core::json::object({
          {"source", file.generic_string()}, {"destination", "copy.png"}, {"options", options}
        });
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto revision = database.revision();
        const auto reply = editor.send("asset.import", args);
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("colourSpace") != std::string::npos);
        CHECK(database.revision() == revision);
        CHECK_FALSE(editor.context().filesystem().exists("assets://copy.png"));
        CHECK_FALSE(editor.context().filesystem().exists("assets://copy.png.meta"));
    }

    TEST_CASE("asset.info - source stamps, worker facts and the last failure follow the file") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/brick.png");
        const auto asset = core::json::object({{"asset", "brick.png"}});
        (void) editor.ok("asset.import", core::json::object({{"source", "brick.png"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path("assets://brick.png");
        REQUIRE(id.has_value());
        const auto record = database.find(*id);
        REQUIRE(record.has_value());
        const auto info = editor.ok("asset.info", asset);
        CHECK(info.root()["sourceSize"].as_u64() == editor_test::tiny_png_bytes().size());
        CHECK(info.root()["sourceWriteTime"].is_integer());
        CHECK(info.root()["sourceWriteTime"].as_i64() == record->sourceWriteTime);
        CHECK(info.root()["warnings"].is_array());
        CHECK(info.root()["lastFailure"].is_string());
        CHECK(info.root()["lastFailure"].as_string().empty());
        const auto facts = info.root()["facts"];
        CHECK(named_row(facts, "key", "dimensions")["text"].as_string() == "2 x 2");
        CHECK(named_row(facts, "key", "memory")["tooltip"].as_string() == "What it takes on the graphics card");

        const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        const auto reader = database.importers().fact_reader(record->importerId);
        CONJURE_CHECK_ERROR(
          read_import_facts(cache, reader, *id, record->payloadHash),
          core::error_code::INVALID_STATE
        );

        editor.log().allow_errors();
        CONJURE_REQUIRE_OK(editor.context().filesystem().write_text_file("assets://brick.png", "not a picture"));
        CHECK(editor.fail("asset.reimport", asset) == protocol_error_code::INVALID_ARGS);
        const auto failed = editor.ok("asset.info", asset);
        CHECK_FALSE(failed.root()["lastFailure"].as_string().empty());
        CHECK(failed.root()["lastFailure"].as_string() == database.last_import(*id).failure);
        CHECK(failed.root()["facts"] == facts);
        (void) editor_test::write_tiny_png(file);
        (void) editor.ok("asset.reimport", asset);
        CHECK(editor.ok("asset.info", asset).root()["lastFailure"].as_string().empty());
    }

    TEST_CASE("asset.info - a busy worker cannot hold the record or make the main thread open the blob") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets/brick.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "brick.png"}}));
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        REQUIRE(jobs.worker_count() == 1);
        std::binary_semaphore entered(0);
        std::binary_semaphore release(0);
        const auto held = jobs.schedule([&] {
            entered.release();
            release.acquire();
        });
        entered.acquire();
        std::atomic<bool> ran = false;
        const auto unrelated = jobs.schedule([&] { ran.store(true); });
        const auto reply = editor.send("asset.info", core::json::object({{"asset", "brick.png"}}));
        const bool helped = ran.load();
        release.release();
        jobs.wait(held);
        jobs.wait(unrelated);
        CHECK_FALSE(helped);
        CHECK(reply.ok);
        CHECK(reply.result.root()["uuid"].is_string());
        CHECK(reply.result.root()["facts"].is_array());
        CHECK(reply.result.root()["facts"].size() == 0);
    }
#endif
}
