#include "ui/input_router.h"

#include <type_traits>
#include <variant>

namespace conjure::ui::detail {

    const hit_entry *hit_list::topmost_at(math::vec2 point) const noexcept {
        for (auto entry = mEntries.rbegin(); entry != mEntries.rend(); ++entry) {
            // Half open, as pixels are: the right and the lower edge are already the next element's, or a bar's.
            const math::rect &rect = entry->rect;
            if (point.x >= rect.min.x && point.y >= rect.min.y && point.x < rect.max.x && point.y < rect.max.y) {
                return &*entry;
            }
        }
        return nullptr;
    }

    route_outcome input_router::route(const platform::event &event) noexcept {
        route_outcome outcome = {};
        std::visit(
          [this, &outcome](const auto &concrete) {
              using event_type = std::decay_t<decltype(concrete)>;
              if constexpr (std::is_same_v<event_type, platform::mouse_move_event>) {
                  mPointer = concrete.position;
                  mPointerInside = true;
              } else if constexpr (std::is_same_v<event_type, platform::cursor_enter_event>) {
                  mPointerInside = concrete.entered;
              } else if constexpr (std::is_same_v<event_type, platform::focus_event>) {
                  if (!concrete.focused) {
                      cancel_press();
                  }
              } else if constexpr (std::is_same_v<event_type, platform::mouse_button_event>) {
                  if (concrete.button != platform::mouse_button::LEFT) {
                      return;
                  }
                  if (concrete.action == platform::button_action::PRESS) {
                      mPressed = target_at_pointer();
                      outcome.consumed = mPressed.is_valid();
                  } else if (concrete.action == platform::button_action::RELEASE) {
                      if (mPressed.is_valid() && target_at_pointer() == mPressed) {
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

    bool input_router::captures_pointer() const noexcept {
        return target_at_pointer().is_valid();
    }

    element_handle input_router::target_at_pointer() const noexcept {
        if (!mPointerInside) {
            return {};
        }
        const hit_entry *hit = mHits.topmost_at(mPointer);
        return hit != nullptr ? hit->target : element_handle{};
    }
}
