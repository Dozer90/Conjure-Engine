#include "ui/navigation.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>

namespace conjure::ui::detail {

    namespace {

        constexpr f32 FIRST_REPEAT = 0.40f;
        constexpr f32 NEXT_REPEAT = 0.08f;

        bool inside_scope(const ui_program &program, u16 node, u16 scope) noexcept {
            while (node != PROGRAM_NONE && node != scope) {
                node = program.nodes[node].parent;
            }
            return node == scope;
        }

        u16 first_stop(const ui_program &program, const std::vector<u16> &stops, u16 scope, u32 wanted) {
            u16 first = PROGRAM_NONE;
            for (const u16 stop : stops) {
                if (inside_scope(program, stop, scope)) {
                    if (program.nodes[stop].id == wanted) {
                        return stop;
                    }
                    if (first == PROGRAM_NONE) {
                        first = stop;
                    }
                }
            }
            return first;
        }

        // Edges decide eligibility. Intersecting bounds have zero forward gap, so a distant stop
        // cannot outrank a neighbour just because its bounding box clears ours.
        // Only a positive cross-axis overlap counts. Touching the corner of a cell is not being in its row.
        using stop_rank = std::tuple<f32, bool, f32>;

        std::optional<stop_rank> rank_stop(const math::rect &a, const math::rect &b, direction way, bool wrap) {
            const int along = way == direction::LEFT || way == direction::RIGHT ? 0 : 1;
            const int across = 1 - along;
            const bool forward = way == direction::DOWN || way == direction::RIGHT;
            const f32 gap = forward ? b.min[along] - a.max[along] : a.min[along] - b.max[along];
            const f32 reverse = forward ? a.min[along] - b.max[along] : b.min[along] - a.max[along];
            const f32 offset = std::max(b.min[across] - a.max[across], a.min[across] - b.max[across]);
            const bool overlaps = gap < -1.0f;
            if (wrap ? reverse < -1.0f : overlaps && (offset >= 0.0f || gap <= reverse)) {
                return std::nullopt;
            }
            const f32 score = (wrap ? gap : std::max(0.0f, gap)) + 2.0f * std::max(0.0f, offset);
            const f32 side = std::abs((b.min[across] - a.min[across]) + (b.max[across] - a.max[across]));
            return stop_rank{score, offset >= 0.0f, side};
        }
    }

    element_handle focus_map::current(const element_tree &tree, u8 player) const noexcept {
        const u16 node = players[player].stop;
        return node == PROGRAM_NONE ? element_handle{} : tree.handle_of(node);
    }

    void focus_map::focus(const element_tree &tree, u8 player, u16 node) {
        if (std::find(stops.begin(), stops.end(), node) == stops.end()) {
            return;
        }
        player_focus &seat = players[player];
        seat.stop = node;
        for (u16 at = node; at != PROGRAM_NONE; at = tree.program()->nodes[at].parent) {
            if (tree.program()->nodes[at].focusScope) {
                seat.memory[at] = node;
            }
        }
    }

    void focus_map::refresh(const element_tree &tree, const hit_list &hits, bool reset) {
        const ui_program &program = *tree.program();
        stops.clear();
        const auto elements = tree.elements();
        // Paint already applied clips, transforms and enabled/visible ancestors. A label on a control
        // also points at that control. Keep just the control, with its own clipped rectangle.
        bounds.resize(elements.size());
        const instance_handle instance = tree.handle_of(0).instance;
        for (const hit_entry &hit : hits.entries()) {
            if (!hit.target.is_valid() || hit.target != hit.element || hit.target.instance != instance) {
                continue;
            }
            const auto index = tree.node_of(hit.target);
            if (index.has_value() && program.nodes[index.value()].focusable) {
                stops.push_back(index.value());
                bounds[index.value()] = hit.rect;
            }
        }
        for (u8 player = 0; player < MAX_PLAYERS; ++player) {
            player_focus &seat = players[player];
            if (reset) {
                seat.memory.clear();
            }
            seat.memory.resize(elements.size(), PROGRAM_NONE);
            if (!reset && std::find(stops.begin(), stops.end(), seat.stop) != stops.end()) {
                continue;
            }
            u16 next = PROGRAM_NONE;
            if (!reset && seat.stop != PROGRAM_NONE) {
                for (u16 at = program.nodes[seat.stop].parent; at != PROGRAM_NONE; at = program.nodes[at].parent) {
                    const program_node &scope = program.nodes[at];
                    if (scope.focusScope) {
                        next = first_stop(program, stops, at, scope.focusDefault);
                        if (next != PROGRAM_NONE) {
                            break;
                        }
                    }
                }
            }
            seat.stop = PROGRAM_NONE;
            if (next == PROGRAM_NONE) {
                const u32 id = program.defaultFocus != 0 ? program.defaultFocus : program.nodes.front().focusDefault;
                next = first_stop(program, stops, 0, id);
            }
            focus(tree, player, next);
        }
    }

    void focus_map::move(const element_tree &tree, u8 player, direction way) {
        const player_focus &seat = players[player];
        const u16 start = seat.stop;
        if (start == PROGRAM_NONE || way == direction::NONE) {
            return;
        }
        const ui_program &program = *tree.program();
        const auto &nodes = program.nodes;
        const bool tab = way == direction::NEXT || way == direction::PREVIOUS;
        // Follow authored links through hidden or disabled nodes. A null link stops, a missing link
        // or cycle falls back to geometry. Keep the trap check below even for an explicit target.
        u32 target = tab ? 0 : nodes[start].nav[static_cast<usize>(way)];
        for (usize left = nodes.size(); target != 0 && target != ~0u; --left) {
            const auto found = std::find_if(nodes.begin(), nodes.end(), [target](const auto &node) {
                return node.id == target;
            });
            if (found == nodes.end() || left == 0) {
                target = 0;
                break;
            }
            const u16 index = static_cast<u16>(found - nodes.begin());
            if (std::find(stops.begin(), stops.end(), index) != stops.end()) {
                if (index == start) {
                    return;
                }
                break;
            }
            target = found->nav[static_cast<usize>(way)];
        }
        if (target == ~0u) {
            return;
        }
        u16 next = PROGRAM_NONE;
        for (u16 at = nodes[start].parent; at != PROGRAM_NONE; at = nodes[at].parent) {
            const program_node &scope = nodes[at];
            if (at != 0 && !scope.focusScope && !scope.wrapFocus) {
                continue;
            }
            const bool trapped = at == 0 || scope.trapFocus;
            const bool cycle = tab ? trapped : scope.wrapFocus;
            for (int pass = 0; pass < (cycle ? 2 : 1) && next == PROGRAM_NONE; ++pass) {
                std::optional<stop_rank> best = std::nullopt;
                for (const u16 stop : stops) {
                    if (stop == start || !inside_scope(program, stop, at)) {
                        continue;
                    }
                    if (target != 0) {
                        if (nodes[stop].id == target) {
                            focus(tree, player, stop);
                            return;
                        }
                        continue;
                    }
                    if (tab) {
                        const bool forward = way == direction::NEXT;
                        if ((stop > start) == (forward == (pass == 0))) {
                            next = stop;
                            if (forward) {
                                break;
                            }
                        }
                    } else {
                        const auto score = rank_stop(bounds[start], bounds[stop], way, pass != 0);
                        if (score && (!best || *score < *best)) {
                            next = stop;
                            best = score;
                        }
                    }
                }
            }
            if (next != PROGRAM_NONE || trapped) {
                break;
            }
        }
        if (next == PROGRAM_NONE) {
            return;
        }
        for (u16 at = nodes[next].parent; at != PROGRAM_NONE; at = nodes[at].parent) {
            const program_node &scope = nodes[at];
            if (scope.focusScope && !inside_scope(program, start, at)) {
                const u16 last = seat.memory[at];
                if (scope.lastFocus && std::find(stops.begin(), stops.end(), last) != stops.end()) {
                    next = last;
                } else {
                    next = first_stop(program, stops, at, scope.focusDefault);
                }
            }
        }
        focus(tree, player, next);
    }

    void navigation_input::cancel() noexcept {
        confirm = {};
        pad = direction::NONE;
        count = 0;
        pressed.reset();
        awaitCentre = std::hypot(stick.x, stick.y) > 0.35f;
        axis = direction::NONE;
        delay = 0.0f;
    }

    void navigation_input::hold(direction way, bool down) noexcept {
        if (way >= direction::NEXT) {
            return;
        }
        auto end = held.begin() + count;
        const auto found = std::find(held.begin(), end, way);
        if (found != end) {
            std::move(found + 1, end, found);
            --count;
        }
        if (down) {
            held[count++] = way;
        }
        const auto next = count == 0 ? direction::NONE : held[count - 1];
        if (pad != next) {
            pad = next;
            delay = FIRST_REPEAT;
        }
    }

    direction navigation_input::deflect() noexcept {
        const f32 radius = std::hypot(stick.x, stick.y);
        if (radius <= 0.35f) {
            awaitCentre = false;
            axis = direction::NONE;
            return direction::NONE;
        }
        if (awaitCentre || (axis == direction::NONE && radius < 0.50f)) {
            return direction::NONE;
        }
        const f32 x = std::abs(stick.x);
        const f32 y = std::abs(stick.y);
        bool horizontal = x >= y;
        if (axis == direction::LEFT || axis == direction::RIGHT) {
            horizontal = y < 1.2f * x;
        } else if (axis == direction::UP || axis == direction::DOWN) {
            horizontal = x >= 1.2f * y;
        }
        const direction next = horizontal
          ? (stick.x < 0.0f ? direction::LEFT : direction::RIGHT)
          : (stick.y < 0.0f ? direction::UP : direction::DOWN);
        if (axis == next) {
            return direction::NONE;
        }
        axis = next;
        delay = FIRST_REPEAT;
        return axis;
    }

    direction navigation_input::repeat(f32 seconds) noexcept {
        const direction current = pad != direction::NONE ? pad : axis;
        if (current == direction::NONE || seconds <= 0.0f) {
            return direction::NONE;
        }
        delay -= seconds;
        if (delay > 0.0f) {
            return direction::NONE;
        }
        delay = std::max(delay + NEXT_REPEAT, NEXT_REPEAT * 0.5f);
        return current;
    }

    direction key_direction(const platform::key_event &key) noexcept {
        using platform::key_modifier_flags;
        switch (key.keyCode) {
            case platform::key::UP:
            case platform::key::W:
                return direction::UP;
            case platform::key::DOWN:
            case platform::key::S:
                return direction::DOWN;
            case platform::key::LEFT:
            case platform::key::A:
                return direction::LEFT;
            case platform::key::RIGHT:
            case platform::key::D:
                return direction::RIGHT;
            case platform::key::TAB:
                return (key.modifiers & key_modifier_flags::SHIFT) != key_modifier_flags::NONE
                  ? direction::PREVIOUS : direction::NEXT;
            case platform::key::E:
                return direction::NEXT;
            case platform::key::Q:
                return direction::PREVIOUS;
            default:
                return direction::NONE;
        }
    }

    direction pad_direction(platform::gamepad_button button) noexcept {
        switch (button) {
            case platform::gamepad_button::DPAD_UP:
                return direction::UP;
            case platform::gamepad_button::DPAD_DOWN:
                return direction::DOWN;
            case platform::gamepad_button::DPAD_LEFT:
                return direction::LEFT;
            case platform::gamepad_button::DPAD_RIGHT:
                return direction::RIGHT;
            case platform::gamepad_button::RIGHT_BUMPER:
                return direction::NEXT;
            case platform::gamepad_button::LEFT_BUMPER:
                return direction::PREVIOUS;
            default:
                return direction::NONE;
        }
    }
}
