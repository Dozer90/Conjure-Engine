#include "editor/core/undo_payload_store.h"
#include "editor/core/asset_move_files.h"

#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <system_error>
#include <utility>

namespace conjure::editor {

    struct undo_session {
        /// <summary>
        /// A file of the undo folder and the name to rescue it under: a line of the note.
        /// </summary>
        struct moved_file {
            std::string file = "";      // "0000000000000001.tmp"; "kept-0000000000000001-stone.png" once marked
            std::string name = "";      // "stone.png"
        };

        std::filesystem::path project = {};         // the project's folder
        std::filesystem::path recovered = {};       // <project>/.conjure/recovered
        std::filesystem::path folder = {};          // <project>/.conjure/undo/s...; empty until made and once closed
        std::vector<moved_file> stuck = {};         // files a rescue could not move: closing tries again
        std::vector<std::string> rescued = {};      // where files went that no WARN has named yet
        u32 scopes = 0;                             // undo_move_scope
        bool warned = false;                        // one warning about a redirected path per store
        bool noted = false;                         // the folder has a note
    };

    namespace {
        using moved_file = undo_session::moved_file;

        constexpr std::string_view STATE_FOLDER = ".conjure";
        constexpr std::string_view UNDO_FOLDER = "undo";
        constexpr std::string_view FOLDER_PROBE = "check.tmp";
        constexpr std::string_view RECOVERED_FOLDER = "recovered";
        constexpr std::string_view LOCK_FILE_NAME = "session.lock";
        constexpr std::string_view NOTE_FILE_NAME = "moving.txt";
        constexpr std::string_view COMPUTER_FILE_NAME = "computer.txt";     // whose session it is (names_this_computer)
        constexpr std::string_view PAYLOAD_EXTENSION = ".tmp";
        constexpr std::string_view PART_EXTENSION = ".part";    // a copy that is not complete, its original still there
        constexpr std::string_view KEPT_PREFIX = "kept-";       // a file no clean-up deletes (mark_stuck)
        constexpr usize PAYLOAD_DIGITS = 16;

        [[nodiscard]] std::string utf8_of(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(reinterpret_cast<const char *>(text.data()), text.size());
        }

        [[nodiscard]] std::filesystem::path path_of(std::string_view text) {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        [[nodiscard]] core::error undo_io_error(const std::string &message) {
            return core::make_error(protocol_error_code::IO_ERROR, message);
        }

        /// <summary>
        /// Whether 'name' is a session folder's: "s", the decimal id of its process, "-" and 8 hex digits. 'outProcess'
        /// gets the id's digits.
        /// </summary>
        [[nodiscard]] bool is_session_name(std::string_view name, std::string_view &outProcess) noexcept {
            constexpr usize HEX_DIGITS = 8;
            const auto isDigit = [](char character) {
                return character >= '0' && character <= '9';
            };
            const auto isHex = [&isDigit](char character) {
                return isDigit(character) || (character >= 'a' && character <= 'f');
            };
            if (name.size() < HEX_DIGITS + 3 || name.front() != 's' || name[name.size() - HEX_DIGITS - 1] != '-') {
                return false;
            }
            outProcess = name.substr(1, name.size() - HEX_DIGITS - 2);
            return std::ranges::all_of(outProcess, isDigit) &&
              std::ranges::all_of(name.substr(name.size() - HEX_DIGITS), isHex);
        }

        /// <summary>
        /// Whether a process with the decimal id 'digits' runs on this computer.
        /// </summary>
        [[nodiscard]] bool is_running(std::string_view digits) noexcept {
            u32 id = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), id);
            return parsed.ec == std::errc{} && core::is_process_running(id);
        }

        /// <summary>
        /// Whether 'name' is a payload's: 16 hex digits and ".tmp".
        /// </summary>
        [[nodiscard]] bool is_payload_name(std::string_view name) noexcept {
            return name.size() == PAYLOAD_DIGITS + PAYLOAD_EXTENSION.size() && name.ends_with(PAYLOAD_EXTENSION) &&
              name.find_first_not_of("0123456789abcdef") == PAYLOAD_DIGITS;
        }

        /// <summary>
        /// Whether 'name' is one that mark_stuck() gives.
        /// </summary>
        [[nodiscard]] bool is_kept_name(std::string_view name) noexcept {
            return name.starts_with(KEPT_PREFIX);
        }

        /// <summary>
        /// This computer as a session's folder names it; "" when it has no name. Windows and a Linux under it share
        /// their name, and neither sees the other's locks.
        /// </summary>
        [[nodiscard]] std::string this_computer() {
            const std::string name = core::computer_name();
            return name.empty() ? name : std::format("{} {}", CONJURE_PLATFORM_NAME, name);
        }

        /// <summary>
        /// The name a rescued file gets: the last part of 'text', or 'file' when that names no file. A note comes from
        /// disk, so its names are not trusted to stay in a folder.
        /// </summary>
        [[nodiscard]] std::string rescue_name(std::string_view text, std::string_view file) {
            const std::string_view name = text.substr(text.find_last_of("/\\") + 1);
            return std::string(core::vfs::path_utils::is_portable_name(name) ? name : file);
        }

        /// <summary>
        /// The name to rescue the file under that mark_stuck() called 'file'.
        /// </summary>
        [[nodiscard]] std::string name_of_kept(std::string_view file) {
            const usize start = KEPT_PREFIX.size() + PAYLOAD_DIGITS + 1;
            return rescue_name(file.substr(std::min(start, file.size())), file);
        }

        /// <summary>
        /// Where 'path' of 'files' is on disk; std::nullopt for a file system that is no folder on disk.
        /// </summary>
        [[nodiscard]] std::optional<std::filesystem::path> path_on_disk(
          const core::vfs::file_system &files,
          std::string_view path
        ) {
            const auto *native = dynamic_cast<const core::vfs::native_file_system *>(&files);
            if (native == nullptr) {
                return std::nullopt;
            }
            core::result<std::filesystem::path> mapped = native->to_native(path);
            if (!mapped.has_value()) {
                return std::nullopt;
            }
            return std::move(mapped).value();
        }

        // The project may be opened through a link. Its .conjure must itself be a real
        // directory, though it can be on another device. Check it again at each use as a root.
        [[nodiscard]] core::result<std::filesystem::path> state_root(const std::filesystem::path &project) {
            const auto root = project / STATE_FOLDER;
            CONJURE_TRY_ASSIGN(const auto kind, core::vfs::native_kind_of(root));
            if (kind != core::vfs::native_entry_kind::DIRECTORY) {
                return undo_io_error(std::format("Cannot safely reach '{}'", utf8_of(root)));
            }
            return root;
        }

        [[nodiscard]] core::result<void> copy_on_disk(
          const std::filesystem::path &from,
          const std::filesystem::path &to,
          const std::filesystem::path &project = {}
        ) {
            std::error_code error = {};
            std::filesystem::copy_file(core::native_path(from), core::native_path(to), error);
            if (error) {
                if (error != std::errc::file_exists) {
                    if (project.empty()) {
                        std::error_code ignored = {};
                        std::filesystem::remove(core::native_path(to), ignored);    // a part of it
                    } else if (const auto root = state_root(project); root.has_value()) {
                        static_cast<void>(core::vfs::remove_native_entry_below(
                          *root, to.lexically_relative(*root), core::vfs::native_cleanup::ENTRY
                        ));
                    }
                }
                return undo_io_error(std::format(
                  "cannot write '{}': {}",
                  utf8_of(to),
                  core::system_error_message(error)
                ));
            }
            return core::result<void>::success();
        }

        [[nodiscard]] core::result<u64> size_on_disk(const std::filesystem::path &path) {
            std::error_code error = {};
            const std::uintmax_t size = std::filesystem::file_size(core::native_path(path), error);
            if (error) {
                return undo_io_error(std::format(
                  "cannot read '{}': {}",
                  utf8_of(path),
                  core::system_error_message(error)
                ));
            }
            return static_cast<u64>(size);
        }

        [[nodiscard]] bool is_missing(const std::filesystem::path &path) {
            const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
            return !kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND;
        }

        [[nodiscard]] bool is_there(const std::filesystem::path &path) {
            return core::vfs::native_kind_of(path).has_value();
        }

        // Never open a session, a lock or a moving note through a link below the project.
        bool refuse_route(undo_session &session, const std::filesystem::path &path) {
            if (!std::exchange(session.warned, true)) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "The undo path '{}' is linked or inaccessible. Its files were left alone. "
                  "Copy any files you need to a safe place before you open the project again.",
                  utf8_of(path)
                );
            }
            return false;
        }

        [[nodiscard]] bool safe_route(undo_session &session, const std::filesystem::path &folder) {
            const auto relative = folder.lexically_relative(session.project);
            if (relative.empty() || relative.has_root_path()) {
                return refuse_route(session, folder);
            }
            auto path = session.project;
            for (const auto &part : relative) {
                if (part == ".." || part == "." || part.has_root_path()) {
                    return refuse_route(session, folder);
                }
                path /= part;
                const auto kind = core::vfs::native_kind_of(path);
                if (!kind.has_value()) {
                    const bool missing = kind.get_error().generic_code() == core::error_code::NOT_FOUND;
                    return missing || refuse_route(session, path);
                }
                if (kind.value() == core::vfs::native_entry_kind::LINK) {
                    return refuse_route(session, path);
                }
                if (kind.value() != core::vfs::native_entry_kind::DIRECTORY) {
                    // Let a plain obstruction report the original recovery diagnostic.
                    return path == session.recovered;
                }
                if (path == session.project / STATE_FOLDER) {
                    continue;
                }
                // Below .conjure a mount is a boundary, including for startup and recovery.
                const auto checked = core::vfs::move_native_entry_below(
                  path.parent_path(), part, core::uuid::generate().to_string(), core::vfs::native_move::CHECK
                );
                if (!checked.has_value()) {
                    return refuse_route(session, path);
                }
            }
            return true;
        }

        [[nodiscard]] bool safe_session(undo_session &session, const std::filesystem::path &folder) {
            if (!safe_route(session, folder)) {
                return false;
            }
            for (const auto name : {LOCK_FILE_NAME, NOTE_FILE_NAME, COMPUTER_FILE_NAME}) {
                const auto kind = core::vfs::native_kind_of(folder / name);
                if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::LINK) {
                    return refuse_route(session, folder / name);
                }
            }
            return true;
        }

        bool clean_entry(
          const undo_session &session,
          const std::filesystem::path &path,
          core::vfs::native_cleanup how = core::vfs::native_cleanup::ENTRY
        ) {
            const auto root = state_root(session.project);
            return root.has_value() && core::vfs::remove_native_entry_below(
              *root, path.lexically_relative(*root), how
            ).has_value();
        }

        [[nodiscard]] core::result<void> move_kept(
          const undo_session &session,
          const std::filesystem::path &from,
          const std::filesystem::path &to
        ) {
            CONJURE_TRY_ASSIGN(const auto root, state_root(session.project));
            return core::vfs::move_native_entry_below(
              root, from.lexically_relative(root), to.lexically_relative(root), core::vfs::native_move::STORE
            );
        }

        /// <summary>
        /// Whether 'file' of the folder of 'session' is gone for good. A drive that is unplugged says "not found" of
        /// everything on it, the project's folder included; while that one answers, somebody deleted the file, alone
        /// or with the folders above it.
        /// </summary>
        [[nodiscard]] bool is_gone(const undo_session &session, const std::filesystem::path &file) {
            return is_missing(file) && (is_there(file.parent_path()) || is_there(session.project));
        }

        /// <summary>
        /// Whether the session's folder 'folder' is one of this computer, called 'computer'. A folder that does not say
        /// belongs to nobody yet: its editor writes that before the folder gets anything else (make_session).
        /// </summary>
        [[nodiscard]] bool names_this_computer(const std::filesystem::path &folder, std::string_view computer) {
            if (is_missing(folder / COMPUTER_FILE_NAME)) {
                return is_there(folder);
            }
            const core::result<std::string> named =
              core::vfs::native_file_system(folder, true).read_text_file(COMPUTER_FILE_NAME);
            return !computer.empty() && named.has_value() && named.value() == computer;
        }

        /// <summary>
        /// Moves 'file' into the folder 'recovered' as 'name', or as "name (2)" and so on when that is taken. Where it
        /// lies then; the reason when it stays where it is.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> move_to_recovered(
          undo_session &session,
          const std::filesystem::path &file,
          const std::string &name
        ) {
            constexpr u32 ATTEMPTS = 1000;
            CONJURE_TRY(core::vfs::native_kind_of(file));
            const auto &recovered = session.recovered;
            if (!safe_route(session, recovered)) {
                return undo_io_error("cannot use a redirected recovery folder");
            }
            std::error_code error = {};
            std::filesystem::create_directory(core::native_path(recovered), error);
            if (error) {
                return undo_io_error(core::system_error_message(error));
            }
            const std::string stem(core::vfs::path_utils::stem(name));
            const std::string extension = name.substr(stem.size());
            for (u32 attempt = 1; attempt <= ATTEMPTS; ++attempt) {
                const std::filesystem::path target =
                  recovered / path_of(attempt == 1 ? name : std::format("{} ({}){}", stem, attempt, extension));
                const core::result<void> moved = move_kept(session, file, target);
                if (moved.has_value()) {
                    return target;
                }
                if (moved.get_error().generic_code() != core::error_code::ALREADY_EXISTS) {
                    return core::error(moved.get_error());
                }
            }
            return undo_io_error(std::format("every name for '{}' is taken", name));
        }

        /// <summary>
        /// A 'path' in the folder 'recovered' as the Console shows it, from the project's folder on.
        /// </summary>
        [[nodiscard]] std::string shown(const std::filesystem::path &path, const std::filesystem::path &recovered) {
            return std::format("{}/{}/{}", STATE_FOLDER, RECOVERED_FOLDER, utf8_of(path.lexically_relative(recovered)));
        }

        /// <summary>
        /// One WARN about every file rescued since the last one.
        /// </summary>
        void report_rescued(undo_session &session) {
            if (session.rescued.empty()) {
                return;
            }
            constexpr usize SHOWN = 5;
            const usize count = session.rescued.size();
            std::string list = "";
            for (usize index = 0; index < std::min(count, SHOWN); ++index) {
                list += std::format("{}'{}'", index == 0 ? "" : ", ", session.rescued[index]);
            }
            if (count > SHOWN) {
                list += std::format(" and {} more", count - SHOWN);
            }
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "Undo cannot bring back {} it had taken out of the project. Kept for you: {}.",
              count == 1 ? std::string("a file") : std::format("{} files", count),
              list
            );
            session.rescued.clear();
        }

        /// <summary>
        /// Adds a line to the note of 'folder'; false when it cannot be written. That does not stop a move: the note
        /// only matters should the editor end before the move does.
        /// </summary>
        bool append_note(const std::filesystem::path &folder, const moved_file &moved) {
            std::ofstream stream(core::native_path(folder / NOTE_FILE_NAME), std::ios::binary | std::ios::app);
            stream << moved.file << '\t' << moved.name << '\n';
            stream.close();
            return stream.good();
        }

        /// <summary>
        /// The files the note of 'folder' names, none without a note. IO_ERROR when there is one that cannot be read.
        /// The folder may come with a project from anywhere, so nothing but the names of payloads is taken from it.
        /// </summary>
        [[nodiscard]] core::result<std::vector<moved_file>> read_note(const std::filesystem::path &folder) {
            const std::filesystem::path note = folder / NOTE_FILE_NAME;
            std::vector<moved_file> files = {};
            if (is_missing(note) && is_there(folder)) {
                return files;
            }
            const core::result<std::string> text =
              core::vfs::native_file_system(folder, true).read_text_file(NOTE_FILE_NAME);
            if (!text.has_value()) {
                return undo_io_error(std::format("cannot read '{}': {}", utf8_of(note), text.get_error().message()));
            }
            std::string_view rest = text.value();
            while (!rest.empty()) {
                const usize lineEnd = std::min(rest.find('\n'), rest.size());
                const std::string_view line = rest.substr(0, lineEnd);
                rest.remove_prefix(std::min(lineEnd + 1, rest.size()));
                // A line that was cut short, as on a full drive, still names its file.
                const usize tab = std::min(line.find('\t'), line.size());
                const std::string file(line.substr(0, tab));
                const bool isKnown = std::ranges::any_of(files, [&file](const moved_file &known) {
                    return known.file == file;
                });
                if (is_payload_name(file) && !isKnown) {
                    files.push_back({file, rescue_name(line.substr(std::min(tab + 1, line.size())), file)});
                }
            }
            return files;
        }

        /// <summary>
        /// The files of 'folder' that mark_stuck() has marked. IO_ERROR when the folder cannot be listed.
        /// </summary>
        [[nodiscard]] core::result<std::vector<moved_file>> marked_files(const std::filesystem::path &folder) {
            const core::result<std::vector<core::vfs::native_entry>> entries =
              core::vfs::list_native_directory(folder);
            if (!entries.has_value()) {
                return undo_io_error(entries.get_error().message());
            }
            std::vector<moved_file> files = {};
            for (const core::vfs::native_entry &entry : entries.value()) {
                const std::string name = utf8_of(entry.path.filename());
                if (is_kept_name(name)) {
                    files.push_back({name, name_of_kept(name)});
                }
            }
            return files;
        }

        /// <summary>
        /// The computer that the session's folder 'folder' names, for a message. The text comes with the project from
        /// anywhere, so only its first line is shown, and not much of that.
        /// </summary>
        [[nodiscard]] std::string shown_computer(const std::filesystem::path &folder) {
            constexpr usize MOST_BYTES = 100;
            const core::result<std::string> named =
              core::vfs::native_file_system(folder, true).read_text_file(COMPUTER_FILE_NAME);
            const std::string_view text = named.has_value() ? std::string_view(named.value()) : std::string_view();
            const std::string_view line = text.substr(0, text.find_first_of("\r\n"));
            const bool isPlain = !line.empty() && line.size() <= MOST_BYTES && core::str::is_valid_utf8(line) &&
              std::ranges::none_of(line, [](char character) {
                  return static_cast<unsigned char>(character) < 0x20 || character == 0x7f;
              });
            return isPlain ? std::format("the computer '{}'", line) : std::string("an unknown computer");
        }

        /// <summary>
        /// Says that the session's folder 'folder' stays because it is another computer's, which this one never cleans
        /// up: after a computer got a new name, or a project a new computer, nobody else would. A WARN names the files
        /// in it that undo could not bring back.
        /// </summary>
        void report_foreign(const std::filesystem::path &folder) {
            const core::result<std::vector<core::vfs::native_entry>> entries =
              core::vfs::list_native_directory(folder);
            if (!entries.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "Cannot look at the undo files of another editor in '{}': {}.",
                  utf8_of(folder),
                  entries.get_error().message()
                );
                return;
            }
            u64 bytes = 0;
            std::string kept = "";
            for (const core::vfs::native_entry &entry : entries.value()) {
                const std::string name = utf8_of(entry.path.filename());
                const bool file = entry.kind == core::vfs::native_entry_kind::REGULAR_FILE;
                const core::result<u64> size = file ? size_on_disk(entry.path) : core::result<u64>(u64{0});
                bytes += size.has_value() ? size.value() : 0;
                if (is_kept_name(name)) {
                    kept += std::format("{}'{}'", kept.empty() ? "" : ", ", name);
                }
            }
            const std::string computer = shown_computer(folder);
            if (kept.empty()) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "The undo files in '{}' ({}) are of an editor on {}. Delete that folder if no editor there has this "
                  "project open.",
                  utf8_of(folder),
                  core::str::format_bytes(bytes),
                  computer
                );
            } else {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "The undo files in '{}' ({}) are of an editor on {}, which could not move {} to a safe place. Copy "
                  "what you need, then delete that folder if no editor there has this project open.",
                  utf8_of(folder),
                  core::str::format_bytes(bytes),
                  computer,
                  kept
                );
            }
        }

        /// <summary>
        /// Gives a file that is stuck in 'folder' a name there that no clean-up deletes and every later one tries to
        /// rescue. Unlike a line of the note, that takes no room on a full drive. False when it cannot be renamed.
        /// </summary>
        bool mark_stuck(const undo_session &session, moved_file &moved) {
            const auto &folder = session.folder;
            if (is_kept_name(moved.file)) {
                return true;
            }
            constexpr usize MOST_EXTENSION_BYTES = 32;
            const std::string prefix = std::format("{}{}-", KEPT_PREFIX, moved.file.substr(0, PAYLOAD_DIGITS));
            const std::string extension = moved.name.substr(core::vfs::path_utils::stem(moved.name).size());
            // The second one is for a file whose own name leaves no room for more.
            const std::array<std::string, 2> names = {
                prefix + moved.name,
                prefix + "file" + (extension.size() <= MOST_EXTENSION_BYTES ? extension : std::string())
            };
            for (const std::string &name : names) {
                if (move_kept(session, folder / path_of(moved.file), folder / path_of(name)).has_value()) {
                    moved.file = name;
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// Writes the note of 'session' anew: the stuck files that could not be marked, or no note when there are none.
        /// False when it does not name them all now.
        /// </summary>
        bool rewrite_note(undo_session &session) {
            if (!safe_session(session, session.folder)) {
                return false;
            }
            std::string text = "";
            for (const moved_file &moved : session.stuck) {
                if (!is_kept_name(moved.file)) {
                    text += std::format("{}\t{}\n", moved.file, moved.name);
                }
            }
            session.noted = !text.empty();
            if (text.empty()) {
                clean_entry(session, session.folder / NOTE_FILE_NAME);
                return true;
            }
            // In one step: on a full drive the note that is there stays.
            return core::vfs::native_file_system(session.folder)
              .write_file_atomic(NOTE_FILE_NAME, std::as_bytes(std::span(text)))
              .has_value();
        }

        /// <summary>
        /// Moves the files of 'session' that are stuck to the recovered folder. Those that still cannot be moved stay
        /// stuck; one that is gone is forgotten.
        /// </summary>
        void rescue_stuck(undo_session &session) {
            std::erase_if(session.stuck, [&session](const moved_file &moved) {
                const std::filesystem::path file = session.folder / path_of(moved.file);
                const core::result<std::filesystem::path> placed =
                  move_to_recovered(session, file, moved.name);
                if (placed.has_value()) {
                    session.rescued.push_back(shown(placed.value(), session.recovered));
                    return true;
                }
                return is_gone(session, file);
            });
        }

        /// <summary>
        /// Removes the folder of 'session' with what is in it: the undo files first, the lock file last, so that a
        /// folder whose removal is cut short is found again. Files that are stuck are rescued before; while one stays,
        /// so does the folder, with a note. With 'logs' a line says what went.
        /// </summary>
        void remove_session(undo_session &session, core::file_lock &lock, bool logs) {
            const auto leaveStuck = [&]() {
                for (const auto &moved : session.stuck) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "Closing leaves '{}' at '{}'. Copy it to a safe place before you open the project again.",
                      moved.name,
                      utf8_of(session.folder / path_of(moved.file))
                    );
                }
                lock.release();
            };
            if (!safe_session(session, session.folder)) {
                leaveStuck();
                return;
            }
            if (!session.stuck.empty() && !safe_route(session, session.recovered)) {
                // A dead session's entries were just read from existing notes and marks.
                // A live session may have had no way to protect these files until now.
                if (!logs) {
                    for (moved_file &moved : session.stuck) {
                        static_cast<void>(mark_stuck(session, moved));
                    }
                    static_cast<void>(rewrite_note(session));
                }
                leaveStuck();
                return;
            }
            rescue_stuck(session);
            report_rescued(session);
            if (!session.stuck.empty()) {
                for (moved_file &moved : session.stuck) {
                    static_cast<void>(mark_stuck(session, moved));
                }
                const bool isMarked = rewrite_note(session);
                for (const auto &moved : session.stuck) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "The file of '{}' cannot be moved out of '{}'. {}",
                      moved.name,
                      utf8_of(session.folder / path_of(moved.file)),
                      isMarked ? "The project's next start tries again." :
                        "Copy it to a safe place before you open the project again: that may delete it."
                    );
                }
                lock.release();
                return;
            }
            const core::result<std::vector<core::vfs::native_entry>> entries =
              core::vfs::list_native_directory(session.folder);
            if (!entries.has_value()) {
                lock.release();
                return;
            }
            const std::filesystem::path lockFile = session.folder / LOCK_FILE_NAME;
            const std::filesystem::path computerFile = session.folder / COMPUTER_FILE_NAME;
            usize files = 0;
            u64 bytes = 0;
            bool isEmpty = true;
            for (const core::vfs::native_entry &entry : entries.value()) {
                if (entry.path.filename() == lockFile.filename() || entry.path.filename() == computerFile.filename()) {
                    continue;
                }
                const std::string name = utf8_of(entry.path.filename());
                if (is_kept_name(name)) {
                    isEmpty = false;
                    continue;
                }
                const bool isPayload = is_payload_name(name);
                const bool file = entry.kind == core::vfs::native_entry_kind::REGULAR_FILE;
                const auto size = isPayload && file ? size_on_disk(entry.path) : core::result<u64>(u64{0});
                if (!clean_entry(session, entry.path, core::vfs::native_cleanup::TREE)) {
                    isEmpty = false;
                } else if (isPayload) {
                    ++files;
                    bytes += size.has_value() ? size.value() : 0;
                }
            }
            if (logs && files != 0) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "Removed {} undo {} ({}) of an editor that did not close: '{}'.",
                  files,
                  files == 1 ? "file" : "files",
                  core::str::format_bytes(bytes),
                  utf8_of(session.folder)
                );
            }
            if (!isEmpty) {
                lock.release();
                return;
            }
            clean_entry(session, computerFile);
            if (!safe_session(session, session.folder)) {
                lock.release();
                return;
            }
            if (lock.held()) {
                static_cast<void>(lock.release_and_remove());
            } else {
                clean_entry(session, lockFile);
            }
            clean_entry(session, session.folder);
        }
    }

    core::result<void> make_state_folder(const std::filesystem::path &projectRoot) {
        const std::filesystem::path folder = projectRoot / STATE_FOLDER;
        std::error_code error = {};
        std::filesystem::create_directories(core::native_path(folder), error);
        if (error) {
            return undo_io_error(std::format(
              "cannot make the folder '{}': {}",
              utf8_of(folder),
              core::system_error_message(error)
            ));
        }
        constexpr std::string_view IGNORE_FILE = ".gitignore";
        if (!is_missing(folder / IGNORE_FILE)) {
            return core::result<void>::success();
        }
        const core::result<void> written = core::vfs::native_file_system(folder).write_text_file(IGNORE_FILE, "*\n");
        if (!written.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "Git may see the files in '{}', which belong to this machine alone: {}.",
              utf8_of(folder),
              written.get_error().message()
            );
        }
        return core::result<void>::success();
    }

    std::string name_beside(std::string_view path) {
        namespace path_utils = core::vfs::path_utils;
        // write_file_atomic() may add such a suffix once more.
        constexpr usize MAX_NAME_BYTES = 255;
        const std::string suffix = std::format(".tmp-{}", core::uuid::generate().to_string());
        const std::string_view name = path_utils::filename(path);
        const bool fits = name.size() + 2 * suffix.size() <= MAX_NAME_BYTES;
        const std::string beside = std::format("{}{}", fits ? name : std::string_view(), suffix);
        const std::string_view folder = path.substr(0, path.size() - name.size());
        return std::string(folder) + beside;
    }

    core::result<void> place_beside(
      core::vfs::file_system &files,
      std::string_view beside,
      std::string_view path
    ) {
        const std::optional<std::filesystem::path> from = path_on_disk(files, beside);
        const std::optional<std::filesystem::path> to = path_on_disk(files, path);
        // Unlike a rename of the file system, the move never replaces a file that came there meanwhile.
        const core::result<void> placed = from.has_value() && to.has_value()
          ? core::vfs::move_native_entry(*from, *to)
          : files.rename(beside, path);
        if (!placed.has_value()) {
            static_cast<void>(files.remove(beside));
        }
        return placed;
    }

    bool is_read_only_file(const core::vfs::file_system &files, std::string_view path) {
        const std::optional<std::filesystem::path> file = path_on_disk(files, path);
        if (!file.has_value()) {
            return false;
        }
        std::error_code error = {};
        const std::filesystem::file_status status = std::filesystem::status(core::native_path(*file), error);
        constexpr std::filesystem::perms ANY_WRITE = std::filesystem::perms::owner_write |
          std::filesystem::perms::group_write | std::filesystem::perms::others_write;
        return !error && status.permissions() != std::filesystem::perms::unknown &&
          (status.permissions() & ANY_WRITE) == std::filesystem::perms::none;
    }

    bool discard_if_redundant(undo_payload &payload, core::vfs::file_system &files, std::string_view path) {
        if (!payload.copied()) {
            return false;
        }
        const core::result<core::vfs::file_stat> there = files.stat(path);
        if (!there.has_value() || !there.value().isRegular || there.value().size != payload.byte_size()) {
            return false;
        }
        payload.discard();
        return true;
    }

    std::optional<core::vfs::native_file_identity> identify_file(
      const core::vfs::file_system &files,
      std::string_view path
    ) {
        const std::optional<std::filesystem::path> file = path_on_disk(files, path);
        if (!file.has_value()) {
            return std::nullopt;
        }
        const core::result<core::vfs::native_file_identity> identity = core::vfs::identify_native_file(*file);
        if (!identity.has_value()) {
            return std::nullopt;
        }
        return identity.value();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // undo_payload

    undo_payload::undo_payload(
      std::shared_ptr<undo_session> session,
      std::string name,
      std::string_view asset,
      undo_payload_use use
    ) :
        mSession(std::move(session)),
        mName(std::move(name)),
        mAsset(asset),
        mUse(use) {}

    undo_payload::~undo_payload() {
        if (mExpired) {
            discard();
        }
        rescue();
    }

    void undo_payload::discard() noexcept {
        if (!stored()) {
            return;
        }
        // One that cannot be removed goes with the session's folder, now or when the project is opened next.
        if (!mSession->folder.empty() && safe_route(*mSession, mFile.parent_path())) {
            clean_entry(*mSession, mFile, core::vfs::native_cleanup::TREE);
        }
        mFile.clear();
        mByteSize = 0;
    }

    void undo_payload::rescue() {
        if (!stored()) {
            return;
        }
        const std::filesystem::path file = std::exchange(mFile, {});
        mByteSize = 0;
        if (mSession->folder.empty()) {
            return;     // the store is closed
        }
        const std::string name = rescue_name(mAsset, mName);
        if (!safe_session(*mSession, file.parent_path())) {
            // Retry the note at the next command even if the project cannot be reached until then.
            mSession->stuck.push_back({mName, name});
            mSession->noted = true;
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "Undo cannot bring back '{}'. It stays at '{}'. Copy it to a safe place before you close the "
              "editor. A later start may delete it.",
              mAsset,
              utf8_of(file)
            );
            return;
        }
        const core::result<std::filesystem::path> moved = move_to_recovered(*mSession, file, name);
        if (moved.has_value()) {
            mSession->rescued.push_back(shown(moved.value(), mSession->recovered));
            if (mSession->scopes == 0) {
                report_rescued(*mSession);
            }
            return;
        }
        if (is_gone(*mSession, file)) {
            return;     // somebody deleted it
        }
        moved_file stuck = {mName, name};
        bool isMarked = mark_stuck(*mSession, stuck);
        if (!isMarked) {
            isMarked = append_note(mSession->folder, stuck);
            mSession->noted = true;
        }
        mSession->stuck.push_back(stuck);
        if (isMarked && !safe_route(*mSession, mSession->recovered)) {
            return;     // already warned about the redirection
        }
        CONJURE_LOG_WARN(
          LOG_EDITOR,
          "Undo cannot bring back '{}' and could not move its file to '{}/{}': {}. It stays at '{}'{}",
          mAsset,
          STATE_FOLDER,
          RECOVERED_FOLDER,
          moved.get_error().message(),
          utf8_of(mSession->folder / path_of(stuck.file)),
          isMarked ? "; closing the project tries again." :
            ". Copy it to a safe place before you close the editor: a later start may delete it."
        );
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // undo_move_scope

    undo_move_scope::undo_move_scope(const undo_payload_store &store) :
        mSession(store.mSession) {
        ++mSession->scopes;
    }

    undo_move_scope::~undo_move_scope() {
        --mSession->scopes;
        if (mSession->scopes != 0) {
            return;
        }
        if (mSession->noted && !mSession->folder.empty()) {
            static_cast<void>(rewrite_note(*mSession));
        }
        report_rescued(*mSession);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // undo_payload_store

    undo_payload_store::undo_payload_store(const std::filesystem::path &projectRoot) :
        mProject(projectRoot),
        mSession(std::make_shared<undo_session>()) {
        if (projectRoot.empty()) {
            return;
        }
        mSession->project = projectRoot;
        mSession->recovered = projectRoot / STATE_FOLDER / RECOVERED_FOLDER;
        static_cast<void>(visit_dead_sessions({}));
    }

    undo_payload_store::~undo_payload_store() {
        close_session();
    }

    void undo_payload_store::close_session() {
        if (mSession->folder.empty()) {
            return;
        }
        if (!moving::pending(mSession->folder)) {
            remove_session(*mSession, mLock, false);
        }
        mLock.release();
        mSession->folder.clear();
    }

    core::result<void> undo_payload_store::prepare() {
        if (!available()) {
            return undo_io_error("no project is open to keep undo files in");
        }
        const std::filesystem::path &folder = mSession->folder;
        if (folder.empty() ? !safe_route(*mSession, mProject / STATE_FOLDER / UNDO_FOLDER) :
                             !safe_session(*mSession, folder)) {
            return undo_io_error("cannot safely reach the project's undo folder");
        }
        if (folder.empty()) {
            return make_session();
        }
        // A volume without locks has no lock file to miss (make_session).
        const std::filesystem::path lockFile = folder / LOCK_FILE_NAME;
        const core::result<core::vfs::native_entry_kind> seen =
          core::vfs::native_kind_of(mLock.held() ? lockFile : folder);
        if (seen.has_value()) {
            return core::result<void>::success();
        }
        if (seen.get_error().generic_code() != core::error_code::NOT_FOUND) {
            return undo_io_error(std::format("cannot reach '{}': {}", utf8_of(folder), seen.get_error().message()));
        }
        if (!is_there(folder)) {
            return make_session();      // somebody deleted the folder, with the files that were in it
        }
        // Only the lock file is gone. Without a new one no later start would clean this folder up.
        core::result<core::file_lock> lock = core::file_lock::try_acquire(lockFile, core::file_lock_open::CREATE);
        if (!lock.has_value() || !lock.value().held()) {
            return undo_io_error(std::format(
              "cannot lock '{}': {}",
              utf8_of(folder),
              lock.has_value() ? "another program holds its lock file" : lock.get_error().message()
            ));
        }
        mLock = std::move(lock).value();
        return core::result<void>::success();
    }

    core::result<void> undo_payload_store::check_folder(std::string_view path) const {
        if (!available()) {
            return undo_io_error("no project is open to keep undo files in");
        }
        const auto parent = mSession->folder.empty() ? mProject / STATE_FOLDER / UNDO_FOLDER : mSession->folder;
        return core::vfs::move_native_entry_below(
          mProject, path_of(path), parent.lexically_relative(mProject) / FOLDER_PROBE, core::vfs::native_move::CHECK
        );
    }

    core::result<void> undo_payload_store::prepare_folder() {
        CONJURE_TRY(prepare());
        // The lock can still be there after the session lost permission to create directories.
        // Only a successful creation gives us anything to remove. Never clear an occupant or a tree.
        const auto &folder = mSession->folder;
        const auto probe = folder / FOLDER_PROBE;
        std::error_code error = {};
        if (!std::filesystem::create_directory(core::native_path(probe), error)) {
            return undo_io_error(std::format(
              "Undo cannot create a folder in '{}': {}",
              utf8_of(folder),
              error ? core::system_error_message(error) : "the check name is already occupied"
            ));
        }
        const auto removed = core::vfs::remove_native_entry_below(
          mProject, probe.lexically_relative(mProject), core::vfs::native_cleanup::ENTRY
        );
        if (!removed.has_value()) {
            return undo_io_error(std::format("Undo cannot remove its check folder: {}", removed.get_error().message()));
        }
        return core::result<void>::success();
    }

    core::result<void> undo_payload_store::move_folder(
      undo_payload &payload,
      std::string_view path,
      u64 bytes,
      bool restore
    ) {
        if (payload.mSession != mSession || payload.stored() != restore) {
            return undo_io_error("the folder no longer has its expected place in undo");
        }
        if (!restore) {
            CONJURE_TRY(check_folder(path));
            CONJURE_TRY(prepare());
            note_move(payload);
        }
        const auto location = restore ? payload.mFile : file_of(payload);
        const auto slot = location.lexically_relative(mProject);
        const auto source = path_of(path);
        if (restore) {
            // CHECK walks existing parents without following a link. COMMIT checks the completed route again.
            CONJURE_TRY(core::vfs::move_native_entry_below(mProject, slot, source, core::vfs::native_move::CHECK));
            if (!safe_session(*mSession, location.parent_path())) {
                return undo_io_error("Cannot safely reach the folder kept for Undo");
            }
            note_move(payload);
            std::error_code error = {};
            std::filesystem::create_directories(core::native_path((mProject / source).parent_path()), error);
            if (error) {
                return undo_io_error(std::format(
                  "cannot create the parent of '{}': {}", path, core::system_error_message(error)
                ));
            }
        }
        const auto moved = restore ? core::vfs::move_native_entry_below(mProject, slot, source) :
          core::vfs::move_native_entry_below(mProject, source, slot);
        if (!moved.has_value()) {
            const auto code = moved.get_error().generic_code();
            if ((restore && code == core::error_code::ALREADY_EXISTS) || code == core::error_code::UNSUPPORTED) {
                return moved.get_error();
            }
            return undo_io_error(std::format("cannot move '{}': {}", path, moved.get_error().message()));
        }
        payload.mFile = restore ? std::filesystem::path{} : location;
        payload.mByteSize = restore ? 0 : bytes;
        return core::status::success();
    }

    core::result<void> undo_payload_store::make_session() {
        CONJURE_TRY(make_state_folder(mProject));
        const std::filesystem::path root = mProject / STATE_FOLDER / UNDO_FOLDER;
        std::error_code error = {};
        std::filesystem::create_directories(core::native_path(root), error);
        if (error) {
            return undo_io_error(std::format(
              "cannot make the folder '{}': {}",
              utf8_of(root),
              core::system_error_message(error)
            ));
        }
        constexpr u32 ATTEMPTS = 4;
        const std::string computer = this_computer();
        std::string failure = "every name tried is taken";
        for (u32 attempt = 0; attempt < ATTEMPTS; ++attempt) {
            const std::filesystem::path session = root / std::format(
              "s{}-{:08x}",
              core::current_process_id(),
              static_cast<u32>(core::uuid::generate().high() >> 32)
            );
            const bool made = std::filesystem::create_directory(core::native_path(session), error);
            if (error) {
                return undo_io_error(std::format(
                  "cannot make the folder '{}': {}",
                  utf8_of(session),
                  core::system_error_message(error)
                ));
            }
            if (!made) {
                continue;
            }
            // Before the lock file, which another computer may take for one nobody holds.
            const core::result<void> named =
              core::vfs::native_file_system(session).write_text_file(COMPUTER_FILE_NAME, computer);
            if (named.has_value()) {
                core::result<core::file_lock> lock = core::file_lock::try_acquire(
                  session / LOCK_FILE_NAME,
                  core::file_lock_open::CREATE
                );
                // A volume without locks keeps the files all the same: nothing tells them from a live editor's later,
                // so the folder of a crashed editor stays there.
                const bool isHeld = lock.has_value() && lock.value().held();
                const bool hasNoLocks =
                  !lock.has_value() && lock.get_error().generic_code() == core::error_code::UNSUPPORTED;
                if (hasNoLocks) {
                    // It was made all the same, and prepare() must not take it for one that is held.
                    clean_entry(*mSession, session / LOCK_FILE_NAME);
                }
                if (isHeld || hasNoLocks) {
                    mLock = isHeld ? std::move(lock).value() : core::file_lock();
                    mSession->folder = session;
                    return core::result<void>::success();
                }
                failure = lock.has_value() ? "another program holds its lock file" : lock.get_error().message();
            } else {
                failure = named.get_error().message();
            }
            // Another editor that starts now may have removed the folder while it was still empty.
            clean_entry(*mSession, session / COMPUTER_FILE_NAME);
            clean_entry(*mSession, session);
        }
        return undo_io_error(std::format("cannot make a folder in '{}': {}", utf8_of(root), failure));
    }

    std::shared_ptr<undo_payload> undo_payload_store::reserve(undo_payload_use use, std::string_view asset) {
        if (mLive.size() >= mPruneAt) {
            std::erase_if(mLive, [](const auto &entry) {
                return entry.second.expired();
            });
            mPruneAt = std::max<usize>(64, mLive.size() * 2);
        }
        const std::string name = std::format("{:016x}{}", mNextIndex, PAYLOAD_EXTENSION);
        auto payload = std::make_shared<undo_payload>(mSession, name, asset, use);
        ++mNextIndex;
        mLive.emplace(name, payload);
        return payload;
    }

    std::shared_ptr<undo_payload> undo_payload_store::find(std::string_view name) const {
        const auto found = mLive.find(std::string(name));
        return found != mLive.end() ? found->second.lock() : nullptr;
    }

    undo_file_state undo_payload_store::state_of(const undo_payload &payload) const {
        if (payload.mMemory.has_value()) {
            return undo_file_state::INTACT;
        }
        if (!payload.stored()) {
            return undo_file_state::GONE;
        }
        if (!safe_route(*mSession, payload.mFile.parent_path())) {
            return undo_file_state::UNREACHABLE;
        }
        const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(payload.mFile);
        if (!kind.has_value()) {
            return is_gone(*mSession, payload.mFile) ? undo_file_state::GONE : undo_file_state::UNREACHABLE;
        }
        if (kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
            return undo_file_state::CHANGED;
        }
        const core::result<u64> size = size_on_disk(payload.mFile);
        if (!size.has_value()) {
            return undo_file_state::UNREACHABLE;
        }
        return size.value() == payload.mByteSize ? undo_file_state::INTACT : undo_file_state::CHANGED;
    }

    void undo_payload_store::remember(const std::shared_ptr<undo_payload> &payload, std::vector<std::byte> bytes) {
        if (bytes.size() > REMEMBERED_FILE_LIMIT) {
            return;
        }
        payload->mMemory = std::move(bytes);
        std::erase_if(mRemembered, [&payload](const std::weak_ptr<undo_payload> &entry) {
            const std::shared_ptr<undo_payload> other = entry.lock();
            return other == nullptr || other == payload;
        });
        mRemembered.push_back(payload);
        const auto size_of = [](const std::shared_ptr<undo_payload> &remembered) {
            return remembered != nullptr && remembered->mMemory.has_value() ? remembered->mMemory->size() : usize{0};
        };
        usize total = 0;
        for (const std::weak_ptr<undo_payload> &entry : mRemembered) {
            total += size_of(entry.lock());
        }
        while (total > REMEMBERED_LIMIT || mRemembered.size() > REMEMBERED_COUNT) {
            const std::shared_ptr<undo_payload> oldest = mRemembered.front().lock();
            total -= size_of(oldest);
            if (oldest != nullptr) {
                oldest->mMemory.reset();
            }
            mRemembered.pop_front();
        }
    }

    core::result<void> undo_payload_store::store(undo_payload &payload, std::span<const std::byte> bytes) {
        CONJURE_TRY(prepare());
        payload.rescue();
        const auto slot = file_of(payload);
        if (!is_missing(slot)) {
            return undo_io_error(std::format("cannot keep a copy in '{}': that name is occupied", utf8_of(slot)));
        }
        core::vfs::native_file_system folder(mSession->folder);
        const core::result<void> written = folder.write_file(payload.name(), bytes);
        if (!written.has_value()) {
            clean_entry(*mSession, slot);
            return undo_io_error(std::format(
              "cannot keep a file in '{}': {}",
              utf8_of(mSession->folder),
              written.get_error().message()
            ));
        }
        payload.mFile = slot;
        payload.mByteSize = bytes.size();
        payload.mCopied = false;
        return core::result<void>::success();
    }

    void undo_payload_store::note_move(const undo_payload &payload) const {
        static_cast<void>(append_note(
          mSession->folder, {payload.mName, rescue_name(payload.mAsset, payload.mName)}
        ));
        mSession->noted = true;
    }

    core::result<bool> undo_payload_store::take(
      undo_payload &payload,
      core::vfs::file_system &files,
      std::string_view path
    ) {
        if (payload.use() == undo_payload_use::COPY && payload.stored()) {
            return false;
        }
        CONJURE_TRY(prepare());
        payload.rescue();
        const std::optional<std::filesystem::path> source = path_on_disk(files, path);
        if (!source.has_value()) {
            const core::result<std::vector<std::byte>> bytes = files.read_file(path);
            if (!bytes.has_value()) {
                return undo_io_error(std::format("cannot read '{}': {}", path, bytes.get_error().message()));
            }
            CONJURE_TRY(store(payload, bytes.value()));
            if (!payload.mContents.has_value()) {
                payload.mContents = core::uuid::generate().high();
            }
            payload.mCopied = true;
            return false;
        }
        const undo_move_scope moving(*this);
        CONJURE_TRY_ASSIGN(const u64 size, size_on_disk(*source));
        const std::filesystem::path target = file_of(payload);
        // A link stays where it is, its file is copied: moved, it would name another place.
        const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(*source);
        if (!payload.mContents.has_value()) {
            payload.mContents = noted_contents(files, path).value_or(core::uuid::generate().high());
        }
        note_move(payload);
        const bool moved = kind.has_value() && kind.value() == core::vfs::native_entry_kind::REGULAR_FILE &&
          core::vfs::move_native_entry(*source, target).has_value();
        if (!moved) {
            // The note names a copy only once it is complete: a part of a file is not worth a rescue, and the original
            // is still in its place.
            const std::filesystem::path part = std::filesystem::path(target).replace_extension(path_of(PART_EXTENSION));
            CONJURE_TRY(copy_on_disk(*source, part, mProject));
            const core::result<void> completed = move_kept(*mSession, part, target);
            if (!completed.has_value()) {
                clean_entry(*mSession, part, core::vfs::native_cleanup::TREE);
                return undo_io_error(completed.get_error().message());
            }
        }
        payload.mFile = target;
        payload.mByteSize = size;
        payload.mCopied = !moved;
        return moved;
    }

    core::result<void> undo_payload_store::give_back(
      undo_payload &payload,
      core::vfs::file_system &files,
      std::string_view path
    ) {
        const undo_move_scope moving(*this);
        const std::optional<std::filesystem::path> target = path_on_disk(files, path);
        const bool mayMove = payload.stored() && payload.use() != undo_payload_use::COPY && target.has_value();
        if (mayMove && file_is_intact(payload)) {
            note_move(payload);
            if (core::vfs::move_native_entry(payload.mFile, *target).has_value()) {
                payload.mFile.clear();
                payload.mByteSize = 0;
                note_placed(files, path, payload.mContents.value_or(core::uuid::generate().high()));
                return core::result<void>::success();
            }
        }
        if (target.has_value() ? is_there(*target) : files.exists(path)) {
            return undo_io_error(std::format("cannot write '{}': something is there already", path));
        }
        CONJURE_TRY_ASSIGN(const std::string beside, write_beside(payload, files, path));
        return place_copy(payload, files, beside, path);
    }

    core::result<std::vector<std::byte>> undo_payload_store::read(
      const undo_payload &payload,
      std::string_view path
    ) const {
        switch (state_of(payload)) {
            case undo_file_state::INTACT:
                break;
            case undo_file_state::GONE:
                return undo_io_error(std::format("the copy undo kept of '{}' is gone", path));
            case undo_file_state::CHANGED:
                return undo_io_error(std::format("another program changed the copy undo kept of '{}'", path));
            case undo_file_state::UNREACHABLE:
                return undo_io_error(std::format("cannot reach the copy undo kept of '{}'", path));
        }
        if (payload.mMemory.has_value()) {
            return *payload.mMemory;
        }
        core::vfs::native_file_system folder(mSession->folder);
        core::result<std::vector<std::byte>> bytes = folder.read_file(payload.name());
        if (!bytes.has_value()) {
            return undo_io_error(
              std::format("cannot read the copy undo kept of '{}': {}", path, bytes.get_error().message())
            );
        }
        return bytes;
    }

    core::result<std::string> undo_payload_store::copy_beside(
      const undo_payload &payload,
      core::vfs::file_system &files,
      std::string_view path
    ) {
        const std::optional<std::filesystem::path> target = path_on_disk(files, path);
        if (payload.stored() && payload.use() != undo_payload_use::COPY && target.has_value() &&
          safe_route(*mSession, payload.mFile.parent_path())) {
            const core::result<core::vfs::native_file_identity> kept = core::vfs::identify_native_file(payload.mFile);
            const core::result<core::vfs::native_file_identity> there = core::vfs::identify_native_file(*target);
            if (kept.has_value() && there.has_value() && kept.value().volume == there.value().volume) {
                return std::string();
            }
        }
        return write_beside(payload, files, path);
    }

    core::result<std::string> undo_payload_store::write_beside(
      const undo_payload &payload,
      core::vfs::file_system &files,
      std::string_view path
    ) {
        switch (state_of(payload)) {
            case undo_file_state::INTACT:
                break;
            case undo_file_state::GONE:
                return undo_io_error(std::format("the copy undo kept of '{}' is gone", path));
            case undo_file_state::CHANGED:
                return undo_io_error(std::format("another program changed the copy undo kept of '{}'", path));
            case undo_file_state::UNREACHABLE:
                return undo_io_error(std::format("cannot reach the copy undo kept of '{}'", path));
        }
        const bool hasFile = file_is_intact(payload);
        std::string beside = name_beside(path);
        const std::optional<std::filesystem::path> target = path_on_disk(files, beside);
        if (hasFile && target.has_value()) {
            std::error_code ignored = {};
            std::filesystem::create_directories(core::native_path(target->parent_path()), ignored);
            CONJURE_TRY(copy_on_disk(payload.mFile, *target));
            // The file in the undo folder may go once this copy is in place, so it has to be on the drive by then.
            const core::result<void> flushed = core::vfs::flush_native_file(*target);
            if (!flushed.has_value()) {
                static_cast<void>(core::vfs::remove_native_entry(*target, core::vfs::read_only_files::REMOVE));
                return undo_io_error(std::format("cannot write '{}': {}", path, flushed.get_error().message()));
            }
            return beside;
        }
        std::vector<std::byte> bytes = {};
        if (hasFile) {
            core::result<std::vector<std::byte>> read =
              core::vfs::native_file_system(mSession->folder, true).read_file(payload.name());
            if (!read.has_value()) {
                return undo_io_error(std::format(
                  "cannot read the copy undo kept of '{}': {}",
                  path,
                  read.get_error().message()
                ));
            }
            bytes = std::move(read).value();
        } else {
            bytes = *payload.mMemory;
        }
        const core::result<void> written = files.write_file_atomic(beside, bytes);
        if (!written.has_value()) {
            return undo_io_error(std::format("cannot write '{}': {}", path, written.get_error().message()));
        }
        return beside;
    }

    core::result<void> undo_payload_store::place_copy(
      undo_payload &payload,
      core::vfs::file_system &files,
      std::string_view beside,
      std::string_view path
    ) {
        const core::result<void> placed = place_beside(files, beside, path);
        if (!placed.has_value()) {
            return undo_io_error(std::format("cannot write '{}': {}", path, placed.get_error().message()));
        }
        note_placed(files, path, payload.mContents.value_or(core::uuid::generate().high()));
        if (payload.use() != undo_payload_use::COPY) {
            payload.discard();      // the project has the file again
        }
        return core::result<void>::success();
    }

    void undo_payload_store::note_placed(
      const core::vfs::file_system &files,
      std::string_view path,
      u64 contents
    ) {
        const std::optional<std::filesystem::path> file = path_on_disk(files, path);
        const std::optional<core::vfs::native_file_identity> identity = identify_file(files, path);
        if (!file.has_value() || !identity.has_value()) {
            return;
        }
        const std::string place = utf8_of(*file);
        const auto known = mPlaces.try_emplace(file_key_of(*identity), place).first;
        if (known->second != place) {
            // The file was noted under another path. It was renamed, unless it has both names.
            const auto old = mPlaced.find(known->second);
            const core::result<core::vfs::native_file_identity> there =
              core::vfs::identify_native_file(path_of(known->second));
            const bool hasBoth = there.has_value() && file_key_of(there.value()) == known->first;
            if (old != mPlaced.end() && file_key_of(old->second.identity) == known->first && !hasBoth) {
                mPlaced.erase(old);
            }
            known->second = place;
        }
        const auto before = mPlaced.find(place);
        if (before != mPlaced.end() && file_key_of(before->second.identity) != known->first) {
            // The file that was here is noted nowhere now, so nothing has to find it.
            const auto old = mPlaces.find(file_key_of(before->second.identity));
            if (old != mPlaces.end() && old->second == place) {
                mPlaces.erase(old);
            }
        }
        mPlaced.insert_or_assign(place, placed_file{*identity, contents});
    }

    std::optional<u64> undo_payload_store::noted_contents(
      const core::vfs::file_system &files,
      std::string_view path
    ) const {
        const std::optional<std::filesystem::path> file = path_on_disk(files, path);
        const std::optional<core::vfs::native_file_identity> identity = identify_file(files, path);
        if (!file.has_value() || !identity.has_value()) {
            return std::nullopt;
        }
        const auto noted_at = [&](const std::string &place) -> std::optional<u64> {
            const auto found = mPlaced.find(place);
            const bool isSame = found != mPlaced.end() && found->second.identity.same_file_and_time(*identity);
            return isSame ? std::optional<u64>(found->second.contents) : std::nullopt;
        };
        const std::optional<u64> here = noted_at(utf8_of(*file));
        if (here.has_value()) {
            return here;
        }
        // It may have another name for a moment, as a file that is about to be deleted has.
        const auto known = mPlaces.find(file_key_of(*identity));
        return known != mPlaces.end() ? noted_at(known->second) : std::nullopt;
    }

    u64 undo_payload_store::contents_at(const core::vfs::file_system &files, std::string_view path) {
        const std::optional<std::filesystem::path> file = path_on_disk(files, path);
        const std::optional<core::vfs::native_file_identity> identity = identify_file(files, path);
        if (file.has_value() && identity.has_value()) {
            const auto noted = mPlaced.find(utf8_of(*file));
            if (noted != mPlaced.end() && noted->second.identity.same_file_and_time(*identity) &&
              noted->second.identity.changeTime == identity->changeTime) {
                return noted->second.contents;
            }
        }
        const u64 contents = core::uuid::generate().high();
        note_placed(files, path, contents);
        return contents;
    }

    core::result<bool> undo_payload_store::is_placed(
      const core::vfs::file_system &files,
      std::string_view path,
      u64 contents,
      bool strict
    ) const {
        const std::optional<std::filesystem::path> file = path_on_disk(files, path);
        const auto found = file.has_value() ? mPlaced.find(utf8_of(*file)) : mPlaced.end();
        if (found == mPlaced.end() || found->second.contents != contents) {
            return false;
        }
        const core::result<core::vfs::native_file_identity> now = core::vfs::identify_native_file(*file);
        if (!now.has_value()) {
            if (now.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return false;
            }
            return undo_io_error(now.get_error().message());
        }
        const core::vfs::native_file_identity &noted = found->second.identity;
        const bool isUntouched = noted.changeTime != 0 && now.value().changeTime == noted.changeTime;
        return now.value().same_file_and_time(noted) && (!strict || isUntouched);
    }

    bool undo_payload_store::file_is_intact(const undo_payload &payload) const {
        if (!payload.stored() || !safe_session(*mSession, payload.mFile.parent_path())) {
            return false;
        }
        const auto kind = core::vfs::native_kind_of(payload.mFile);
        if (!kind.has_value() || kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
            return false;
        }
        const core::result<u64> size = size_on_disk(payload.mFile);
        return size.has_value() && size.value() == payload.mByteSize;
    }

    void undo_payload_store::set_copy_parked(undo_payload &slot, u64 bytes, bool parked) {
        slot.mFile = parked ? file_of(slot) : std::filesystem::path{};
        slot.mByteSize = parked ? bytes : 0;
    }

    std::filesystem::path undo_payload_store::file_of(const undo_payload &payload) const {
        return mSession->folder / payload.mName;
    }

    core::result<std::filesystem::path> undo_payload_store::move_session() {
        CONJURE_TRY(prepare_folder());
        if (!mLock.held() || !safe_session(*mSession, mSession->folder)) {
            return undo_io_error("Cannot lock the project's Undo folder for this move");
        }
        return mSession->folder;
    }

    core::result<bool> undo_payload_store::repair_moves(
      const std::filesystem::path &project,
      const std::filesystem::path &assets,
      std::vector<std::string> &warnings
    ) {
        undo_payload_store probe({});
        probe.mProject = project;
        probe.mSession->project = project;
        // The regular store checks these routes again with the Console ready. Leave its warning to that pass.
        // This probe still refuses unsafe routes and reports any interrupted move it cannot recover.
        probe.mSession->warned = true;
        return probe.visit_dead_sessions(assets, &warnings);
    }

    bool undo_payload_store::has_interrupted_move(const std::filesystem::path &project) {
        undo_session probe = {};
        probe.project = project;
        probe.warned = true;    // the store that opens next warns about an unsafe route
        const std::filesystem::path root = project / STATE_FOLDER / UNDO_FOLDER;
        if (!safe_route(probe, root)) {
            return false;
        }
        const core::result<std::vector<core::vfs::native_entry>> entries = core::vfs::list_native_directory(root);
        if (!entries.has_value()) {
            return false;     // no undo folder yet
        }
        return std::ranges::any_of(entries.value(), [](const core::vfs::native_entry &entry) {
            const std::string name = utf8_of(entry.path.filename());
            std::string_view process = {};
            return entry.kind == core::vfs::native_entry_kind::DIRECTORY && is_session_name(name, process) &&
              moving::pending(entry.path);
        });
    }

    core::result<bool> undo_payload_store::visit_dead_sessions(
      const std::filesystem::path &assets,
      std::vector<std::string> *startupWarnings
    ) const {
        bool repaired = false;
        if (!safe_route(*mSession, mProject / STATE_FOLDER / UNDO_FOLDER)) {
            return false;
        }
        const core::result<std::vector<core::vfs::native_entry>> entries =
          core::vfs::list_native_directory(mProject / STATE_FOLDER / UNDO_FOLDER);
        if (!entries.has_value()) {
            return false;     // no undo folder yet
        }
        constexpr usize MOST_REMOVED = 8;       // a start must not wait for the leftovers of many crashes
        const std::string self = std::to_string(core::current_process_id());
        const std::string computer = this_computer();
        usize removed = 0;
        for (const core::vfs::native_entry &entry : entries.value()) {
            const std::string name = utf8_of(entry.path.filename());
            std::string_view process = {};
            if (!is_session_name(name, process)) {
                continue;
            }
            if (!safe_session(*mSession, entry.path)) {
                // An unsafe lock inside an otherwise reachable session must not let a split pair reach the scan.
                if (startupWarnings != nullptr && entry.kind == core::vfs::native_entry_kind::DIRECTORY &&
                    safe_route(*mSession, entry.path) && moving::pending(entry.path)) {
                    return undo_io_error(std::format(
                      "Cannot safely lock '{}' for move recovery. Check for redirected files and reopen the project.",
                      utf8_of(entry.path)
                    ));
                }
                continue;
            }
            // Validate before filtering by kind so a redirected session gives the same warning as its parents.
            if (entry.kind != core::vfs::native_entry_kind::DIRECTORY) {
                continue;
            }
            // A reused PID may delay ordinary cleanup. A pending move must be resolved before
            // scanning, even if the new editor itself has that PID. Its session lock decides.
            const bool pending = moving::pending(entry.path);
            const bool repairing = startupWarnings != nullptr;
            if (pending != repairing || (!pending && (process == self || moving::disputed(entry.path)))) {
                continue;
            }
            if (!pending && !names_this_computer(entry.path, computer)) {
                report_foreign(entry.path);
                continue;
            }
            if (!pending && is_running(process)) {
                continue;
            }
            core::result<core::file_lock> lock = core::file_lock::try_acquire(
              entry.path / LOCK_FILE_NAME,
              pending ? core::file_lock_open::CREATE : core::file_lock_open::EXISTING
            );
            if (pending && (!lock.has_value() || !lock.value().held())) {
                return undo_io_error(std::format(
                  "Cannot lock '{}' to repair an interrupted move. Close Conjure on the other computer or "
                  "in the other window, or try again in a few minutes.",
                  utf8_of(entry.path)
                ));
            }
            if (!lock.has_value()) {
                if (lock.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    // Without a lock file its editor may be about to make one: only an empty folder goes.
                    clean_entry(*mSession, entry.path);
                }
                continue;
            }
            if (!lock.value().held()) {
                continue;       // another editor has the project open
            }
            if (pending) {
                // A copied session can outlive its computer. Only take over an old note, under the lock.
                if (!moving::pending(entry.path)) {
                    continue;
                }
                const bool foreign = !names_this_computer(entry.path, computer);
                if (foreign) {
                    CONJURE_TRY_ASSIGN(const bool oldEnough, moving::old_enough_to_recover(entry.path));
                    if (!oldEnough) {
                        return undo_io_error(std::format(
                          "A move in '{}' started on another computer. Close Conjure there, or try again in a few "
                          "minutes. Recovery waits until the note is more than ten minutes old.", utf8_of(entry.path)
                        ));
                    }
                }
                const auto result = moving::recover({mProject, assets}, entry.path, startupWarnings);
                if (!result.has_value()) {
                    return undo_io_error(std::format(
                      "Check the interrupted move in '{}'. {}", utf8_of(entry.path), result.get_error().message()
                    ));
                }
                if (foreign) {
                    startupWarnings->push_back(std::format(
                      "Recovered an interrupted move from another computer using the note in '{}'.",
                      utf8_of(entry.path)
                    ));
                }
                repaired = true;
                continue;
            }
            // Recheck under the lock before cleaning up a session that could have changed hands.
            if (moving::pending(entry.path) || moving::disputed(entry.path)) {
                continue;
            }
            core::result<std::vector<moved_file>> noted = read_note(entry.path);
            const core::result<std::vector<moved_file>> marked = marked_files(entry.path);
            if (!noted.has_value() || !marked.has_value()) {
                // It may name the only copy of a file.
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "The undo files of an editor that did not close stay in '{}': {}.",
                  utf8_of(entry.path),
                  (noted.has_value() ? marked : noted).get_error().message()
                );
                continue;
            }
            undo_session dead = {};
            dead.warned = mSession->warned;
            dead.project = mProject;
            dead.recovered = mSession->recovered;
            dead.folder = entry.path;
            dead.stuck = std::move(noted).value();
            dead.stuck.insert(dead.stuck.end(), marked.value().begin(), marked.value().end());
            remove_session(dead, lock.value(), true);
            mSession->warned = dead.warned;
            ++removed;
            if (removed == MOST_REMOVED) {
                break;
            }
        }
        return repaired;
    }
}
