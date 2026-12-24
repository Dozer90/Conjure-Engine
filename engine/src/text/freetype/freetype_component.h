#pragma once

#include "conjure/core/platform_detect.h"

#include <cstddef>
#include <cstdint>

// The C boundary of the conjure_freetype runtime component (docs/design/19_ui_system.md 12.1.15).
//
// conjure_freetype is a shared library that links FreeType and no engine library, so any process can load it, test
// executables that replace the global allocation functions included. This header is the only one both sides
// include, and only the C types below cross it: the engine passes a services table, faces are opaque handles, and
// glyph images are written into buffers the caller owns. The component allocates every byte through the services
// table (FreeType's FT_Memory included) and frees through it what it allocated, so the loading process counts all of
// it and never releases a block the other side made. The records use snake_case fields, the C-ABI convention of
// conjure/scripting/native_api.h.
//
// The library exports two C symbols. conjure_freetype_identity() returns the component's identity: the interface
// version below, the hash the build computes over this file (CONJURE_FREETYPE_INTERFACE_HASH, which
// engine/src/text/freetype/CMakeLists.txt writes into a generated header) and FreeType's version.
// conjure_freetype_create() takes the services and the identity the caller expects and returns the function table,
// or null after logging the reason through the services when the identities differ. The engine adapts the table to
// text::detail::glyph_rasteriser (engine/src/text/glyph_rasteriser.cpp).
//
// Threads: a component instance may create contexts from several threads at once; a context, and every face made
// from it, is then used by one thread at a time. Every function returns 0 on success and otherwise a FreeType error
// code (FreeType's fterrdef.h). A null pointer, a size, shift, hinting or spread outside its range, or a buffer or
// pitch too small for the image returns 0x06, FreeType's "invalid argument"; a glyph past the font's last returns 0x10
// ("invalid glyph index"), an empty program or a font without outlines 0x02 ("unknown file format"), and an outline
// a distance field would take too much time or memory for 0x62 ("raster overflow").

#define CONJURE_FREETYPE_INTERFACE_VERSION 2u
#define CONJURE_FREETYPE_IDENTITY_SYMBOL "conjure_freetype_identity"
#define CONJURE_FREETYPE_CREATE_SYMBOL "conjure_freetype_create"

// The FreeType error code a refused argument returns (FT_Err_Invalid_Argument).
#define CONJURE_FREETYPE_INVALID_ARGUMENT 0x06

// The FreeType error code (FT_Err_Raster_Overflow) for a glyph of more than 16 em, which FreeType does not render and
// the measuring functions refuse already, and render_sdf's for an outline of more points or contours than it makes a
// field of.
#define CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX 0x62

// Placed on the two entry points' definitions: C linkage and exported whatever the library's default visibility.
#define CONJURE_FREETYPE_API extern "C" CONJURE_SYMBOL_EXPORT

// Message levels of conjure_freetype_services::log.
#define CONJURE_FREETYPE_LOG_INFO 0u
#define CONJURE_FREETYPE_LOG_WARNING 1u
#define CONJURE_FREETYPE_LOG_ERROR 2u

// Hinting of conjure_freetype_glyph_request::hinting: FreeType's light hinting (vertical only), or none.
#define CONJURE_FREETYPE_HINTING_LIGHT 0u
#define CONJURE_FREETYPE_HINTING_NONE 1u

// The range of conjure_freetype_sdf_request::spread_px, which is FreeType's sdf module's.
#define CONJURE_FREETYPE_MIN_SPREAD_PX 2u
#define CONJURE_FREETYPE_MAX_SPREAD_PX 32u

// The services the loading process lends the component. allocate returns null when it is out of memory; free
// accepts null. log receives a NUL-terminated UTF-8 message.
struct conjure_freetype_services {
    void *user_data;
    void *(*allocate)(void *user_data, std::size_t size, std::size_t alignment);
    void (*free)(void *user_data, void *pointer);
    void (*log)(void *user_data, std::uint32_t level, const char *message);
};

// What identifies a build of the component: two builds load each other's library only when all of it is equal. The
// caller reads it from a library of any build before it knows that build's interface version, so this record's
// layout and conjure_freetype_identity_function never change: a new interface version changes only what the hash
// and conjure_freetype_api cover.
struct conjure_freetype_identity_record {
    std::uint32_t interface_version;
    std::uint32_t freetype_major;
    std::uint64_t interface_hash;
    std::uint32_t freetype_minor;
    std::uint32_t freetype_patch;
};

// A glyph to rasterise: the glyph index, the size of the em in pixels, a shift to the right in pixels (the subpixel
// phase, in [0, 1)) and the hinting.
struct conjure_freetype_glyph_request {
    std::uint32_t glyph;
    float size_px;
    float offset_x;
    std::uint32_t hinting;
};

// A glyph to bake as a signed distance field, unhinted: the glyph index, the size of the em in pixels, and the
// distance in pixels that 128 steps of the field stand for. 'overlaps' (0 or 1) makes each contour's field on its own
// and joins them, which a glyph whose contours overlap needs: one field of all its edges has a seam wherever the edge
// of one contour runs inside another. The joined field loses a shape that lies in a hole of another (the letter of a
// copyright sign), so the caller chooses for each glyph.
struct conjure_freetype_sdf_request {
    std::uint32_t glyph;
    float size_px;
    std::uint32_t spread_px;
    std::uint32_t overlaps;
};

// A glyph's R8 image, coverage or distances: its size (0 x 0 for a glyph without ink) and the position of its top left
// pixel relative to the pen (x to the right, y up). 'work' estimates what loading and rendering it takes, a distance
// of a field counting 1, whether it has ink or not: a caller that renders many images bounds their sum with it.
struct conjure_freetype_glyph_image {
    std::uint32_t width;
    std::uint32_t height;
    std::int32_t bearing_x;
    std::int32_t bearing_y;
    std::uint64_t work;
};

struct conjure_freetype_instance;
struct conjure_freetype_context;
struct conjure_freetype_face;

// The component's functions. The caller keeps a font program's bytes alive until its face is destroyed, destroys
// every face before its context and every context before the instance.
struct conjure_freetype_api {
    std::uint32_t struct_size;
    std::uint32_t interface_version;
    conjure_freetype_instance *instance;

    void (*destroy_instance)(conjure_freetype_instance *instance);
    std::int32_t (*create_context)(conjure_freetype_instance *instance, conjure_freetype_context **context);
    void (*destroy_context)(conjure_freetype_context *context);
    // A face of the program's first font.
    std::int32_t (*create_face)(
      conjure_freetype_context *context,
      const void *program,
      std::size_t size,
      conjure_freetype_face **face
    );
    void (*destroy_face)(conjure_freetype_face *face);
    // The image a glyph needs, without rendering it.
    std::int32_t (*measure_glyph)(
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request *request,
      conjure_freetype_glyph_image *image
    );
    // Renders the glyph's coverage into 'pixels', rows top first, 'pitch' bytes apart; the buffer holds at least
    // pitch x height bytes of the image measure_glyph gave, and its width must be at most 'pitch'.
    std::int32_t (*render_glyph)(
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request *request,
      std::uint8_t *pixels,
      std::size_t pitch,
      std::size_t size
    );
    // The image a glyph's distance field needs: its unhinted coverage image with 'spread_px' more on every side. Its
    // work is that of the field and of the coverage, or of the coverage alone where render_sdf refuses the outline.
    std::int32_t (*measure_sdf)(
      conjure_freetype_face *face,
      const conjure_freetype_sdf_request *request,
      conjure_freetype_glyph_image *image
    );
    // Renders the glyph's distance field, the buffer as for render_glyph: 128 is on the outline, more is inside it and
    // less outside, 128 steps to 'spread_px' pixels. The time and memory it takes are bounded; an outline past the
    // bound returns CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX before any of it is spent.
    std::int32_t (*render_sdf)(
      conjure_freetype_face *face,
      const conjure_freetype_sdf_request *request,
      std::uint8_t *pixels,
      std::size_t pitch,
      std::size_t size
    );
};

using conjure_freetype_identity_function = conjure_freetype_identity_record (*)();
using conjure_freetype_create_function = const conjure_freetype_api *(*)(
  const conjure_freetype_services *services,
  const conjure_freetype_identity_record *expected
);
