#include "editor/core/commands/asset_undo_files.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "editor/core/commands/command_support.h"

#include "conjure/core/uuid.h"

#include <format>
#include <string>

namespace conjure::editor::support {

    core::result<std::shared_ptr<undo_payload>> undo_file(
      editor_context &context,
      std::string_view name,
      std::string_view path
    ) {
        std::shared_ptr<undo_payload> payload = context.undo_payloads().find(name);
        if (payload == nullptr) {
            return io_error(std::format("undo has no copy of '{}' any more", path));
        }
        return payload;
    }

    core::result<void> check_undo_file(editor_context &context, undo_payload &payload, bool &outRetry) {
        outRetry = false;
        switch (context.undo_payloads().state_of(payload)) {
            case undo_file_state::INTACT:
                return core::result<void>::success();
            case undo_file_state::GONE:
                return io_error(std::format("the copy undo kept of '{}' is gone", payload.asset()));
            case undo_file_state::CHANGED:
                payload.rescue();
                return io_error(std::format("another program changed the copy undo kept of '{}'", payload.asset()));
            case undo_file_state::UNREACHABLE:
                outRetry = true;
                break;
        }
        return io_error(std::format("cannot reach the copy undo kept of '{}'", payload.asset()));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // undo_file_keeper

    undo_file_keeper::undo_file_keeper(editor_context &context, bool needsAll) :
        mStore(&context.undo_payloads()),
        mNeedsAll(needsAll) {}

    core::result<void> undo_file_keeper::expect_named(editor_context &context, const core::json::value &keepFiles) {
        if (!keepFiles.is_object()) {
            return invalid_args("args.keepFiles: expected an object of uuids and undo files");
        }
        for (const core::json::member entry : keepFiles.members()) {
            const std::optional<core::uuid> id = core::uuid::parse(entry.key);
            if (!id.has_value()) {
                return invalid_args(std::format("args.keepFiles: '{}' is no uuid", entry.key));
            }
            const assets::asset_database *database = context.asset_database();
            const std::string path =
              database != nullptr ? database->asset_path_of(*id).value_or(id->to_string()) : id->to_string();
            CONJURE_TRY_ASSIGN(std::shared_ptr<undo_payload> payload, undo_file(context, entry.item.as_string(), path));
            expect(*id, std::move(payload));
        }
        return core::result<void>::success();
    }

    void undo_file_keeper::expect(const assets::asset_id &id, std::shared_ptr<undo_payload> payload) {
        mPayloads.emplace_back(id, std::move(payload));
    }

    std::shared_ptr<undo_payload> undo_file_keeper::payload_of(const assets::asset_id &id) const {
        for (const auto &[expected, payload] : mPayloads) {
            if (expected == id) {
                return payload;
            }
        }
        return nullptr;
    }

    core::json::document undo_file_keeper::named() const {
        core::json::document names = core::json::document::object();
        for (const auto &[id, payload] : mPayloads) {
            names.set(id.to_string(), payload->name());
        }
        return names;
    }

    std::vector<std::shared_ptr<undo_payload>> undo_file_keeper::payloads() const {
        std::vector<std::shared_ptr<undo_payload>> list = {};
        list.reserve(mPayloads.size());
        for (const auto &entry : mPayloads) {
            list.push_back(entry.second);
        }
        return list;
    }

    core::result<bool> undo_file_keeper::keep(
      const assets::asset_id &id,
      core::vfs::file_system &files,
      std::string_view path
    ) {
        const std::shared_ptr<undo_payload> payload = payload_of(id);
        if (payload == nullptr) {
            return false;
        }
        core::result<bool> taken = mStore->take(*payload, files, path);
        if (taken.has_value()) {
            return taken;
        }
        const bool forRedo = payload->use() == undo_payload_use::REDO;
        if (forRedo && !mNeedsAll) {
            if (!payload->holds_contents()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "An undone import cannot be redone: {}.", taken.get_error().message());
            }
            return false;
        }
        mFailure = taken.get_error();
        mUndoFailed = !forRedo;
        return taken;
    }

    core::result<void> undo_file_keeper::give_back(
      const assets::asset_id &id,
      core::vfs::file_system &files,
      std::string_view path
    ) {
        const std::shared_ptr<undo_payload> payload = payload_of(id);
        if (payload == nullptr) {
            return internal("no undo file for the source to be put back");
        }
        return mStore->give_back(*payload, files, path);
    }
}
