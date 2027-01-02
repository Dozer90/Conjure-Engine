#pragma once

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The C# facade generator (docs/design/19_ui_system.md 8.1, 8.2): typed C# access to a project's UI documents, written
// into the project's assets (scripts/Generated/UI/ until the folder is moved), where Game.csproj compiles it with the
// game's scripts.
//
//   <ContractName>.g.cs   one readonly struct per contract: a property per exposed property (no setter for an "out"
//                         one), a UiEvent per declared event, and the contract hash every call passes
//   UiInstances.g.cs      one C# 14 extension property of UiInstances per registration (UI.Instances.Hud)
//   GlobalUsings.g.cs     global using <RootNamespace>;, so a script in any namespace sees the generated types
//   ui.contracts.json     the manifest: asset id, contract name, contract hash and file of every facade. Where it
//                         lies, the next generation writes
//
// Generation is all or nothing: a document that fails to read, two documents sharing a contract name, a name the
// generated code already takes or a registration naming no document fail it with diagnostics and produce no file.
// The writer replaces only what changed and removes the generated files no document produces any more; what it
// returns puts the folder back as it was, so one generation is one undo entry. Private to the editor. Main thread.

namespace conjure::engine {
    class project;
}

namespace conjure::assets {
    class asset_database;
}

namespace conjure::editor::game_ui {

    /// <summary>
    /// The folder of a project's first generated files, relative to its assets folder.
    /// </summary>
    inline constexpr std::string_view GENERATED_UI_FOLDER = "scripts/Generated/UI";

    inline constexpr std::string_view INSTANCES_FILE_NAME = "UiInstances.g.cs";
    inline constexpr std::string_view GLOBAL_USINGS_FILE_NAME = "GlobalUsings.g.cs";
    inline constexpr std::string_view MANIFEST_FILE_NAME = "ui.contracts.json";

    /// <summary>
    /// The suffix of every generated C# file; the writer owns the files of the folder that carry it.
    /// </summary>
    inline constexpr std::string_view GENERATED_SOURCE_SUFFIX = ".g.cs";

    /// <summary>
    /// The namespace of the generated code when Game.csproj names none (the game template's RootNamespace).
    /// </summary>
    inline constexpr std::string_view DEFAULT_ROOT_NAMESPACE = "Game";

    /// <summary>
    /// The diagnostic code of a contract name the project cannot use: another document's, or one the generated code
    /// or the UI library's namespace takes.
    /// </summary>
    inline constexpr std::string_view CONTRACT_NAME_TAKEN = "UI_CONTRACT_NAME_TAKEN";

    /// <summary>
    /// One UI document: its asset path ("assets://ui/hud.ui.json"), its asset id (written to the manifest) and its
    /// source text.
    /// </summary>
    struct ui_document_source {
        std::string assetPath = {};
        assets::asset_id id = {};
        std::string text = {};
    };

    /// <summary>
    /// The registry document whose registrations become UI.Instances.&lt;Name&gt;.
    /// </summary>
    struct ui_registry_source {
        std::string assetPath = {};
        std::string text = {};
    };

    /// <summary>
    /// Everything one generation reads.
    /// </summary>
    struct codegen_input {
        std::string rootNamespace = std::string(DEFAULT_ROOT_NAMESPACE);
        std::vector<ui_document_source> documents = {};
        // The text of a document that a project's widget extends and 'documents' does not hold, one of the engine's; no
        // facade is made of it.
        conjure::ui::ui_source_reader bases = {};
        std::optional<ui_registry_source> registry = std::nullopt;     // none: UiInstances.g.cs lists nothing
    };

    /// <summary>
    /// One generated file: its name inside the generated folder and its text (UTF-8, '\n' line ends).
    /// </summary>
    struct generated_file {
        std::string name = {};
        std::string text = {};

        [[nodiscard]] bool operator==(const generated_file &) const = default;
    };

    /// <summary>
    /// One file of the generated folder in a given state: its text, or nullopt for no file.
    /// </summary>
    struct generated_file_state {
        std::string name = {};
        std::optional<std::string> text = std::nullopt;

        [[nodiscard]] bool operator==(const generated_file_state &) const = default;
    };

    /// <summary>
    /// Why a project contract cannot take 'name' regardless of the other documents, or nullopt when it can:
    /// "UiLibrary" belongs to the UI library's namespace, the names of the generated files and types
    /// (UiInstances, GlobalUsings, UiProfiles, GeneratedUiInstances) would clash with them, and a Windows device
    /// name (CON, NUL, COM1...) cannot name the facade's file. Those tests ignore ASCII case, because the facade's
    /// file is named after the contract and Windows file names do too. The namespaces "Conjure" and "System" and the
    /// name of a public top-level non-generic type of the Conjure SDK (Log, Time, Color, UI, Light,
    /// EntityNotAliveException...) are refused too, compared as C# compares names: a facade is a type in the project's
    /// root namespace, where it would hide that name from the project's scripts. A generic type (AssetRef&lt;T&gt;)
    /// stays free, because C# tells types of one name apart by their number of type parameters.
    /// </summary>
    [[nodiscard]] std::optional<std::string> reserved_contract_name_reason(std::string_view name);

    /// <summary>
    /// The RootNamespace of a Game.csproj's text, or DEFAULT_ROOT_NAMESPACE when it names none (an empty value
    /// included).
    /// </summary>
    [[nodiscard]] std::string read_root_namespace(std::string_view projectFileText);

    /// <summary>
    /// Generates every file of the folder from 'input': the facades sorted by file name, then UiInstances.g.cs,
    /// GlobalUsings.g.cs and the manifest. 'diagnostics' is cleared, then gets every problem: a document's own (as
    /// ui::parse_ui_contract reports them), UI_CONTRACT_NAME_TAKEN for a contract name two documents share (on each
    /// later document, naming both files) or reserved_contract_name_reason refuses, UI_MEMBER_RESERVED_NAME for a
    /// member named like a member the facade declares or inherits (ContractHash, Instance, IsValid, _instance,
    /// ToString...) or another member's event argument type (&lt;Event&gt;Args) and for a registration named like a
    /// member of UiInstances (Get, ToString...), UI_ROOT_NAMESPACE_INVALID for a RootNamespace that is not a C#
    /// namespace, the registry's own problems and UI_ASSET_NOT_FOUND for a registration whose document is not in
    /// 'input'. Any problem fails with DOCUMENT_INVALID, one line per problem ("file:line: code at 'pointer':
    /// message", without ":line" when the line is not known). Supply the open project's resolver to check
    /// the assets each document names before generating any files.
    /// </summary>
    [[nodiscard]] core::result<std::vector<generated_file>> generate_game_ui(
      const codegen_input &input,
      std::vector<conjure::ui::ui_diagnostic> &diagnostics,
      const assets::asset_path_resolver &resolver = {}
    );

    /// <summary>
    /// Reads the UI document at an asset path from any mount of the project (ui::parse_ui_contract's 'bases'):
    /// NOT_FOUND when no asset has exactly that path. 'database' must outlive the reader.
    /// </summary>
    [[nodiscard]] conjure::ui::ui_source_reader document_reader(const assets::asset_database &database);

    /// <summary>
    /// The generation input of an open project: every UI document of the "assets" mount (a primary record whose path
    /// ends in ".ui.json"), read through the database's file system; the registry named by ui.registry if set;
    /// and the RootNamespace of Game.csproj in the project's folder when that file exists.
    /// UI_ASSET_NOT_FOUND (as DOCUMENT_INVALID) when ui.registry names a file the database does not hold; the read's
    /// own error when a source cannot be read. Its 'bases' reads through 'database', which must outlive it.
    /// </summary>
    [[nodiscard]] core::result<codegen_input> collect_project_sources(
      const assets::asset_database &database,
      const engine::project &project,
      std::vector<conjure::ui::ui_diagnostic> &diagnostics
    );

    /// <summary>
    /// Makes 'folder' hold exactly 'files' among the files the generator owns (its regular files ending in
    /// GENERATED_SOURCE_SUFFIX, and MANIFEST_FILE_NAME): removes every owned file 'files' does not name, then writes
    /// each file whose text differs (atomically, creating the folder), so a facade renamed only in case survives on a
    /// file system that ignores case. Other files and subfolders are left alone. Returns the earlier state of every
    /// file it changed, in the order it changed them: an empty list when nothing changed, and what
    /// apply_generated_files takes to undo the write. All or nothing: IO_FAILURE naming the file when a write or a
    /// removal fails, after the files changed before it are put back. On failure outUnchanged tells
    /// the enclosing batch whether the original contents were preserved.
    /// </summary>
    [[nodiscard]] core::result<std::vector<generated_file_state>> write_generated_files(
      const std::filesystem::path &folder,
      std::span<const generated_file> files,
      bool *outUnchanged = nullptr
    );

    /// <summary>
    /// Puts each named file of 'folder' in its state (writes the text, or removes the file), in reverse order, and
    /// returns the states it replaced in the order of 'states', so applying the result again redoes the change.
    /// INVALID_ARGUMENT, with nothing changed, for a name the generator does not own; otherwise all or nothing, with
    /// the errors of write_generated_files. 'outUnchanged' tells after a failure whether the files changed before it
    /// are back.
    /// </summary>
    [[nodiscard]] core::result<std::vector<generated_file_state>> apply_generated_files(
      const std::filesystem::path &folder,
      std::span<const generated_file_state> states,
      bool *outUnchanged = nullptr
    );

    /// <summary>
    /// The states as JSON, the arguments of an undo step: [{"name": "Hud.g.cs", "text": "..." or null}, ...].
    /// </summary>
    [[nodiscard]] core::json::document generated_states_to_json(std::span<const generated_file_state> states);

    /// <summary>
    /// Reads generated_states_to_json's form back. INVALID_ARGUMENT for anything else, a name that is not a plain
    /// file name of the generator's included (so an undo step can never reach outside the folder).
    /// </summary>
    [[nodiscard]] core::result<std::vector<generated_file_state>> generated_states_from_json(
      const core::json::value &json
    );
}
