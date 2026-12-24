#include "ft_rasteriser.h"

#include <ft2build.h>
#include <freetype/freetype.h>
#include <freetype/ftmodapi.h>
#include <freetype/ftoutln.h>

#include <climits>
#include <cmath>
#include <cstring>
#include <new>

// FreeType behind the component's table (docs/design/19_ui_system.md 12.1.6, 12.1.8, 12.1.15). Each context owns an
// FT_Library whose FT_Memory calls the services, so FreeType's own blocks are counted by the loading process. A face
// keeps the last glyph it loaded: the glyph pool measures a glyph and then renders it, and the second call reuses the
// outline the first one loaded and hinted. The subpixel shift is FreeType's load transform, so the bitmap metrics
// FreeType presets at load already hold it and a glyph is never rendered to be measured.

static_assert(FT_Err_Invalid_Argument == CONJURE_FREETYPE_INVALID_ARGUMENT,
              "the boundary's invalid-argument code is FreeType's");

struct conjure_freetype_context {
    const conjure_freetype_services *services = nullptr;
    FT_MemoryRec_ memory = {};
    FT_Library library = nullptr;
};

struct conjure_freetype_face {
    conjure_freetype_context *context = nullptr;
    FT_Face face = nullptr;
    // The request whose outline the face's glyph slot holds, and whether the slot was rendered since.
    conjure_freetype_glyph_request loaded = {};
    bool hasLoaded = false;
    bool rendered = false;
    // The size last set on the face, in 26.6 pixels; 0 when none was.
    FT_F26Dot6 sizeSet = 0;
};

namespace conjure::text::detail {

    namespace {

        // Every block FreeType asks for is aligned for any of its types.
        constexpr std::size_t FT_BLOCK_ALIGNMENT = 16;

        // The largest em the component rasterises, in pixels: the glyph pool's size key stops below it.
        constexpr float FT_MAX_SIZE_PX = 16384.0f;

        void *ft_memory_allocate(FT_Memory memory, long size) {
            const conjure_freetype_context *context = static_cast<const conjure_freetype_context *>(memory->user);
            if (size <= 0) {
                return nullptr;
            }
            return ft_allocate(*context->services, static_cast<std::size_t>(size));
        }

        void ft_memory_free(FT_Memory memory, void *block) {
            const conjure_freetype_context *context = static_cast<const conjure_freetype_context *>(memory->user);
            ft_free(*context->services, block);
        }

        // The services have no reallocation: a new block, the kept bytes copied, the old block freed. A failure leaves
        // the old block as it was, as FreeType expects.
        void *ft_memory_reallocate(FT_Memory memory, long currentSize, long newSize, void *block) {
            const conjure_freetype_context *context = static_cast<const conjure_freetype_context *>(memory->user);
            if (newSize <= 0) {
                return nullptr;
            }
            void *moved = ft_allocate(*context->services, static_cast<std::size_t>(newSize));
            if (moved == nullptr) {
                return nullptr;
            }
            if (block != nullptr && currentSize > 0) {
                const long kept = currentSize < newSize ? currentSize : newSize;
                std::memcpy(moved, block, static_cast<std::size_t>(kept));
            }
            ft_free(*context->services, block);
            return moved;
        }

        [[nodiscard]] bool same_request(
          const conjure_freetype_glyph_request &left,
          const conjure_freetype_glyph_request &right
        ) noexcept {
            return left.glyph == right.glyph && left.size_px == right.size_px && left.offset_x == right.offset_x &&
              left.hinting == right.hinting;
        }

        [[nodiscard]] bool valid_request(const conjure_freetype_glyph_request &request) noexcept {
            if (!std::isfinite(request.size_px) || request.size_px <= 0.0f || request.size_px > FT_MAX_SIZE_PX) {
                return false;
            }
            if (!std::isfinite(request.offset_x) || request.offset_x < 0.0f || request.offset_x >= 1.0f) {
                return false;
            }
            return request.hinting == CONJURE_FREETYPE_HINTING_LIGHT ||
              request.hinting == CONJURE_FREETYPE_HINTING_NONE;
        }

        // Loads the request's outline into the face's slot, scaled, hinted and shifted, with its bitmap metrics
        // preset; a slot that already holds it is kept.
        [[nodiscard]] std::int32_t load(conjure_freetype_face &face, const conjure_freetype_glyph_request &request) {
            if (face.hasLoaded && same_request(face.loaded, request)) {
                return 0;
            }
            face.hasLoaded = false;
            face.rendered = false;
            if (request.glyph >= static_cast<std::uint32_t>(face.face->num_glyphs)) {
                return FT_Err_Invalid_Glyph_Index;
            }

            const FT_F26Dot6 size = static_cast<FT_F26Dot6>(std::lround(request.size_px * 64.0f));
            if (size <= 0) {
                return FT_Err_Invalid_Pixel_Size;
            }
            if (size != face.sizeSet) {
                const FT_Error sized = FT_Set_Char_Size(face.face, 0, size, 72, 72);
                if (sized != 0) {
                    face.sizeSet = 0;
                    return sized;
                }
                face.sizeSet = size;
            }

            FT_Vector shift = {};
            shift.x = static_cast<FT_Pos>(std::lround(request.offset_x * 64.0f));
            FT_Set_Transform(face.face, nullptr, &shift);

            FT_Int32 flags = FT_LOAD_NO_BITMAP;
            if (request.hinting == CONJURE_FREETYPE_HINTING_NONE) {
                flags |= FT_LOAD_NO_HINTING;
            } else {
                flags |= FT_LOAD_TARGET_LIGHT;
            }
            const FT_Error loaded = FT_Load_Glyph(face.face, request.glyph, flags);
            if (loaded != 0) {
                return loaded;
            }
            if (face.face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
                return FT_Err_Invalid_Glyph_Format;
            }
            face.loaded = request;
            face.hasLoaded = true;
            return 0;
        }

        // Copies the slot's rendered bitmap into the caller's buffer, rows top first.
        [[nodiscard]] std::int32_t copy_bitmap(
          const FT_Bitmap &bitmap,
          std::uint8_t *pixels,
          std::size_t pitch,
          std::size_t size
        ) noexcept {
            if (bitmap.width == 0 || bitmap.rows == 0) {
                return 0;
            }
            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.width > pitch) {
                return CONJURE_FREETYPE_INVALID_ARGUMENT;
            }
            // The last row ends at (rows - 1) x pitch + width, compared without overflowing.
            const std::size_t rows = bitmap.rows;
            if (size < bitmap.width || rows - 1 > (size - bitmap.width) / pitch) {
                return CONJURE_FREETYPE_INVALID_ARGUMENT;
            }

            // A negative pitch stores the rows bottom first; the caller's buffer is top first either way.
            const std::size_t sourcePitch = static_cast<std::size_t>(bitmap.pitch < 0 ? -bitmap.pitch : bitmap.pitch);
            for (std::size_t row = 0; row < rows; ++row) {
                const std::size_t sourceRow = bitmap.pitch < 0 ? rows - 1 - row : row;
                std::memcpy(pixels + row * pitch, bitmap.buffer + sourceRow * sourcePitch, bitmap.width);
            }
            return 0;
        }

        int walk_to(const FT_Vector *, void *) {
            return 0;
        }

        int walk_conic(const FT_Vector *, const FT_Vector *, void *) {
            return 0;
        }

        int walk_cubic(const FT_Vector *, const FT_Vector *, const FT_Vector *, void *) {
            return 0;
        }

        // Whether FreeType can walk the outline. Its sdf module does not free what it made of an outline it then
        // refuses, so a damaged one is refused before the module sees it.
        [[nodiscard]] FT_Error walk_outline(FT_Outline &outline) {
            FT_Outline_Funcs functions = {};
            functions.move_to = walk_to;
            functions.line_to = walk_to;
            functions.conic_to = walk_conic;
            functions.cubic_to = walk_cubic;
            return FT_Outline_Decompose(&outline, &functions, nullptr);
        }

        // The outline a distance field is made of: unhinted and unshifted.
        [[nodiscard]] conjure_freetype_glyph_request sdf_outline(const conjure_freetype_sdf_request &request) noexcept {
            conjure_freetype_glyph_request outline = {};
            outline.glyph = request.glyph;
            outline.size_px = request.size_px;
            outline.hinting = CONJURE_FREETYPE_HINTING_NONE;
            return outline;
        }

        [[nodiscard]] bool valid_sdf_request(const conjure_freetype_sdf_request &request) noexcept {
            return request.spread_px >= CONJURE_FREETYPE_MIN_SPREAD_PX &&
              request.spread_px <= CONJURE_FREETYPE_MAX_SPREAD_PX && request.overlaps <= 1u &&
              valid_request(sdf_outline(request));
        }
    }

    void *ft_allocate(const conjure_freetype_services &services, std::size_t size) noexcept {
        return services.allocate(services.user_data, size, FT_BLOCK_ALIGNMENT);
    }

    void ft_free(const conjure_freetype_services &services, void *pointer) noexcept {
        if (pointer != nullptr) {
            services.free(services.user_data, pointer);
        }
    }

    std::int32_t ft_create_context(
      const conjure_freetype_services *services,
      conjure_freetype_context **context
    ) noexcept {
        if (services == nullptr || context == nullptr) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }
        *context = nullptr;
        void *storage = services->allocate(services->user_data, sizeof(conjure_freetype_context),
                                           alignof(conjure_freetype_context));
        if (storage == nullptr) {
            return FT_Err_Out_Of_Memory;
        }
        conjure_freetype_context *made = new (storage) conjure_freetype_context();
        made->services = services;
        made->memory.user = made;
        made->memory.alloc = ft_memory_allocate;
        made->memory.free = ft_memory_free;
        made->memory.realloc = ft_memory_reallocate;

        const FT_Error created = FT_New_Library(&made->memory, &made->library);
        if (created != 0) {
            made->~conjure_freetype_context();
            services->free(services->user_data, storage);
            return created;
        }
        // The modules of the build's list (config/conjure_ftmodule.inc). FT_Init_FreeType would also read
        // FREETYPE_PROPERTIES from the environment; the build leaves that out, so every process rasterises alike.
        FT_Add_Default_Modules(made->library);
        *context = made;
        return 0;
    }

    void ft_destroy_context(conjure_freetype_context *context) noexcept {
        if (context == nullptr) {
            return;
        }
        const conjure_freetype_services *services = context->services;
        static_cast<void>(FT_Done_Library(context->library));
        context->~conjure_freetype_context();
        services->free(services->user_data, context);
    }

    std::int32_t ft_create_face(
      conjure_freetype_context *context,
      const void *program,
      std::size_t size,
      conjure_freetype_face **face
    ) noexcept {
        if (context == nullptr || face == nullptr || (program == nullptr && size != 0)) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }
        *face = nullptr;
        if (size == 0) {
            return FT_Err_Unknown_File_Format;
        }
        // FT_Long is 32 bits on Windows.
        if (size > static_cast<std::size_t>(LONG_MAX)) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }

        void *storage = context->services->allocate(context->services->user_data, sizeof(conjure_freetype_face),
                                                    alignof(conjure_freetype_face));
        if (storage == nullptr) {
            return FT_Err_Out_Of_Memory;
        }
        conjure_freetype_face *made = new (storage) conjure_freetype_face();
        made->context = context;
        const FT_Error opened = FT_New_Memory_Face(
          context->library,
          static_cast<const FT_Byte *>(program),
          static_cast<FT_Long>(size),
          0,
          &made->face
        );
        // A face without outlines (a bitmap-only font) has nothing the component can scale.
        FT_Error refused = opened;
        if (refused == 0 && !FT_IS_SCALABLE(made->face)) {
            refused = FT_Err_Unknown_File_Format;
        }
        if (refused != 0) {
            if (made->face != nullptr) {
                static_cast<void>(FT_Done_Face(made->face));
            }
            made->~conjure_freetype_face();
            context->services->free(context->services->user_data, storage);
            return refused;
        }
        *face = made;
        return 0;
    }

    void ft_destroy_face(conjure_freetype_face *face) noexcept {
        if (face == nullptr) {
            return;
        }
        const conjure_freetype_services *services = face->context->services;
        static_cast<void>(FT_Done_Face(face->face));
        face->~conjure_freetype_face();
        services->free(services->user_data, face);
    }

    std::int32_t ft_measure_glyph(
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request *request,
      conjure_freetype_glyph_image *image
    ) noexcept {
        if (face == nullptr || request == nullptr || image == nullptr || !valid_request(*request)) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }
        *image = {};
        const std::int32_t loaded = load(*face, *request);
        if (loaded != 0) {
            return loaded;
        }
        const FT_GlyphSlot slot = face->face->glyph;
        image->width = slot->bitmap.width;
        image->height = slot->bitmap.rows;
        image->bearing_x = slot->bitmap_left;
        image->bearing_y = slot->bitmap_top;
        if (image->width == 0 || image->height == 0) {
            *image = {};
        }
        return 0;
    }

    std::int32_t ft_render_glyph(
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request *request,
      std::uint8_t *pixels,
      std::size_t pitch,
      std::size_t size
    ) noexcept {
        if (face == nullptr || request == nullptr || pixels == nullptr || !valid_request(*request)) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }
        const bool kept = face->hasLoaded && face->rendered && same_request(face->loaded, *request);
        if (!kept) {
            const std::int32_t loaded = load(*face, *request);
            if (loaded != 0) {
                return loaded;
            }
            // The preset size is the one measure_glyph gave; the renderer produces exactly that bitmap.
            const FT_GlyphSlot slot = face->face->glyph;
            const FT_Error rendered = FT_Render_Glyph(slot, FT_RENDER_MODE_LIGHT);
            if (rendered != 0) {
                face->hasLoaded = false;
                return rendered;
            }
            face->rendered = true;
        }

        return copy_bitmap(face->face->glyph->bitmap, pixels, pitch, size);
    }

    std::int32_t ft_measure_sdf(
      conjure_freetype_face *face,
      const conjure_freetype_sdf_request *request,
      conjure_freetype_glyph_image *image
    ) noexcept {
        if (face == nullptr || request == nullptr || image == nullptr || !valid_sdf_request(*request)) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }
        const conjure_freetype_glyph_request outline = sdf_outline(*request);
        const std::int32_t measured = ft_measure_glyph(face, &outline, image);
        if (measured != 0 || image->width == 0) {
            return measured;
        }
        // The sdf module pads the coverage image by the spread on every side (ftsdfrend.c).
        image->width += 2 * request->spread_px;
        image->height += 2 * request->spread_px;
        image->bearing_x -= static_cast<std::int32_t>(request->spread_px);
        image->bearing_y += static_cast<std::int32_t>(request->spread_px);
        return 0;
    }

    std::int32_t ft_render_sdf(
      conjure_freetype_face *face,
      const conjure_freetype_sdf_request *request,
      std::uint8_t *pixels,
      std::size_t pitch,
      std::size_t size
    ) noexcept {
        if (face == nullptr || request == nullptr || pixels == nullptr || !valid_sdf_request(*request)) {
            return CONJURE_FREETYPE_INVALID_ARGUMENT;
        }
        // The properties are the library's, and each context has its own.
        const FT_Int spread = static_cast<FT_Int>(request->spread_px);
        const FT_Bool overlaps = request->overlaps != 0 ? FT_Bool{1} : FT_Bool{0};
        const FT_Library library = face->context->library;
        const FT_Error spreadSet = FT_Property_Set(library, "sdf", "spread", &spread);
        const FT_Error overlapsSet = FT_Property_Set(library, "sdf", "overlaps", &overlaps);
        if (spreadSet != 0 || overlapsSet != 0) {
            return spreadSet != 0 ? spreadSet : overlapsSet;
        }

        // A render turns the slot's outline into a bitmap, so a slot that was rendered is loaded again.
        if (face->rendered) {
            face->hasLoaded = false;
        }
        const std::int32_t loaded = load(*face, sdf_outline(*request));
        if (loaded != 0) {
            return loaded;
        }
        const FT_GlyphSlot slot = face->face->glyph;
        const FT_Error walked = walk_outline(slot->outline);
        if (walked != 0) {
            return walked;
        }
        const FT_Error rendered = FT_Render_Glyph(slot, FT_RENDER_MODE_SDF);
        // The slot holds no coverage, whatever happened: the next call loads the outline it needs.
        face->hasLoaded = false;
        if (rendered != 0) {
            return rendered;
        }
        return copy_bitmap(slot->bitmap, pixels, pitch, size);
    }
}
