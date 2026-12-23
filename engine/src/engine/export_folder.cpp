#include "engine/export_folder.h"

#include "conjure/engine/export.h"
#include "conjure/engine/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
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
    constexpr std::string_view ENDED_STATE_FILE = ".conjure_export/state.json.ended";
    constexpr std::string_view LOCK_FILE_NAME = "lock";
    constexpr u32 STATE_SCHEMA = 1;
    constexpr std::string_view PHASE_WRITING = "writing";
    constexpr std::string_view PHASE_MOVING = "moving";
    constexpr std::string_view PHASE_MOVED = "moved";

    // Whether the files of an earlier folder go aside one by one, or the folder goes whole (export_folder.h).
    constexpr bool CONTENTS_GO_ONE_BY_ONE = CONJURE_PLATFORM_WINDOWS != 0;

    /// <summary>
    /// What state.json says. 'move' is set while 'moving' is.
    /// </summary>
    struct export_state {
        bool moving = false;
        export_move move = {};
    };

    /// <summary>
    /// What the entries directly in .conjure_export say about it.
    /// </summary>
    struct work_folder_marks {
        bool isExports = false;     // made by an export, not by somebody else
        bool hasState = false;      // state.json is there
    };

    [[nodiscard]] std::string to_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    [[nodiscard]] std::filesystem::path from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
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
    /// What is at 'path' itself, a link not followed; empty when the system says that nothing is there. Whatever keeps
    /// it from looking is an error, never "not there": a move is undone from these answers.
    /// </summary>
    [[nodiscard]] core::result<std::optional<core::vfs::native_entry_kind>> kind_at(const std::filesystem::path &path) {
        const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
        if (kind.has_value()) {
            return std::optional<core::vfs::native_entry_kind>(kind.value());
        }
        if (kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
            return std::optional<core::vfs::native_entry_kind>();
        }
        return kind.get_error();
    }

    [[nodiscard]] core::result<bool> is_there(const std::filesystem::path &path) {
        CONJURE_TRY_ASSIGN(const std::optional<core::vfs::native_entry_kind> kind, kind_at(path));
        return kind.has_value();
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
            state.set("emptied", path_list(move.emptied));
            state.set("folders", path_list(move.folders));
            state.set("files", path_list(move.files));
        }
        return state.write_file(folder / STATE_FILE, true);
    }

    /// <summary>
    /// Ends the state "moving", in which the files in previous/ are the ones to keep. A full drive may have no room for
    /// a new state.json; renaming the one there needs none, and without a state.json no move is under way.
    /// </summary>
    [[nodiscard]] core::result<void> end_moving_state(const std::filesystem::path &folder, std::string_view phase) {
        const core::result<void> written = write_state(folder, phase);
        if (written.has_value()) {
            return written;
        }
        const core::result<void> renamed =
          core::vfs::move_native_entry(folder / STATE_FILE, folder / ENDED_STATE_FILE);
        return renamed.has_value() ? renamed : written;
    }

    /// <summary>
    /// What the existing state.json of 'folder' says. A file this version cannot read is an error: whether a move has
    /// to be undone is then unknown.
    /// </summary>
    [[nodiscard]] core::result<export_state> read_state(const std::filesystem::path &folder) {
        const std::filesystem::path file = folder / STATE_FILE;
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
            state.move.emptied = read_path_list(root["emptied"]);
            state.move.folders = read_path_list(root["folders"]);
            state.move.files = read_path_list(root["files"]);
        }
        return state;
    }

    /// <summary>
    /// What the existing entry 'work' is. It is an export's when it is a folder with state.json (or what became of that
    /// file) in it, or with nothing but the lock, as after a kill at the very start.
    /// </summary>
    [[nodiscard]] core::result<work_folder_marks> read_marks(const std::filesystem::path &work) {
        work_folder_marks marks = {};
        CONJURE_TRY_ASSIGN(const std::optional<core::vfs::native_entry_kind> kind, kind_at(work));
        if (kind != core::vfs::native_entry_kind::DIRECTORY) {
            return marks;
        }
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> entries,
          core::vfs::list_native_directory(work)
        );
        marks.isExports = true;
        bool onlyLock = true;
        bool anyState = false;
        for (const core::vfs::native_entry &entry : entries) {
            const std::string name = to_utf8(entry.path.filename());
            marks.hasState = marks.hasState || name == STATE_FILE_NAME;
            anyState = anyState || name.starts_with(STATE_FILE_NAME);
            onlyLock = onlyLock && name == LOCK_FILE_NAME;
        }
        marks.isExports = anyState || onlyLock;
        return marks;
    }

    /// <summary>
    /// Removes .conjure_export from 'folder'. state.json goes after the big folders, so a removal that stops halfway
    /// leaves a folder the next export knows as an export's. Read-only files go too: a copied file keeps that mark.
    /// </summary>
    [[nodiscard]] core::result<void> remove_work_folder(const std::filesystem::path &folder, core::file_lock &lock) {
        const core::vfs::read_only_files readOnly = core::vfs::read_only_files::REMOVE;
        CONJURE_TRY(core::vfs::remove_native_entry(folder / PREVIOUS_FOLDER, readOnly));
        CONJURE_TRY(core::vfs::remove_native_entry(folder / NEW_FOLDER, readOnly));
        CONJURE_TRY(core::vfs::remove_native_entry(folder / STATE_FILE, readOnly));
        lock.release();
        return core::vfs::remove_native_entry(folder / EXPORT_WORK_DIRECTORY, readOnly);
    }

    /// <summary>
    /// The entry of 'aside' that 'path' is or lies in; nullptr when there is none.
    /// </summary>
    [[nodiscard]] const std::filesystem::path *entry_around(
      const std::set<std::filesystem::path> &aside,
      const std::filesystem::path &path
    ) {
        for (std::filesystem::path candidate = path; !candidate.empty(); candidate = candidate.parent_path()) {
            const auto found = aside.find(candidate);
            if (found != aside.end()) {
                return &*found;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// True while 'folder' or a folder in it holds a file or a link; one that does not exist holds nothing.
    /// </summary>
    [[nodiscard]] core::result<bool> holds_files(const std::filesystem::path &folder) {
        CONJURE_TRY_ASSIGN(const bool exists, is_there(folder));
        if (!exists) {
            return false;
        }
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> entries,
          core::vfs::list_native_directory(folder)
        );
        for (const core::vfs::native_entry &entry : entries) {
            if (entry.kind != core::vfs::native_entry_kind::DIRECTORY) {
                return true;
            }
            CONJURE_TRY_ASSIGN(const bool below, holds_files(entry.path));
            if (below) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] core::result<void> do_move(const std::filesystem::path &folder, const export_move &move) {
        core::vfs::native_file_system files(folder, false);
        CONJURE_TRY(files.create_directories(PREVIOUS_FOLDER));
        for (const std::filesystem::path &entry : move.aside) {
            CONJURE_TRY(core::vfs::move_native_entry(folder / entry, folder / PREVIOUS_FOLDER / entry));
        }
        for (auto entry = move.emptied.rbegin(); entry != move.emptied.rend(); ++entry) {
            // One that somebody has open (an Explorer window, a terminal) or put something into stays: it is empty or
            // holds nothing of the earlier export, and the new one may use the folder itself.
            const core::result<void> removed = files.remove(to_utf8(*entry));
            if (!removed.has_value()) {
                CONJURE_LOG_DEBUG(LOG_ENGINE, "export: an emptied folder stays: {}", removed.get_error().message());
            }
        }
        for (const std::filesystem::path &entry : move.folders) {
            CONJURE_TRY(files.create_directories(to_utf8(entry)));
        }
        for (const std::filesystem::path &entry : move.files) {
            CONJURE_TRY(core::vfs::move_native_entry(folder / NEW_FOLDER / entry, folder / entry));
        }
        return end_moving_state(folder, PHASE_MOVED);
    }

    /// <summary>
    /// Takes back whatever part of 'move' was done, found from what is where, so that it can also go on with an undo
    /// that was interrupted itself, and with a new/ that somebody deleted to free the drive. Then nothing of the
    /// earlier export is in .conjure_export any more, state.json no longer says "moving" and what is left can go.
    /// </summary>
    [[nodiscard]] core::result<void> undo_move(const std::filesystem::path &folder, const export_move &move) {
        core::vfs::native_file_system files(folder, false);
        const std::filesystem::path previous = folder / PREVIOUS_FOLDER;
        const std::set<std::filesystem::path> aside(move.aside.begin(), move.aside.end());
        const std::set<std::filesystem::path> emptied(move.emptied.begin(), move.emptied.end());
        // While an entry of the earlier export is not in previous/, what is at its place is that entry itself.
        const auto isEarlier = [&](const std::filesystem::path &entry) -> core::result<bool> {
            const std::filesystem::path *around = entry_around(aside, entry);
            if (around == nullptr) {
                return false;
            }
            CONJURE_TRY_ASSIGN(const bool wentAside, is_there(previous / *around));
            return !wentAside;
        };
        for (auto entry = move.files.rbegin(); entry != move.files.rend(); ++entry) {
            const std::filesystem::path written = folder / NEW_FOLDER / *entry;
            CONJURE_TRY_ASSIGN(const bool notMoved, is_there(written));
            CONJURE_TRY_ASSIGN(const std::optional<core::vfs::native_entry_kind> placed, kind_at(folder / *entry));
            // The export writes files alone: a folder here is the earlier export's.
            if (notMoved || !placed.has_value() || placed == core::vfs::native_entry_kind::DIRECTORY) {
                continue;
            }
            CONJURE_TRY_ASSIGN(const bool earlier, isEarlier(*entry));
            if (!earlier) {
                CONJURE_TRY(core::vfs::move_native_entry(folder / *entry, written));
            }
        }
        for (auto entry = move.folders.rbegin(); entry != move.folders.rend(); ++entry) {
            CONJURE_TRY_ASSIGN(const std::optional<core::vfs::native_entry_kind> created, kind_at(folder / *entry));
            if (created != core::vfs::native_entry_kind::DIRECTORY || emptied.contains(*entry)) {
                continue;
            }
            CONJURE_TRY_ASSIGN(const bool earlier, isEarlier(*entry));
            if (!earlier && !files.remove(to_utf8(*entry)).has_value()) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format(
                    "'{}' is in the way: something holds the folder open or was put into it meanwhile",
                    to_utf8(folder / *entry)
                  )
                );
            }
        }
        for (const std::filesystem::path &entry : move.emptied) {
            CONJURE_TRY(files.create_directories(to_utf8(entry)));
        }
        for (auto entry = move.aside.rbegin(); entry != move.aside.rend(); ++entry) {
            CONJURE_TRY_ASSIGN(const bool wentAside, is_there(previous / *entry));
            if (wentAside) {
                // Refused when something is at its place.
                CONJURE_TRY(core::vfs::move_native_entry(previous / *entry, folder / *entry));
            }
        }
        // The one check that does not depend on the names above: previous/ is deleted next.
        CONJURE_TRY_ASSIGN(const bool isLeft, holds_files(previous));
        if (isLeft) {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format("'{}' still holds files after everything known was put back", to_utf8(previous))
            );
        }
        // First, so that a drive that is full has room for the state. What stays is removed with .conjure_export.
        const core::result<void> removed =
          core::vfs::remove_native_entry(folder / NEW_FOLDER, core::vfs::read_only_files::REMOVE);
        if (!removed.has_value()) {
            CONJURE_LOG_DEBUG(LOG_ENGINE, "export: {}", removed.get_error().message());
        }
        return end_moving_state(folder, PHASE_WRITING);
    }

    /// <summary>
    /// The error of an undo that stopped, with the place of the earlier files when some are still put aside.
    /// </summary>
    [[nodiscard]] core::error undo_error(const std::filesystem::path &folder, const core::error &cause) {
        // Not known counts as yes: the person looks there then.
        const bool isAside = holds_files(folder / PREVIOUS_FOLDER).value_or(true);
        return core::error(
          cause.generic_code(),
          std::format(
            "{}{}; the next export into '{}' tries again",
            cause.message(),
            isAside
              ? std::format("; files of the earlier export are in '{}', keep them", to_utf8(folder / PREVIOUS_FOLDER))
              : std::string(),
            to_utf8(folder)
          )
        );
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

export_folder::export_folder(std::filesystem::path folder) :
    mFolder(std::move(folder)) {}

export_folder::export_folder(export_folder &&other) noexcept :
    mFolder(std::exchange(other.mFolder, {})),
    mLock(std::move(other.mLock)),
    mKeepsEarlier(other.mKeepsEarlier) {}

export_folder::~export_folder() {
    // A move that could not be undone stays for repair_interrupted_export(): its files are the earlier export's.
    if (mFolder.empty() || mKeepsEarlier) {
        return;
    }
    const core::result<void> removed = remove_work_folder(mFolder, mLock);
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
    // What the earlier entries hold, by its name without the case of ASCII letters.
    std::map<std::string, std::filesystem::path> earlierNames = {};
    std::vector<std::filesystem::path> open(earlier.begin(), earlier.end());
    while (!open.empty()) {
        const std::filesystem::path entry = std::move(open.back());
        open.pop_back();
        earlierNames.emplace(core::str::to_lower(to_utf8(entry)), entry);
        CONJURE_TRY_ASSIGN(const std::optional<core::vfs::native_entry_kind> kind, kind_at(mFolder / entry));
        if (kind != core::vfs::native_entry_kind::DIRECTORY || !CONTENTS_GO_ONE_BY_ONE) {
            move.aside.push_back(entry);
            continue;
        }
        move.emptied.push_back(entry);
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> listed,
          core::vfs::list_native_directory(mFolder / entry)
        );
        for (const core::vfs::native_entry &inside : listed) {
            open.push_back(entry / inside.path.filename());
        }
    }
    // A Windows volume finds an earlier file whatever the case of its name. The new one then takes the name as the
    // earlier one spells it, so that one name stands for one entry in the lists.
    const auto spelled = [&](const std::filesystem::path &relative) {
        const auto found = earlierNames.find(core::str::to_lower(to_utf8(relative)));
        std::error_code ignored = {};
        const bool same = found != earlierNames.end() && found->second != relative
          && std::filesystem::equivalent(mFolder / found->second, mFolder / relative, ignored);
        return same ? found->second : relative;
    };
    const auto isReplaced = [&earlier](const std::filesystem::path &relative) {
        return std::find(earlier.begin(), earlier.end(), *relative.begin()) != earlier.end();
    };
    const std::filesystem::path written = output();
    open.assign(1, std::filesystem::path());
    while (!open.empty()) {
        const std::filesystem::path parent = std::move(open.back());
        open.pop_back();
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> entries,
          core::vfs::list_native_directory(parent.empty() ? written : written / parent)
        );
        for (const core::vfs::native_entry &entry : entries) {
            const std::filesystem::path relative = spelled(parent / entry.path.filename());
            const std::filesystem::path target = mFolder / relative;
            const bool isFolder = entry.kind == core::vfs::native_entry_kind::DIRECTORY;
            if (isFolder) {
                open.push_back(relative);
            }
            CONJURE_TRY_ASSIGN(const std::optional<core::vfs::native_entry_kind> present, kind_at(target));
            if (!present.has_value() || isReplaced(relative)) {
                (isFolder ? move.folders : move.files).push_back(relative);
                continue;
            }
            std::error_code ignored = {};
            const bool targetIsFolder = present == core::vfs::native_entry_kind::DIRECTORY
              || (present == core::vfs::native_entry_kind::LINK && std::filesystem::is_directory(target, ignored));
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
            // Decided here and not by asking the disk again, which may not answer.
            mKeepsEarlier = true;
            return core::error(
              core::error_code::IO_FAILURE,
              std::format(
                "{}; what was moved could not be taken back either: {}",
                moved.get_error().message(),
                undo_error(mFolder, undone.get_error()).message()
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
    CONJURE_TRY_ASSIGN(const bool exists, is_there(work));
    if (!exists) {
        return false;
    }
    CONJURE_TRY_ASSIGN(const work_folder_marks found, read_marks(work));
    if (!found.isExports) {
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
    // Again, now that no export changes it. Only a listing without the file says that no move was announced.
    CONJURE_TRY_ASSIGN(const work_folder_marks marks, read_marks(work));
    export_state state = {};
    if (marks.hasState) {
        CONJURE_TRY_ASSIGN(state, read_state(folder));
    }
    const bool hadEarlier = state.moving && !state.move.aside.empty();
    if (state.moving) {
        const core::result<void> undone = undo_move(folder, state.move);
        if (!undone.has_value()) {
            return undo_error(folder, undone.get_error());
        }
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "export: an export into '{}' was interrupted while it was moved into place; {}",
          to_utf8(folder),
          hadEarlier ? "the earlier files were put back" : "the unfinished export was removed"
        );
    }
    CONJURE_TRY(remove_work_folder(folder, lock));
    return hadEarlier;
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
        const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
        if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::DIRECTORY) {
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
