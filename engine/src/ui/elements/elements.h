#pragma once

#include "conjure/ui/handles.h"
#include "conjure/ui/providers.h"
#include "conjure/ui/value.h"
#include "ui/model/program.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The run-time elements of one instance (docs/design/19_ui_system.md 6.1, 11.1, 11.5): one element per node of the
// document's program, holding the properties bindings write at 4.2 and the rectangle layout gives it at 4.7. Each
// element kind's measure and paint live beside it in elements/<kind>.cpp; layout.h and paint.h walk the tree.
//
//   detail::element_tree tree(instance, document.program());
//   CONJURE_TRY(tree.apply(binding.node, binding.property, value));     // 4.2: marks what the change needs
//   if (tree.needs_layout(surface, scale)) { layout_tree(tree, frame, services); }
//
// A measure is kept until its text, image, scale or family changes. A family that finishes loading or reloads, or an
// image provider installed or replaced, changes what a measure reads without a write: the engine then calls
// invalidate_content() on every tree, and layout measures again.

namespace conjure::text {
    class font_family;
    class layout_cache;
}

namespace conjure::ui::detail {

    /// <summary>
    /// Resolves the family a text node draws with (19 12.8): its own, else the context's default. Main thread.
    /// </summary>
    class font_source {
        public:
            font_source();
            virtual ~font_source();

            font_source(const font_source &) = delete;
            font_source &operator=(const font_source &) = delete;

        public:
            /// <summary>
            /// The family 'family' names (null: the default family), or nullptr when none resolves; the text then
            /// draws with the tofu family. A family still loading is the asset system's fallback, the tofu family.
            /// </summary>
            [[nodiscard]] virtual const text::font_family *find_family(assets::asset_id family) const noexcept = 0;
    };

    /// <summary>
    /// The family 'family' resolves to through 'fonts', or the tofu family (also for a null 'fonts').
    /// </summary>
    [[nodiscard]] const text::font_family &resolve_family(const font_source *fonts, assets::asset_id family) noexcept;

    /// <summary>
    /// What measuring text needs: the layout cache paint shares and the font source.
    /// </summary>
    struct text_services {
        text::layout_cache *layouts = nullptr;
        const font_source *fonts = nullptr;
    };

    /// <summary>
    /// One node's run-time state: the properties a binding may change, seeded from the node, and its last layout.
    /// </summary>
    struct element {
        std::string text = {};                              // label
        math::rect rect = {};                               // the last layout, surface pixels, unsnapped
        math::vec4 colour = math::vec4(0.0f);               // linear RGBA: box fill, image tint, label text
        math::vec2 content = math::vec2(0.0f);              // the measured content in pixels, while contentValid
        assets::asset_id image = {};                        // image
        assets::asset_id font = {};                         // label; null for the default family
        u64 measuredFamily = 0;                             // label: the identity of the family content is measured in
        f32 anchorEndX = 1.0f;                              // a STRETCH axis's end, as bound
        f32 anchorEndY = 1.0f;
        node_type type = node_type::PANEL;
        bool visible = true;
        bool enabled = true;
        bool contentValid = false;
    };

    /// <summary>
    /// The elements of one instance, in the program's pre-order (index = node index; 0 is the root). Authored nodes
    /// live as long as the tree, so an element handle is its node index with generation 1. Not copyable; movable.
    /// </summary>
    class element_tree {
        private:
            std::shared_ptr<const ui_program> mProgram = nullptr;
            std::vector<element> mElements = {};
            math::rect mLaidOutSurface = {};
            instance_handle mInstance = {};
            f32 mLaidOutScale = 0.0f;
            bool mLayoutDirty = true;
            bool mPaintDirty = true;
            bool mAwaitingImages = false;                   // a FIT image had no metrics at the last layout

        public:
            /// <summary>
            /// The elements of 'program' for 'instance', every property at its node's value. A null program has no
            /// elements.
            /// </summary>
            element_tree(instance_handle instance, std::shared_ptr<const ui_program> program);
            ~element_tree();

            element_tree(const element_tree &) = delete;
            element_tree &operator=(const element_tree &) = delete;
            element_tree(element_tree &&) noexcept;
            element_tree &operator=(element_tree &&) noexcept;

        public:
            [[nodiscard]] instance_handle instance() const noexcept {
                return mInstance;
            }

            [[nodiscard]] const ui_program *program() const noexcept {
                return mProgram.get();
            }

            [[nodiscard]] std::span<element> elements() noexcept {
                return mElements;
            }

            [[nodiscard]] std::span<const element> elements() const noexcept {
                return mElements;
            }

            /// <summary>
            /// Sets a node property (4.2) from a value of its kind; an equal value changes nothing. A text, image or
            /// placement change marks layout, any change marks paint. A node outside the tree, a property the node's
            /// type lacks, an anchor end of an axis that does not stretch or a value of another kind asserts (a
            /// decoded program's bindings never write one) and returns INVALID_ARGUMENT.
            /// </summary>
            [[nodiscard]] core::result<void> apply(u16 node, node_property property, const value_view &value);

            /// <summary>
            /// The handle of a node's element (19 6.1).
            /// </summary>
            [[nodiscard]] element_handle handle_of(u16 node) const noexcept;

            /// <summary>
            /// The node of an element handle. Fails with ELEMENT_NOT_ALIVE for a handle of another instance or one
            /// this tree never issued.
            /// </summary>
            [[nodiscard]] core::result<u16> node_of(element_handle handle) const;

            /// <summary>
            /// Drops every measure and marks layout. The engine calls it when a family finishes loading or reloads,
            /// and when the image provider is installed or replaced: a measure may be stale with no property changed.
            /// </summary>
            void invalidate_content() noexcept;

            /// <summary>
            /// True when layout must run: a change marked it, the surface or scale moved since the last layout, or
            /// a FIT image is waiting for its metrics.
            /// </summary>
            [[nodiscard]] bool needs_layout(const math::rect &surface, f32 scale) const noexcept;

            /// <summary>
            /// True when something changed since the last paint.
            /// </summary>
            [[nodiscard]] bool needs_paint() const noexcept {
                return mPaintDirty;
            }

            /// <summary>
            /// The scale of the last layout; 0 before the first. Content measured at another scale is stale.
            /// </summary>
            [[nodiscard]] f32 laid_out_scale() const noexcept {
                return mLaidOutScale;
            }

            /// <summary>
            /// Layout records the surface and scale it ran at, and whether a FIT image waits; it marks paint.
            /// </summary>
            void finish_layout(const math::rect &surface, f32 scale, bool awaitingImages) noexcept;

            /// <summary>
            /// Paint clears the paint mark.
            /// </summary>
            void finish_paint() noexcept {
                mPaintDirty = false;
            }
    };

    /// <summary>
    /// A label's text size in pixels at a context scale.
    /// </summary>
    [[nodiscard]] f32 label_size_px(const program_node &node, f32 scale) noexcept;

    /// <summary>
    /// A label's measured text box in pixels on one line (12.4) in 'family', the family it resolves to; zero when
    /// the text cannot be laid out.
    /// </summary>
    [[nodiscard]] math::vec2 measure_label(
      const element &label,
      const program_node &node,
      f32 scale,
      text::layout_cache *layouts,
      const text::font_family &family
    );

    /// <summary>
    /// An image's content in pixels: its texture's size times the scale (11.2); zero with no image or no provider,
    /// and nothing while the provider does not know the image yet.
    /// </summary>
    [[nodiscard]] std::optional<math::vec2> measure_image(
      const element &image,
      const image_metrics_provider *images,
      f32 scale
    ) noexcept;

    /// <summary>
    /// True when a pointer press on the element runs its control (14.2): a button shown and enabled, its ancestors
    /// included ('shown' and 'enabled' are inherited, D41).
    /// </summary>
    [[nodiscard]] bool button_takes_pointer(const element &button, bool shown, bool enabled) noexcept;
}
