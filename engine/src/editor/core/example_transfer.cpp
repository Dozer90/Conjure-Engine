#include "editor/core/example_store.h"

#include "editor/core/commands/command_support.h"

#include <array>
#include <format>

namespace conjure::editor::examples {
    namespace {
        using support::io_error;

        bool allowed(std::string_view url) {
            if (url.size() > 8192 || !url.starts_with("https://")) {
                return false;
            }
            for (const char c : url) {
                if (c < '!' || c > '~' || c == '\\') {
                    return false;
                }
            }
            url.remove_prefix(8);
            return url.starts_with("github.com/") || url.starts_with("release-assets.githubusercontent.com/") ||
              url.starts_with("objects.githubusercontent.com/") ||
              url.starts_with("github-releases.githubusercontent.com/");
        }

        core::result<void> local(
          const std::filesystem::path &engine,
          const definition &pack,
          receiver &output
        ) {
            core::vfs::native_file_system files(engine / "examples", true);
            CONJURE_TRY_ASSIGN(auto file, files.open_read(archive_name(pack)));
            if (file->size() != output.limit) {
                return io_error("The local example is the wrong size.");
            }
            std::array<char, 32768> buffer = {};
            while (output.data.size() < output.limit && !output.stop.stop_requested()) {
                CONJURE_TRY_ASSIGN(const auto n, file->read_at(
                  output.data.size(), std::as_writable_bytes(std::span(buffer))
                ));
                if (!n || !output.append({buffer.data(), n})) {
                    return io_error("Could not read the local example.");
                }
            }
            return core::status::success();
        }
    }


    core::result<void> transfer(
      const std::filesystem::path &engine,
      const definition &pack,
      const source &fetch,
      receiver &output
    ) {
        if (output.stop.stop_requested()) {
            return io_error("Download cancelled.");
        }
        output.limit = pack.entry.bytes;
        output.data.reserve(static_cast<usize>(output.limit));
        if (pack.tag.empty()) {
            if (!local(engine, pack, output).has_value()) {
                return io_error("Cannot read the local example. Reinstall the editor.");
            }
        } else {
            std::string url = std::format(
              "https://github.com/Dozer90/Conjure-Engine/releases/download/{}/{}", pack.tag, archive_name(pack)
            );
            for (u32 redirects = 0;; ++redirects) {
                if (redirects > 4 || !allowed(url)) {
                    return io_error("Unexpected example download address.");
                }
                if (output.stop.stop_requested() || !fetch) {
                    return io_error("Download cancelled.");
                }
                auto reply = fetch(url, output);
                if (output.overflow) {
                    return io_error("The download is larger than expected.");
                }
                if (!reply.has_value()) {
                    return io_error("Download interrupted. Check your connection.");
                }
                const auto code = reply.value().code;
                if (code == 200) {
                    break;
                }
                if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) {
                    return io_error("The example is unavailable on GitHub.");
                }
                output.data.clear();
                output.received.store(0, std::memory_order_relaxed);
                url = std::move(reply.value().location);
            }
        }
        if (output.overflow || output.data.size() != output.limit) {
            return io_error("The download is the wrong size.");
        }
        return core::status::success();
    }
}
