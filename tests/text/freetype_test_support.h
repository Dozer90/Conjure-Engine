#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/text/register.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/vfs/native_file_system.h"

#include <cstddef>
#include <vector>

// The conjure_freetype component in the text tests (docs/design/19_ui_system.md 12.1.15): tests/text/CMakeLists.txt
// builds it before conjure_text_tests and passes its absolute path, so the statically linked test executable loads
// the build's own library.

namespace conjure::text::testing {

    /// <summary>
    /// Loads the build's conjure_freetype and installs it as the process's rasteriser for its lifetime; the destructor
    /// uninstalls it before the library unloads.
    /// </summary>
    class scoped_freetype_component {
        private:
            core::dynamic_library mLibrary = {};

        public:
            scoped_freetype_component() {
                core::result<core::dynamic_library> loaded =
                  core::dynamic_library::load(CONJURE_TEST_FREETYPE_COMPONENT);
                CONJURE_REQUIRE_OK(loaded);
                mLibrary = std::move(loaded).value();
                CONJURE_REQUIRE_OK(install_freetype_component(mLibrary));
            }

            ~scoped_freetype_component() {
                uninstall_glyph_rasteriser();
            }

            scoped_freetype_component(const scoped_freetype_component &) = delete;
            scoped_freetype_component &operator=(const scoped_freetype_component &) = delete;
            scoped_freetype_component(scoped_freetype_component &&) = delete;
            scoped_freetype_component &operator=(scoped_freetype_component &&) = delete;

        public:
            [[nodiscard]] const core::dynamic_library &library() const noexcept {
                return mLibrary;
            }
    };

    /// <summary>
    /// The engine font's regular face (Inter), from the engine content installed beside the test executable.
    /// </summary>
    [[nodiscard]] inline std::vector<std::byte> engine_font_regular() {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        core::result<std::vector<std::byte>> bytes = content.read_file("fonts/inter/Inter-Regular.ttf");
        CONJURE_REQUIRE_OK(bytes);
        return std::move(bytes).value();
    }
}
