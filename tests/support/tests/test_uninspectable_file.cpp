#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "conjure/testing/uninspectable_file.h"

#include "conjure/core/error.h"
#include "conjure/core/vfs/native_file_system.h"

#include <filesystem>
#include <system_error>

using namespace conjure;
using namespace conjure::testing;

TEST_SUITE("testing/uninspectable_file") {
    TEST_CASE("uninspectable_file - asking about it is an error, not NOT_FOUND, and its folder can go afterwards") {
        const temp_directory directory = {};
        const std::filesystem::path folder = directory.file("folder");
        {
            const uninspectable_file hidden(folder / "file.txt");
            REQUIRE_MESSAGE(hidden.failure().empty(), hidden.failure());
            CONJURE_CHECK_ERROR(core::vfs::native_kind_of(folder / "file.txt"), core::error_code::IO_FAILURE);
        }
        std::error_code error = {};
        CHECK(std::filesystem::remove_all(folder, error) > 0);
        CHECK_FALSE(error);
    }

    TEST_CASE("uninspectable_file - a folder that cannot be made is a reason, never an empty string") {
        const temp_directory directory = {};
        const uninspectable_file hidden(directory.file("missing") / "folder" / "file.txt");
        CHECK_FALSE(hidden.failure().empty());
    }
}
