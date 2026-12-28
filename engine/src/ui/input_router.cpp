#include "ui/input_router.h"

#include <optional>
#include <type_traits>
#include <variant>

namespace conjure::ui::detail {

    const hit_entry *hit_list::topmost_at(math::vec2 point) const noexcept {
        // A rectangle's last pixels end at its maximum, where what lies beside it begins.
        const auto covers = [point](const math::rect &rect) {
            return point.x >= rect.min.x && point.x < rect.max.x && point.y >= rect.min.y && point.y < rect.max.y;
        };
        for (auto entry = mEntries.rbegin(); entry != mEntries.rend(); ++entry) {
            if (!covers(entry->rect)) {
                continue;
            }
            const std::optional<hit_shape> &shape = entry->shape;
            if (!shape.has_value() || shape->rect.contains(shape->fromSurface.apply(point))) {
                return &*entry;
            }
        }
        return nullptr;
    }

    void pointer_state::observe(const platform::event &event) noexcept {
        if (const auto *move = platform::event_as<platform::mouse_move_event>(event)) {
            position = move->position;
            inside = true;
        } else if (const auto *enter = platform::event_as<platform::cursor_enter_event>(event)) {
            inside = enter->entered;
        }
    }

    route_outcome input_router::route(const platform::event &event, const pointer_state &pointer) noexcept {
        route_outcome outcome = {};
        std::visit(
          [this, &outcome, &pointer](const auto &concrete) {
              using event_type = std::decay_t<decltype(concrete)>;
              if constexpr (std::is_same_v<event_type, platform::focus_event>) {
                  if (!concrete.focused) {
                      cancel_press();
                  }
              } else if constexpr (std::is_same_v<event_type, platform::mouse_button_event>) {
                  if (concrete.button != platform::mouse_button::LEFT) {
                      return;
                  }
                  if (concrete.action == platform::button_action::PRESS) {
                      mPressed = target_at(pointer);
                      outcome.consumed = mPressed.is_valid();
                  } else if (concrete.action == platform::button_action::RELEASE) {
                      if (mPressed.is_valid() && target_at(pointer) == mPressed) {
                          outcome.clicked = mPressed;
                      }
                      mPressed = {};
                  }
              }
          },
          event
        );
        return outcome;
    }

    void input_router::forget_lost_press() noexcept {
        if (!mPressed.is_valid()) {
            return;
        }
        for (const hit_entry &entry : mHits.entries()) {
            if (entry.target == mPressed) {
                return;
            }
        }
        cancel_press();
    }

    bool input_router::captures_pointer(const pointer_state &pointer) const noexcept {
        return target_at(pointer).is_valid();
    }

    element_handle input_router::target_at(const pointer_state &pointer) const noexcept {
        if (!pointer.inside) {
            return {};
        }
        const hit_entry *hit = mHits.topmost_at(pointer.position);
        return hit != nullptr ? hit->target : element_handle{};
    }
}
