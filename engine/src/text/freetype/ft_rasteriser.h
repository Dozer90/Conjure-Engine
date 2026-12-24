#pragma once

#include "freetype_component.h"

#include <cstddef>
#include <cstdint>

// The component's rasteriser behind its C table (freetype_component.h): one FreeType library per context, allocating
// through the services, and faces that rasterise coverage glyphs with light hinting and bake unhinted distance fields.
// component.cpp fills the table with these functions.

namespace conjure::text::detail {

    /// <summary>
    /// Allocates through the services: null for a size the services refuse.
    /// </summary>
    [[nodiscard]] void *ft_allocate(const conjure_freetype_services &services, std::size_t size) noexcept;

    /// <summary>
    /// Frees a block ft_allocate made; null is ignored.
    /// </summary>
    void ft_free(const conjure_freetype_services &services, void *pointer) noexcept;

    /// <summary>
    /// A new context (a FreeType library with the component's modules) whose memory comes from 'services', which must
    /// outlive it.
    /// </summary>
    [[nodiscard]] std::int32_t ft_create_context(
      const conjure_freetype_services *services,
      conjure_freetype_context **context
    ) noexcept;

    /// <summary>
    /// Destroys a context and its FreeType library; null is ignored.
    /// </summary>
    void ft_destroy_context(conjure_freetype_context *context) noexcept;

    /// <summary>
    /// A face of the program's first font, which must be scalable; the bytes outlive the face.
    /// </summary>
    [[nodiscard]] std::int32_t ft_create_face(
      conjure_freetype_context *context,
      const void *program,
      std::size_t size,
      conjure_freetype_face **face
    ) noexcept;

    /// <summary>
    /// Destroys a face; null is ignored.
    /// </summary>
    void ft_destroy_face(conjure_freetype_face *face) noexcept;

    /// <summary>
    /// The image a glyph needs, without rendering it.
    /// </summary>
    [[nodiscard]] std::int32_t ft_measure_glyph(
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request *request,
      conjure_freetype_glyph_image *image
    ) noexcept;

    /// <summary>
    /// Renders a glyph's coverage into the caller's buffer, rows top first.
    /// </summary>
    [[nodiscard]] std::int32_t ft_render_glyph(
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request *request,
      std::uint8_t *pixels,
      std::size_t pitch,
      std::size_t size
    ) noexcept;

    /// <summary>
    /// The image a glyph's distance field needs, without rendering it.
    /// </summary>
    [[nodiscard]] std::int32_t ft_measure_sdf(
      conjure_freetype_face *face,
      const conjure_freetype_sdf_request *request,
      conjure_freetype_glyph_image *image
    ) noexcept;

    /// <summary>
    /// Renders a glyph's distance field into the caller's buffer, rows top first.
    /// </summary>
    [[nodiscard]] std::int32_t ft_render_sdf(
      conjure_freetype_face *face,
      const conjure_freetype_sdf_request *request,
      std::uint8_t *pixels,
      std::size_t pitch,
      std::size_t size
    ) noexcept;
}
