#include "engine/export_folder.h"

#include "conjure/engine/export.h"
#include "conjure/engine/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <format>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    constexpr std::string_view NEW_FOLDER = ".conjure_export/new";
    constexpr std::string_view PREVIOUS_FOLDER = ".conjure_export/previous";
    constexpr std::string_view STATE_FILE = ".conjure_export/state.json";
    constexpr std::string_view LOCK_FILE = ".conjure_export/lock";
    constexpr std::string_view STATE_FILE_NAME = "state.json";
    constexpr std::string_view LOCK_FILE_NAME = "lock";
    constexpr u32 STATE_SCHEMA = 1;
    constexpr std::string_view PHASE_WRITING = "writing";
    constexpr std::string_view PHASE_MOVING = "moving";
    constexpr std::string_view PHASE_MOVED = "moved";

    /// <summary>
    /// What state.json says. 'move' is set while 'moving' is.
    /// </summary>
    struct export_state {
        bool moving = false;
        export_move move = {};
    };

    [[nodiscard]] std::string to_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    [[nodiscard]] std::filesystem::path from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    [[nodiscard]] std::string in_folder(std::string_view folder, const std::filesystem::path &relative) {
        return std::format("{}/{}", folder, to_utf8(relative));
    }

    [[nodiscard]] core::json::document path_list(const std::vector<std::filesystem::path> &paths) {
        core::json::document list = core::json::document::array();
        for (const std::filesystem::path &path : paths) {
            list.push_back(to_utf8(path));
        }
        return list;
    }

    [[nodiscard]] std::vector<std::filesystem::path> read_path_list(core::json::value list) {
        std::vector<std::filesystem::path> paths = {};
        paths.reserve(list.size());
        for (const core::json::value item : list) {
            paths.push_back(from_utf8(item.as_string()));
        }
        return paths;
    }

    /// <summary>
    /// Replaces state.json whole, flushed to the disk before the renames it announces.
    /// </summary>
    [[nodiscard]] core::result<void> write_state(
      const std::filesystem::path &folder,
      std::string_view phase,
      const export_move &move = {}
    ) {
        core::json::document state = core::json::document::object();
        state.set("schema", STATE_SCHEMA);
        state.set("phase", phase);
        if (phase == PHASE_MOVING) {
            state.set("aside", path_list(move.aside));
            state.set("folders", path_list(move.folders));
            state.set("files", path_list(move.files));
        }
        return state.write_file(folder / STATE_FILE, true);
    }

    /// <summary>
    /// What the state.json of 'folder' says; one that is missing announced no move. A file this version cannot read is
    /// an error: whether a move has to be undone is then unknown.
    /// </summary>
    [[nodiscard]] core::result<export_state> read_state(const std::filesystem::path &folder) {
        const std::filesystem::path file = folder / STATE_FILE;
        std::error_code ignored = {};
        if (!std::filesystem::exists(file, ignored)) {
            return export_state{};
        }
        CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse_file(file));
        const core::json::value root = document.root();
        const std::string_view phase = root["phase"].as_string();
        const bool known = phase == PHASE_WRITING || phase == PHASE_MOVING || phase == PHASE_MOVED;
        if (root["schema"].as_u64() != STATE_SCHEMA || !known) {
            return core::error(
              core::error_code::UNSUPPORTED,
              std::format("'{}' was not written by this version of Conjure", to_utf8(file))
            );
        }
        export_state state = {};
        state.moving = phase == PHASE_MOVING;
        if (state.moving) {
            state.move.aside = read_path_list(root["aside"]);
            state.move.folders = read_path_list(root["folders"]);
            state.move.files = read_path_list(root["files"]);
        }
        return state;
    }

    /// <summary>
    /// True when the existing entry 'work' is a folder an export made: it holds state.json, or nothing but what comes
    /// before that file (the lock, state.json's own temporary), as after a kill at the very start.
    /// </summary>
    [[nodiscard]] core::result<bool> is_export_work_folder(const std::filesystem::path &work) {
        std::error_code ignored = {};
        if (std::filesystem::symlink_status(work, ignored).type() != std::filesystem::file_type::directory) {
            return false;
        }
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> entries,
          core::vfs::list_native_directory(work)
        );
        const auto isState = [](const core::vfs::native_entry &entry) {
            return to_utf8(entry.path.filename()) == STATE_FILE_NAME;
        };
        const auto isEarly = [](const core::vfs::native_entry &entry) {
            const std::string name = to_utf8(entry.path.filename());
            return name == LOCK_FILE_NAME || name.starts_with(STATE_FILE_NAME);
        };
        return std::any_of(entries.begin(), entries.end(), isState)
          || std::all_of(entries.begin(), entries.end(), isEarly);
    }

    /// <summary>
    /// Removes .conjure_export from 'folder'. state.json goes after the big folders, so a removal that stops halfway
    /// leaves a folder the next export knows as an export's.
    /// </summary>
    [[nodiscard]] core::result<void> remove_work_folder(const std::filesystem::path &folder, core::file_lock &lock) {
        CONJURE_TRY(core::vfs::remove_native_entry(folder / PREVIOUS_FOLDER));
        CONJURE_TRY(core::vfs::remove_native_entry(folder / NEW_FOLDER));
        CONJURE_TRY(core::vfs::remove_native_entry(folder / STATE_FILE));
        lock.release();
        return core::vfs::remove_native_entry(folder / EXPORT_WORK_DIRECTORY);
    }

    /// <summary>
    /// The entry of 'aside' that 'path' is or lies in; nullptr when there is none.
    /// </summary>
    [[nodiscard]] const std::filesystem::path *entry_around(
      const std::vector<std::filesystem::path> &aside,
      const std::filesystem::path &path
    ) {
        const auto holds = [&path](const std::filesystem::path &entry) {
            return std::mismatch(entry.begin(), entry.end(), path.begin(), path.end()).first == entry.end();
        };
        const auto found = std::find_if(aside.begin(), aside.end(), holds);
        return found == aside.end() ? nullptr : &*found;
    }

    [[nodiscard]] core::result<void> do_move(const std::filesystem::path &folder, const export_move &move) {
        core::vfs::native_file_system files(folder, false);
        CONJURE_TRY(files.create_directories(PREVIOUS_FOLDER));
        for (const std::filesystem::path &entry : move.aside) {
            const std::string target = in_folder(PREVIOUS_FOLDER, entry);
            CONJURE_TRY(files.create_directories(to_utf8(from_utf8(target).parent_path())));
            CONJURE_TRY(files.rename(to_utf8(entry), target));
        }
        for (const std::filesystem::path &entry : move.folders) {
            CONJURE_TRY(files.create_directories(to_utf8(entry)));
        }
        for (const std::filesystem::path &entry : move.files) {
            CONJURE_TRY(files.rename(in_folder(NEW_FOLDER, entry), to_utf8(entry)));
        }
        return write_state(folder, PHASE_MOVED);
    }

    /// <summary>
    /// Takes back whatever part of 'move' was done, found from what is where, so that it can also go on with an undo
    /// that was interrupted itself. Then state.json says "writing", and what is left can be removed.
    /// </summary>
    [[nodiscard]] core::result<void> undo_move(const std::filesystem::path &folder, const export_move &move) {
        core::vfs::native_file_system files(folder, false);
        for (auto entry = move.files.rbegin(); entry != move.files.rend(); ++entry) {
            const std::string written = in_folder(NEW_FOLDER, *entry);
            const std::string placed = to_utf8(*entry);
            if (!files.exists(written) && files.exists(placed)) {
                // Somebody may have tidied up in .conjure_export since; the earlier files come back all the same.
                CONJURE_TRY(files.create_directories(to_utf8(from_utf8(written).parent_path())));
                CONJURE_TRY(files.rename(placed, written));
            }
        }
        for (auto entry = move.folders.rbegin(); entry != move.folders.rend(); ++entry) {
            // A folder of the earlier export that never went aside is not the one this move creates.
            const std::filesystem::path *around = entry_around(move.aside, *entry);
            if (around != nullptr && !files.exists(in_folder(PREVIOUS_FOLDER, *around))) {
                continue;
            }
            const std::string created = to_utf8(*entry);
            if (files.exists(created)) {
                // Refuses a folder that something was put into meanwhile.
                CONJURE_TRY(files.remove(created));
            }
        }
        for (auto entry = move.aside.rbegin(); entry != move.aside.rend(); ++entry) {
            const std::string kept = in_folder(PREVIOUS_FOLDER, *entry);
            const std::string original = to_utf8(*entry);
            if (!files.exists(kept)) {
                continue;
            }
            if (files.exists(original)) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format("'{}' is in the way of the file the export put aside", to_utf8(folder / *entry))
                );
            }
            CONJURE_TRY(files.rename(kept, original));
        }
        return write_state(folder, PHASE_WRITING);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

export_folder::export_folder(std::filesystem::path folder) :
    mFolder(std::move(folder)) {}

export_folder::export_folder(export_folder &&other) noexcept :
    mFolder(std::exchange(other.mFolder, {})),
    mLock(std::move(other.mLock)) {}

export_folder::~export_folder() {
    if (mFolder.empty()) {
        return;
    }
    // A move that could not be undone stays for repair_interrupted_export(): its files are the earlier export's.
    const bool keep = holds_interrupted_move(mFolder);
    const core::result<void> removed = keep ? core::result<void>::success() : remove_work_folder(mFolder, mLock);
    if (!removed.has_value()) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "export: the unfinished export in '{}' could not be removed ({}); the next export into the folder does it",
          to_utf8(mFolder / EXPORT_WORK_DIRECTORY),
          removed.get_error().message()
        );
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<export_folder> export_folder::create(const std::filesystem::path &folder) {
    CONJURE_TRY(repair_interrupted_export(folder));
    core::vfs::native_file_system files(folder, false);
    CONJURE_TRY(files.create_directories(EXPORT_WORK_DIRECTORY));
    CONJURE_TRY_ASSIGN(
      core::file_lock lock,
      core::file_lock::try_acquire(folder / LOCK_FILE, core::file_lock_open::CREATE)
    );
    if (!lock.held()) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("another export is writing into '{}'", to_utf8(folder))
        );
    }
    // From here on the destructor removes the folder.
    export_folder created(folder);
    created.mLock = std::move(lock);
    CONJURE_TRY(write_state(folder, PHASE_WRITING));
    CONJURE_TRY(files.create_directories(NEW_FOLDER));
    return created;
}

std::filesystem::path export_folder::output() const {
    return mFolder / NEW_FOLDER;
}

core::result<export_move> export_folder::plan_move(std::span<const std::filesystem::path> earlier) const {
    export_move move = {};
    move.aside.assign(earlier.begin(), earlier.end());
    // The earlier entries only: a file put aside below holds nothing.
    const std::vector<std::filesystem::path> replaced = move.aside;
    const std::filesystem::path written = output();
    std::vector<std::filesystem::path> open = {std::filesystem::path()};
    while (!open.empty()) {
        const std::filesystem::path parent = std::move(open.back());
        open.pop_back();
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> entries,
          core::vfs::list_native_directory(parent.empty() ? written : written / parent)
        );
        for (const core::vfs::native_entry &entry : entries) {
            const std::filesystem::path relative = parent / entry.path.filename();
            const std::filesystem::path target = mFolder / relative;
            const bool isFolder = entry.kind == core::vfs::native_entry_kind::DIRECTORY;
            std::error_code ignored = {};
            const bool isFree = entry_around(replaced, relative) != nullptr
              || !std::filesystem::exists(std::filesystem::symlink_status(target, ignored));
            if (isFolder) {
                open.push_back(relative);
            }
            if (isFree) {
                (isFolder ? move.folders : move.files).push_back(relative);
                continue;
            }
            const bool targetIsFolder = std::filesystem::is_directory(target, ignored);
            if (isFolder != targetIsFolder) {
                return core::error(
                  core::error_code::ALREADY_EXISTS,
                  std::format(
                    "'{}' is a {}, and the export has a {} of that name; move it away and export again",
                    to_utf8(target),
                    targetIsFolder ? "folder" : "file",
                    isFolder ? "folder" : "file"
                  )
                );
            }
            if (!isFolder) {
                move.aside.push_back(relative);
                move.files.push_back(relative);
            }
        }
    }
    return move;
}

core::result<void> export_folder::move_into_place(const export_move &move, std::vector<std::string> &warnings) {
    CONJURE_ASSERT(!mFolder.empty(), "export_folder::move_into_place needs a folder that was not moved yet");
    CONJURE_TRY(write_state(mFolder, PHASE_MOVING, move));
    const core::result<void> moved = do_move(mFolder, move);
    if (!moved.has_value()) {
        const core::result<void> undone = undo_move(mFolder, move);
        if (!undone.has_value()) {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format(
                "{}; the earlier files could not all be put back either ({}): they are in '{}', and the next export "
                "into the folder tries again",
                moved.get_error().message(),
                undone.get_error().message(),
                to_utf8(mFolder / PREVIOUS_FOLDER)
              )
            );
        }
        return moved;
    }
    const std::filesystem::path folder = std::exchange(mFolder, {});
    const core::result<void> removed = remove_work_folder(folder, mLock);
    mLock.release();
    if (!removed.has_value()) {
        warnings.push_back(std::format(
          "the earlier files in '{}' could not be removed ({}); the game does not need them, and the next export into "
          "the folder removes them",
          to_utf8(folder / EXPORT_WORK_DIRECTORY),
          removed.get_error().message()
        ));
        CONJURE_LOG_WARN(LOG_ENGINE, "export: {}", warnings.back());
    }
    return core::result<void>::success();
}

core::result<bool> conjure::engine::repair_interrupted_export(const std::filesystem::path &folder) {
    const std::filesystem::path work = folder / EXPORT_WORK_DIRECTORY;
    std::error_code ignored = {};
    if (!std::filesystem::exists(std::filesystem::symlink_status(work, ignored))) {
        return false;
    }
    CONJURE_TRY_ASSIGN(const bool isExports, is_export_work_folder(work));
    if (!isExports) {
        return core::error(
          core::error_code::ALREADY_EXISTS,
          std::format(
            "'{}' was not made by an export, which needs that name for its own files; rename or remove it",
            to_utf8(work)
          )
        );
    }
    CONJURE_TRY_ASSIGN(
      core::file_lock lock,
      core::file_lock::try_acquire(folder / LOCK_FILE, core::file_lock_open::CREATE)
    );
    if (!lock.held()) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("another export is writing into '{}'", to_utf8(folder))
        );
    }
    CONJURE_TRY_ASSIGN(const export_state state, read_state(folder));
    if (state.moving) {
        CONJURE_TRY(undo_move(folder, state.move));
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "export: an export into '{}' was interrupted while it was moved into place; the earlier files were put back",
          to_utf8(folder)
        );
    }
    CONJURE_TRY(remove_work_folder(folder, lock));
    return state.moving;
}


/*===========================================================================*/
/*===========================================================================*/
// Questions about a folder

std::optional<std::filesystem::path> conjure::engine::find_file_in_use(
  const std::filesystem::path &folder,
  std::span<const std::filesystem::path> entries
) {
    std::vector<std::filesystem::path> open = {};
    for (const std::filesystem::path &entry : entries) {
        open.push_back(folder / entry);
    }
    while (!open.empty()) {
        const std::filesystem::path path = std::move(open.back());
        open.pop_back();
        std::error_code ignored = {};
        if (std::filesystem::symlink_status(path, ignored).type() == std::filesystem::file_type::directory) {
            const core::result<std::vector<core::vfs::native_entry>> listed = core::vfs::list_native_directory(path);
            if (listed.has_value()) {
                for (const core::vfs::native_entry &entry : listed.value()) {
                    open.push_back(entry.path);
                }
            }
            continue;
        }
        if (core::vfs::is_file_in_use(path).value_or(false)) {
            return path;
        }
    }
    return std::nullopt;
}

u64 conjure::engine::size_on_disk(const std::filesystem::path &path) {
    std::error_code ignored = {};
    const std::filesystem::file_type type = std::filesystem::symlink_status(path, ignored).type();
    if (type == std::filesystem::file_type::regular) {
        const std::uintmax_t size = std::filesystem::file_size(path, ignored);
        return ignored ? u64{0} : static_cast<u64>(size);
    }
    u64 total = 0;
    if (type == std::filesystem::file_type::directory) {
        const core::result<std::vector<core::vfs::native_entry>> listed = core::vfs::list_native_directory(path);
        if (listed.has_value()) {
            for (const core::vfs::native_entry &entry : listed.value()) {
                total += size_on_disk(entry.path);
            }
        }
    }
    return total;
}

core::result<void> conjure::engine::check_free_space(
  u64 needed,
  u64 available,
  const std::filesystem::path &folder
) {
    if (needed <= available) {
        return core::result<void>::success();
    }
    return core::error(
      core::error_code::IO_FAILURE,
      std::format(
        "exporting needs at least {} on the drive of '{}', {} are free, {} are missing",
        core::str::format_bytes(needed),
        to_utf8(folder),
        core::str::format_bytes(available),
        core::str::format_bytes(needed - available)
      )
    );
}

bool conjure::engine::holds_interrupted_move(const std::filesystem::path &folder) {
    const core::result<export_state> state = read_state(folder);
    return state.has_value() && state.value().moving;
}
