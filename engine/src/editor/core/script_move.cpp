#include "editor/core/script_move.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project_scripts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <span>
#include <system_error>
#include <utility>

namespace conjure::editor {

    namespace {
        constexpr std::string_view SCRIPT_ENDING = ".cs";
        constexpr std::string_view PROJECT_FILE = "Game.csproj";
        constexpr std::string_view OLD_UI_MANIFEST = "Generated/UI/ui_contracts.json";
        constexpr std::string_view NEW_UI_MANIFEST = "Generated/UI/ui.contracts.json";
        constexpr std::string_view BUILD_PROPS = ".conjure/scripts/Conjure.props";
        constexpr usize MAX_NAMED = 5;              // files in one sentence

        // What MSBuild and NuGet read beside the project file or in a folder above it.
        constexpr std::string_view BUILD_FILES[] = {
            "Directory.Build.props", "Directory.Build.targets", "Directory.Build.rsp", "Directory.Packages.props",
            "packages.lock.json", "global.json",
        };
        constexpr std::string_view NUGET_FILE = "nuget.config";     // in any case

        // The MSBuild properties that hold the folder of the project file or of the file they stand in.
        constexpr std::string_view OWN_FOLDER_PROPERTIES[] = {
            "$(MSBuildProjectDirectory)", "$(MSBuildThisFileDirectory)", "$(ProjectDir)",
        };

        [[nodiscard]] std::string shown(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        [[nodiscard]] std::filesystem::path from_utf8(std::string_view text) {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        [[nodiscard]] core::error refused(std::string message) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(message));
        }

        [[nodiscard]] std::span<const std::byte> bytes_of(std::string_view text) noexcept {
            return std::as_bytes(std::span(text));
        }

        [[nodiscard]] u64 hash_of(std::string_view text) noexcept {
            return core::hash::fnv1a64(bytes_of(text));
        }

        [[nodiscard]] bool is_vacant(const std::filesystem::path &path) {
            const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
            return !kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND;
        }

        [[nodiscard]] bool is_kind(const std::filesystem::path &path, core::vfs::native_entry_kind wanted) {
            const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
            return kind.has_value() && kind.value() == wanted;
        }

        [[nodiscard]] core::result<std::string> read_text(const std::filesystem::path &file) {
            core::vfs::native_file_system folder(file.parent_path(), true);
            const core::result<std::vector<std::byte>> bytes = folder.read_file(shown(file.filename()));
            if (!bytes.has_value()) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format("cannot read '{}': {}", shown(file), bytes.get_error().message())
                );
            }
            return std::string(reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size());
        }

        [[nodiscard]] std::string name_paths(std::span<const std::string> paths) {
            const usize count = paths.size() <= MAX_NAMED ? paths.size() : MAX_NAMED - 1;
            std::string names = core::str::join(paths.first(count), ", ");
            if (count < paths.size()) {
                names += std::format(" and {} more", paths.size() - count);
            }
            return names;
        }

        /*---------------------------------------------------------------*/
        // The project file's text

        struct xml_attribute {
            std::string_view name = {};
            std::string_view value = {};
        };

        /// <summary>
        /// One tag of an XML text with the place it takes in it.
        /// </summary>
        struct xml_tag {
            std::string_view name = {};
            usize begin = 0;                        // of its '<'
            usize end = 0;                          // after its '>'
            usize depth = 0;                        // elements around it; the root element's tags have 0
            bool closes = false;                    // </name>
            bool isEmpty = false;                   // <name/>
            std::vector<xml_attribute> attributes = {};

            [[nodiscard]] std::string_view attribute(std::string_view wanted) const {
                const auto found = std::ranges::find(attributes, wanted, &xml_attribute::name);
                return found == attributes.end() ? std::string_view() : found->value;
            }
        };

        constexpr std::string_view XML_BLANKS = " \t\r\n";

        /// <summary>
        /// Reads the attributes in 'inside', which lies between a tag's name and its end; false when it is damaged.
        /// </summary>
        [[nodiscard]] bool read_attributes(std::string_view inside, std::vector<xml_attribute> &attributes) {
            for (usize at = inside.find_first_not_of(XML_BLANKS); at != std::string_view::npos;
                 at = inside.find_first_not_of(XML_BLANKS, at)) {
                const usize equals = inside.find('=', at);
                const usize open = equals == std::string_view::npos
                  ? equals
                  : inside.find_first_not_of(XML_BLANKS, equals + 1);
                if (open == std::string_view::npos || (inside[open] != '"' && inside[open] != '\'')) {
                    return false;
                }
                const usize close = inside.find(inside[open], open + 1);
                if (close == std::string_view::npos) {
                    return false;
                }
                attributes.push_back({
                  core::str::trim(inside.substr(at, equals - at)),
                  inside.substr(open + 1, close - open - 1)
                });
                at = close + 1;
            }
            return true;
        }

        /// <summary>
        /// Where the tag that starts at 'begin' ends: its '>' outside quotes.
        /// </summary>
        [[nodiscard]] usize find_tag_end(std::string_view text, usize begin) {
            char quote = '\0';
            for (usize at = begin; at < text.size(); ++at) {
                if (quote != '\0') {
                    quote = text[at] == quote ? '\0' : quote;
                } else if (text[at] == '"' || text[at] == '\'') {
                    quote = text[at];
                } else if (text[at] == '>') {
                    return at;
                }
            }
            return std::string_view::npos;
        }

        /// <summary>
        /// The tags of an XML text in order, without comments, declarations and CDATA. nullopt when it is no whole
        /// document: a tag that does not end or is not closed.
        /// </summary>
        [[nodiscard]] std::optional<std::vector<xml_tag>> read_tags(std::string_view text) {
            constexpr std::pair<std::string_view, std::string_view> SKIPPED[] = {
                {"<!--", "-->"}, {"<![CDATA[", "]]>"}, {"<?", "?>"}, {"<!", ">"},
            };
            std::vector<xml_tag> tags = {};
            std::vector<std::string_view> open = {};
            usize at = text.find('<');
            while (at != std::string_view::npos) {
                const auto skipped = std::ranges::find_if(SKIPPED, [&text, at](const auto &form) {
                    return text.substr(at).starts_with(form.first);
                });
                if (skipped != std::end(SKIPPED)) {
                    const usize end = text.find(skipped->second, at + skipped->first.size());
                    if (end == std::string_view::npos) {
                        return std::nullopt;
                    }
                    at = text.find('<', end + skipped->second.size());
                    continue;
                }
                const usize close = find_tag_end(text, at);
                if (close == std::string_view::npos) {
                    return std::nullopt;
                }
                std::string_view inside = text.substr(at + 1, close - at - 1);
                xml_tag tag = {.begin = at, .end = close + 1};
                tag.closes = inside.starts_with('/');
                tag.isEmpty = !tag.closes && inside.ends_with('/');
                inside = inside.substr(tag.closes ? 1 : 0, inside.size() - (tag.closes || tag.isEmpty ? 1 : 0));
                tag.name = inside.substr(0, inside.find_first_of(XML_BLANKS));
                if (tag.closes) {
                    if (open.empty() || open.back() != tag.name) {
                        return std::nullopt;
                    }
                    open.pop_back();
                } else if (tag.name.empty() ||
                  !read_attributes(inside.substr(tag.name.size()), tag.attributes)) {
                    return std::nullopt;
                }
                tag.depth = open.size();
                if (!tag.closes && !tag.isEmpty) {
                    open.push_back(tag.name);
                }
                tags.push_back(std::move(tag));
                at = text.find('<', close + 1);
            }
            return open.empty() ? std::optional(std::move(tags)) : std::nullopt;
        }

        /// <summary>
        /// One of the lines that took in every script below the old folder, or the one this editor writes.
        /// </summary>
        [[nodiscard]] bool is_own_compile_line(const xml_tag &tag, const xml_tag &written) {
            constexpr std::string_view OLD_INCLUDE = "**/*.cs";
            constexpr std::string_view OLD_EXCLUDE = "bin/**;obj/**";
            const usize expected = tag.attribute("Exclude").empty() ? 1 : 2;
            if (!tag.isEmpty || tag.attributes.size() != expected) {
                return false;
            }
            const std::string_view include = tag.attribute("Include");
            const std::string_view exclude = tag.attribute("Exclude");
            const bool isOld = include == OLD_INCLUDE && (exclude.empty() || exclude == OLD_EXCLUDE);
            return isOld || (include == written.attribute("Include") && exclude == written.attribute("Exclude"));
        }

        /// <summary>
        /// The comment at the head of a project file the editor wrote, "<!--" and "-->" included; empty when there is
        /// none or a person changed how it starts or ends.
        /// </summary>
        [[nodiscard]] std::string_view find_own_comment(std::string_view text) {
            constexpr std::string_view START = "<!-- The project of a game's C# scripts. The engine keeps one copy";
            constexpr std::string_view END = "-->";
            constexpr std::string_view LAST_WORDS[] = {"for them.", "missing-reference error."};
            const usize begin = text.find(START);
            const usize end = begin == std::string_view::npos ? begin : text.find(END, begin);
            if (end == std::string_view::npos) {
                return {};
            }
            const std::string_view words = core::str::trim(text.substr(begin, end - begin));
            const bool isOwn = std::ranges::any_of(LAST_WORDS, [words](std::string_view last) {
                return words.ends_with(last);
            });
            return isOwn ? text.substr(begin, end + END.size() - begin) : std::string_view();
        }

        /// <summary>
        /// 'path' starts in the folder of the file that names it, through a property that says so.
        /// </summary>
        [[nodiscard]] bool starts_in_own_folder(std::string_view path) {
            return std::ranges::any_of(OWN_FOLDER_PROPERTIES, [path](std::string_view property) {
                return core::str::istarts_with(path, property);
            });
        }

        /// <summary>
        /// 'value' can only be a path from the folder of the file that names it, whatever holds it.
        /// </summary>
        [[nodiscard]] bool is_spelled_relative(std::string_view value) {
            return value.starts_with("./") || value.starts_with("../") || value.starts_with(".\\") ||
              value.starts_with("..\\") || starts_in_own_folder(value);
        }

        [[nodiscard]] bool is_relative_path(std::string_view path) {
            if (starts_in_own_folder(path)) {
                return true;
            }
            const bool isDrive = path.size() > 1 && path[1] == ':';
            const bool isAbsolute = path.starts_with('/') || path.starts_with('\\') || isDrive;
            // Any other $(Property), @(Item) and %(Metadata) says for itself where it lies.
            const bool isValue = path.starts_with("$(") || path.starts_with("@(") || path.starts_with("%(");
            return !path.empty() && !isAbsolute && !isValue && path.find("://") == std::string_view::npos;
        }

        /// <summary>
        /// Adds the relative paths 'tag' names, where 'content' is the text after it.
        /// </summary>
        void add_relative_paths(const xml_tag &tag, std::string_view content, std::vector<std::string> &paths) {
            constexpr std::string_view PATH_ATTRIBUTES[] = {
                "Include", "Exclude", "Update", "Remove", "Project", "HintPath",
            };
            // Here a value without a slash is a file as well; elsewhere it is a name ("Newtonsoft.Json").
            constexpr std::string_view FILE_ELEMENTS[] = {
                "Import", "HintPath", "ProjectReference", "None", "Content", "EmbeddedResource", "AdditionalFiles",
                "Analyzer",
            };
            const bool namesFiles = std::ranges::find(FILE_ELEMENTS, tag.name) != std::end(FILE_ELEMENTS);
            const auto add = [&](std::string_view value) {
                for (const std::string_view part : core::str::split(value, ';')) {
                    const std::string_view path = core::str::trim(part);
                    const bool isPath = namesFiles || path.find_first_of("/\\") != std::string_view::npos;
                    if (isPath && is_relative_path(path) && std::ranges::find(paths, path) == paths.end()) {
                        paths.emplace_back(path);
                    }
                }
            };
            if (tag.closes || !tag.attribute("Sdk").empty()) {
                return;
            }
            for (const xml_attribute &attribute : tag.attributes) {
                const bool holdsPaths =
                  std::ranges::find(PATH_ATTRIBUTES, attribute.name) != std::end(PATH_ATTRIBUTES);
                if (holdsPaths) {
                    add(attribute.value);
                }
            }
            const std::string_view value = core::str::trim(content);
            if (!tag.isEmpty && (tag.name == "HintPath" || is_spelled_relative(value))) {
                add(value);
            }
        }

        /// <summary>
        /// The values in a build file's text, quoted or between two tags, that are spelled as a path from its folder.
        /// </summary>
        [[nodiscard]] std::vector<std::string> find_relative_values(std::string_view text) {
            std::vector<std::string> values = {};
            for (usize at = text.find_first_of("\"'>"); at != std::string_view::npos;
                 at = text.find_first_of("\"'>", at + 1)) {
                const bool isElement = text[at] == '>';
                const std::string_view rest = isElement ? core::str::trim(text.substr(at + 1)) : text.substr(at + 1);
                if (is_spelled_relative(rest)) {
                    const char last = isElement ? '<' : text[at];
                    const std::string_view value = core::str::trim(rest.substr(0, rest.find(last)));
                    if (std::ranges::find(values, value) == values.end()) {
                        values.emplace_back(value);
                    }
                }
            }
            return values;
        }

        /// <summary>
        /// A build adds the reference to Conjure.Ui to a project file that has this one.
        /// </summary>
        [[nodiscard]] bool has_managed_reference(std::string_view text) {
            const std::optional<std::vector<xml_tag>> tags = read_tags(text);
            return tags.has_value() && std::ranges::any_of(*tags, [text](const xml_tag &tag) {
                return text.substr(tag.begin).starts_with("<Reference Include=\"Conjure.Managed\"");
            });
        }

        /*---------------------------------------------------------------*/
        // Finding what is there

        struct old_scripts {
            std::vector<std::filesystem::path> scripts = {};
            std::vector<std::filesystem::path> links = {};      // scripts and folders behind a link: they stay
            std::vector<std::filesystem::path> others = {};     // files that are no scripts
        };

        [[nodiscard]] bool is_build_folder(const std::filesystem::path &path) {
            const std::string name = shown(path.filename());
            return core::str::iequals(name, "bin") || core::str::iequals(name, "obj");
        }

        /// <summary>
        /// 'path' is 'folder' or lies below it, by its spelling.
        /// </summary>
        [[nodiscard]] bool lies_in(const std::filesystem::path &path, const std::filesystem::path &folder) {
            const std::filesystem::path relative =
              path.lexically_normal().lexically_relative(folder.lexically_normal());
            return !relative.empty() && *relative.begin() != std::filesystem::path("..");
        }

        /// <summary>
        /// 'path', which lies below 'folder', with the names the disk has for the part of it that is there. Windows
        /// finds a file under any letter case, but its record has one spelling. INVALID_ARGUMENT (core) when a link on
        /// the way leads out of 'folder', IO_FAILURE (core) when the system can't tell.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> spell_as_on_disk(
          const std::filesystem::path &path,
          const std::filesystem::path &folder
        ) {
            std::error_code error = {};
            const std::filesystem::path canonicalFolder = core::canonical_path(folder, error);
            const std::filesystem::path canonical =
              error ? std::filesystem::path() : core::canonical_path(path, error);
            if (error) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format("cannot resolve '{}': {}", shown(path), error.message())
                );
            }
            if (!lies_in(canonical, canonicalFolder)) {
                return refused(std::format(
                  "Nothing was moved: a link leads from {} to another folder. Remove the link and try again.",
                  shown(path)
                ));
            }
            return folder / canonical.lexically_relative(canonicalFolder);
        }

        /// <summary>
        /// spell_as_on_disk() for a path that is only looked at: as it is when that fails.
        /// </summary>
        [[nodiscard]] std::filesystem::path spell_or_keep(
          const std::filesystem::path &path,
          const std::filesystem::path &folder
        ) {
            const core::result<std::filesystem::path> spelled = spell_as_on_disk(path, folder);
            return spelled.has_value() ? spelled.value() : path;
        }

        /// <summary>
        /// The folder scripts lay in, when there is one of the project's own outside its assets.
        /// </summary>
        [[nodiscard]] std::optional<std::filesystem::path> old_folder(const script_move_folders &folders) {
            const std::filesystem::path old = engine::old_scripts_folder(folders.root);
            if (!is_kind(old, core::vfs::native_entry_kind::DIRECTORY)) {
                return std::nullopt;
            }
            std::filesystem::path spelled = spell_or_keep(old, folders.root);
            return lies_in(spelled, folders.assets) ? std::nullopt : std::optional(std::move(spelled));
        }

        [[nodiscard]] core::result<old_scripts> list_old_scripts(
          const std::filesystem::path &old,
          const std::filesystem::path &assets
        ) {
            old_scripts found = {};
            std::vector<std::filesystem::path> open = {old};
            while (!open.empty()) {
                const std::filesystem::path folder = std::move(open.back());
                open.pop_back();
                // The files of an IDE's own folder (.vs, .idea) are nobody's to look at.
                const bool isHidden = std::ranges::any_of(folder.lexically_relative(old), [](const auto &name) {
                    return name != std::filesystem::path(".") && shown(name).starts_with('.');
                });
                const core::result<std::vector<core::vfs::native_entry>> entries =
                  core::vfs::list_native_directory(folder);
                if (!entries.has_value()) {
                    return core::error(
                      core::error_code::IO_FAILURE,
                      std::format("cannot list '{}': {}", shown(folder), entries.get_error().message())
                    );
                }
                for (const core::vfs::native_entry &entry : entries.value()) {
                    const bool isScript = core::str::iends_with(shown(entry.path.filename()), SCRIPT_ENDING);
                    std::error_code ignored = {};
                    if (entry.kind == core::vfs::native_entry_kind::DIRECTORY) {
                        // The build's own folders lie at the top; an assets folder in here is where the rest goes.
                        if ((folder != old || !is_build_folder(entry.path)) && !lies_in(entry.path, assets)) {
                            open.push_back(entry.path);
                        }
                    } else if (entry.kind == core::vfs::native_entry_kind::LINK) {
                        if (isScript || std::filesystem::is_directory(core::native_path(entry.path), ignored)) {
                            found.links.push_back(entry.path);
                        } else if (!isHidden && entry.path != old / from_utf8(PROJECT_FILE)) {
                            found.others.push_back(entry.path);
                        }
                    } else if (isScript) {
                        found.scripts.push_back(entry.path);
                    } else if (!isHidden) {
                        found.others.push_back(entry.path);
                    }
                }
            }
            std::ranges::sort(found.scripts);
            std::ranges::sort(found.links);
            std::ranges::sort(found.others);
            return found;
        }

        /// <summary>
        /// The Game.csproj files a move takes when they are of the kind 'wanted': in the old folder, and in
        /// assets/scripts, where somebody who dragged the whole folder into the assets left it.
        /// </summary>
        [[nodiscard]] std::vector<std::filesystem::path> find_project_files(
          const script_move_folders &folders,
          core::vfs::native_entry_kind wanted
        ) {
            std::vector<std::filesystem::path> found = {};
            const std::filesystem::path places[] = {
                engine::old_scripts_folder(folders.root),
                engine::default_scripts_folder(folders.assets),
            };
            for (const std::filesystem::path &place : places) {
                const std::filesystem::path file = place / from_utf8(PROJECT_FILE);
                if (!is_kind(place, core::vfs::native_entry_kind::DIRECTORY) || !is_kind(file, wanted)) {
                    continue;
                }
                // The folder alone for a link, which would be followed.
                std::filesystem::path spelled = wanted == core::vfs::native_entry_kind::LINK
                  ? spell_or_keep(place, folders.root) / from_utf8(PROJECT_FILE)
                  : spell_or_keep(file, folders.root);
                if (std::ranges::find(found, spelled) == found.end()) {
                    found.push_back(std::move(spelled));
                }
            }
            return found;
        }

        /*---------------------------------------------------------------*/
        // Planning

        /// <summary>
        /// Collects the files of a plan and what stands in their way.
        /// </summary>
        class plan_builder {
            private:
                struct planned_source {
                    std::string from = "";
                    u64 hash = 0;                               // of the bytes the target gets
                };

                const script_move_folders &mFolders;
                script_move_plan mPlan = {};
                std::map<std::string, planned_source> mTargets = {};    // by the file the plan puts there
                std::string mFirstSource = {};
                std::vector<std::string> mTaken = {};                   // targets another file has
                std::vector<std::string> mDifferent = {};               // two files that both go to one target
                std::vector<std::string> mUnportable = {};

            public:
                explicit plan_builder(const script_move_folders &folders) noexcept
                    : mFolders(folders) {}

            public:
                [[nodiscard]] std::string relative(const std::filesystem::path &path) const {
                    return shown(path.lexically_relative(mFolders.root));
                }

                void note(std::string sentence, bool needsLook = true) {
                    mPlan.notes.push_back({std::move(sentence), needsLook});
                }

                void note_relative_paths(std::string_view file, std::span<const std::string> paths) {
                    note(std::format(
                      "{} names paths relative to its old folder: {}. Check them.", file, name_paths(paths)
                    ));
                }

                /// <summary>
                /// A script or the manifest, which keeps its bytes.
                /// </summary>
                [[nodiscard]] core::result<void> add_asset(
                  const std::filesystem::path &from,
                  const std::filesystem::path &to
                ) {
                    CONJURE_TRY_ASSIGN(const std::filesystem::path target, spell_as_on_disk(to, mFolders.assets));
                    const std::string inAssets = shown(target.lexically_relative(mFolders.assets));
                    if (!engine::script_path_problem(inAssets, mFolders.assetsFolder).empty()) {
                        mUnportable.push_back(relative(from));
                        return {};
                    }
                    CONJURE_TRY_ASSIGN(const std::string text, read_text(from));
                    return add(from, target, text);
                }

                /// <summary>
                /// A file MSBuild or NuGet reads: it stays when the project's folder has one.
                /// </summary>
                [[nodiscard]] core::result<void> add_build_file(const std::filesystem::path &from) {
                    const std::filesystem::path to = mFolders.root / from.filename();
                    CONJURE_TRY_ASSIGN(const std::string text, read_text(from));
                    const bool isFree = is_vacant(to) && !mTargets.contains(relative(to));
                    if (!isFree) {
                        note(std::format(
                          "{} stays, because the project folder has one. Check whether it needs anything from it.",
                          relative(from)
                        ));
                        return {};
                    }
                    const std::string name = shown(from.filename());
                    if (const std::vector<std::string> paths = find_relative_values(text); !paths.empty()) {
                        note_relative_paths(name, paths);
                    } else {
                        note(std::format("{} moved to the project folder.", name), false);
                    }
                    return add(from, to, text);
                }

                [[nodiscard]] core::result<void> add_project_file(const std::filesystem::path &from) {
                    const std::filesystem::path to = engine::game_project_file(mFolders.root);
                    CONJURE_TRY_ASSIGN(std::string text, read_text(from));
                    CONJURE_TRY_ASSIGN(
                      moved_game_project moved,
                      move_game_project_text(text, mFolders.assetsFolder, relative(from))
                    );
                    if (!moved.relativePaths.empty()) {
                        note_relative_paths(PROJECT_FILE, moved.relativePaths);
                    }
                    if (has_managed_reference(moved.text)) {
                        // The next build would add it, and an undo leaves a file that changed since the move.
                        core::result<std::optional<std::string>> withUi =
                          engine::game_project_with_ui_reference(moved.text);
                        if (withUi.has_value() && withUi.value().has_value()) {
                            moved.text = std::move(*withUi.value());
                        }
                    }
                    CONJURE_TRY(add(from, to, moved.text));
                    if (mPlan.files.empty() || mPlan.files.back().from != relative(from)) {
                        return {};
                    }
                    script_move_file &file = mPlan.files.back();
                    file.oldText = std::move(text);
                    file.newText = std::move(moved.text);
                    return {};
                }

                /// <summary>
                /// The plan, or why the move is refused.
                /// </summary>
                [[nodiscard]] core::result<script_move_plan> finish(script_move_conflict *conflict) {
                    if (!mUnportable.empty()) {
                        return refused(std::format(
                          "Nothing was moved: assets can't have the name of {}. Rename {} and try again.",
                          name_paths(mUnportable),
                          mUnportable.size() == 1 ? "it" : "them"
                        ));
                    }
                    if (!mDifferent.empty()) {
                        return refused(std::format(
                          "Nothing was moved: {} are different. Keep one, delete or rename the other, and try again.",
                          mDifferent.front()
                        ));
                    }
                    if (mTaken.size() == 1) {
                        if (conflict != nullptr) {
                            *conflict = {.from = std::move(mFirstSource), .to = mTaken.front()};
                        }
                        return refused(std::format(
                          "Nothing was moved: {} already exists with other content. Rename or delete one of the two "
                          "and try again.",
                          mTaken.front()
                        ));
                    }
                    if (!mTaken.empty()) {
                        return refused(std::format(
                          "Nothing was moved: these files already exist with other content: {}. Rename or delete one "
                          "of each two and try again.",
                          name_paths(mTaken)
                        ));
                    }
                    return std::move(mPlan);
                }

                void count_script() noexcept {
                    ++mPlan.scripts;
                }

            private:
                /// <summary>
                /// Adds a file whose target will hold 'text', or notes that the target is taken.
                /// </summary>
                [[nodiscard]] core::result<void> add(
                  const std::filesystem::path &from,
                  const std::filesystem::path &to,
                  std::string_view text
                ) {
                    script_move_file file = {.from = relative(from), .to = relative(to), .hash = hash_of(text)};
                    if (const auto planned = mTargets.find(file.to); planned != mTargets.end()) {
                        file.wasThere = planned->second.hash == file.hash;
                        if (!file.wasThere) {
                            mDifferent.push_back(std::format("{} and {}", planned->second.from, file.from));
                            return {};
                        }
                    } else if (!is_vacant(to)) {
                        std::optional<std::string> present = std::nullopt;
                        if (is_kind(to, core::vfs::native_entry_kind::REGULAR_FILE)) {
                            CONJURE_TRY_ASSIGN(present, read_text(to));
                        }
                        file.wasThere = present == text;
                        // A project file the editor wrote and nobody touched has nothing to lose.
                        const bool givesWay = !file.wasThere && file.to == PROJECT_FILE && present.has_value() &&
                          *present == engine::game_project_text(mFolders.assetsFolder);
                        if (!file.wasThere && !givesWay) {
                            if (mTaken.empty()) {
                                mFirstSource = std::move(file.from);
                            }
                            mTaken.push_back(std::move(file.to));
                            return {};
                        }
                        if (givesWay) {
                            file.replaced = std::move(present);
                        }
                    }
                    mTargets.emplace(file.to, planned_source{file.from, file.hash});
                    mPlan.files.push_back(std::move(file));
                    return {};
                }
        };

        [[nodiscard]] core::result<void> add_build_files(
          plan_builder &plan,
          const std::filesystem::path &folder,
          std::vector<std::filesystem::path> &others
        ) {
            const core::result<std::vector<core::vfs::native_entry>> entries = core::vfs::list_native_directory(folder);
            if (!entries.has_value()) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format("cannot list '{}': {}", shown(folder), entries.get_error().message())
                );
            }
            for (const core::vfs::native_entry &entry : entries.value()) {
                const std::string name = shown(entry.path.filename());
                const bool isBuildFile = std::ranges::find(BUILD_FILES, name) != std::end(BUILD_FILES) ||
                  core::str::iequals(name, NUGET_FILE);
                if (isBuildFile && entry.kind == core::vfs::native_entry_kind::REGULAR_FILE) {
                    CONJURE_TRY(plan.add_build_file(entry.path));
                    std::erase(others, entry.path);
                }
            }
            return {};
        }

        void note_build_folders(plan_builder &plan, const std::filesystem::path &folder) {
            std::vector<std::string> unused = {};
            for (const std::string_view name : {"bin", "obj"}) {
                const std::filesystem::path build = folder / from_utf8(name);
                if (is_kind(build, core::vfs::native_entry_kind::DIRECTORY)) {
                    unused.push_back(plan.relative(build));
                }
            }
            if (unused.size() == 1) {
                plan.note(std::format("{} isn't used any more. You can delete it.", unused.front()), false);
            } else if (!unused.empty()) {
                plan.note(
                  std::format("{} and {} aren't used any more. You can delete them.", unused[0], unused[1]),
                  false
                );
            }
        }

        /*---------------------------------------------------------------*/
        // Moving

        /// <summary>
        /// The folders above 'file' that are missing, the highest first.
        /// </summary>
        void note_missing_folders(
          const script_move_folders &folders,
          const std::filesystem::path &file,
          std::vector<std::string> &missing
        ) {
            std::vector<std::string> above = {};
            for (std::filesystem::path folder = file.parent_path(); folder != folders.root && is_vacant(folder);
                 folder = folder.parent_path()) {
                above.push_back(shown(folder.lexically_relative(folders.root)));
            }
            missing.insert(missing.end(), above.rbegin(), above.rend());
        }

        [[nodiscard]] core::result<void> move_file(const script_move_folders &folders, const script_move_file &file) {
            const std::filesystem::path from = folders.root / from_utf8(file.from);
            const std::filesystem::path to = folders.root / from_utf8(file.to);
            if (!file.wasThere && !file.newText.has_value()) {
                return core::vfs::move_native_entry(from, to);
            }
            if (!file.wasThere) {
                CONJURE_TRY(core::vfs::write_native_file_atomic(to, bytes_of(*file.newText)));
            }
            if (file.from == file.to) {
                return {};
            }
            const core::result<void> removed =
              core::vfs::remove_native_entry(from, core::vfs::read_only_files::REMOVE);
            if (!removed.has_value() && !file.wasThere) {
                // Nothing of this file has moved after an error.
                if (file.replaced.has_value()) {
                    static_cast<void>(core::vfs::write_native_file_atomic(to, bytes_of(*file.replaced)));
                } else {
                    static_cast<void>(core::vfs::remove_native_entry(to));
                }
            }
            return removed;
        }

        [[nodiscard]] core::result<void> put_back(
          const script_move_folders &folders,
          const script_move_file &file,
          std::string_view text
        ) {
            const std::filesystem::path from = folders.root / from_utf8(file.from);
            const std::filesystem::path to = folders.root / from_utf8(file.to);
            if (!file.oldText.has_value() && !file.wasThere) {
                return core::vfs::move_native_entry(to, from);
            }
            CONJURE_TRY(core::vfs::write_native_file_atomic(
              from,
              bytes_of(file.oldText.has_value() ? std::string_view(*file.oldText) : text)
            ));
            if (file.wasThere || file.from == file.to) {
                return {};
            }
            core::result<void> cleared = file.replaced.has_value()
              ? core::vfs::write_native_file_atomic(to, bytes_of(*file.replaced))
              : core::vfs::remove_native_entry(to, core::vfs::read_only_files::REMOVE);
            if (!cleared.has_value()) {
                // The file is still at 'to', so it isn't at 'from' as well.
                static_cast<void>(core::vfs::remove_native_entry(from));
            }
            return cleared;
        }

        /// <summary>
        /// Removes the folders of the old place that the move emptied, the old folder among them.
        /// </summary>
        void remove_emptied_folders(const script_move_folders &folders, std::span<const script_move_file> files) {
            const std::filesystem::path old = spell_or_keep(engine::old_scripts_folder(folders.root), folders.root);
            std::set<std::filesystem::path> emptied = {};
            for (const script_move_file &file : files) {
                std::filesystem::path folder = (folders.root / from_utf8(file.from)).parent_path();
                for (; lies_in(folder, old); folder = folder.parent_path()) {
                    emptied.insert(folder);
                }
            }
            for (const std::filesystem::path &folder : std::views::reverse(emptied)) {
                std::error_code notEmpty = {};
                std::filesystem::remove(core::native_path(folder), notEmpty);
            }
        }
    }

    core::result<std::optional<script_move_offer>> find_script_move(const script_move_folders &folders) {
        script_move_offer offer = {};
        if (const std::optional<std::filesystem::path> old = old_folder(folders)) {
            CONJURE_TRY_ASSIGN(const old_scripts found, list_old_scripts(*old, folders.assets));
            for (const std::filesystem::path &script : found.scripts) {
                offer.files.push_back(shown(script.lexically_relative(folders.root)));
            }
        }
        offer.scripts = offer.files.size();
        for (const std::filesystem::path &file :
             find_project_files(folders, core::vfs::native_entry_kind::REGULAR_FILE)) {
            const std::filesystem::path relative = file.lexically_relative(folders.root);
            offer.files.push_back(shown(relative));
            if (offer.projectFileFolder.empty()) {
                offer.projectFileFolder = shown(relative.parent_path());
            }
        }
        return offer.files.empty() ? std::optional<script_move_offer>() : std::optional(std::move(offer));
    }

    std::string linked_scripts_note(const script_move_folders &folders) {
        const std::filesystem::path old = engine::old_scripts_folder(folders.root);
        if (!is_kind(old, core::vfs::native_entry_kind::LINK)) {
            return {};
        }
        // A link to a folder in the assets leaves nothing out, and one to other files is nobody's scripts folder.
        const std::vector<std::filesystem::path> strays = engine::find_stray_scripts(folders.root, folders.assets);
        const bool hasScripts = std::ranges::any_of(strays, [&old](const std::filesystem::path &file) {
            return lies_in(file, old);
        });
        return hasScripts
          ? "The folder scripts is a link, so it stays. Put the scripts themselves into the assets folder."
          : "";
    }

    std::string script_move_summary(const script_move_offer &offer) {
        if (offer.scripts == 0) {
            return std::format("This project has its Game.csproj in '{}'.", offer.projectFileFolder);
        }
        return std::format("This project has {} script{} in 'scripts'.", offer.scripts, offer.scripts == 1 ? "" : "s");
    }

    script_move_question ask_script_move(const script_move_offer &offer, std::string_view assetsFolder) {
        constexpr std::string_view UNDO = "Undo takes the move back.";
        if (offer.scripts == 0) {
            return {
              .title = "Move Game.csproj to the project folder?",
              .text = std::format(
                "Conjure only uses a Game.csproj in the project folder. {} {}",
                script_move_summary(offer),
                UNDO
              ),
              .confirm = "Move Game.csproj",
            };
        }
        return {
          .title = "Move the scripts into assets?",
          .text = std::format(
            "Conjure only uses scripts in the assets folder. {} {} to {}/scripts{}. {}",
            script_move_summary(offer),
            offer.scripts == 1 ? "It moves" : "They move",
            assetsFolder,
            offer.projectFileFolder.empty() ? "" : ", and Game.csproj moves to the project folder",
            UNDO
          ),
          .confirm = std::format("Move to {}/scripts", assetsFolder),
        };
    }

    core::result<moved_game_project> move_game_project_text(
      std::string_view text,
      std::string_view assetsFolder,
      std::string_view shownFile
    ) {
        if (text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF")) {
            return refused(std::format("{} is saved as UTF-16. Save it as UTF-8 and try again.", shownFile));
        }
        const std::optional<std::vector<xml_tag>> tags = read_tags(text);
        if (!tags.has_value() || tags->size() < 2 || tags->front().name != "Project" || !tags->back().closes) {
            return refused(std::format(
              "{} isn't a complete project file, so Conjure can't move it. Repair it and try again.",
              shownFile
            ));
        }
        // What the editor writes today is the one copy of the lines that take the place of the old ones.
        const std::string written = engine::game_project_text(assetsFolder);
        const std::vector<xml_tag> writtenTags = read_tags(written).value();
        const auto written_tag = [&writtenTags](std::string_view name) -> const xml_tag & {
            return *std::ranges::find(writtenTags, name, &xml_tag::name);
        };
        const auto text_of = [&written](const xml_tag &tag) {
            return std::string_view(written).substr(tag.begin, tag.end - tag.begin);
        };
        const xml_tag &writtenCompile = written_tag("Compile");
        constexpr std::string_view NO_DEFAULT_ITEMS = "<EnableDefaultItems>false</EnableDefaultItems>";

        struct text_edit {
            usize begin = 0;
            usize end = 0;
            std::string text = "";
        };
        std::vector<text_edit> edits = {};
        moved_game_project moved = {};
        bool hasCompile = false;
        bool hasImport = false;
        bool hasNoDefaults = false;
        const xml_tag *firstProperties = nullptr;
        for (usize index = 0; index < tags->size(); ++index) {
            const xml_tag &tag = (*tags)[index];
            const usize next = index + 1 < tags->size() ? (*tags)[index + 1].begin : text.size();
            const std::string_view content = text.substr(tag.end, next - tag.end);
            if (tag.name == "Compile" && !tag.closes) {
                if (!is_own_compile_line(tag, writtenCompile)) {
                    return refused(std::format(
                      "{} has its own Compile lines, so Conjure can't move it. Remove them and try again.",
                      shownFile
                    ));
                }
                hasCompile = true;
                edits.push_back({tag.begin, tag.end, std::string(text_of(writtenCompile))});
                continue;
            }
            if (tag.name == "Import" && tag.attribute("Project") == BUILD_PROPS) {
                hasImport = true;
                continue;
            }
            const bool isFalse = !tag.closes && !tag.isEmpty && tag.attributes.empty() &&
              core::str::iequals(core::str::trim(content), "false");
            if (tag.name == "EnableDefaultCompileItems" && isFalse && !hasNoDefaults) {
                edits.push_back({tag.begin, (*tags)[index + 1].end, std::string(NO_DEFAULT_ITEMS)});
                hasNoDefaults = true;
            } else if (tag.name == "EnableDefaultItems" && isFalse) {
                hasNoDefaults = true;
            } else if (tag.name == "PropertyGroup" && !tag.closes && tag.depth == 1 && firstProperties == nullptr) {
                firstProperties = &tag;
            }
            add_relative_paths(tag, content, moved.relativePaths);
        }
        if (!hasImport) {
            const std::string line(text_of(written_tag("Import")));
            if (firstProperties != nullptr) {
                const usize lineStart = text.rfind('\n', firstProperties->begin) + 1;
                const std::string_view before = text.substr(lineStart, firstProperties->begin - lineStart);
                const bool isIndent = before.find_first_not_of(" \t") == std::string_view::npos;
                edits.push_back({
                  firstProperties->begin,
                  firstProperties->begin,
                  std::format("{}\n{}", line, isIndent ? before : std::string_view())
                });
            } else {
                edits.push_back({tags->front().end, tags->front().end, std::format("\n  {}", line)});
            }
        }
        if (const std::string_view comment = find_own_comment(text); !comment.empty()) {
            const usize begin = static_cast<usize>(comment.data() - text.data());
            edits.push_back({begin, begin + comment.size(), std::string(find_own_comment(written))});
        }
        std::string added = "";
        if (!hasNoDefaults) {
            added += std::format("  <PropertyGroup>\n    {}\n  </PropertyGroup>\n", NO_DEFAULT_ITEMS);
        }
        if (!hasCompile) {
            added += std::format("  <ItemGroup>\n    {}\n  </ItemGroup>\n", text_of(writtenCompile));
        }
        if (!added.empty()) {
            const usize end = tags->back().begin;
            const bool startsLine = end == 0 || text[end - 1] == '\n';
            edits.push_back({end, end, (startsLine ? "" : "\n") + added});
        }

        const bool hasReturns = text.find("\r\n") != std::string_view::npos;
        std::ranges::stable_sort(edits, {}, &text_edit::begin);
        usize done = 0;
        for (const text_edit &edit : edits) {
            moved.text += text.substr(done, edit.begin - done);
            moved.text += hasReturns ? core::str::replace_all(edit.text, "\n", "\r\n") : edit.text;
            done = edit.end;
        }
        moved.text += text.substr(done);
        return moved;
    }

    core::result<script_move_plan> plan_script_move(
      const script_move_folders &folders,
      script_move_conflict *conflict
    ) {
        if (conflict != nullptr) {
            *conflict = {};
        }
        plan_builder plan(folders);
        const std::filesystem::path target = engine::default_scripts_folder(folders.assets);
        const std::vector<std::filesystem::path> projectFiles =
          find_project_files(folders, core::vfs::native_entry_kind::REGULAR_FILE);
        old_scripts found = {};
        const std::optional<std::filesystem::path> old = old_folder(folders);
        if (old.has_value()) {
            CONJURE_TRY_ASSIGN(found, list_old_scripts(*old, folders.assets));
        } else if (std::string note = linked_scripts_note(folders); !note.empty()) {
            plan.note(std::move(note));
        }
        for (const std::filesystem::path &file : projectFiles) {
            CONJURE_TRY(add_build_files(plan, file.parent_path(), found.others));
        }
        if (old.has_value()) {
            const std::filesystem::path manifest = *old / from_utf8(OLD_UI_MANIFEST);
            if (std::erase(found.others, manifest) != 0) {
                CONJURE_TRY(plan.add_asset(manifest, target / from_utf8(NEW_UI_MANIFEST)));
            }
        }
        for (const std::filesystem::path &script : found.scripts) {
            const std::filesystem::path relative = script.lexically_relative(*old);
            CONJURE_TRY(plan.add_asset(script, target / relative));
            plan.count_script();
            const std::filesystem::path above = relative.parent_path();
            if (std::ranges::any_of(above, is_build_folder)) {
                plan.note(std::format(
                  "{} isn't compiled any more: it lies in a folder named bin or obj, where builds write their output.",
                  plan.relative(target / relative)
                ));
            }
        }
        for (const std::filesystem::path &link : found.links) {
            plan.note(std::format(
              "{} is a link, so it stays. Put the scripts themselves into the assets folder.",
              plan.relative(link)
            ));
        }
        for (const std::filesystem::path &file : projectFiles) {
            CONJURE_TRY(plan.add_project_file(file));
            std::erase(found.others, file);
            note_build_folders(plan, file.parent_path());
        }
        if (projectFiles.empty() && old.has_value()) {
            note_build_folders(plan, *old);
        }
        for (const std::filesystem::path &link : find_project_files(folders, core::vfs::native_entry_kind::LINK)) {
            plan.note(std::format(
              "{} is a link, so it stays. Put the file itself into the project folder.",
              plan.relative(link)
            ));
        }
        if (!found.others.empty()) {
            plan.note(std::format(
              "{} {} in the scripts folder: only scripts and their build files are moved.",
              engine::name_files(found.others),
              found.others.size() == 1 ? "stays" : "stay"
            ));
        }
        return plan.finish(conflict);
    }

    core::result<void> check_same_move(
      const script_move_folders &folders,
      const script_move_plan &plan,
      std::span<const script_move_file> earlier
    ) {
        std::vector<std::string> changed = {};
        for (const script_move_file &file : plan.files) {
            const auto known = std::ranges::find(earlier, file.from, &script_move_file::from);
            if (known == earlier.end() || known->hash != file.hash) {
                changed.push_back(file.from);
            }
        }
        for (const script_move_file &file : earlier) {
            const bool isPlanned =
              std::ranges::find(plan.files, file.from, &script_move_file::from) != plan.files.end();
            if (!isPlanned && is_vacant(folders.root / from_utf8(file.to))) {
                changed.push_back(file.from);
            }
        }
        if (changed.empty()) {
            return core::result<void>::success();
        }
        return refused(std::format(
          "Nothing was moved: {} changed since the move was undone. Open the project again to move what is there now.",
          name_paths(changed)
        ));
    }

    core::result<script_move_record> carry_out_script_move(
      const script_move_folders &folders,
      const script_move_plan &plan,
      bool &outUnchanged
    ) {
        outUnchanged = true;
        script_move_record record = {};
        for (const script_move_file &file : plan.files) {
            note_missing_folders(folders, folders.root / from_utf8(file.to), record.madeFolders);
            const core::result<void> moved = move_file(folders, file);
            if (moved.has_value()) {
                record.files.push_back(file);
                continue;
            }
            std::vector<std::string> stayed = {};
            outUnchanged = take_back_script_move(folders, record, stayed).size() == record.files.size();
            remove_made_folders(folders, record);
            if (file.from == file.to) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format(
                    "Nothing was moved: {} can't be changed ({}). Make it writable and try again.",
                    file.from,
                    moved.get_error().message()
                  )
                );
            }
            return core::error(
              core::error_code::IO_FAILURE,
              std::format(
                "cannot move '{}' to '{}': {}{}{}",
                file.from,
                file.to,
                moved.get_error().message(),
                stayed.empty() ? "" : "; ",
                core::str::join(stayed, " ")
              )
            );
        }
        remove_emptied_folders(folders, record.files);
        return record;
    }

    std::vector<script_move_file> take_back_script_move(
      const script_move_folders &folders,
      const script_move_record &record,
      std::vector<std::string> &outNotes
    ) {
        std::vector<script_move_file> back = {};
        for (const script_move_file &file : std::views::reverse(record.files)) {
            const std::filesystem::path to = folders.root / from_utf8(file.to);
            const core::result<std::string> text = read_text(to);
            if (!text.has_value() && !is_vacant(to)) {
                outNotes.push_back(std::format("{} isn't moved back: {}", file.to, text.get_error().message()));
                continue;
            }
            if (!text.has_value() || hash_of(text.value()) != file.hash) {
                outNotes.push_back(std::format(
                  "{} was {} after the move, so it isn't moved back.",
                  file.to,
                  text.has_value() ? "changed" : "moved or deleted"
                ));
                continue;
            }
            if (file.from != file.to && !is_vacant(folders.root / from_utf8(file.from))) {
                outNotes.push_back(std::format("{} isn't moved back: {} is there again.", file.to, file.from));
                continue;
            }
            const core::result<void> moved = put_back(folders, file, text.value());
            if (!moved.has_value()) {
                outNotes.push_back(std::format("{} isn't moved back: {}", file.to, moved.get_error().message()));
                continue;
            }
            back.push_back(file);
        }
        return back;
    }

    void remove_made_folders(const script_move_folders &folders, const script_move_record &record) {
        for (const std::string &folder : std::views::reverse(record.madeFolders)) {
            std::error_code notEmpty = {};
            std::filesystem::remove(core::native_path(folders.root / from_utf8(folder)), notEmpty);
        }
    }
}
