#pragma once

#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include "conjure/core/error.h"
#include "conjure/core/types.h"

#include <array>
#include <string>
#include <string_view>

// Per-file diagnostics shared by the reader and writer. A merge can repeat the same problem on thousands
// of parts. Keep the first example of each kind, and give the person opening the file a place to look.
namespace conjure::scene::nested {

    enum class warning : u8 {
        UNKNOWN_KEY,
        MERGED,
        OWN_PART,
        INSTANCE_FIELD,
        REMOVED_KEYS,
        REPEATED_REFERENCE,
        COUNT
    };

    struct file_check {
        std::string_view fileName = {};
        std::string part = "header";
        std::array<bool, static_cast<usize>(warning::COUNT)> warned = {};

        /// <summary>Names the file, part, and invalid field.</summary>
        [[nodiscard]] core::error bad(std::string_view field, std::string_view reason) const;

        /// <summary>Reports the first example of each problem this file can survive.</summary>
        void warn(warning kind, std::string_view field, std::string_view reason);
    };
}
