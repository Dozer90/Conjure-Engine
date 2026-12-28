#pragma once

#include "conjure/ui/contract.h"
#include "conjure/ui/store.h"
#include "conjure/ui/ui_registry.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// An imported UI document (docs/design/19_ui_system.md 18.1, 18.5): a `.ui.json` file compiled to a program, loaded
// through the asset manager as the type "conjure.ui.document".
//
//   assets::asset_handle<ui::ui_document> hud = manager.load<ui::ui_document>(hudId);
//   const ui::contract &contract = hud.get()->contract();
//
// A document is immutable after load and cheap to copy: copies share the compiled program. The members() layouts
// (store.h) are what an instance's store is built from; the bytes a default views live as long as any copy of the
// document.
//
// The import refuses a document with any problem, reporting every schema problem with its file, JSON pointer and line,
// and then, when there are none, every asset path no asset has; forms of schema 1 this version of the engine does not
// run are refused with UI_NOT_YET_SUPPORTED, never ignored.

namespace conjure::ui {

    namespace detail {
        struct ui_program;
    }

    /// <summary>
    /// The "format" a UI document declares, its schema version and its file extension.
    /// </summary>
    inline constexpr std::string_view UI_DOCUMENT_FORMAT = "conjure.ui";
    inline constexpr u32 UI_DOCUMENT_VERSION = 1;
    inline constexpr std::string_view UI_DOCUMENT_EXTENSION = ".ui.json";

    /// <summary>
    /// Where a text-drawing node's font family comes from (12.8): none of its own (the context's default family),
    /// a family it names, or a binding, whose value may name none, which draws in the default family.
    /// </summary>
    enum class text_family_source : u8 {
        NONE,
        LITERAL,
        BOUND
    };

    /// <summary>
    /// One text-drawing node of a document, for the font-use analysis of an export.
    /// </summary>
    struct text_node {
        u32 nodeId = 0;                     // as the document that has the node writes it
        u32 levelsUp = 0;                   // which that is: 0 the document, 1 the one it extends, 2 that one's base
        std::string name = {};              // the node's name; empty when it has none
        text_family_source source = text_family_source::NONE;
        assets::asset_id family = {};       // the font document the node names; null when it names none

        [[nodiscard]] bool operator==(const text_node &) const = default;
    };

    /// <summary>
    /// A compiled UI document: its contract, the store layout of its members and its text nodes.
    /// </summary>
    class CONJURE_API ui_document {
        private:
            std::shared_ptr<const detail::ui_program> mProgram = nullptr;
            assets::asset_id mId = {};
            ui::contract mContract = {};
            std::vector<member_layout> mMembers = {};
            std::shared_ptr<const std::vector<std::string>> mDefaults = nullptr;    // what some of the defaults view
            std::vector<text_node> mTextNodes = {};

        public:
            ui_document();
            ~ui_document();

            ui_document(const ui_document &other);
            ui_document &operator=(const ui_document &other);
            ui_document(ui_document &&other) noexcept;
            ui_document &operator=(ui_document &&other) noexcept;

        public:
            /// <summary>
            /// Reads a cooked document. Fails with DOCUMENT_INVALID for a payload this build did not cook or that is
            /// damaged.
            /// </summary>
            [[nodiscard]] static core::result<ui_document> from_payload(
              assets::asset_id id,
              std::span<const std::byte> payload
            );

            /// <summary>
            /// The document's asset id (null for one read outside the asset manager).
            /// </summary>
            [[nodiscard]] assets::asset_id id() const noexcept {
                return mId;
            }

            /// <summary>
            /// The exposed contract.
            /// </summary>
            [[nodiscard]] const ui::contract &contract() const noexcept {
                return mContract;
            }

            /// <summary>
            /// The contract's hash (contract.h): what the generated C# facade checks before it binds.
            /// </summary>
            [[nodiscard]] u64 contract_hash() const noexcept {
                return mContract.hash;
            }

            /// <summary>
            /// The store layout by member index: the properties, then the members the exposed elements list.
            /// </summary>
            [[nodiscard]] std::span<const member_layout> members() const noexcept {
                return mMembers;
            }

            /// <summary>
            /// The text-drawing nodes, in document order.
            /// </summary>
            [[nodiscard]] std::span<const text_node> text_nodes() const noexcept {
                return mTextNodes;
            }

            /// <summary>
            /// The compiled program the runtime executes; null for a default-constructed document.
            /// </summary>
            [[nodiscard]] const std::shared_ptr<const detail::ui_program> &program() const noexcept {
                return mProgram;
            }
    };

    /// <summary>
    /// Reads the source text of the document at an asset path, for a widget that extends it.
    /// </summary>
    using ui_source_reader = std::function<core::result<std::string>(std::string_view path)>;

    /// <summary>
    /// JSON pointers to asset literals in this file, including bindings, defaults, and its direct
    /// base widget. The reader resolves inheritance so moves leave captions and other files alone.
    /// If supplied, inherited receives each inherited path and the source file that stores it.
    /// required receives the local pointers to widget paths that can be replaced but cannot be cleared.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<std::string>> document_asset_pointers(
      std::string_view text,
      std::string_view file,
      const ui_source_reader &bases = {},
      const std::function<void(std::string_view path, std::string_view source)> &inherited = {},
      const std::function<void(std::string_view pointer)> &required = {}
    );

    /// <summary>
    /// Reads only a document's contract from its source text, for the C# facade generator. 'diagnostics' is cleared,
    /// then gets every problem of the document, each naming 'file'; any problem fails with DOCUMENT_INVALID, one line
    /// per problem. Supplying the project's resolver also checks every asset path as at import. A widget that
    /// extends another has the whole contract, including inherited members. Its bases are read through 'bases',
    /// without which it is refused.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<contract> parse_ui_contract(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics,
      const assets::asset_path_resolver &resolver = {},
      const ui_source_reader &bases = {}
    );

    /// <summary>
    /// The text nodes of a cooked document, without loading it (an export's font-use analysis reads cooked blobs).
    /// Fails like ui_document::from_payload.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<text_node>> read_text_nodes(std::span<const std::byte> payload);
}

CONJURE_DECLARE_ASSET_TYPE(conjure::ui::ui_document, "conjure.ui.document");
