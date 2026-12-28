#pragma once

#include "editor/core/commands/asset_move.h"
#include "editor/core/commands/asset_usage.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/vfs/native_file_system.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace conjure::editor::resolving {

    struct choice {
        std::string action = "";
        std::string to = "";
        std::string destination = "";
    };

    struct replacement_target {
        assets::asset_id id = {};
        std::string path = "";
        u64 stamp = 0;
    };

    struct plan {
        std::string folder = "";
        inventory items = {};
        std::map<std::string, choice> choices = {};
        std::vector<replacement_target> targets = {};
        std::set<std::string> retained = {};
        std::set<std::string> removed = {};
        moving::changes moves = {};
        bool ready = false;
    };

    // An empty side means that the entity has no such component then.
    struct component_change {
        core::uuid entity = {};
        std::string type = "";
        std::string before = "";
        std::string after = "";
    };

    struct parking {
        std::string name = "";
        bool folder = false;
    };

    struct history {
        moving::location root = {};
        std::vector<moving::replacement> documents = {};
        std::vector<component_change> live = {};
        std::vector<replacement_target> targets = {};
        std::vector<std::pair<std::string, std::string>> relocations = {};
        std::vector<parking> parked = {};
        std::vector<assets::asset_database::folder_records> records = {};
        std::vector<assets::asset_id> ids = {};
        std::set<std::string> names = {};
        std::map<std::string, std::string> contents = {};
        // Each file as it was when its contents were read. The same file in the same state isn't read again.
        std::map<std::string, core::vfs::native_file_identity> states = {};
        std::shared_ptr<undo_payload> slot = {};
        std::string folder = "";
        std::string scene = "";
        std::map<std::string, u64> uses = {};   // a digest for each file, and one for the open scene
        u64 bytes = 0;
        bool dirty = false;
        bool closeScene = false;
        std::vector<std::pair<std::string, std::string>> transfers = {};
        std::set<std::string> absent = {};
        std::set<std::string> inherited = {};    // refresh without editing these widgets

        [[nodiscard]] usize memory() const noexcept;
    };

    [[nodiscard]] core::result<u64> target_stamp(const moving::location &root, const std::string &path);
    [[nodiscard]] core::result<void> collect_edits(editor_context &context, plan &work, history &saved);
    [[nodiscard]] core::result<void> apply_live(editor_context &context, const history &saved, bool undo);
    // Whether the rest of the folder can go while some of its files stay.
    [[nodiscard]] core::result<void> check_rest(const plan &work);
    [[nodiscard]] core::result<void> prepare_files(editor_context &context, plan &work, history &saved);
    [[nodiscard]] core::result<void> exchange(
      command_invocation &invocation, const history &saved, bool undo, bool first
    );
    [[nodiscard]] core::result<command_outcome> execute(
      command_invocation &invocation, command_outcome outcome, plan &work
    );
    [[nodiscard]] core::result<command_outcome> replay(command_invocation &invocation, const history &saved);

    [[nodiscard]] core::result<plan> preview(
      command_invocation &invocation, command_outcome &outcome, inventory items,
      std::string_view folder, std::string_view listing
    );

    void keep_resolution(command_inverse &inverse, std::shared_ptr<history> saved);

}   // namespace conjure::editor::resolving
