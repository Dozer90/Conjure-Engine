#include "editor/kit/text/font_loader.h"

#include "editor/kit/text/baked_characters.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/text/font_check.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <utility>

namespace conjure::editor::kit::text {

    namespace {
        /*-------------------------------------------------------------------*/
        // Finding files

        /// <summary>
        /// The family as compared: ASCII letters lowered, spaces, hyphens and underscores removed.
        /// </summary>
        [[nodiscard]] std::string family_key(std::string_view family) {
            std::string key = {};
            key.reserve(family.size());
            for (const char character : family) {
                if (character == ' ' || character == '-' || character == '_') {
                    continue;
                }
                key.push_back(core::str::to_lower(character));
            }
            return key;
        }

        /// <summary>
        /// The stem of a font file name and the rank of its extension (0 for .ttf, 1 for .otf); an empty stem when it
        /// has neither.
        /// </summary>
        [[nodiscard]] std::pair<std::string_view, i32> font_stem(std::string_view fileName) {
            if (core::str::iends_with(fileName, ".ttf")) {
                return {fileName.substr(0, fileName.size() - 4), 0};
            }
            if (core::str::iends_with(fileName, ".otf")) {
                return {fileName.substr(0, fileName.size() - 4), 1};
            }
            return {std::string_view(), -1};
        }

        /// <summary>
        /// How well a file name fits a family: 0 to 3 (lower is better: -Regular before bare, .ttf before .otf), or
        /// -1 when it is not the family's file.
        /// </summary>
        [[nodiscard]] i32 file_rank(std::string_view fileName, std::string_view family) {
            constexpr std::string_view REGULAR_SUFFIX = "-regular";
            const auto [stem, extensionRank] = font_stem(fileName);
            const std::string wanted = family_key(family);
            if (extensionRank < 0 || wanted.empty()) {
                return -1;
            }
            if (core::str::iends_with(stem, REGULAR_SUFFIX)) {
                const std::string_view base = stem.substr(0, stem.size() - REGULAR_SUFFIX.size());
                if (family_key(base) == wanted) {
                    return extensionRank;
                }
            }
            if (family_key(stem) == wanted) {
                return 2 + extensionRank;
            }
            return -1;
        }

        /// <summary>
        /// How well a file name fits a family's weight: 0 for .ttf, 1 for .otf, -1 when it is not that weight's file.
        /// REGULAR ranks as file_rank() does.
        /// </summary>
        [[nodiscard]] i32 weight_rank(std::string_view fileName, std::string_view family, font_weight weight) {
            if (weight == font_weight::REGULAR) {
                return file_rank(fileName, family);
            }
            const auto [stem, extensionRank] = font_stem(fileName);
            const std::string wanted = family_key(family);
            const std::string suffix = std::format("-{}", weight_name(weight));
            if (extensionRank < 0 || wanted.empty() || !core::str::iends_with(stem, suffix)) {
                return -1;
            }
            return family_key(stem.substr(0, stem.size() - suffix.size())) == wanted ? extensionRank : -1;
        }

        /// <summary>
        /// The files of one folder a rank function accepts, by rank and then by file name (so the order never depends
        /// on how the folder lists them). A folder that is missing or cannot be listed has none.
        /// </summary>
        template <typename Rank>
        void collect_ranked(const std::filesystem::path &folder, Rank &&rank, std::vector<std::filesystem::path> &out) {
            if (folder.empty()) {
                return;
            }
            std::vector<std::pair<i32, std::string>> candidates = {};
            core::vfs::native_file_system files(folder, true);
            (void) files.enumerate(
              "",
              core::vfs::enumerate_flags::FILES,
              [&](std::string_view path, const core::vfs::file_stat &stat) {
                  (void) stat;
                  const i32 fit = rank(path);
                  if (fit >= 0) {
                      candidates.emplace_back(fit, std::string(path));
                  }
              }
            );
            std::sort(candidates.begin(), candidates.end());
            for (const auto &[fit, name] : candidates) {
                (void) fit;
                out.push_back(folder / std::filesystem::path(std::u8string(name.begin(), name.end())));
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Files

    std::string_view weight_name(font_weight weight) noexcept {
        switch (weight) {
            case font_weight::MEDIUM:
                return "Medium";
            case font_weight::SEMI_BOLD:
                return "SemiBold";
            case font_weight::REGULAR:
                break;
        }
        return "Regular";
    }

    bool font_file_matches(std::string_view fileName, std::string_view family) noexcept {
        return file_rank(fileName, family) >= 0;
    }

    bool weight_file_matches(std::string_view fileName, std::string_view family, font_weight weight) noexcept {
        return weight_rank(fileName, family, weight) >= 0;
    }

    std::vector<std::filesystem::path> find_font_files(
      std::span<const std::filesystem::path> folders,
      std::string_view family
    ) {
        std::vector<std::filesystem::path> found = {};
        if (family_key(family).empty()) {
            return found;
        }
        for (const std::filesystem::path &folder : folders) {
            collect_ranked(folder, [family](std::string_view name) { return file_rank(name, family); }, found);
        }
        return found;
    }

    std::optional<std::filesystem::path> find_font_file(
      std::span<const std::filesystem::path> folders,
      std::string_view family
    ) {
        std::vector<std::filesystem::path> found = find_font_files(folders, family);
        if (found.empty()) {
            return std::nullopt;
        }
        return std::move(found.front());
    }

    std::vector<std::filesystem::path> find_weight_files(
      const std::filesystem::path &folder,
      std::string_view family,
      font_weight weight
    ) {
        std::vector<std::filesystem::path> found = {};
        if (family_key(family).empty()) {
            return found;
        }
        collect_ranked(
          folder,
          [family, weight](std::string_view name) { return weight_rank(name, family, weight); },
          found
        );
        return found;
    }

    core::result<void> check_font_data(std::span<const std::byte> data) {
        return conjure::text::check_font_data(data, BAKED_CHARACTERS);
    }

    std::optional<font_file> read_font_file(const std::filesystem::path &path, std::string_view family) {
        const std::string shown = font_path_text(path);
        std::error_code ignored = {};
        const std::uintmax_t size = std::filesystem::file_size(core::native_path(path), ignored);
        if (ignored || size > MAX_FONT_FILE_SIZE) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "font '{}': {} is not used: it is larger than 32 MiB or unreadable",
              family,
              shown
            );
            return std::nullopt;
        }
        core::vfs::native_file_system files(path.parent_path(), true);
        const std::u8string fileName = path.filename().generic_u8string();
        core::result<std::vector<std::byte>> read = files.read_file(std::string(fileName.begin(), fileName.end()));
        if (!read.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "font '{}': {} could not be read: {}",
              family,
              shown,
              read.get_error().message()
            );
            return std::nullopt;
        }
        const core::result<void> checked = check_font_data(read.value());
        if (!checked.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "font '{}': {} is not used: {}",
              family,
              shown,
              checked.get_error().message()
            );
            return std::nullopt;
        }
        font_file file = {};
        file.family = std::string(family);
        file.path = path;
        file.data = std::move(read).value();
        return file;
    }

    std::optional<font_file> usable_font_file(
      std::span<const std::filesystem::path> folders,
      std::string_view family
    ) {
        for (const std::filesystem::path &path : find_font_files(folders, family)) {
            std::optional<font_file> file = read_font_file(path, family);
            if (file.has_value()) {
                return file;
            }
        }
        return std::nullopt;
    }

    std::optional<font_file> usable_weight_file(
      const std::filesystem::path &folder,
      std::string_view family,
      font_weight weight
    ) {
        for (const std::filesystem::path &path : find_weight_files(folder, family, weight)) {
            std::optional<font_file> file = read_font_file(path, family);
            if (file.has_value()) {
                return file;
            }
        }
        return std::nullopt;
    }

    std::string font_path_text(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }
}
