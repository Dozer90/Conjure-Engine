#pragma once

#include "conjure/assets/asset_types.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <format>
#include <span>
#include <string>
#include <vector>

// How the Console and a refused export show a dependency cycle: the files of the loop, each naming the next. The
// database finds the members of a cycle, and this the way round for one of them.

namespace conjure::assets::detail {

    /// <summary>
    /// The shortest way from 'id' back to itself: 'id', then each asset the one before it names. Empty when there is
    /// none. 'namedBy' gives a list of the assets that an asset names; it may leave out those in no cycle, which spares
    /// the walk.
    /// </summary>
    template <typename named_by_function>
    [[nodiscard]] std::vector<asset_id> shortest_loop(const asset_id &id, const named_by_function &namedBy) {
        struct step {
            asset_id asset = {};
            usize previous = 0;     // the step that led here; the first one leads to itself
        };
        std::vector<step> steps = {step{id, 0}};
        core::flat_hash_map<asset_id, bool> seen = {};
        for (usize next = 0; next < steps.size(); ++next) {
            for (const asset_id &dependency : namedBy(steps[next].asset)) {
                if (dependency == id) {
                    std::vector<asset_id> loop = {};
                    for (usize at = next; at != 0; at = steps[at].previous) {
                        loop.push_back(steps[at].asset);
                    }
                    loop.push_back(id);
                    std::reverse(loop.begin(), loop.end());
                    return loop;
                }
                if (seen.try_emplace(dependency, true).second) {
                    steps.push_back(step{dependency, next});
                }
            }
        }
        return {};
    }

    /// <summary>
    /// A loop for a person to read: "'assets://a.font.json' -> 'assets://b.font.json' -> 'assets://a.font.json'". Of
    /// a long one, the first ten and how many more there are. Empty for an empty loop. 'nameOf' gives the text for an
    /// asset, its path.
    /// </summary>
    template <typename name_function>
    [[nodiscard]] std::string loop_text(std::span<const asset_id> loop, const name_function &nameOf) {
        constexpr usize MAX_NAMED = 10;
        std::string text = {};
        for (const asset_id &id : loop.first(std::min(loop.size(), MAX_NAMED))) {
            text += std::format("'{}' -> ", nameOf(id));
        }
        if (loop.size() > MAX_NAMED) {
            text += std::format("({} more) -> ", loop.size() - MAX_NAMED);
        }
        return loop.empty() ? text : std::format("{}'{}'", text, nameOf(loop.front()));
    }
}
