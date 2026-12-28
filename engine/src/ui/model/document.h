#pragma once

#include "json_reader.h"
#include "literal.h"
#include "program.h"

#include "conjure/ui/ui_registry.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The UI document reader (docs/design/19_ui_system.md 18.1, 18.8): `.ui.json` text to a ui_program, with every
// problem as a ui_diagnostic. The binding compiler (binding_compiler.h) is its part for `bindings`, the literals
// (literal.h) its part for values.

namespace conjure::ui::detail {

    /// <summary>
    /// The "format" value of a UI document.
    /// </summary>
    inline constexpr std::string_view DOCUMENT_FORMAT = "conjure.ui";

    /// <summary>
    /// What the file name of a UI document ends in.
    /// </summary>
    inline constexpr std::string_view DOCUMENT_EXTENSION = ".ui.json";

    /// <summary>
    /// The schema version this build reads.
    /// </summary>
    inline constexpr u32 DOCUMENT_VERSION = 1;

    /// <summary>
    /// What the checks of the stored forms (stored_forms.h) and of the bindings need to know of a node and the program
    /// does not say.
    /// </summary>
    struct node_facts {
        u16 templateOf = PROGRAM_NONE;      // the repeat whose inline template holds the node
        u16 record = PROGRAM_NONE;          // a repeat's: the record of its rows, where it is known
        bool popup = false;
        bool hover = false;                 // raises the hover events: by its form, or as a popup's anchor
        bool textInput = false;
        bool drag = false;
        bool valueDrag = false;
        bool dragSource = false;
        bool dropTarget = false;
        bool paged = false;                 // a scroll view with "paging"
        bool repeat = false;
        bool prompts = false;               // a repeat over the live prompts
        bool tree = false;
        bool opaque = false;                // its rows are another document's nodes
        bool nested = false;                // it is another document's root
        bool focusable = false;
        bool unfocusable = false;           // it says so
        bool group = false;                 // a toggle group
    };

    /// <summary>
    /// Who may name a member (7.7), each level with the ones before it: its own document, those that extend it, those
    /// that nest it, and Game code.
    /// </summary>
    enum class member_access : u8 {
        PRIVATE,
        PROTECTED,
        PUBLIC,
        EXPOSED
    };

    /// <summary>
    /// What a member is; the values are hashed (contract.cpp).
    /// </summary>
    enum class member_sort : u8 {
        PROPERTY = 0,
        EVENT = 1,
        FUNCTION = 3
    };

    /// <summary>
    /// A member below EXPOSED (`members`). A property has its kind and its rows' record where they could be read.
    /// 'signature' holds what else its generated C# depends on: a property's type, an event's payload, a function's
    /// parameters and completion event.
    /// </summary>
    struct own_member {
        u32 id = 0;
        std::string name = {};
        member_sort sort = member_sort::PROPERTY;
        member_access access = member_access::PRIVATE;
        std::optional<program_kind> kind = {};
        u16 record = PROGRAM_NONE;
        std::string signature = {};
        std::vector<std::string> types = {};        // the enums and records the signature names
    };

    /// <summary>
    /// A property the document sees, exposed or below: what a form that names it has to know.
    /// </summary>
    struct member_facts {
        std::optional<program_kind> kind = {};      // empty when a member below EXPOSED does not say it well
        program_asset_type assetType = program_asset_type::ANY;
        u16 record = PROGRAM_NONE;                  // the record of a LIST's rows
        u16 property = PROGRAM_NONE;                // its place in the contract; PROGRAM_NONE below EXPOSED
        bool input = false;                         // only Game code writes it
    };

    /// <summary>
    /// A read document: the program with every ASSET value's id still null, the ASSET literals to resolve, the forms
    /// that are read and that the runtime does not run yet ('later', each a finished UI_NOT_YET_SUPPORTED), and the
    /// warnings. 'later' and 'warnings' name no file.
    /// </summary>
    struct parsed_document {
        ui_program program = {};
        std::vector<asset_site> assets = {};
        std::vector<ui_diagnostic> later = {};
        std::vector<ui_diagnostic> warnings = {};
        std::vector<own_member> ownMembers = {};
        std::vector<node_facts> facts = {};                     // by the program's node index
        std::unordered_map<u32, u16> nodeIndices = {};          // each node's index by its id
        std::unordered_map<std::string, u16> memberIndices = {};    // the contract's members by name (index_members)
        std::unordered_map<std::string, usize> ownIndices = {};     // in ownMembers, by name
        std::unordered_map<u32, usize> ownIds = {};                 // in ownMembers, by id

        /// <summary>
        /// The index of the node with that id.
        /// </summary>
        [[nodiscard]] std::optional<u16> find_node(u32 id) const;

        /// <summary>
        /// program_contract::find through the index, which index_members() makes once the contract is read, and again
        /// once its elements are, whose members come before the events.
        /// </summary>
        [[nodiscard]] u16 find_member(std::string_view name) const;
        void index_members();

        /// <summary>
        /// The property with that name, exposed or below.
        /// </summary>
        [[nodiscard]] std::optional<member_facts> find_property(std::string_view name) const;

        /// <summary>
        /// The member below EXPOSED with that name or id, or nullptr.
        /// </summary>
        [[nodiscard]] const own_member *find_own(std::string_view name) const;
        [[nodiscard]] const own_member *find_own(u32 id) const;
    };

    /// <summary>
    /// Checks "format" and "version" among a root's members, before anything else is read. False after reporting one
    /// that is missing, wrong or newer than this build.
    /// </summary>
    [[nodiscard]] bool check_header(json_reader &reader, std::span<const json_member> members);

    /// <summary>
    /// True after reporting UI_ACCESS_DENIED: 'member' is PRIVATE to another document of the chain than the one that
    /// 'written', the text naming it, stands in. nullptr is no such member.
    /// </summary>
    [[nodiscard]] bool deny_access(
      json_reader &reader,
      const own_member *member,
      std::string_view written,
      std::string pointer,
      u32 line
    );

    /// <summary>
    /// The public hash (7.7; contract.cpp has the bytes): the contract's members and the PUBLIC ones, each with its
    /// access.
    /// </summary>
    [[nodiscard]] u64 compute_public_hash(const parsed_document &document);

    /// <summary>
    /// The kind with that name (program_kind_name).
    /// </summary>
    [[nodiscard]] std::optional<program_kind> find_kind(std::string_view name) noexcept;

    /// <summary>
    /// Finds an asset by path; nothing when no record has that path.
    /// </summary>
    using asset_resolver = std::function<std::optional<core::uuid>(std::string_view path)>;

    /// <summary>
    /// Reads the text of the document at an asset path, for a document that extends it.
    /// </summary>
    using document_source = std::function<core::result<std::string>(std::string_view path)>;

    /// <summary>
    /// Reads a UI document strictly. 'diagnostics' is cleared, then gets every problem, each naming 'file'; any
    /// problem fails with DOCUMENT_INVALID (json_reader.h's document_error). A bad "format" or "version" stops the
    /// read there. A document that extends another is read whole, its bases through 'bases' (inheritance.h); what is
    /// said of it then names the file of the chain it stands in.
    /// </summary>
    [[nodiscard]] core::result<parsed_document> parse_document(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics,
      const document_source &bases = {}
    );

    /// <summary>
    /// Resolves every ASSET literal of 'document' through 'resolver' and fills the program's dependency list; a path
    /// no asset has is UI_ASSET_NOT_FOUND. 'diagnostics' gets the problems, each naming 'file'; any problem fails with
    /// DOCUMENT_INVALID.
    /// </summary>
    [[nodiscard]] core::result<ui_program> resolve_document(
      parsed_document document,
      const asset_resolver &resolver,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    );
}
