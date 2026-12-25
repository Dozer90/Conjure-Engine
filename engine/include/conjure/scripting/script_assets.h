#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"

#include <string_view>

// A project's C# files as assets (#424).
//
//   CONJURE_TRY(scripting::register_asset_types(types, importers));                 // engine start-up, main thread
//
// A script is a source: it is compiled into the game's assembly, so its type is never packed (EXCLUDE_FROM_PACK) and
// no loader reads it. As an asset it has a record, a .meta and a uuid, so the project's asset database knows every
// script, whether scripting runs or not. What an import keeps of the file is canonical JSON with two members, "hash"
// (FNV-1a of its bytes, 16 hexadecimal digits) and "lines", never its text: the asset cache holds no copy of a game's
// source.

namespace conjure::assets {
    class asset_type_registry;
    class importer_registry;
}

namespace conjure::scripting {

    /// <summary>
    /// The asset type of a .cs file, and its importer's id.
    /// </summary>
    inline constexpr std::string_view SCRIPT_SOURCE_TYPE_NAME = "conjure.scripting.script_source";
    inline constexpr std::string_view SCRIPT_SOURCE_IMPORTER_ID = "conjure.scripting.script_source_importer";

    /// <summary>
    /// The extension of a script, matched in any letter case.
    /// </summary>
    inline constexpr std::string_view SCRIPT_SOURCE_EXTENSION = ".cs";

    /// <summary>
    /// Registers the type and its importer. Main thread, from the scripting subsystem's startup, also when it starts no
    /// runtime. Errors are those of the two registries (TYPE_DUPLICATE, ALREADY_EXISTS, ...).
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> register_asset_types(
      assets::asset_type_registry &types,
      assets::importer_registry &importers
    );
}
