#include "editor/core/project_rename.h"

#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/engine/project.h"

#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace conjure::editor {

    namespace {
        namespace vfs = core::vfs;

        [[nodiscard]] std::string rename_path(const std::filesystem::path &path) {
            const auto text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        [[nodiscard]] core::result<void> check_writable(const std::filesystem::path &path) {
            using perms = std::filesystem::perms;
            std::error_code error = {};
            const auto mode = std::filesystem::symlink_status(core::native_path(path), error).permissions();
            constexpr auto WRITE = perms::owner_write | perms::group_write | perms::others_write;
            if (error || mode == perms::unknown || (mode & WRITE) == perms::none) {
                return core::make_error(core::error_code::IO_FAILURE, "Cannot change '{}'.", rename_path(path));
            }
            return core::status::success();
        }
    }

    core::result<std::shared_ptr<const project_rename>> project_rename::inspect(
      const std::filesystem::path &selected
    ) {
        if (selected.filename() != engine::PROJECT_FILE_NAME) {
            return std::shared_ptr<const project_rename>();
        }
        const auto root = selected.parent_path();
        const auto request = std::make_shared<project_rename>();
        request->source = selected;
        CONJURE_TRY_ASSIGN(request->folder, vfs::identify_native_directory(root));
        CONJURE_TRY_ASSIGN(request->file, vfs::identify_native_file(selected));
        vfs::native_file_system files(root, true);
        CONJURE_TRY_ASSIGN(request->bytes, files.read_file(engine::PROJECT_FILE_NAME));
        const std::string_view text(
          request->bytes.empty() ? "" : reinterpret_cast<const char *>(request->bytes.data()), request->bytes.size()
        );
        auto parsed = engine::project::parse(text, root, engine::project_parse_warnings::QUIET);
        if (!parsed.has_value()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT, "'{}': {}", rename_path(selected), parsed.get_error().message()
            );
        }
        if (parsed.value().description().cooked) {
            return std::shared_ptr<const project_rename>();
        }
        request->target = parsed.value().file_path();
        CONJURE_TRY(request->verify());
        return std::shared_ptr<const project_rename>(request);
    }

    core::result<void> project_rename::verify(bool moved) const {
        const auto &path = moved ? target : source;
        const auto root = path.parent_path();
        const auto stale = [&]() {
            return core::make_error(
              core::error_code::IO_FAILURE,
              "The file or folder changed. Check '{}' and '{}' and open the project again.",
              rename_path(source), rename_path(target)
            );
        };
        CONJURE_TRY_ASSIGN(const auto directory, vfs::native_kind_of(root));
        if (directory != vfs::native_entry_kind::DIRECTORY) {
            return stale();
        }
        CONJURE_TRY_ASSIGN(const auto parent, vfs::identify_native_directory(root));
        if (folder.volume != parent.volume || folder.file != parent.file || !parent.stableFileNumber) {
            return stale();
        }
        // Folder discovery also rules out a competing manifest, including a dangling link.
        CONJURE_TRY_ASSIGN(const auto selected, engine::project::locate(root));
        if (selected != path) {
            return stale();
        }
        if (!moved) {
            CONJURE_TRY(check_writable(root));
            CONJURE_TRY(check_writable(source));
        }
        vfs::native_file_system files(root, true);
        CONJURE_TRY_ASSIGN(const auto data, files.read_file(rename_path(path.filename())));
        CONJURE_TRY_ASSIGN(const auto current, vfs::identify_native_file(path));
        if (!file.stableFileNumber || !file.same_file_and_time(current) || bytes != data ||
            (!moved && file.changeTime != current.changeTime)) {
            return stale();
        }
        return core::status::success();
    }

    core::result<void> project_rename::commit() const {
        CONJURE_TRY(verify());
        const auto result = vfs::move_native_entry_below(
          source.parent_path(), source.filename(), target.filename(), vfs::native_move::COMMIT
        );
        if (!result.has_value()) {
            return core::make_error(
              core::error_code::IO_FAILURE, "Cannot rename '{}' to '{}': {}",
              rename_path(source), rename_path(target), result.get_error().message()
            );
        }
        const auto checked = verify(true);
        if (!checked.has_value()) {
            return core::make_error(
              core::error_code::IO_FAILURE, "Renamed '{}' to '{}' but could not verify the result. {}",
              rename_path(source), rename_path(target), checked.get_error().message()
            );
        }
        return core::status::success();
    }
}
