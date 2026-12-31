#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {

    class editor_context;

    namespace resolving {

        enum class storage : u8 {
            ASSET,
            SCRIPT,
            PATH,
            REQUIRED_PATH,   // a widget that must be named even in a form not yet playable
            INHERITED,  // the pointer holds the source file, not a field to patch in the derived widget
            INSTANCE,   // of a prefab: it can be unpacked, but never take another prefab
            UNCHECKED,  // a document that must be skipped, even if its last good import named an asset
            UNCERTAIN
        };

        // owner is the containing file. A nonempty entity identifies a live slot in the edit scene.
        //
        // An open scene whose text names its parts has its places in that text (text is true), and only there: what
        // a copy shows by its prefab's word is no place of the scene's. 'pointer' leads into the text as it was
        // written for the inventory, and 'entity' only says that the place is in the open scene.
        struct site {
            std::string owner = "";
            std::string entity = "";
            std::string component = "";
            std::string pointer = "";
            storage kind = storage::UNCERTAIN;
            std::string reason = "";
            u64 stamp = 0;
            bool text = false;
            // A nested copy has a stable address in pointer (GUID or part path), even in unsorted text.
            assets::asset_id expectedPrefab = {};
        };

        struct item {
            std::string key = "";       // uuid for a record, canonical path for a loose file
            std::string path = "";      // primary path, shared by the parts
            std::string type = "";
            std::string part = "";
            bool missing = false;
            std::vector<site> sites = {};
        };

        using inventory = std::map<std::string, item, std::less<>>;

        struct user_file {
            std::string path = {};
            std::string importer = {};
            bool untitled = false;
        };

        // One per search. Count from the first changed revision, even if importing more files keeps
        // resetting the quiet period. Only called while the index is newer than the one searched.
        class usage_refresh {
            private:
                u64 mRevision = 0;
                u32 mAge = 0;
                u32 mQuiet = 0;

            public:
                [[nodiscard]] bool due(u64 revision) noexcept {
                    mQuiet = mAge != 0 && mRevision == revision ? mQuiet + 1 : 0;
                    mRevision = revision;
                    ++mAge;
                    return mQuiet >= 15 || mAge >= 60;
                }
        };

        // Owned by the Properties panel, whose workspace is detached before the project's database goes away.
        // Keep a complete answer through a refresh, but never through a change of asset or project.
        class usage_search {
            private:
                struct work;
                std::unique_ptr<work> mWork{};
                std::optional<std::vector<user_file>> mLast = {};

            public:
                usage_search();
                ~usage_search();

                void cancel();
                [[nodiscard]] const std::vector<user_file> *poll(editor_context &context, assets::asset_id id);
        };

        // A model may name its side files in another letter case, which a case-insensitive volume finds as well.
        // Finds the one listed file such a spelling stands for, unless a file of its own has that spelling.
        struct other_spellings {
            std::filesystem::path assets = {};
            std::map<std::string, std::string> files = {};

            void add(const std::string &path);
            [[nodiscard]] std::string find(std::string_view path) const;
        };

        [[nodiscard]] core::result<inventory> inspect(
          editor_context &context, std::span<const assets::asset_id> ids, const std::set<std::string> &files = {},
          bool includeLive = true
        );
        [[nodiscard]] core::json::document broken_users(
          const inventory &items, std::span<const std::string> otherOwners = {}
        );

    }   // namespace resolving
}   // namespace conjure::editor
