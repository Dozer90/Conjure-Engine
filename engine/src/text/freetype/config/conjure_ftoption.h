#pragma once

// FreeType's options for conjure_freetype (docs/design/19_ui_system.md 12.1.6): FreeType's own ftoption.h, then the
// features the component leaves out. third_party/CMakeLists.txt names this file as FT_CONFIG_OPTIONS_H.
//
// - No compression libraries (zlib, LZW, bzip2), no PNG, Brotli, HarfBuzz (linked or loaded at run time) or Apple's
//   HVF: the build compiles none of them, so nothing looks for them on the machine.
// - No SVG glyphs and no Macintosh resource forks: the component reads font programs from memory as outlines.
// - No FREETYPE_PROPERTIES from the environment: every process rasterises a glyph to the same bytes.
// - No file streams: faces are opened from the caller's bytes only.

#include <freetype/config/ftoption.h>

#undef FT_CONFIG_OPTION_ENVIRONMENT_PROPERTIES
#undef FT_CONFIG_OPTION_USE_LZW
#undef FT_CONFIG_OPTION_USE_ZLIB
#undef FT_CONFIG_OPTION_USE_BZIP2
#undef FT_CONFIG_OPTION_USE_PNG
#undef FT_CONFIG_OPTION_USE_HARFBUZZ
#undef FT_CONFIG_OPTION_USE_HARFBUZZ_DYNAMIC
#undef FT_CONFIG_OPTION_USE_BROTLI
#undef FT_CONFIG_OPTION_HVF
#undef FT_CONFIG_OPTION_SVG
#undef FT_CONFIG_OPTION_MAC_FONTS
#undef FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK

#ifndef FT_CONFIG_OPTION_DISABLE_STREAM_SUPPORT
    #define FT_CONFIG_OPTION_DISABLE_STREAM_SUPPORT
#endif
