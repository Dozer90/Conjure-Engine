#pragma once

#include "conjure/ui/handles.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>
#include <vector>

// The project's UI registry document, `.uiregistry.json` (docs/design/19_ui_system.md 6.2): the named instances the
// runtime creates and registers, the cook root for documents only code names (18.5) and the source of the generated
// UI.Instances.<Name>. This build creates STARTUP entries when the runtime starts or Play begins, before any script's
// OnCreate; MANUAL entries, profiles and drag types belong to later waves and are refused with UI_NOT_YET_SUPPORTED.
//
//   {
//     "format": "conjure.ui_registry",
//     "version": 1,
//     "instances": [ { "name": "Gameplay", "asset": "assets://ui/gameplay_hud.ui.json", "create": "STARTUP" } ]
//   }
//
//   std::vector<ui::ui_diagnostic> diagnostics;
//   core::result<ui::registry_document> registry = ui::parse_registry_document(text, diagnostics);
//   // on failure: diagnostics[i].code "UI_DUPLICATE_NAME", pointer "/instances/1/name", line 7

namespace conjure::ui {

    /// <summary>
    /// The registry document's "format" value.
    /// </summary>
    inline constexpr std::string_view REGISTRY_FORMAT = "conjure.ui_registry";

    /// <summary>
    /// The registry schema version this build reads and writes.
    /// </summary>
    inline constexpr u32 REGISTRY_VERSION = 1;

    /// <summary>
    /// When a registry entry's instance is created (19 6.2).
    /// </summary>
    enum class registry_create : u8 {
        STARTUP,    // created (hidden) and registered when the runtime starts or Play begins
        MANUAL      // created by Game code with UI.Create (a later wave; refused when read)
    };

    /// <summary>
    /// One registration: the name Game code uses, the document as written ("assets://ui/hud.ui.json") and when it
    /// is created. The importer resolves the path to an asset id.
    /// </summary>
    struct registry_entry {
        std::string name = {};
        std::string asset = {};
        registry_create create = registry_create::STARTUP;

        [[nodiscard]] bool operator==(const registry_entry &) const = default;
    };

    /// <summary>
    /// A registry document: its registrations in file order.
    /// </summary>
    struct CONJURE_API registry_document {
        std::vector<registry_entry> instances = {};
        std::string startScreen = {};    // Registration name of the initial base screen. Empty starts hidden.

        /// <summary>
        /// The entry registered under 'name', or nullptr.
        /// </summary>
        [[nodiscard]] const registry_entry *find(std::string_view name) const noexcept;

        [[nodiscard]] bool operator==(const registry_document &) const = default;
    };

    /// <summary>
    /// One problem found in a UI document (19 18.5, 24.1): a stable code ("UI_DUPLICATE_NAME"), the file
    /// ("assets://ui/project.uiregistry.json"; "" when the reader was given none), the JSON pointer of the value at
    /// fault ("/instances/1/name"; "" for the whole document), a 1-based line (its member's key; for a value with no
    /// key of its own, such as an array item, the line of the member that holds it; 0 when unknown) and a sentence
    /// for the game maker.
    /// </summary>
    struct ui_diagnostic {
        std::string code = {};
        std::string file = {};
        std::string pointer = {};
        u32 line = 0;
        std::string message = {};
    };

    /// <summary>
    /// True for a name Game code can use as UI.Instances.&lt;Name&gt;: an ASCII letter or '_' followed by letters,
    /// digits and '_', at most 64 bytes, and not a reserved C# keyword ("class", "int"), so the generated property
    /// compiles without an '@'.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_registration_name(std::string_view name) noexcept;

    /// <summary>
    /// Reads a registry document strictly. 'diagnostics' is cleared, then gets every problem the reader finds, in line
    /// order, each naming 'file'; any problem fails the read with DOCUMENT_INVALID, one line per problem. A bad
    /// "format" or "version" stops the read there, so the members after it are not checked. Codes: UI_JSON_INVALID (not
    /// JSON, with the parser's line), UI_SCHEMA (a missing or unknown member, a value of the wrong type, another format
    /// or version), UI_REGISTRATION_NAME_INVALID (is_registration_name false), UI_DUPLICATE_NAME (a name used twice),
    /// UI_ASSET_PATH_INVALID (not "&lt;mount&gt;://&lt;path&gt;", or a path with an empty, "." or ".." segment or a
    /// backslash) and UI_NOT_YET_SUPPORTED ("create": "MANUAL", "profiles", "dragTypes").
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<registry_document> parse_registry_document(
      std::string_view json,
      std::vector<ui_diagnostic> &diagnostics,
      std::string_view file = {}
    );

    /// <summary>
    /// The canonical text of a registry document: two-space indentation, members in schema order, "create" always
    /// written, a final newline. parse_registry_document reads it back equal, and writing that again gives the same
    /// bytes. 'document' is assumed valid (names and paths as parse_registry_document accepts them).
    /// </summary>
    [[nodiscard]] CONJURE_API std::string write_registry_document(const registry_document &document);
}
