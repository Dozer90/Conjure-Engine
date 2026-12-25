#pragma once

#include "conjure/core/platform_detect.h"

#include <imgui.h>
#include <imgui_internal.h>

// stb_rect_pack and stb_truetype configured exactly as ImGui configures them in imgui_draw.cpp (its assert, its sort,
// its allocator, its maths), compiled as static functions of the file that includes this: ImGui keeps its own copies
// static too, so they never meet, and the packing predict_packing foresees, the code ligatures' alternates and the
// glyphs added to a built atlas come from the same code as ImGui's. Only ligature_atlas.cpp and added_glyphs.cpp
// include it. stb_rect_pack comes first, as in imgui_draw.cpp, so stb_truetype uses it rather than its own stand-in.
// stb's implementations are C: their own casts around these macros are C casts, and GCC reports a warning inside a
// macro expansion at the macro's definition, which is here and not in the third-party header, so -Wold-style-cast is
// silenced for this block alone (Clang counts the expansions as the system header's and is silent).
#if CONJURE_COMPILER_GCC
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wold-style-cast"
#endif
#define STBRP_STATIC
#define STBRP_ASSERT(x) do { IM_ASSERT(x); } while (0)
#define STBRP_SORT ImQsort
#define STB_RECT_PACK_IMPLEMENTATION
#include <imstb_rectpack.h>

#define STBTT_malloc(x, u) ((void) (u), IM_ALLOC(x))
#define STBTT_free(x, u) ((void) (u), IM_FREE(x))
#define STBTT_assert(x) IM_ASSERT(x)
#define STBTT_fmod(x, y) ImFmod(x, y)
#define STBTT_sqrt(x) ImSqrt(x)
#define STBTT_pow(x, y) ImPow(x, y)
#define STBTT_fabs(x) ImFabs(x)
#define STBTT_ifloor(x) (static_cast<int>(ImFloor(x)))
#define STBTT_iceil(x) (static_cast<int>(ImCeil(x)))
#define STBTT_strlen(x) ImStrlen(x)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>
#if CONJURE_COMPILER_GCC
    #pragma GCC diagnostic pop
#endif
