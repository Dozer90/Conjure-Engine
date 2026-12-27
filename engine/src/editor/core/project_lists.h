#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/project.h"

#include <array>
#include <bitset>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {

    /// A group's raw fields travel with it when a preceding sibling is removed.
    struct sound_group_row {
        std::string name = {};
        std::string parent = {};
        f32 gain = 1.0f;
        core::json::document source = core::json::document::object();

        [[nodiscard]] bool operator==(const sound_group_row &) const = default;
    };

    /// Project lists are edited by slot. Only sound groups are addressed by name in scene files.
    struct project_lists {
        std::vector<std::string> objects = {};
        std::vector<std::string> collisions = {"default"};
        std::bitset<32> retired = {};
        std::array<std::bitset<32>, 32> ignored = {};
        std::vector<sound_group_row> groups = {};

        [[nodiscard]] static core::result<project_lists> read(const engine::project_description &description);
        [[nodiscard]] core::result<void> validate() const;
        [[nodiscard]] core::json::document patch(const project_lists &before) const;
        [[nodiscard]] bool operator==(const project_lists &) const = default;
        [[nodiscard]] bool contact(usize a, usize b) const;
        void set_contact(usize a, usize b, bool enabled);
        [[nodiscard]] std::string collision_label(usize slot) const;
        [[nodiscard]] std::string sound_label(std::string_view name) const;
        void rename_group(usize index, const std::string &name);
        void remove_group(usize index);
    };
}
