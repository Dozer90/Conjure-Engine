#pragma once

#include "document.h"
#include "json_reader.h"
#include "program.h"

#include "conjure/core/types.h"

#include <optional>
#include <string_view>
#include <vector>

// Widget inheritance (docs/design/19_ui_system.md 18.9, D60, D130): a WIDGET that "extends" another one holds only what
// it changes. Its chain of bases is read, and their JSON trees are put together, the root of the chain first, into the
// tree the document would be if it were written out whole. The document reader then reads that one tree by its ordinary
// rules, so nothing of a derived document is checked twice or differently.
//
//   "extends"            the base's asset path
//   "add"                nodes put into inherited parents
//   "overrides"          members of inherited nodes that get another value: {"node": "^3", "prop": "layout.x.position",
//                        "value": 4}; "repeat" replaces an inherited repeat's template (D130)
//   "memberOverrides"    an inherited property's default, an inherited overridable function's body
//   "bindings"           replace the inherited one on the same node and property; "source": null removes it
//   other lists          come after the inherited ones; other members replace the inherited one
//
// An inherited node, member or reaction is named "^12", id 12 of the document one level up, "^^3" two levels up. The
// json_reader turns ids into qualified ones, depth << 24 | id with the chain's root at depth 0, and keeps for every
// value the document it came from, so each problem names the file, the pointer and the line where it is written.

namespace conjure::ui::detail {

    /// <summary>
    /// The most documents in a chain: a widget and three ancestors.
    /// </summary>
    inline constexpr usize MAX_EXTENDS_DEPTH = 4;

    /// <summary>
    /// Puts the chain of 'reader''s document together and gives the reader the flattened tree as its root. Returns its
    /// ancestors, the nearest first, or nothing after reporting what is wrong: the document is not read then. 'file' is
    /// the document's asset path ("" when unknown: its mount is not checked then). 'warnings' gets what lets it load.
    /// </summary>
    [[nodiscard]] std::optional<std::vector<program_ancestor>> flatten_chain(
      json_reader &reader,
      std::string_view file,
      const document_source &bases,
      std::vector<ui_diagnostic> &warnings
    );
}
