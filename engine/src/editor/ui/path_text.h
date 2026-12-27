#pragma once

#include "editor/ui/display_text.h"

#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"

#include "conjure/core/types.h"

#include <string>
#include <string_view>

// A path in a given width. Apart from display_text.h because it measures with the widget kit's fonts, and the editor's
// commands, which word things too, are built without the kit.

namespace conjure::editor::ui::display {

    /// <summary>
    /// A path shown in 'width' pixels of a role (as 'metrics' measures it) with the end that tells it apart kept: the
    /// path itself where it fits; else its head (up to its first separator after a name: "A:/", "/home/"), the
    /// ellipsis and as many of its last folders as fit ("A:/.../lane_a4/t/grid_sweeper"); else the ellipsis and its
    /// last name ("...\grid_sweeper"); else the ellipsis and as much of the end of that name as fits. "" when not even
    /// the ellipsis fits. '/' and '\' both separate.
    /// </summary>
    [[nodiscard]] inline std::string elide_path(
      std::string_view path,
      f32 width,
      kit::type_role role,
      const kit::text_metrics &metrics
    ) {
        const auto fits = [&](std::string_view text) {
            return metrics.measure(role, text).x <= width;
        };
        if (fits(path)) {
            return std::string(path);
        }
        const auto separator = [](char c) {
            return c == '/' || c == '\\';
        };
        // The head: through the first separator that follows a name.
        usize head = 0;
        for (usize index = 0; index < path.size(); ++index) {
            if (separator(path[index]) && index > 0 && !separator(path[index - 1])) {
                head = index + 1;
                break;
            }
        }
        std::string candidate = {};
        if (head > 0) {
            for (usize index = head; index < path.size(); ++index) {
                if (!separator(path[index])) {
                    continue;
                }
                candidate.assign(path.substr(0, head));
                candidate += ELLIPSIS;
                candidate += path.substr(index);
                if (fits(candidate)) {
                    return candidate;
                }
            }
        }
        usize last = path.size();
        while (last > 0 && !separator(path[last - 1])) {
            --last;
        }
        if (last > 0) {
            candidate.assign(ELLIPSIS);
            candidate += path.substr(last - 1);
            if (fits(candidate)) {
                return candidate;
            }
        }
        // The end of the last name, a character at a time.
        for (usize start = last; start < path.size(); ++start) {
            if ((static_cast<u8>(path[start]) & 0xC0u) == 0x80u) {
                continue;
            }
            candidate.assign(ELLIPSIS);
            candidate += path.substr(start);
            if (fits(candidate)) {
                return candidate;
            }
        }
        return fits(ELLIPSIS) ? std::string(ELLIPSIS) : std::string();
    }
}
