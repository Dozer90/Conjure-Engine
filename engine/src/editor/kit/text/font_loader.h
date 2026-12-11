#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The editor's font files (docs/design/04_editor.md 3.15, 04b_editor_widget_kit.md 3.16.2): a theme names font families
// (fonts.ui, fonts.mono); this finds them as font files with TrueType outlines in font folders, with their Medium and
// SemiBold weights, and checks each file before ImGui sees it. The kit's typography (editor/kit/typography.h) builds
// the font atlas from what it finds. Private to conjure_editor_kit; ImGui-free.
//
// The file name rule: a family's file is "<Family>-Regular.ttf" or "<Family>.ttf" (".otf" alike) in a font folder,
// the family compared without spaces, hyphens or underscores and without ASCII letter case, the extension without
// case. "Fira Code" is found as FiraCode-Regular.ttf, the name its release uses; "Inter" as Inter-Regular.ttf and
// "JetBrains Mono" as JetBrainsMono-Regular.ttf. Folders are searched in their order and, inside one, "-Regular"
// before the bare family and .ttf before .otf; a file that is refused (below) gives way to the next one in that order.
// A weight is "<Family>-Medium" or "<Family>-SemiBold" in the folder of the family's chosen file, so a family's
// weights always come from one place: a user's Inter-Regular.ttf without its Medium file falls back to Regular rather
// than mixing with the bundled Medium.
//
// A file is checked before ImGui sees it (check_font_data): ImGui's rasteriser (stb_truetype) asserts on data it
// cannot read, which would end a Debug editor, and reads unchecked offsets, so a file is refused with one WARN naming
// it when it is not a font, is truncated, is a collection, has CFF outlines (an OpenType .otf font: stb_truetype walks
// CFF data without bounds, so the editor reads TrueType outlines only; the bundled families ship .ttf files), or
// has no Unicode character map of format 4 or 12. The check reads tables as the rasteriser finds them (a directory
// record at offset 0 is a missing table), covers the table directory, the tables the rasteriser reads at load (the em
// within the 16 to 16384 units OpenType allows), and the glyph locations of every glyph: each lies inside the glyph
// table, in order, and each glyph that is not empty holds at least its 10-byte header, so the glyph box the rasteriser
// reads for any glyph id below the glyph count (the code ligatures' alternates included) lies inside the file. It
// computes the glyph of every character the kit bakes (text/baked_characters.h) the way the rasteriser does
// (opentype_font.h's format4_glyph and format12_glyph: its format 4 binary search with whatever search fields the file
// has, its format 12 group search): every read stays inside the character map, every glyph id is below the glyph
// count, and some printable ASCII character has a glyph. It does not read glyph outlines (contours, points, composite
// components), so it cannot vouch for rasterising every glyph of a file that passes; that risk is the same for the
// glyphs ImGui bakes itself.
//
// The build installs Inter, Fira Code and JetBrains Mono (Regular, Medium and SemiBold, each family's licence beside
// them) into <executable>/fonts from their pinned release archives (third_party/CMakeLists.txt); a file of the same
// family in <user configuration folder>/fonts, searched first, replaces the bundled one
// (docs/handbook/editor/editor/guides/fonts.md).

namespace conjure::editor::kit::text {

    /// <summary>
    /// The name of the font folder inside the user configuration folder and next to the executable.
    /// </summary>
    inline constexpr std::string_view FONT_FOLDER_NAME = "fonts";

    /// <summary>
    /// The largest font file the loader reads (larger files are refused): far above any text font.
    /// </summary>
    inline constexpr u64 MAX_FONT_FILE_SIZE = 32ull * 1024ull * 1024ull;

    /// <summary>
    /// The ImFontConfig::Name prefixes of the fonts the typography bakes: the editor's UI font and monospace font for
    /// the stock widgets of a legacy module panel drawn in COMPAT (ImGui's default font, and the font a stock panel
    /// finds by this tag), and the type roles ("conjure-kit CAPTION: Inter").
    /// </summary>
    inline constexpr std::string_view UI_FONT_TAG = "conjure-ui";
    inline constexpr std::string_view MONO_FONT_TAG = "conjure-mono";
    inline constexpr std::string_view ROLE_FONT_TAG = "conjure-kit";

    /// <summary>
    /// The weights the kit bakes (3.16.2), with the CSS numbers they stand for.
    /// </summary>
    enum class font_weight : u16 {
        REGULAR = 400,
        MEDIUM = 500,
        SEMI_BOLD = 600
    };

    /// <summary>
    /// The file name part of a weight: "Regular", "Medium", "SemiBold".
    /// </summary>
    [[nodiscard]] std::string_view weight_name(font_weight weight) noexcept;

    /// <summary>
    /// True when a file of that name is a file of the family under the file name rule of the header comment.
    /// </summary>
    [[nodiscard]] bool font_file_matches(std::string_view fileName, std::string_view family) noexcept;

    /// <summary>
    /// True when a file of that name is the family's file of a weight: "<Family>-Medium.ttf" for MEDIUM (".otf"
    /// alike, compared as the file name rule compares), font_file_matches() for REGULAR.
    /// </summary>
    [[nodiscard]] bool weight_file_matches(
      std::string_view fileName,
      std::string_view family,
      font_weight weight
    ) noexcept;

    /// <summary>
    /// Every file of a family in the folders, in the order of the header comment: by folder, then "-Regular" before
    /// the bare family and .ttf before .otf, then by file name. A folder that does not exist or cannot be listed is
    /// skipped. An empty family has no file.
    /// </summary>
    [[nodiscard]] std::vector<std::filesystem::path> find_font_files(
      std::span<const std::filesystem::path> folders,
      std::string_view family
    );

    /// <summary>
    /// The first of find_font_files(), nullopt when there is none.
    /// </summary>
    [[nodiscard]] std::optional<std::filesystem::path> find_font_file(
      std::span<const std::filesystem::path> folders,
      std::string_view family
    );

    /// <summary>
    /// Every file of a family's weight in one folder (the folder of the family's chosen file), .ttf before .otf, then
    /// by file name; REGULAR gives find_font_files() of that folder.
    /// </summary>
    [[nodiscard]] std::vector<std::filesystem::path> find_weight_files(
      const std::filesystem::path &folder,
      std::string_view family,
      font_weight weight
    );

    /// <summary>
    /// Checks that ImGui's rasteriser can load the data without asserting (see the header comment); INVALID_ARGUMENT
    /// with a sentence saying what is wrong otherwise.
    /// </summary>
    [[nodiscard]] core::result<void> check_font_data(std::span<const std::byte> data);

    /// <summary>
    /// A font file read and checked.
    /// </summary>
    struct font_file {
        std::string family = {};
        std::filesystem::path path = {};
        std::vector<std::byte> data = {};
    };

    /// <summary>
    /// Reads and checks one file of a family; nullopt with one WARN naming the file when it is larger than
    /// MAX_FONT_FILE_SIZE, cannot be read or fails check_font_data.
    /// </summary>
    [[nodiscard]] std::optional<font_file> read_font_file(const std::filesystem::path &path, std::string_view family);

    /// <summary>
    /// The first file of a family, in find_font_files() order, that reads and passes check_font_data; one WARN for
    /// each file refused on the way. nullopt when none does.
    /// </summary>
    [[nodiscard]] std::optional<font_file> usable_font_file(
      std::span<const std::filesystem::path> folders,
      std::string_view family
    );

    /// <summary>
    /// The first file of a family's weight in a folder (find_weight_files() order) that reads and passes
    /// check_font_data; one WARN for each file refused on the way. nullopt when none does.
    /// </summary>
    [[nodiscard]] std::optional<font_file> usable_weight_file(
      const std::filesystem::path &folder,
      std::string_view family,
      font_weight weight
    );

    /// <summary>
    /// A path as UTF-8 text with forward slashes, for log messages.
    /// </summary>
    [[nodiscard]] std::string font_path_text(const std::filesystem::path &path);
}
