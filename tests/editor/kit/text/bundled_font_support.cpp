#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "kit/text/bundled_font_support.h"

#include "editor/kit/text/font_loader.h"

#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/ui/theme_applier.h"

#include <format>
#include <string>

using namespace conjure;

namespace editor_test {

    std::filesystem::path bundled_font_folder() {
        headless_editor editor = {};
        REQUIRE(editor.is_initialised());
        const editor::ui::theme_applier applier = {};
        const std::vector<std::filesystem::path> folders = applier.font_folders(editor.context());
        REQUIRE_FALSE(folders.empty());
        CHECK(folders.back() == editor.context().engine().engine_directory() / editor::kit::text::FONT_FOLDER_NAME);
        return folders.back();
    }

    std::filesystem::path bundled_font_file(
      const std::filesystem::path &folder,
      std::string_view stem,
      std::string_view weight
    ) {
        return folder / std::format("{}-{}.ttf", stem, weight);
    }

    std::vector<std::byte> read_file_bytes(const std::filesystem::path &path) {
        core::vfs::native_file_system files(path.parent_path(), true);
        const std::u8string name = path.filename().generic_u8string();
        core::result<std::vector<std::byte>> read = files.read_file(std::string(name.begin(), name.end()));
        REQUIRE_MESSAGE(read.has_value(), path.generic_string());
        return std::move(read).value();
    }
}
