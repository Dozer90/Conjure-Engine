#include "modules/module_loader.h"

#include "conjure/modules/module_error.h"
#include "modules/path_text.h"
#include "modules/shadow_copy.h"

#include "conjure/core/assert.h"
#include "conjure/core/native_path.h"
#include "conjure/core/runtime_loading.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;
using conjure::modules::detail::path_text;

namespace {
    std::string utf8_of(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return std::string(reinterpret_cast<const char *>(text.data()), text.size());
    }

    // The library loader's message names the path it was handed. A path opened in the extended-length
    // form is named in the classic form instead, like the paths the module system stores and reports
    // (native_path.h); path_length_note() below says which form opened it.
    std::string with_classic_path(
      std::string message,
      const std::filesystem::path &opened,
      const std::filesystem::path &classic
    ) {
        if (opened.native() == classic.native()) {
            return message;
        }
        const std::string openedText = utf8_of(opened);
        const std::string classicText = utf8_of(classic);
        for (usize at = message.find(openedText); at != std::string::npos;
             at = message.find(openedText, at + classicText.size())) {
            message.replace(at, openedText.size(), classicText);
        }
        return message;
    }

    // The clause a failed load appends when 'opened' is the extended-length form of 'classic', which only Windows
    // has: the path's length and the limits. Facts only, no cause: that form opens a path of any length, and
    // core::dynamic_library still searches the module's own folder for its dependencies (the standard library calls
    // the form absolute). Empty for a path opened as it is, one given in that form included.
    std::string path_length_note(const std::filesystem::path &opened, const std::filesystem::path &classic) {
        constexpr usize CLASSIC_PATH_LIMIT = 260;    // MAX_PATH of the Windows headers
        if (core::display_path(opened) == opened || core::display_path(classic) != classic) {
            return {};
        }
        return std::format(
          "; the path has {} characters and was opened in Windows' extended-length form, which the module "
          "system uses from {} characters on (MAX_PATH is {})",
          core::display_path(opened).native().size(),
          core::EXTENDED_PATH_THRESHOLD,
          CLASSIC_PATH_LIMIT
        );
    }
}

result<void> conjure::modules::detail::check_module_binary(
  const module_manifest &manifest,
  const std::filesystem::path &binaryPath,
  const module_manager_desc &desc
) {
    if (!desc.allowSharedLibraries) {
        return core::make_error(
          module_error::SHARED_LIBRARIES_DISABLED,
          "module '{}' needs the shared library '{}' but this host does not load shared libraries",
          manifest.name,
          path_text(binaryPath)
        );
    }

    std::error_code ignored = {};
    if (!std::filesystem::is_regular_file(core::native_path(binaryPath), ignored)) {
        return core::make_error(
          module_error::BINARY_NOT_FOUND,
          "module '{}': binary '{}' does not exist",
          manifest.name,
          path_text(binaryPath)
        );
    }
    return {};
}

result<modules::detail::opened_binary> conjure::modules::detail::open_module_binary(
  const module_manifest &manifest,
  const std::filesystem::path &binaryPath,
  const module_manager_desc &desc,
  const std::filesystem::path &shadowDirectory,
  u32 copyIndex
) {
    CONJURE_TRY(check_module_binary(manifest, binaryPath, desc));

    // A native module is an entry of the runtime-loading allowlist (docs/CONVENTIONS.md section 9): enforced, it
    // loads only at startup and only as a file the export lists, with the identity the export recorded. The original
    // is checked, before a shadow copy is made of it, so with shadow copies on the identity is that of the file the
    // copy is taken from, not of the copy that loads; only the editor makes shadow copies (modules_subsystem.cpp),
    // and the runtime host of an export, where the gate is enforced, loads in place. The ABI and name checks below
    // are its identity check after the load.
    const result<void> admitted = runtime_loading::admit(runtime_component::GAME_MODULE, binaryPath);
    if (!admitted.has_value()) {
        return core::make_error(
          module_error::BINARY_LOAD_FAILED,
          "module '{}': {}",
          manifest.name,
          admitted.get_error().message()
        );
    }

    // The caller passes the instance folder whenever shadow copies are on: loading the original in place would
    // lock it on Windows, the failure shadow copies exist to prevent.
    CONJURE_ASSERT(
      !desc.shadowCopyBinaries || !shadowDirectory.empty(),
      "open_module_binary: shadow copies are on but no instance folder was given for '{}'",
      manifest.name
    );

    opened_binary opened = {};
    std::filesystem::path pathToOpen = binaryPath;
    if (!shadowDirectory.empty()) {
        CONJURE_TRY_ASSIGN(pathToOpen, shadow_copy_binary(binaryPath, shadowDirectory, manifest.name, copyIndex));
        opened.loadedPath = pathToOpen;
    }

    // The loader refuses a long classic path (native_path.h), so such a path is opened in the
    // extended-length form, and a failure names the classic form and says how long the path is.
    std::error_code ignored = {};
    const std::filesystem::path absolutePath = std::filesystem::absolute(pathToOpen, ignored);
    const std::filesystem::path extendedPath = core::native_path(absolutePath);
    result<dynamic_library> loaded = dynamic_library::load(extendedPath);
    if (!loaded.has_value()) {
        remove_shadow_copy(opened.loadedPath);
        return core::make_error(
          module_error::BINARY_LOAD_FAILED,
          "module '{}': {}{}",
          manifest.name,
          with_classic_path(loaded.get_error().message(), extendedPath, absolutePath),
          path_length_note(extendedPath, absolutePath)
        );
    }
    opened.library = std::move(loaded).value();

    const auto describe = opened.library.symbol_as<conjure_module_describe_fn>(CONJURE_MODULE_DESCRIBE_SYMBOL);
    opened.entry = opened.library.symbol_as<conjure_module_entry_fn>(CONJURE_MODULE_ENTRY_SYMBOL);
    if (describe == nullptr || opened.entry == nullptr) {
        const std::string_view missing =
          describe == nullptr ? CONJURE_MODULE_DESCRIBE_SYMBOL : CONJURE_MODULE_ENTRY_SYMBOL;
        opened.library.unload();
        remove_shadow_copy(opened.loadedPath);
        return core::make_error(
          module_error::ENTRY_SYMBOL_MISSING,
          "module '{}': '{}' does not export {} (is it built with CONJURE_DECLARE_MODULE?)",
          manifest.name,
          path_text(binaryPath),
          missing
        );
    }

    // describe() is a static-data getter: the only module code that runs before the check.
    const conjure_module_info *info = describe();
    if (info == nullptr) {
        opened.library.unload();
        remove_shadow_copy(opened.loadedPath);
        return core::make_error(
          module_error::ABI_MISMATCH,
          "module '{}': conjure_module_describe returned null",
          manifest.name
        );
    }

    const result<void> compared = compare_abi(info->abi, host_abi_signature());
    if (!compared.has_value()) {
        opened.library.unload();
        remove_shadow_copy(opened.loadedPath);
        return core::make_error(
          module_error::ABI_MISMATCH,
          "module '{}': {}",
          manifest.name,
          compared.get_error().message()
        );
    }

    // Copied before the binary is closed: the name points into the module's own image.
    const std::string binaryName = info->name == nullptr ? std::string() : std::string(info->name);
    if (binaryName != manifest.name) {
        opened.library.unload();
        remove_shadow_copy(opened.loadedPath);
        return core::make_error(
          module_error::NAME_MISMATCH,
          "module '{}': the binary describes itself as '{}'",
          manifest.name,
          binaryName
        );
    }

    return opened;
}
