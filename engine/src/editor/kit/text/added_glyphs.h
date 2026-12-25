#pragma once

#include "conjure/core/types.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

// Glyphs added to ImGui 1.91.9b's font atlas after it was built (docs/design/04b_editor_widget_kit.md 3.16.2). The
// atlas bakes text/baked_characters.h in advance; every other character of text/latin_characters.h costs nothing until
// a text holds it. Then its glyph is drawn into free rows of the same texture, in the frame that asks and before the
// text is measured, so no frame shows a placeholder and no width is measured without it.
//
// Pixels. A glyph of the font's own file is rasterised, padded, oversampled and placed exactly as ImGui's stb_truetype
// builder does it (text/imgui_stb.h), so it cannot be told from a baked one. A character the file lacks comes from the
// first of the font's other faces that has it, at the same em on the same baseline. In a font of fixed cells such a
// glyph is centred in the cell, and one wider than the cell is narrowed to it at its full height, so columns stay
// columns. Accents (U+0300 to U+036F) get no advance: the typography composes or places them (text/accents.h).
//
// Characters no face has. A space becomes an empty advance of its width (SPACE_WIDTHS), the non-breaking hyphen the
// normal one; anything else stays missing, and ImGui draws its '?'.
//
// Room. Glyphs go below the rows the build used, packed by the same stb_rect_pack. make_room(), between two frames,
// makes the texture twice as tall when fewer than MIN_FREE_GLYPHS average glyphs still fit, or half of the room is
// used: it copies the pixels and halves the vertical texture coordinates, which is exact, so nothing on screen
// changes. It never passes the GPU's texture limit; once the texture is full there, a new character draws as '?'.
// Inside a frame the texture never changes size, since the frame's draw lists already hold its coordinates.
//
// The GPU's copy. revision() counts the changes to the pixels: whoever renders uploads the texture again when it moved
// (theme_applier::upload_glyphs). The atlas's own pixels always hold every glyph, so a renderer made anew uploads the
// current texture.
//
// A rebuild of the atlas drops the added glyphs with the rest: begin() starts empty, and texts add them again.
//
// Main thread only, asserted where a glyph is added. Private to conjure_editor_kit.

struct ImFont;
struct ImFontAtlas;

namespace conjure::editor::kit::text {

    /// <summary>
    /// The average glyphs the texture has room for at the start of every frame, below the GPU's limit: more new
    /// characters than one frame brings (a first screen of Vietnamese in three roles is some 300).
    /// </summary>
    inline constexpr usize MIN_FREE_GLYPHS = 500;

    /// <summary>
    /// Whether a font's characters stand in cells of one width.
    /// </summary>
    enum class glyph_cells : u8 {
        PROPORTIONAL = 0,
        FIXED               // when the font's own characters do; otherwise it counts as proportional
    };

    class added_glyphs {
        private:
            struct state;
            std::unique_ptr<state> mState;
            u64 mRevision = 0;

        public:
            added_glyphs();
            ~added_glyphs();

            added_glyphs(const added_glyphs &) = delete;
            added_glyphs &operator=(const added_glyphs &) = delete;
            added_glyphs(added_glyphs &&) = delete;
            added_glyphs &operator=(added_glyphs &&) = delete;

        public:
            /// <summary>
            /// Forgets the atlas, the faces and the fonts.
            /// </summary>
            void reset() noexcept;

            /// <summary>
            /// Starts over with an atlas that was just built and uses its first 'usedRows' rows
            /// (atlas_packing::height), in a texture that may grow to 'maxTextureSize' a side.
            /// </summary>
            void begin(ImFontAtlas &atlas, i32 usedRows, u32 maxTextureSize);

            /// <summary>
            /// Keeps the bytes of a checked font file (check_font_data) for add_font() and gives its number. The file
            /// is read when a character first needs it; one that cannot be read then is logged once, by its 'name'.
            /// </summary>
            [[nodiscard]] usize add_face(std::string_view name, std::span<const std::byte> data);

            /// <summary>
            /// Lets a font of the atlas take added glyphs: 'faces' are add_face()'s numbers, the file it was baked
            /// from first, then the faces to look in for what that file lacks.
            /// </summary>
            void add_font(ImFont &font, std::span<const usize> faces, glyph_cells cells);

            /// <summary>
            /// Adds the glyphs of 'text' that 'font' lacks and the kit adds on demand. Nothing for a font add_font()
            /// was not given.
            /// </summary>
            void prepare(ImFont &font, std::string_view text);

            /// <summary>
            /// True when 'font' has a glyph for 'character', after adding it if it can.
            /// </summary>
            [[nodiscard]] bool ready(ImFont &font, char32_t character);

            /// <summary>
            /// Adds every character of ADDED_BLOCKS a face has to 'font', once per begin(), growing the texture as it
            /// needs. For a font whose texts do not pass prepare(). Between two frames only.
            /// </summary>
            void add_all(ImFont &font);

            /// <summary>
            /// Makes the texture taller when it runs short of room (see the header comment); true when it did.
            /// Between two frames only.
            /// </summary>
            bool make_room();

            /// <summary>
            /// How many average glyphs still fit the texture; 0 before begin().
            /// </summary>
            [[nodiscard]] usize free_glyphs() const noexcept;

            /// <summary>
            /// True once a character found no room although the texture is as large as the GPU takes.
            /// </summary>
            [[nodiscard]] bool full() const noexcept;

            /// <summary>
            /// How many characters were added since begin().
            /// </summary>
            [[nodiscard]] usize size() const noexcept;

            /// <summary>
            /// Counts the changes to the atlas's pixels; it never goes back, over begin() and reset() too.
            /// </summary>
            [[nodiscard]] u64 revision() const noexcept {
                return mRevision;
            }

        private:
            bool add(ImFont &font, char32_t character);
            bool grow();
    };
}
