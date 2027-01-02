#include "editor/core/commands/command_support.h"
#include "editor/core/commands/script_files.h"
#include "editor/core/game_ui/game_ui_codegen.h"

#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/hash.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/ui/contract.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// ui.* (docs/design/19_ui_system.md 20.1): authoring a project's UI documents. Every write is an undoable ON_DISK
// edit: ui.create, ui.edit and ui.registry.edit use asset.delete, asset.restore and project.set_settings, ui.generate
// through its own restore form. A document's revision is a hash of its bytes, so an edit made from a stale read is
// refused whoever changed the file.

namespace conjure::editor::support {

    namespace {
        constexpr std::string_view FIRST_REGISTRY_PATH = "assets://ui/project.uiregistry.json";
        constexpr std::string_view ENGINE_FONT_PATH = "engine://fonts/inter/inter.font.json";
        constexpr std::string_view UI_DOCUMENTS_MOUNT = "assets";

        [[nodiscard]] std::string revision_of(std::string_view text) {
            return std::format("{:016x}", core::hash::fnv1a64(text));
        }

        [[nodiscard]] command_request request_of(const command_inverse &step) {
            command_request request = {};
            request.name = step.name;
            request.args = step.args;
            return request;
        }

        [[nodiscard]] std::span<const std::byte> bytes_of(std::string_view text) noexcept {
            return std::span<const std::byte>(reinterpret_cast<const std::byte *>(text.data()), text.size());
        }

        [[nodiscard]] std::string game_ui_path_text(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        struct open_project {
            assets::asset_database *database = nullptr;
            engine::project *project = nullptr;
        };

        [[nodiscard]] core::result<open_project> require_open_project(editor_context &context) {
            open_project session = {};
            session.database = context.asset_database();
            session.project = context.project();
            if (session.database == nullptr || session.project == nullptr) {
                return not_available("the asset database is not available (cooked project or no project)");
            }
            return session;
        }

        [[nodiscard]] core::result<std::string> document_path_argument(const core::json::value &args) {
            CONJURE_TRY_ASSIGN(const std::string_view text, require_string(args, "path"));
            CONJURE_TRY_ASSIGN(const std::string path, checked_asset_path(text));
            if (!core::str::ends_with(path, conjure::ui::UI_DOCUMENT_EXTENSION)) {
                return invalid_args(
                  std::format("args.path: '{}' is not a UI document ({})", text, conjure::ui::UI_DOCUMENT_EXTENSION)
                );
            }
            return path;
        }

        // The document reader accepts only mounted paths. These go straight to the same index the importer
        // queries, including the read-only engine mount, without importing or touching the source or its meta.
        [[nodiscard]] assets::asset_path_resolver document_resolver(const assets::asset_database &database) {
            return [&database](std::string_view path) {
                return database.find_by_path(path);
            };
        }

        [[nodiscard]] core::json::document diagnostics_json(std::span<const conjure::ui::ui_diagnostic> diagnostics) {
            core::json::document list = core::json::document::array();
            for (const conjure::ui::ui_diagnostic &diagnostic : diagnostics) {
                list.push_back(core::json::object({
                  {"code", std::string_view(diagnostic.code)},
                  {"file", std::string_view(diagnostic.file)},
                  {"pointer", std::string_view(diagnostic.pointer)},
                  {"line", diagnostic.line},
                  {"message", std::string_view(diagnostic.message)},
                }));
            }
            return list;
        }

        /// <summary>
        /// The answer to a document or generation that failed with diagnostics: CONTRACT_NAME_TAKEN_CODE when one of
        /// them is a taken contract name, INVALID_ARGS otherwise, the reader's message (one line per problem) kept
        /// and every diagnostic in errorDetails.diagnostics.
        /// </summary>
        [[nodiscard]] core::error diagnostics_error(
          command_invocation &invocation,
          const core::error &failure,
          std::span<const conjure::ui::ui_diagnostic> diagnostics
        ) {
            invocation.errorDetails.set("diagnostics", diagnostics_json(diagnostics));
            const bool taken = std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto &item) {
                return item.code == editor::game_ui::CONTRACT_NAME_TAKEN;
            });
            const protocol_error_code code = taken ? CONTRACT_NAME_TAKEN_CODE : protocol_error_code::INVALID_ARGS;
            return core::make_error(code, failure.message());
        }

        /// <summary>
        /// The source of a document through the mount table, which reaches the engine's content too.
        /// </summary>
        [[nodiscard]] core::result<std::string> read_document(editor_context &context, std::string_view assetPath) {
            core::result<std::string> text = context.filesystem().read_text_file(assetPath);
            if (!text.has_value()) {
                return read_failure(assetPath, text.get_error());
            }
            return std::move(text).value();
        }

        /// <summary>
        /// The asset.restore request that writes 'text' and the .meta now beside it at 'assetPath': the undo of an
        /// edit, or the redo of a creation that keeps the asset's uuid.
        /// </summary>
        [[nodiscard]] core::result<command_inverse> restore_request(
          editor_context &context,
          std::string_view assetPath,
          std::string_view text
        ) {
            core::result<std::vector<std::byte>> meta = context.filesystem().read_file(assets::meta_path_of(assetPath));
            if (!meta.has_value()) {
                return read_failure(assets::meta_path_of(assetPath), meta.get_error());
            }
            command_inverse request = {};
            request.name = "asset.restore";
            request.args = core::json::object({
              {"path", assetPath},
              {"contentBase64", base64_encode(bytes_of(text))},
              {"metaBase64", base64_encode(meta.value())},
            });
            return request;
        }

        /*-------------------------------------------------------------------*/
        // ui.create

        /// <summary>
        /// The default contract name of a document: its file name's stem in PascalCase ("gameplay_hud" ->
        /// "GameplayHud").
        /// </summary>
        [[nodiscard]] std::string pascal_case_stem(std::string_view assetPath) {
            std::string_view stem = core::vfs::path_utils::filename(assetPath);
            stem = stem.substr(0, stem.size() - conjure::ui::UI_DOCUMENT_EXTENSION.size());
            std::string name = {};
            bool upper = true;
            for (const char character : stem) {
                if (!core::str::is_alpha(character) && !core::str::is_digit(character)) {
                    upper = true;
                    continue;
                }
                name += upper ? core::str::to_upper(character) : character;
                upper = false;
            }
            return name;
        }

        /// <summary>
        /// The project document whose contract is already named 'contract' (ignoring ASCII case, as the facade's file
        /// name does), or nullopt. Only the assets mount's documents count, as for the generator; a document that is
        /// not JSON names no contract.
        /// </summary>
        [[nodiscard]] std::optional<std::string> contract_owner(
          assets::asset_database &database,
          std::string_view contract
        ) {
            const std::span<const assets::asset_mount> mounts = database.mounts();
            for (const assets::asset_record &record : database.records()) {
                const bool document = !record.is_sub_asset() && record.mountIndex < mounts.size() &&
                  mounts[record.mountIndex].name == UI_DOCUMENTS_MOUNT &&
                  core::str::ends_with(record.relativePath, conjure::ui::UI_DOCUMENT_EXTENSION);
                if (!document) {
                    continue;
                }
                const std::optional<std::string> filePath = database.file_path_of(record.id);
                if (!filePath.has_value()) {
                    continue;
                }
                const core::result<std::string> text = source_files(database, record.id).read_text_file(*filePath);
                if (!text.has_value()) {
                    continue;
                }
                const core::result<core::json::document> parsed = core::json::document::parse(text.value());
                if (!parsed.has_value()) {
                    continue;
                }
                if (core::str::iequals(parsed.value().root()["contract"]["name"].as_string(), contract)) {
                    return database.asset_path_of(record.id);
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] std::string new_document_text(std::string_view kind, std::string_view contract) {
            const core::json::document document = core::json::object({
              {"format", conjure::ui::UI_DOCUMENT_FORMAT},
              {"version", conjure::ui::UI_DOCUMENT_VERSION},
              {"kind", kind},
              {"nextNodeId", 2},
              {"nextMemberId", 1},
              {"contract", core::json::object({
                 {"name", contract},
                 {"properties", core::json::document::array()},
                 {"events", core::json::document::array()},
               })},
              {"root", core::json::object({{"id", 1}, {"type", "panel"}, {"name", "Root"}})},
            });
            return document.to_string(true) + "\n";
        }

        /// <summary>
        /// Save the new UI settings. Return the written document for redo and the request restoring the old one.
        /// </summary>
        [[nodiscard]] core::result<project_settings_file> save_ui_settings(
          engine::project &project,
          std::string_view registry,
          std::string_view defaultFont
        ) {
            const auto patch = core::json::object({
              {"ui", core::json::object({{"registry", registry}, {"default_font", defaultFont}})}
            });
            CONJURE_TRY_ASSIGN(auto file, read_project_settings(project, patch.root(), false));
            auto &next = file.settings;
            if (!next.set_pointer("/ui/registry", registry) || !next.set_pointer("/ui/default_font", defaultFont)) {
                return internal(project.file_name() + "'s \"ui\" is not an object");
            }
            auto parsed = project.reparse(next.to_string());
            if (!parsed.has_value()) {
                return internal(std::format("the ui settings do not parse: {}", parsed.get_error().message()));
            }
            const core::result<void> saved = next.write_file(project.file_path(), true);
            if (!saved.has_value()) {
                return io_error(std::format(
                  "Cannot write {}. 'UI registry' was not saved. {}", project.file_name(), saved.get_error().message()
                ));
            }
            project = std::move(parsed).value();
            return file;
        }

        /// <summary>
        /// One request of several requests: the request itself, or an editor.batch of them.
        /// </summary>
        [[nodiscard]] command_inverse combined(std::vector<command_inverse> requests, std::string_view label) {
            if (requests.size() == 1) {
                return std::move(requests.front());
            }
            return command_inverse{"editor.batch", batch_args(requests, label)};
        }

        struct ui_registration {
            std::string_view name = {};
            std::string_view asset = {};
            std::string_view create = "STARTUP";
            bool remove = false;
            bool newScreen = false;
            bool selectStart = false;
            std::optional<std::string_view> rename = {};
        };

        struct registry_change {
            std::string path = {};
            std::string text = {};
            std::optional<std::string> previous = {};
            std::optional<command_inverse> restore = {};
            assets::asset_id id = {};
            bool write = false;
        };

        // Keep the original bytes, including a possible UTF-8 mark, for Undo and the revision.
        [[nodiscard]] core::result<std::string> ui_source_bytes(editor_context &context, std::string_view path) {
            const auto bytes = context.filesystem().read_file(path);
            if (!bytes.has_value()) {
                return read_failure(path, bytes.get_error());
            }
            if (bytes->empty()) {
                return std::string{};
            }
            return std::string(reinterpret_cast<const char *>(bytes->data()), bytes->size());
        }

        [[nodiscard]] core::result<conjure::ui::registry_document> check_registry(
          command_invocation &invocation,
          std::string_view path,
          std::string_view text
        ) {
            std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
            auto parsed = conjure::ui::parse_registry_document(text, diagnostics, path);
            if (!parsed.has_value()) {
                return diagnostics_error(invocation, parsed.get_error(), diagnostics);
            }
            return parsed;
        }

        [[nodiscard]] bool is_ui_screen(editor_context &context, std::string_view path) {
            const auto text = ui_source_bytes(context, path);
            if (!text.has_value()) {
                return false;
            }
            const auto source = core::json::document::parse(*text);
            return source.has_value() && source->root()["kind"].as_string() == "SCREEN";
        }

        // Read the original before copying any JSON. In particular, never drop duplicate or unknown members
        // through a round trip of the typed registry. Validate references on the result so a bad link can be
        // removed or repaired. The screen that ui.create is about to publish is the only prospective asset.
        [[nodiscard]] core::result<void> edit_registration(
          command_invocation &invocation,
          assets::asset_database &database,
          registry_change &registry,
          const ui_registration &entry
        ) {
            const auto expected = invocation.args["expectedRevision"];
            const std::string revision = registry.previous ? revision_of(*registry.previous) : std::string{};
            if (expected.is_string() && expected.as_string() != revision) {
                invocation.errorDetails.set("revision", revision);
                return core::make_error(
                  protocol_error_code::STALE_STATE,
                  std::format("'{}' changed. Read the registry again before editing it.", registry.path)
                );
            }
            CONJURE_TRY_ASSIGN(const auto before, check_registry(invocation, registry.path, registry.text));
            const auto *found = before.find(entry.name);
            if (found != nullptr && entry.newScreen) {
                return invalid_args(std::format(
                  "The name '{}' is already registered for '{}'. Choose another contract.", entry.name, found->asset
                ));
            }
            if ((entry.remove || entry.rename || (entry.selectStart && !entry.name.empty())) && found == nullptr) {
                return invalid_args(std::format("There is no registration named '{}'.", entry.name));
            }
            auto parsed = core::json::document::parse(registry.text);
            if (!parsed.has_value()) {
                return invalid_args(std::string(parsed.get_error().message()));
            }
            auto instances = core::json::document::from_value(parsed->root()["instances"]);
            const usize index = found == nullptr ? before.instances.size() :
              static_cast<usize>(found - before.instances.data());
            std::string_view start = before.startScreen;
            if (entry.selectStart) {
                start = entry.name;
            } else if (entry.rename) {
                if (!instances.set_pointer(std::format("/{}/name", index), *entry.rename)) {
                    return internal("The registry entry could not be renamed.");
                }
                if (start == entry.name) {
                    start = *entry.rename;
                }
            } else if (entry.remove) {
                instances.erase(index);
                if (start == entry.name) {
                    start = {};
                }
            } else if (found == nullptr) {
                instances.push_back(core::json::object({
                  {"name", entry.name}, {"asset", entry.asset}, {"create", entry.create}
                }));
            } else {
                const std::string pointer = std::format("/{}", index);
                if (!instances.set_pointer(pointer + "/asset", entry.asset) ||
                  (invocation.args.contains("create") && !instances.set_pointer(pointer + "/create", entry.create))) {
                    return internal("The registry entry could not be changed.");
                }
            }
            if (entry.newScreen && bool_or(invocation.args, "showOnStart", false)) {
                start = entry.name;
            }
            if (start != before.startScreen) {
                if (start.empty()) {
                    parsed->erase("startScreen");
                } else {
                    parsed->set("startScreen", start);
                }
            }
            registry.write = start != before.startScreen || instances.root() != parsed->root()["instances"];
            if (registry.write) {
                parsed->set("instances", instances);
                registry.text = parsed->to_string(true) + "\n";
            }
            CONJURE_TRY_ASSIGN(const auto after, check_registry(invocation, registry.path, registry.text));
            if (!start.empty() && !entry.newScreen && (entry.selectStart || start == entry.name)) {
                const auto *selected = after.find(start);
                if (selected == nullptr || !is_ui_screen(invocation.context, selected->asset)) {
                    return invalid_args(std::format("'{}' must be a screen to open when the game starts.", start));
                }
            }
            std::vector<conjure::ui::ui_diagnostic> missing = {};
            for (usize position = 0; position < after.instances.size(); ++position) {
                const auto &asset = after.instances[position].asset;
                if (entry.newScreen && asset == entry.asset) {
                    continue;
                }
                const auto id = database.find_by_path(asset);
                const auto record = id ? database.find(*id) : std::nullopt;
                if (!record || record->importerId != conjure::ui::UI_DOCUMENT_IMPORTER_ID ||
                  record->status == assets::asset_record_status::MISSING_SOURCE) {
                    missing.push_back(conjure::ui::ui_diagnostic{
                      .code = "UI_ASSET_NOT_FOUND",
                      .file = registry.path,
                      .pointer = std::format("/instances/{}/asset", position),
                      .message = std::format(
                        "Registration '{}' needs the missing UI document '{}'.", after.instances[position].name, asset
                      ),
                    });
                }
            }
            if (!missing.empty()) {
                std::string message = {};
                for (const auto &problem : missing) {
                    if (!message.empty()) {
                        message += '\n';
                    }
                    message += problem.message;
                }
                return diagnostics_error(invocation, invalid_args(std::move(message)), missing);
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<registry_change> prepare_registry(
          command_invocation &invocation,
          const open_project &session,
          const std::optional<ui_registration> &entry
        ) {
            auto &context = invocation.context;
            const auto &configured = session.project->description().ui.registry;
            registry_change registry = {};
            registry.path = configured.empty() ? std::string(FIRST_REGISTRY_PATH) : configured;
            if (!entry && !configured.empty()) {
                return registry;
            }
            CONJURE_TRY(prepare_asset_write(context, registry.path));
            if (!core::str::ends_with(registry.path, conjure::ui::UI_REGISTRY_EXTENSION)) {
                return invalid_args("The UI registry needs a .uiregistry.json file.");
            }
            CONJURE_TRY_ASSIGN(const bool blocked, model_path_blocked(context, registry.path));
            if (blocked) {
                return io_error(std::format("Check '{}' and its .meta. Both must be regular files.", registry.path));
            }
            const auto status = context.filesystem().stat(registry.path);
            if (!status.has_value()) {
                if (status.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    return read_failure(registry.path, status.get_error());
                }
                CONJURE_TRY(prepare_asset_write(context, registry.path, asset_write_target::NEW_SOURCE));
                registry.text = conjure::ui::write_registry_document(conjure::ui::registry_document{});
                registry.write = true;
            } else if (entry) {
                CONJURE_TRY_ASSIGN(registry.text, ui_source_bytes(context, registry.path));
                registry.previous = registry.text;
            }
            if (!entry) {
                return registry;
            }
            CONJURE_TRY(edit_registration(invocation, *session.database, registry, *entry));
            if (registry.previous) {
                const auto id = session.database->find_by_path(registry.path);
                const auto meta = assets::read_asset_meta(context.filesystem(), assets::meta_path_of(registry.path));
                if (!id || !meta.has_value() || meta->id != *id ||
                    meta->importerId != conjure::ui::UI_REGISTRY_IMPORTER_ID) {
                    return io_error(std::format("Reimport '{}' before editing its registrations.", registry.path));
                }
                registry.id = *id;
                CONJURE_TRY_ASSIGN(registry.restore, restore_request(context, registry.path, *registry.previous));
            }
            return registry;
        }

        // Another writer can change the destination while the document is being imported.
        [[nodiscard]] core::result<void> check_registry_destination(
          editor_context &context,
          const open_project &session,
          registry_change &registry
        ) {
            const auto project = read_project_settings(*session.project, {}, false, true);
            if (!project.has_value()) {
                return core::error(project.get_error());
            }
            if (project->loaded.description().ui.registry != session.project->description().ui.registry) {
                return io_error(session.project->file_name() + " changed. Reopen it to check its UI registry.");
            }
            CONJURE_TRY_ASSIGN(const bool blocked, model_path_blocked(context, registry.path));
            if (!blocked && !registry.previous) {
                return prepare_asset_write(context, registry.path, asset_write_target::NEW_SOURCE);
            }
            if (!blocked && registry.previous && session.database->find_by_path(registry.path) == registry.id) {
                const auto live = ui_source_bytes(context, registry.path);
                const auto meta = context.filesystem().read_file(assets::meta_path_of(registry.path));
                if (live.has_value() && live.value() == *registry.previous && meta.has_value() &&
                  base64_encode(meta.value()) == registry.restore->args.root()["metaBase64"].as_string()) {
                    return core::status::success();
                }
            }
            return io_error(std::format("Kept '{}'. It changed during the edit.", registry.path));
        }

        struct new_ui_screen {
            std::string_view path = {};
            std::string_view text = {};
            std::string_view contract = {};
        };

        // Publish in dependency order. A later failure takes back the verified writes in reverse, as does Undo.
        [[nodiscard]] core::result<command_outcome> publish_ui(
          command_invocation &invocation,
          const open_project &session,
          const std::optional<ui_registration> &entry,
          const new_ui_screen *screen
        ) {
            auto &context = invocation.context;
            CONJURE_TRY_ASSIGN(auto registry, prepare_registry(invocation, session, entry));
            const auto &description = session.project->description();
            const bool changeSettings = description.ui.registry.empty();
            const std::string defaultFont = changeSettings && description.ui.defaultFont.empty() ?
              std::string(ENGINE_FONT_PATH) : description.ui.defaultFont;
            std::vector<command_inverse> undo = {};
            std::vector<command_inverse> redo = {};
            assets::asset_id documentId = {};
            const auto fail_after = [&](const core::error &failure, bool intact = true) -> core::error {
                bool skipped = false;
                const auto failures = context.dispatcher().dispatch_independent_inverses(
                  undo, invocation.clientId, &skipped
                );
                tell_history(invocation, intact && failures.empty() && !skipped);
                if (!failures.empty() || skipped) {
                    return internal(std::format(
                      "{} Recovery could not restore every file. {}", failure.message(),
                      failures.empty() ? "A file changed outside Conjure." : failures.front()
                    ));
                }
                return failure;
            };
            const auto record = [&](
              const assets::asset_id &id,
              std::string_view path,
              std::string_view text,
              std::optional<command_inverse> previous,
              std::optional<std::string_view> previousText
            ) -> core::result<void> {
                undo.push_back(previous ? std::move(*previous) :
                  command_inverse{"asset.delete", core::json::object({{"asset", id.to_string()}})});
                guard_asset_write(context, undo.back(), id, path, text, previousText);
                if (entry) {
                    // Never register an outside replacement that appeared during import.
                    CONJURE_TRY_ASSIGN(const auto current, ui_source_bytes(context, path));
                    if (current != text || session.database->find_by_path(path) != id) {
                        return io_error(std::format("Kept '{}'. It changed during import.", path));
                    }
                }
                CONJURE_TRY_ASSIGN(auto restore, restore_request(context, path, text));
                redo.push_back(std::move(restore));
                return core::status::success();
            };
            if (screen != nullptr) {
                CONJURE_TRY_ASSIGN(
                  documentId,
                  write_asset_source(context, *session.database, screen->path, screen->text, std::nullopt)
                );
                const auto recorded = record(documentId, screen->path, screen->text, std::nullopt, std::nullopt);
                if (!recorded.has_value()) {
                    return fail_after(recorded.get_error());
                }
            }
            if (!registry.write && changeSettings && screen != nullptr) {
                // The screen may just have made the folder under a different spelling.
                const auto ready = prepare_asset_write(context, registry.path);
                if (!ready.has_value()) {
                    return fail_after(ready.get_error());
                }
            }
            if (registry.write) {
                const auto ready = check_registry_destination(context, session, registry);
                if (!ready.has_value()) {
                    return fail_after(ready.get_error());
                }
                bool intact = true;
                const auto saved = write_asset_source(
                  context, *session.database, registry.path, registry.text, registry.previous, &intact
                );
                if (!saved.has_value()) {
                    return fail_after(saved.get_error(), intact);
                }
                registry.id = saved.value();
                const auto recorded = record(
                  registry.id, registry.path, registry.text, std::move(registry.restore), registry.previous
                );
                if (!recorded.has_value()) {
                    return fail_after(recorded.get_error());
                }
            }
            std::optional<project_settings_file> settings = std::nullopt;
            if (changeSettings) {
                auto saved = save_ui_settings(*session.project, registry.path, defaultFont);
                if (!saved.has_value()) {
                    return fail_after(saved.get_error());
                }
                settings = std::move(saved).value();
                undo.push_back(command_inverse{"project.set_settings", settings->inverse});
                redo.push_back(command_inverse{
                  "project.set_settings",
                  core::json::object({{"settings", settings->settings}, {"replace", true}}),
                });
            }

            command_outcome outcome = {};
            if (screen != nullptr) {
                outcome.label = std::format("Create UI document '{}'", screen->path);
                outcome.result = core::json::object({
                  {"path", screen->path},
                  {"uuid", documentId.to_string()},
                  {"contract", screen->contract},
                  {"documentRevision", revision_of(screen->text)},
                  {"registry", registry.path},
                  {"registryCreated", registry.write && !registry.previous},
                  {"defaultFont", defaultFont},
                });
            } else {
                outcome.label = std::format("Edit UI registration '{}'", entry->name);
                outcome.result = core::json::object({
                  {"path", registry.path},
                  {"name", entry->name},
                  {"changed", !undo.empty()},
                  {"registryRevision", revision_of(registry.text)},
                });
            }
            if (undo.empty()) {
                outcome.skipRecording = true;
                return outcome;
            }
            // A single request retains its guard. A batch needs the guards together in publication order
            // so even its first child cannot run when a later file has changed.
            const bool batch = undo.size() > 1;
            std::reverse(undo.begin(), undo.end());
            outcome.inverse = combined(std::move(undo), "Undo " + outcome.label);
            if (batch && screen != nullptr) {
                guard_asset_write(context, *outcome.inverse, documentId, screen->path, screen->text);
            }
            if (batch && registry.write) {
                guard_asset_write(
                  context, *outcome.inverse, registry.id, registry.path, registry.text, registry.previous
                );
            }
            if (settings.has_value()) {
                // History restores exact bytes unless it has to migrate the legacy rendering key.
                const auto before = settings->inverse.root();
                const auto previous = before["text"].is_string() ? settings->text :
                  core::json::document::from_value(before["settings"]).to_string(true);
                guard_native_file(
                  *outcome.inverse, session.project->file_path(), settings->settings.to_string(true), previous
                );
            }
            const command_inverse replay = combined(std::move(redo), outcome.label);
            outcome.replay = request_of(replay);
            return outcome;
        }

        core::result<command_outcome> ui_registry_edit(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const open_project session, require_open_project(invocation.context));
            CONJURE_TRY_ASSIGN(const std::string_view op, require_string(invocation.args, "op"));
            ui_registration entry = {};
            CONJURE_TRY_ASSIGN(entry.name, require_string(invocation.args, "name"));
            if (op == "set_instance") {
                CONJURE_TRY_ASSIGN(entry.asset, require_string(invocation.args, "asset"));
                entry.create = string_or(invocation.args, "create", "STARTUP");
            } else if (op == "rename_instance") {
                CONJURE_TRY_ASSIGN(entry.rename, require_string(invocation.args, "newName"));
            } else if (op == "set_start_screen") {
                entry.selectStart = true;
            } else if (op == "remove_instance") {
                if (invocation.args.contains("asset") || invocation.args.contains("create")) {
                    return invalid_args("remove_instance takes a name without asset or create.");
                }
                entry.remove = true;
            } else {
                return invalid_args("Use set_instance, rename_instance, remove_instance, or set_start_screen.");
            }
            return publish_ui(invocation, session, entry, nullptr);
        }

        core::result<command_outcome> ui_create(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const open_project session, require_open_project(context));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(std::string path, checked_asset_path(pathText));
            if (!core::str::ends_with(path, conjure::ui::UI_DOCUMENT_EXTENSION)) {
                path += conjure::ui::UI_DOCUMENT_EXTENSION;
            }
            CONJURE_TRY(prepare_asset_write(context, path, asset_write_target::NEW_SOURCE));
            CONJURE_TRY_ASSIGN(const std::string_view kind, require_string(invocation.args, "kind"));
            if (kind != "SCREEN") {
                return invalid_args(std::format(
                  "args.kind: ui.create makes SCREEN documents in this version, not {}",
                  kind
                ));
            }
            const std::string stemName = pascal_case_stem(path);
            const std::string contract = std::string(string_or(invocation.args, "contract", stemName));
            const std::string text = new_document_text(kind, contract);
            std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
            const core::result<conjure::ui::contract> checked = conjure::ui::parse_ui_contract(text, path, diagnostics);
            if (!checked.has_value()) {
                return diagnostics_error(invocation, checked.get_error(), diagnostics);
            }
            // A name that came from the file's stem can be replaced without renaming the file.
            const std::string_view remedy =
              invocation.args.contains("contract") ? "" : "; pass 'contract' to give the document another name";
            const std::optional<std::string> reserved = editor::game_ui::reserved_contract_name_reason(contract);
            if (reserved.has_value()) {
                return core::make_error(
                  CONTRACT_NAME_TAKEN_CODE,
                  std::format("the contract name '{}' cannot be used: {}{}", contract, *reserved, remedy)
                );
            }
            const std::optional<std::string> owner = contract_owner(*session.database, contract);
            if (owner.has_value()) {
                return core::make_error(
                  CONTRACT_NAME_TAKEN_CODE,
                  std::format(
                    "the contract name '{}' is taken by {}: contract names are unique in a project, because each "
                    "names a generated C# type{}",
                    contract,
                    *owner,
                    remedy
                  )
                );
            }

            const new_ui_screen screen{path, text, contract};
            std::optional<ui_registration> entry = std::nullopt;
            if (bool_or(invocation.args, "register", false)) {
                entry = ui_registration{.name = contract, .asset = path, .newScreen = true};
            } else if (bool_or(invocation.args, "showOnStart", false)) {
                return invalid_args("Register the screen before choosing it as the start screen.");
            }
            return publish_ui(invocation, session, entry, &screen);
        }

        /*-------------------------------------------------------------------*/
        // ui.get

        core::result<command_outcome> ui_get(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string path, document_path_argument(invocation.args));
            const std::string_view form = string_or(invocation.args, "form", "TREE");
            CONJURE_TRY_ASSIGN(const std::string text, read_document(context, path));
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"path", path},
              {"revision", revision_of(text)},
              {"readOnly", !require_writable(context, path).has_value()},
              {"form", form},
            });
            if (form == "SOURCE") {
                outcome.result.set("source", text);
                return outcome;
            }
            core::result<core::json::document> tree = core::json::document::parse(text);
            if (!tree.has_value()) {
                return invalid_args(std::format(
                  "'{}' is not JSON ({}); form SOURCE reads it as text",
                  path,
                  tree.get_error().message()
                ));
            }
            outcome.result.set("tree", tree.value());
            return outcome;
        }

        /*-------------------------------------------------------------------*/
        // ui.edit

        [[nodiscard]] std::string pointer_token(std::string_view name) {
            return core::str::replace_all(core::str::replace_all(name, "~", "~0"), "/", "~1");
        }

        /// <summary>
        /// The pointer of the node a reference names (its id, or its name) below the node at 'pointer'.
        /// </summary>
        [[nodiscard]] std::optional<std::string> find_node(
          const core::json::value &node,
          const std::string &pointer,
          const core::json::value &reference
        ) {
            const bool byId = reference.is_integer() && node["id"].is_integer() &&
              node["id"].as_u64() == reference.as_u64(~u64{0});
            const bool byName = reference.is_string() && node["name"].as_string() == reference.as_string();
            if (byId || byName) {
                return pointer;
            }
            const core::json::value children = node["children"];
            for (usize index = 0; children.is_array() && index < children.size(); ++index) {
                std::optional<std::string> found =
                  find_node(children[index], std::format("{}/children/{}", pointer, index), reference);
                if (found.has_value()) {
                    return found;
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] core::result<std::string> node_pointer(
          const core::json::document &document,
          const core::json::value &op,
          std::string_view key
        ) {
            const core::json::value reference = op[key];
            if (!reference.is_integer() && !reference.is_string()) {
                return invalid_args(std::format("{}: expected a node id or a node name", key));
            }
            std::optional<std::string> found = find_node(document.root()["root"], "/root", reference);
            if (!found.has_value()) {
                return path_not_found(std::format("{}: no node {}", key, reference.is_string() ?
                  std::format("named '{}'", reference.as_string()) : std::format("with id {}", reference.as_u64())));
            }
            return std::move(found).value();
        }

        /// <summary>
        /// A pointer split at its last token, read as an array index ("/root/children/2" -> "/root/children", 2).
        /// </summary>
        [[nodiscard]] std::pair<std::string, usize> split_index(const std::string &pointer) {
            const usize slash = pointer.rfind('/');
            usize index = 0;
            const std::string_view token = std::string_view(pointer).substr(slash + 1);
            (void) std::from_chars(token.data(), token.data() + token.size(), index);
            return {pointer.substr(0, slash), index};
        }

        /// <summary>
        /// Sets the value at 'pointer'; INVALID_ARGS naming 'what' and the nearest existing holder when the pointer
        /// passes through a value that is not an object, or names an item past the end of a list.
        /// </summary>
        template <typename T>
        [[nodiscard]] core::result<void> set_at(
          core::json::document &document,
          const std::string &pointer,
          const T &item,
          std::string_view what
        ) {
            if (document.set_pointer(pointer, item)) {
                return core::result<void>::success();
            }
            std::string_view holder = pointer;
            do {
                const usize slash = holder.rfind('/');
                holder = slash == std::string_view::npos ? std::string_view() : holder.substr(0, slash);
            } while (!holder.empty() && !document.at_pointer(holder).is_valid());
            const std::string shown = holder.empty() ? std::string("the document") : std::format("'{}'", holder);
            if (document.at_pointer(holder).is_array()) {
                return invalid_args(std::format("{} cannot be set: {} has no such item", what, shown));
            }
            return invalid_args(std::format("{} cannot be set: {} is not an object", what, shown));
        }

        /// <summary>
        /// Replaces the container at 'pointer' by a copy that leaves out item 'index' (an array) or member 'key' (an
        /// object), so the order of what stays is kept.
        /// </summary>
        [[nodiscard]] core::result<void> erase_item(
          core::json::document &document,
          const std::string &pointer,
          std::string_view key,
          usize index
        ) {
            const core::json::value container = document.at_pointer(pointer);
            core::json::document copy =
              container.is_array() ? core::json::document::array() : core::json::document::object();
            if (container.is_array()) {
                for (usize item = 0; item < container.size(); ++item) {
                    if (item != index) {
                        copy.push_back(container[item]);
                    }
                }
            } else {
                for (const core::json::member member : container.members()) {
                    if (member.key != key) {
                        copy.set(member.key, member.item);
                    }
                }
            }
            return set_at(document, pointer, copy, pointer);
        }

        [[nodiscard]] core::result<void> append_item(
          core::json::document &document,
          const std::string &arrayPointer,
          const core::json::document &item
        ) {
            if (!document.at_pointer(arrayPointer).is_array()) {
                CONJURE_TRY(set_at(document, arrayPointer, core::json::document::array(), arrayPointer));
            }
            return set_at(document, arrayPointer + "/-", item, arrayPointer);
        }

        /// <summary>
        /// Takes the next free id of a space ("nextNodeId", "nextMemberId") and moves the counter past it.
        /// </summary>
        [[nodiscard]] core::result<u64> take_id(core::json::document &document, std::string_view counter) {
            const u64 id = document.root()[counter].as_u64(1);
            CONJURE_TRY(set_at(document, std::format("/{}", counter), id + 1, counter));
            return id;
        }

        /// <summary>
        /// The index in the array at 'pointer' of the entry whose "node" is 'node' and whose 'key' member is 'value'.
        /// </summary>
        [[nodiscard]] std::optional<usize> entry_index(
          const core::json::document &document,
          std::string_view pointer,
          u64 node,
          std::string_view key,
          std::string_view value
        ) {
            const core::json::value entries = document.at_pointer(pointer);
            for (usize index = 0; entries.is_array() && index < entries.size(); ++index) {
                if (entries[index]["node"].as_u64(~u64{0}) == node && entries[index][key].as_string() == value) {
                    return index;
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] core::result<std::string> member_pointer(
          const core::json::document &document,
          std::string_view name
        ) {
            for (const std::string_view list : {std::string_view("properties"), std::string_view("events")}) {
                const core::json::value members = document.root()["contract"][list];
                for (usize index = 0; members.is_array() && index < members.size(); ++index) {
                    if (members[index]["name"].as_string() == name) {
                        return std::format("/contract/{}/{}", list, index);
                    }
                }
            }
            return path_not_found(std::format("member: the contract has no member named '{}'", name));
        }

        /// <summary>
        /// Copies the members of 'source' into a new object after an "id" member, refusing the members 'refused' names.
        /// </summary>
        [[nodiscard]] core::result<core::json::document> with_id(
          const core::json::value &source,
          std::string_view argument,
          u64 id,
          std::initializer_list<std::string_view> refused
        ) {
            if (!source.is_object()) {
                return invalid_args(std::format("{}: expected an object", argument));
            }
            core::json::document item = core::json::object({{"id", id}});
            for (const core::json::member member : source.members()) {
                if (std::find(refused.begin(), refused.end(), member.key) != refused.end()) {
                    return invalid_args(
                      std::format("{}.{}: set by the editor, not by the request", argument, member.key)
                    );
                }
                item.set(member.key, member.item);
            }
            return item;
        }

        /// <summary>
        /// Applies one op of ui.edit to the document; 'addedNodes' gets the id of a node it adds.
        /// </summary>
        [[nodiscard]] core::result<void> apply_op(
          core::json::document &document,
          const core::json::value &op,
          core::json::document &addedNodes
        ) {
            const std::string_view name = op["op"].as_string();
            if (name == "add_node") {
                CONJURE_TRY_ASSIGN(const std::string parent, node_pointer(document, op, "parent"));
                CONJURE_TRY_ASSIGN(const u64 id, take_id(document, "nextNodeId"));
                CONJURE_TRY_ASSIGN(
                  const core::json::document node,
                  with_id(op["node"], "node", id, {"id", "children"})
                );
                const std::string children = parent + "/children";
                const usize count = document.at_pointer(children).size();
                const u64 index = op["index"].as_u64(count);
                if (index > count) {
                    return invalid_args(std::format("index: the parent has {} children", count));
                }
                core::json::document list = core::json::document::array();
                const core::json::value existing = document.at_pointer(children);
                for (usize item = 0; item <= count; ++item) {
                    if (item == index) {
                        list.push_back(node);
                    }
                    if (item < count) {
                        list.push_back(existing[item]);
                    }
                }
                CONJURE_TRY(set_at(document, children, list, "parent"));
                addedNodes.push_back(id);
                return core::result<void>::success();
            }
            if (name == "remove_node") {
                CONJURE_TRY_ASSIGN(const std::string pointer, node_pointer(document, op, "node"));
                if (pointer == "/root") {
                    return invalid_args("node: the root node cannot be removed");
                }
                // Its bindings and routes go with it, and those of every node below it.
                std::vector<u64> removed = {};
                std::vector<core::json::value> pending = {document.at_pointer(pointer)};
                while (!pending.empty()) {
                    const core::json::value node = pending.back();
                    pending.pop_back();
                    removed.push_back(node["id"].as_u64());
                    for (const core::json::value child : node["children"]) {
                        pending.push_back(child);
                    }
                }
                const auto [siblings, position] = split_index(pointer);
                CONJURE_TRY(erase_item(document, siblings, {}, position));
                for (const std::string_view list : {std::string_view("/bindings"), std::string_view("/routes")}) {
                    for (usize index = document.at_pointer(list).size(); index-- > 0;) {
                        const u64 node = document.at_pointer(list)[index]["node"].as_u64(~u64{0});
                        if (std::find(removed.begin(), removed.end(), node) != removed.end()) {
                            CONJURE_TRY(erase_item(document, std::string(list), {}, index));
                        }
                    }
                }
                return core::result<void>::success();
            }
            if (name == "set") {
                CONJURE_TRY_ASSIGN(const std::string node, node_pointer(document, op, "node"));
                CONJURE_TRY_ASSIGN(const std::string_view prop, require_string(op, "prop"));
                const std::vector<std::string_view> segments = core::str::split(prop, '.');
                if (segments.empty() || segments.front() == "id" || segments.front() == "children") {
                    return invalid_args(std::format("prop: '{}' is not a property ui.edit sets", prop));
                }
                std::string pointer = node;
                for (const std::string_view segment : segments) {
                    pointer += "/" + pointer_token(segment);
                }
                const core::json::value value = op["value"];
                if (!value.is_valid()) {
                    return invalid_args("value: a value is required (null clears the node's own value)");
                }
                if (!value.is_null()) {
                    CONJURE_TRY(set_at(document, pointer, value, std::format("prop '{}'", prop)));
                } else if (document.at_pointer(pointer).is_valid()) {
                    const std::string holder = pointer.substr(0, pointer.rfind('/'));
                    if (!document.at_pointer(holder).is_object()) {
                        return invalid_args(std::format("prop: null clears a property, not an item of '{}'", prop));
                    }
                    CONJURE_TRY(erase_item(document, holder, segments.back(), 0));
                }
                return core::result<void>::success();
            }
            if (name == "bind" || name == "unbind") {
                CONJURE_TRY_ASSIGN(const std::string node, node_pointer(document, op, "node"));
                CONJURE_TRY_ASSIGN(const std::string_view prop, require_string(op, "prop"));
                const u64 id = document.at_pointer(node + "/id").as_u64();
                const std::optional<usize> index = entry_index(document, "/bindings", id, "prop", prop);
                if (name == "unbind") {
                    if (!index.has_value()) {
                        return path_not_found(std::format("node {} has no binding on '{}'", id, prop));
                    }
                    CONJURE_TRY(erase_item(document, "/bindings", {}, *index));
                    return core::result<void>::success();
                }
                CONJURE_TRY_ASSIGN(const std::string_view source, require_string(op, "source"));
                core::json::document binding = core::json::object({{"node", id}, {"prop", prop}, {"source", source}});
                for (const std::string_view key : {std::string_view("mode"), std::string_view("convert")}) {
                    if (op.contains(key)) {
                        binding.set(key, op[key]);
                    }
                }
                if (index.has_value()) {
                    CONJURE_TRY(set_at(document, std::format("/bindings/{}", *index), binding, "bindings"));
                } else {
                    CONJURE_TRY(append_item(document, "/bindings", binding));
                }
                return core::result<void>::success();
            }
            if (name == "add_member") {
                CONJURE_TRY_ASSIGN(const std::string_view category, require_string(op, "category"));
                if (category != "PROPERTY" && category != "EVENT") {
                    return invalid_args("category: expected PROPERTY or EVENT");
                }
                CONJURE_TRY_ASSIGN(const u64 id, take_id(document, "nextMemberId"));
                CONJURE_TRY_ASSIGN(core::json::document member, with_id(op["member"], "member", id, {"id"}));
                if (category == "EVENT" && !member.root().contains("payload")) {
                    member.set("payload", core::json::document::array());
                }
                CONJURE_TRY(
                  append_item(document, category == "EVENT" ? "/contract/events" : "/contract/properties", member)
                );
                return core::result<void>::success();
            }
            if (name == "set_member" || name == "remove_member") {
                CONJURE_TRY_ASSIGN(const std::string_view member, require_string(op, "member"));
                CONJURE_TRY_ASSIGN(const std::string pointer, member_pointer(document, member));
                if (name == "remove_member") {
                    const auto [list, position] = split_index(pointer);
                    CONJURE_TRY(erase_item(document, list, {}, position));
                    return core::result<void>::success();
                }
                const core::json::value values = op["values"];
                if (!values.is_object()) {
                    return invalid_args("values: expected an object of the member's fields");
                }
                for (const core::json::member field : values.members()) {
                    if (field.key == "id" || field.key == "name") {
                        return invalid_args(std::format(
                          "values.{0}: set_member does not change a member's {0}",
                          field.key
                        ));
                    }
                }
                for (const core::json::member field : values.members()) {
                    const std::string target = std::format("{}/{}", pointer, pointer_token(field.key));
                    if (!field.item.is_null()) {
                        CONJURE_TRY(set_at(document, target, field.item, std::format("values.{}", field.key)));
                    } else if (document.at_pointer(target).is_valid()) {
                        CONJURE_TRY(erase_item(document, pointer, field.key, 0));
                    }
                }
                return core::result<void>::success();
            }
            if (name == "set_route") {
                CONJURE_TRY_ASSIGN(const std::string node, node_pointer(document, op, "node"));
                CONJURE_TRY_ASSIGN(const std::string_view on, require_string(op, "on"));
                const u64 id = document.at_pointer(node + "/id").as_u64();
                const std::optional<usize> index = entry_index(document, "/routes", id, "on", on);
                const core::json::value actions = op["do"];
                if (actions.is_null()) {
                    if (index.has_value()) {
                        CONJURE_TRY(erase_item(document, "/routes", {}, *index));
                    }
                    return core::result<void>::success();
                }
                if (!actions.is_array()) {
                    return invalid_args("do: expected the route's actions, or null to remove the route");
                }
                const core::json::document route = core::json::object({{"node", id}, {"on", on}, {"do", actions}});
                if (index.has_value()) {
                    CONJURE_TRY(set_at(document, std::format("/routes/{}", *index), route, "routes"));
                } else {
                    CONJURE_TRY(append_item(document, "/routes", route));
                }
                return core::result<void>::success();
            }
            return invalid_args(std::format(
              "op: '{}' is not an op of ui.edit (add_node, remove_node, set, bind, unbind, add_member, set_member, "
              "remove_member, set_route)",
              name
            ));
        }

        core::result<command_outcome> ui_edit(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const open_project session, require_open_project(context));
            CONJURE_TRY_ASSIGN(std::string path, document_path_argument(invocation.args));
            CONJURE_TRY(prepare_asset_write(context, path));
            CONJURE_TRY_ASSIGN(const std::string_view expected, require_string(invocation.args, "expectedRevision"));
            const core::json::value ops = invocation.args["ops"];
            if (!ops.is_array() || ops.size() == 0) {
                return invalid_args("args.ops: expected at least one op");
            }
            CONJURE_TRY_ASSIGN(const std::string text, read_document(context, path));
            const std::string revision = revision_of(text);
            if (revision != expected) {
                invocation.errorDetails.set("revision", revision);
                return core::make_error(
                  protocol_error_code::STALE_STATE,
                  std::format("'{}' is at revision {}, not {}: read it again with ui.get", path, revision, expected)
                );
            }
            core::result<core::json::document> parsed = core::json::document::parse(text);
            if (!parsed.has_value()) {
                return invalid_args(std::format("'{}' is not JSON: {}", path, parsed.get_error().message()));
            }
            core::json::document document = std::move(parsed).value();
            core::json::document addedNodes = core::json::document::array();
            for (usize index = 0; index < ops.size(); ++index) {
                const core::result<void> applied = apply_op(document, ops[index], addedNodes);
                if (!applied.has_value()) {
                    invocation.errorDetails.set("failedIndex", index);
                    return core::make_error(
                      classify_error(applied.get_error()),
                      std::format("ops[{}]: {}", index, applied.get_error().message())
                    );
                }
            }
            const std::string edited = document.to_string(true) + "\n";
            std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
            const conjure::ui::ui_source_reader bases = editor::game_ui::document_reader(*session.database);
            const core::result<conjure::ui::contract> contract =
              conjure::ui::parse_ui_contract(edited, path, diagnostics, document_resolver(*session.database), bases);
            if (!contract.has_value()) {
                return diagnostics_error(invocation, contract.get_error(), diagnostics);
            }
            std::vector<conjure::ui::ui_diagnostic> ignored = {};
            const auto before = conjure::ui::parse_ui_contract(text, path, ignored, {}, bases);
            const bool contractChanged = !before.has_value() || before.value().hash != contract.value().hash;

            CONJURE_TRY_ASSIGN(command_inverse undo, restore_request(context, path, text));
            CONJURE_TRY_ASSIGN(
              const assets::asset_id id,
              write_asset_source(context, *session.database, path, edited, text)
            );
            core::result<command_inverse> redo = restore_request(context, path, edited);
            if (!redo.has_value()) {
                const core::result<void> putBack = context.dispatcher().dispatch_inverses(
                  std::span<const command_inverse>(&undo, 1),
                  invocation.clientId
                );
                if (!putBack.has_value()) {
                    return internal(std::format(
                      "{}; '{}' could not be put back: {}",
                      redo.get_error().message(),
                      path,
                      putBack.get_error().message()
                    ));
                }
                return core::error(redo.get_error());
            }
            command_outcome outcome = {};
            outcome.label = std::format("Edit UI document '{}'", path);
            outcome.result = core::json::object({
              {"path", path},
              {"uuid", id.to_string()},
              {"documentRevision", revision_of(edited)},
              {"contractChanged", contractChanged},
              {"addedNodes", addedNodes},
            });
            guard_asset_write(context, undo, id, path, edited, text);
            outcome.inverse = std::move(undo);
            outcome.replay = request_of(redo.value());
            return outcome;
        }

        /*-------------------------------------------------------------------*/
        // ui.generate

        [[nodiscard]] core::json::document generation_result(
          std::span<const editor::game_ui::generated_file_state> after
        ) {
            core::json::document written = core::json::document::array();
            core::json::document removed = core::json::document::array();
            for (const editor::game_ui::generated_file_state &state : after) {
                (state.text.has_value() ? written : removed).push_back(std::string_view(state.name));
            }
            return core::json::object({{"written", written}, {"removed", removed}});
        }

        /// <summary>
        /// The folder of the generated files: its path below the assets folder and where it lies on disk.
        /// </summary>
        struct generated_folder {
            std::string relative = "";      // empty for the assets folder itself
            std::filesystem::path directory = {};

            [[nodiscard]] std::string asset_path() const {
                return assets::make_asset_path(UI_DOCUMENTS_MOUNT, relative);
            }

            [[nodiscard]] std::string asset_path_of(std::string_view name) const {
                return assets::make_asset_path(UI_DOCUMENTS_MOUNT, core::vfs::path_utils::join(relative, name));
            }
        };

        /// <summary>
        /// The folder that holds the manifest of an earlier generation, wherever the game maker moved it, or
        /// 'otherwise' (relative to the assets folder) when no generation is there. INVALID_ARGS naming both when
        /// there are two, and when the manifest was moved without the other files: the scripts would hold every
        /// generated class twice.
        /// </summary>
        [[nodiscard]] core::result<generated_folder> find_generated_folder(
          const script_project &project,
          std::string otherwise
        ) {
            const std::span<const assets::asset_mount> mounts = project.database->mounts();
            std::vector<std::string> folders = {};
            std::vector<std::string> instances = {};    // the folders that hold UiInstances.g.cs
            for (const assets::asset_record &record : project.database->records()) {
                if (record.is_sub_asset() || record.status == assets::asset_record_status::MISSING_SOURCE ||
                    mounts[record.mountIndex].name != UI_DOCUMENTS_MOUNT) {
                    continue;
                }
                const std::string_view name = core::vfs::path_utils::filename(record.relativePath);
                if (name == editor::game_ui::MANIFEST_FILE_NAME) {
                    folders.emplace_back(core::vfs::path_utils::parent(record.relativePath));
                } else if (name == editor::game_ui::INSTANCES_FILE_NAME) {
                    instances.emplace_back(core::vfs::path_utils::parent(record.relativePath));
                }
            }
            if (folders.size() > 1) {
                std::ranges::sort(folders);
                return invalid_args(std::format(
                  "Two folders hold generated UI code: {} and {}. Delete one of them.",
                  assets::make_asset_path(UI_DOCUMENTS_MOUNT, folders[0]),
                  assets::make_asset_path(UI_DOCUMENTS_MOUNT, folders[1])
                ));
            }
            if (!folders.empty() && !instances.empty() && std::ranges::find(instances, folders[0]) == instances.end()) {
                return invalid_args(std::format(
                  "{} was moved without its files. Move it back to the folder of {}.",
                  editor::game_ui::MANIFEST_FILE_NAME,
                  editor::game_ui::INSTANCES_FILE_NAME
                ));
            }
            generated_folder folder = {};
            folder.relative = folders.empty() ? std::move(otherwise) : std::move(folders.front());
            const std::u8string text(folder.relative.begin(), folder.relative.end());
            const std::filesystem::path below = std::filesystem::path(text).lexically_normal();
            if (below.has_root_path() || (!below.empty() && *below.begin() == "..")) {
                return invalid_args(std::format("'{}' is not a folder in the project's assets", folder.asset_path()));
            }
            folder.directory = project.assets / below;
            return folder;
        }

        /// <summary>
        /// The .meta texts now beside 'files', by file name, for restore_form(): a file that comes back is the same
        /// asset only with its own.
        /// </summary>
        [[nodiscard]] core::json::document read_generated_metas(
          const generated_folder &folder,
          std::span<const editor::game_ui::generated_file_state> files
        ) {
            core::json::document metas = core::json::document::object();
            for (const editor::game_ui::generated_file_state &state : files) {
                const core::result<std::optional<std::string>> meta =
                  read_file_if_there(folder.directory / assets::meta_path_of(state.name));
                if (meta.has_value() && meta.value().has_value()) {
                    metas.set(state.name, std::string_view(*meta.value()));
                }
            }
            return metas;
        }

        /// <summary>
        /// Writes the .meta files of read_generated_metas() for those of 'files' that are there and have none.
        /// </summary>
        void restore_generated_metas(
          const generated_folder &folder,
          std::span<const editor::game_ui::generated_file_state> files,
          const core::json::value &metas
        ) {
            for (const editor::game_ui::generated_file_state &state : files) {
                const core::json::value meta = metas[state.name];
                const std::filesystem::path file = folder.directory / assets::meta_path_of(state.name);
                std::error_code ignored = {};
                if (!state.text.has_value() || !meta.is_string() ||
                    std::filesystem::exists(core::native_path(file), ignored)) {
                    continue;
                }
                const core::result<void> written =
                  core::vfs::write_native_file_atomic(file, bytes_of(meta.as_string()));
                if (!written.has_value()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "{} gets a new .meta: {}", state.name, written.get_error().message());
                }
            }
        }

        /// <summary>
        /// Gives the files a generation changed their records and .meta files, or takes them away.
        /// </summary>
        void follow_generated_files(
          editor_context &context,
          const script_project &project,
          const generated_folder &folder,
          std::span<const editor::game_ui::generated_file_state> changed
        ) {
            using file_state = editor::game_ui::generated_file_state;
            // Where a file system ignores case, a facade renamed only in case is one file: its record takes the new
            // name with its uuid. So the names that are gone come first.
            for (const file_state &gone : changed) {
                if (gone.text.has_value()) {
                    continue;
                }
                const std::string assetPath = folder.asset_path_of(gone.name);
                const std::optional<assets::asset_id> id = project.database->find_by_path(assetPath);
                const bool isRenamed = id.has_value() && context.filesystem().exists(assetPath) &&
                  std::ranges::any_of(changed, [&gone](const file_state &other) {
                      return other.text.has_value() && core::str::iequals(other.name, gone.name);
                  });
                if (!isRenamed) {
                    follow_source_change(context, *project.database, assetPath);
                    continue;
                }
                const core::result<void> marked = project.database->mark_source_missing(*id);
                if (!marked.has_value()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "{}: {}", assetPath, marked.get_error().message());
                }
            }
            for (const file_state &state : changed) {
                if (state.text.has_value()) {
                    follow_source_change(context, *project.database, folder.asset_path_of(state.name));
                }
            }
        }

        [[nodiscard]] command_inverse restore_form(
          const generated_folder &folder,
          std::span<const editor::game_ui::generated_file_state> files,
          const core::json::document &metas,
          const std::optional<std::string> &gameProject
        ) {
            core::json::document restore = core::json::object({
              {"folder", folder.asset_path()},
              {"files", editor::game_ui::generated_states_to_json(files)},
              {"metas", metas},
            });
            if (gameProject.has_value()) {
                restore.set("gameProject", std::string_view(*gameProject));
            }
            return command_inverse{"ui.generate", core::json::object({{"restore", restore}})};
        }

        /// <summary>
        /// Writes Game.csproj's new text, or puts the generated folder back as 'states' had it when that fails, and
        /// tells history whether it could.
        /// </summary>
        [[nodiscard]] core::result<void> write_game_project(
          command_invocation &invocation,
          const std::filesystem::path &file,
          std::string_view text,
          const std::filesystem::path &folder,
          std::span<const editor::game_ui::generated_file_state> states
        ) {
            const core::result<void> written = core::vfs::write_native_file_atomic(file, bytes_of(text));
            if (written.has_value()) {
                return written;
            }
            const auto putBack = editor::game_ui::apply_generated_files(folder, states);
            tell_history(invocation, putBack.has_value());
            return io_error(std::format(
              "cannot write '{}': {}{}",
              game_ui_path_text(file),
              written.get_error().message(),
              putBack.has_value() ? "" : "; the generated files could not be put back"
            ));
        }

        /// <summary>
        /// ui.generate {restore}: puts the generated folder (and Game.csproj) in a state an earlier generation
        /// recorded; the undo and the redo of a generation. A folder moved since then is changed where it lies now.
        /// </summary>
        core::result<command_outcome> ui_generate_restore(
          command_invocation &invocation,
          const core::json::value &restore,
          const script_project &project
        ) {
            // Not split_asset_path(): a '#' belongs to the folder's name.
            std::string_view recorded = restore["folder"].as_string();
            const std::string mount = assets::make_asset_path(UI_DOCUMENTS_MOUNT, "");
            recorded.remove_prefix(recorded.starts_with(mount) ? mount.size() : 0);
            const core::result<generated_folder> found = find_generated_folder(project, std::string(recorded));
            if (!found.has_value()) {
                tell_history(invocation, true);
                return found.get_error();
            }
            const generated_folder &folder = found.value();
            const std::filesystem::path gameProject = project.project_file();
            core::result<std::vector<editor::game_ui::generated_file_state>> states =
              editor::game_ui::generated_states_from_json(restore["files"]);
            if (!states.has_value()) {
                return invalid_args(std::format("args.restore.files: {}", states.get_error().message()));
            }
            const core::json::value projectText = restore["gameProject"];
            if (projectText.is_valid() && !projectText.is_string()) {
                return invalid_args("args.restore.gameProject: expected the text of Game.csproj");
            }
            const core::result<std::optional<std::string>> previousProject = read_file_if_there(gameProject);
            if (!previousProject.has_value()) {
                tell_history(invocation, true);
                return core::error(previousProject.get_error());
            }
            bool unchanged = false;
            const core::result<std::vector<editor::game_ui::generated_file_state>> replaced =
              editor::game_ui::apply_generated_files(folder.directory, states.value(), &unchanged);
            if (!replaced.has_value()) {
                tell_history(invocation, unchanged);
                return io_error(replaced.get_error().message());
            }
            if (projectText.is_string()) {
                CONJURE_TRY(write_game_project(
                  invocation, gameProject, projectText.as_string(), folder.directory, replaced.value()
                ));
            }
            const core::json::document previousMetas = read_generated_metas(folder, states.value());
            restore_generated_metas(folder, states.value(), restore["metas"]);
            follow_generated_files(invocation.context, project, folder, states.value());
            command_outcome outcome = {};
            outcome.label = "Generate UI code";
            outcome.result = generation_result(states.value());
            outcome.result.set("referenceAdded", false);
            outcome.inverse = restore_form(
              folder,
              replaced.value(),
              previousMetas,
              projectText.is_string() ? previousProject.value() : std::nullopt
            );
            return outcome;
        }

        core::result<command_outcome> ui_generate(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            const std::filesystem::path gameProject = project.project_file();
            if (invocation.args.contains("restore")) {
                return ui_generate_restore(invocation, invocation.args["restore"], project);
            }
            CONJURE_TRY_ASSIGN(
              const generated_folder folder,
              find_generated_folder(project, std::string(editor::game_ui::GENERATED_UI_FOLDER))
            );
            std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
            const core::result<editor::game_ui::codegen_input> input =
              editor::game_ui::collect_project_sources(*project.database, *project.project, diagnostics);
            if (!input.has_value()) {
                if (diagnostics.empty()) {
                    return wrap(input.get_error());
                }
                return diagnostics_error(invocation, input.get_error(), diagnostics);
            }
            const core::result<std::vector<editor::game_ui::generated_file>> files =
              editor::game_ui::generate_game_ui(input.value(), diagnostics, document_resolver(*project.database));
            if (!files.has_value()) {
                return diagnostics_error(invocation, files.get_error(), diagnostics);
            }
            CONJURE_TRY_ASSIGN(const std::optional<std::string> projectText, read_file_if_there(gameProject));
            std::optional<std::string> updatedProject = std::nullopt;
            if (projectText.has_value()) {
                // The generated code names Conjure.Ui's types, so a project file without the reference gains it.
                core::result<std::optional<std::string>> referenced =
                  engine::game_project_with_ui_reference(*projectText);
                if (!referenced.has_value()) {
                    return invalid_args(
                      "Game.csproj has no </Project>: the Conjure.Ui reference cannot be added"
                    );
                }
                updatedProject = std::move(referenced).value();
            }
            bool unchanged = false;
            const core::result<std::vector<editor::game_ui::generated_file_state>> states =
              editor::game_ui::write_generated_files(folder.directory, files.value(), &unchanged);
            if (!states.has_value()) {
                tell_history(invocation, unchanged);
                return io_error(states.get_error().message());
            }
            if (updatedProject.has_value()) {
                CONJURE_TRY(write_game_project(
                  invocation, gameProject, *updatedProject, folder.directory, states.value()
                ));
            }
            const core::json::document previousMetas = read_generated_metas(folder, states.value());
            // The folder as this generation left it, for each file it changed: the redo.
            std::vector<editor::game_ui::generated_file_state> after = {};
            for (const editor::game_ui::generated_file_state &state : states.value()) {
                const std::vector<editor::game_ui::generated_file> &made = files.value();
                const auto written = std::find_if(made.begin(), made.end(), [&state](const auto &file) {
                    return file.name == state.name;
                });
                std::optional<std::string> text = std::nullopt;
                if (written != made.end()) {
                    text = written->text;
                }
                after.push_back({state.name, std::move(text)});
            }
            follow_generated_files(context, project, folder, after);
            command_outcome outcome = {};
            outcome.label = "Generate UI code";
            outcome.result = generation_result(after);
            outcome.result.set("referenceAdded", updatedProject.has_value());
            if (after.empty() && !updatedProject.has_value()) {
                outcome.skipRecording = true;
                outcome.inverse = restore_form(folder, after, previousMetas, std::nullopt);
                return outcome;
            }
            outcome.inverse = restore_form(
              folder, states.value(), previousMetas, updatedProject.has_value() ? projectText : std::nullopt
            );
            if (updatedProject.has_value()) {
                guard_native_file(*outcome.inverse, gameProject, *updatedProject, *projectText);
            }
            const command_inverse replay =
              restore_form(folder, after, read_generated_metas(folder, after), updatedProject);
            outcome.replay = request_of(replay);
            return outcome;
        }
    }

    core::result<ui_registry_view> read_ui_registry(editor_context &context) {
        CONJURE_TRY_ASSIGN(const auto session, require_open_project(context));
        const auto &path = session.project->description().ui.registry;
        ui_registry_view view = {};
        if (path.empty()) {
            return view;
        }
        CONJURE_TRY_ASSIGN(const auto text, ui_source_bytes(context, path));
        std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
        CONJURE_TRY_ASSIGN(const auto registry, conjure::ui::parse_registry_document(text, diagnostics, path));
        view.revision = revision_of(text);
        view.startScreen = registry.startScreen;
        for (const auto &entry : registry.instances) {
            const auto id = session.database->find_by_path(entry.asset);
            const auto record = id ? session.database->find(*id) : std::nullopt;
            if (!record || record->status == assets::asset_record_status::MISSING_SOURCE ||
              !context.filesystem().stat(entry.asset).has_value()) {
                if (view.missing.empty()) {
                    view.missing = entry.name;
                }
            } else if (record->importerId == conjure::ui::UI_DOCUMENT_IMPORTER_ID &&
              is_ui_screen(context, entry.asset)) {
                view.screens.push_back(entry.name);
            }
        }
        return view;
    }

    // Match ui.generate, including a moved folder and the script project's reference. The settings panel caches
    // this read-only comparison. A position or colour edit alone need not change a single C# name.
    bool ui_names_current(editor_context &context) {
        const auto project = require_script_project(context);
        if (!project.has_value()) {
            return false;
        }
        const auto folder = find_generated_folder(*project, std::string(game_ui::GENERATED_UI_FOLDER));
        std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
        const auto input = game_ui::collect_project_sources(*project->database, *project->project, diagnostics);
        if (!folder.has_value() || !input.has_value()) {
            return false;
        }
        const auto files = game_ui::generate_game_ui(*input, diagnostics, document_resolver(*project->database));
        if (!files.has_value()) {
            return false;
        }
        for (const auto &file : *files) {
            const auto current = read_file_if_there(folder->directory / file.name);
            if (!current.has_value() || *current != file.text) {
                return false;
            }
        }
        const auto text = read_file_if_there(project->project_file());
        if (!text.has_value() || !text->has_value()) {
            return text.has_value();
        }
        const auto reference = engine::game_project_with_ui_reference(**text);
        return reference.has_value() && !reference->has_value();
    }

    void register_game_ui_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "ui.create",
            "Create UI",
            "Creates a UI document with an empty root panel and its contract (the path's stem in PascalCase unless "
            "contract names one). When ui.registry is empty it also writes the empty registry "
            "assets://ui/project.uiregistry.json (unless that file exists) and sets ui.registry to it, and sets "
            "ui.default_font to the engine font when that is empty too; values already set are kept. A contract name "
            "another document of the project uses, UiLibrary, a name the generated code takes, Conjure, System or the "
            "name of a Conjure SDK type (Log, Time...) is UI_CONTRACT_NAME_TAKEN; a path in the engine's or a "
            "module's read-only content is READ_ONLY_MOUNT. This version creates SCREEN documents. With register "
            "true (default false) the screen is also registered under its contract name. It starts hidden unless "
            "showOnStart is true, replacing the previous start screen. Pass expectedRevision to guard the registry. "
            "A name in use is refused. Run ui.generate and compile scripts to use it "
            "from C#. Undo takes back all the files together.",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("kind":{"type":"string","enum":["SCREEN"]},"contract":{"type":"string"},"register":{"type":"boolean"},)"
            R"("showOnStart":{"type":"boolean"},"expectedRevision":{"type":"string"}},)"
            R"("required":["path","kind"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"uuid":{"type":"string"},)"
            R"("contract":{"type":"string"},"documentRevision":{"type":"string"},"registry":{"type":"string"},)"
            R"("registryCreated":{"type":"boolean"},"defaultFont":{"type":"string"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &ui_create
          )
        );
        add_command(
          registry,
          make_command(
            "ui.registry.edit",
            "Edit UI registry",
            "Edit one registration by exact name. Use op set_instance with asset (a UI document path) and "
            "optional create (STARTUP) to change it in place or append it. Use rename_instance with newName "
            "to rename it. Use set_start_screen with a registered screen name or an empty name for none. "
            "Changes take effect next start. A missing registry is created as for ui.create. "
            "Use op remove_instance with name alone to remove an entry. A missing name is refused. The last "
            "removal leaves the empty registry. Pass the previous registryRevision as expectedRevision to reject "
            "outside changes (STALE_STATE, details.revision). Invalid registries are left alone. Undo takes back "
            "the whole change. Run ui.generate and compile scripts to update UI.Instances.",
            R"({"type":"object","properties":{"op":{"type":"string",)"
            R"("enum":["set_instance","remove_instance","rename_instance","set_start_screen"]},)"
            R"("newName":{"type":"string"},)"
            R"("name":{"type":"string"},"asset":{"type":"string"},"create":{"type":"string"},)"
            R"("expectedRevision":{"type":"string"}},"required":["op","name"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string"},)"
            R"("changed":{"type":"boolean"},"registryRevision":{"type":"string"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &ui_registry_edit
          )
        );
        add_command(
          registry,
          make_command(
            "ui.get",
            "Get UI",
            "Reads a UI document, the engine's included: its JSON tree (form TREE, the default) or its text (form "
            "SOURCE), its revision for ui.edit's expectedRevision, and readOnly for the engine's content and a "
            "module's.",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("form":{"type":"string","enum":["TREE","SOURCE"]}},"required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"revision":{"type":"string"},)"
            R"("readOnly":{"type":"boolean"},"form":{"type":"string"},"tree":{"type":"object"},)"
            R"("source":{"type":"string"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &ui_get
          )
        );
        add_command(
          registry,
          make_command(
            "ui.edit",
            "Edit UI",
            "Applies ops to a UI document in order, all or nothing: add_node {parent, node, index?}, remove_node "
            "{node} (with its children, bindings and routes), set {node, prop, value} (prop a dotted path such as "
            "layout.x.position; null clears it), bind {node, prop, source, convert?, mode?}, unbind {node, prop}, "
            "add_member {category: PROPERTY or EVENT, member}, set_member {member, values}, remove_member {member} "
            "and set_route {node, on, do} (do null removes the route). A node is named by its id or its name, a "
            "member by its name; ids are assigned by the editor. expectedRevision is the revision ui.get gave: "
            "another one is STALE_STATE with details.revision. A document the edit leaves invalid is refused with "
            "every problem in details.diagnostics. The reply's documentRevision is the next expectedRevision; "
            "contractChanged says when ui.generate has new code to write. Edit, undo and redo refresh the loaded "
            "document. A path in the engine's or a module's read-only content is READ_ONLY_MOUNT.",
            R"({"type":"object","properties":{"path":{"type":"string"},"expectedRevision":{"type":"string"},)"
            R"("ops":{"type":"array","items":{"type":"object","properties":{"op":{"type":"string"}},)"
            R"("required":["op"],"additionalProperties":true}}},"required":["path","expectedRevision","ops"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"uuid":{"type":"string"},)"
            R"("documentRevision":{"type":"string"},"contractChanged":{"type":"boolean"},)"
            R"("addedNodes":{"type":"array"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &ui_edit
          )
        );
        add_command(
          registry,
          make_command(
            "ui.generate",
            "Generate UI",
            "Writes the C# of the project's UI documents (a facade per contract, UiInstances.g.cs, GlobalUsings.g.cs, "
            "ui.contracts.json) and removes generated files no document makes any more. The files go where the last "
            "generation's ui.contracts.json lies, or into assets://scripts/Generated/UI; two such files are refused. "
            "An existing Game.csproj without a Conjure.Ui reference gains one. All or nothing: any "
            "problem (two documents with one contract name is UI_CONTRACT_NAME_TAKEN, naming both files) writes "
            "nothing and lists every problem in details.diagnostics. One undo entry; a generation that changes "
            "nothing records none. restore is the form undo and redo send.",
            R"({"type":"object","properties":{"restore":{"type":"object","additionalProperties":true}}})",
            R"({"type":"object","properties":{"written":{"type":"array"},"removed":{"type":"array"},)"
            R"("referenceAdded":{"type":"boolean"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &ui_generate
          )
        );
    }
}
