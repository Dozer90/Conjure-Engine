#include "conjure/testing/uninspectable_file.h"

#include "conjure/testing/folder_link.h"

#include "conjure/core/platform_detect.h"

// Rights are taken through the operating system directly: std::filesystem::permissions only toggles the read-only
// attribute on Windows, which never refuses a question.
#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>

    #include <AclAPI.h>
#endif

#include <format>
#include <fstream>
#include <system_error>
#include <utility>

using namespace conjure::testing;

#if CONJURE_PLATFORM_WINDOWS
namespace {
    // A protected, empty DACL grants nothing; an unprotected one takes the parent's entries again. The owner may
    // always change it, which is how the destructor gets the file back.
    [[nodiscard]] DWORD set_access(const std::filesystem::path &path, bool granted) {
        ACL empty = {};
        if (InitializeAcl(&empty, sizeof(empty), ACL_REVISION) == 0) {
            return GetLastError();
        }
        const SECURITY_INFORMATION source =
          granted ? UNPROTECTED_DACL_SECURITY_INFORMATION : PROTECTED_DACL_SECURITY_INFORMATION;
        std::wstring name = path.native();
        return SetNamedSecurityInfoW(
          name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | source, nullptr, nullptr, &empty, nullptr
        );
    }
}
#endif

uninspectable_file::uninspectable_file(std::filesystem::path file) :
    mFile(std::move(file)) {
    const std::filesystem::path folder = mFile.parent_path();
#if CONJURE_PLATFORM_WINDOWS
    // Windows calls an entry below a junction that leads back to itself "not found", so the entry is really there.
    std::error_code error = {};
    std::filesystem::create_directory(folder, error);
    if (error) {
        mFailure = std::format("cannot create the folder ({})", error.value());
        return;
    }
    if (!std::ofstream(mFile, std::ios::binary)) {
        mFailure = "cannot create the file";
        return;
    }
    // Both: whoever may list a folder is told about its files even when a file itself grants nothing.
    for (const std::filesystem::path &path : {mFile, folder}) {
        const DWORD refused = set_access(path, false);
        if (refused != ERROR_SUCCESS) {
            mFailure = std::format("cannot take the rights away ({})", refused);
            return;
        }
    }
#else
    mFailure = link_folder(folder, folder);
#endif
}

uninspectable_file::~uninspectable_file() {
#if CONJURE_PLATFORM_WINDOWS
    // The folder first, whose entries the file inherits.
    (void) set_access(mFile.parent_path(), true);
    (void) set_access(mFile, true);
#endif
}

const std::string &uninspectable_file::failure() const noexcept {
    return mFailure;
}
