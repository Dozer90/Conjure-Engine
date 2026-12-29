#pragma once

#include "conjure/ui/context.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/layout_axis.h"
#include "conjure/ui/providers.h"
#include "conjure/ui/value.h"
#include "ui/model/program.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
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
    /// The family 'family' resolves to through 'fonts', or the tofu family (also for a null 'fonts').
    /// </summary>
    [[nodiscard]] const text::font_family &resolve_family(const font_provider *fonts, assets::asset_id family) noexcept;

    /// <summary>
    /// What measuring text needs: the layout cache paint shares and the font provider.
    /// </summary>
    struct text_services {
        text::layout_cache *layouts = nullptr;
        const font_provider *fonts = nullptr;
    };

    /// <summary>
    /// One node's run-time state: the properties a binding may change, seeded from the node, and its last layout.
    /// </summary>
    struct element {
        std::string text = {};                              // label
        math::rect rect = {};                               // the last layout, surface pixels, unsnapped, before any
                                                            // render transform
        math::rect inner = {};                              // rect less the padding: where children anchor, and what a
                                                            // label's text and an image fill
        math::vec4 colour = math::vec4(0.0f);               // linear RGBA: box fill, image tint, label text
        math::vec2 content = math::vec2(0.0f);              // the text's or the image's pixels, while contentValid
        math::vec2 measure = math::vec2(0.0f);              // the size the element asks for where 'measured'
        assets::asset_id image = {};                        // image
        assets::asset_id font = {};                         // label; null for the default family
        u64 measuredFamily = 0;                             // label: the identity of the family content is measured in
        f32 anchorX = 0.0f;                                 // a POINT axis's anchor or a STRETCH axis's start, as bound
        f32 anchorY = 0.0f;
        f32 anchorEndX = 1.0f;                              // a STRETCH axis's end, as bound
        f32 anchorEndY = 1.0f;
        f32 opacity = 1.0f;                                 // 0 to 1
        f32 splitRatio = 0.5f;                              // split: the first pane's share, 0 to 1
        node_type type = node_type::PANEL;
        bool visible = true;
        bool enabled = true;
        f32 sliderValue = 0.0f;
        u16 sliderSource = PROGRAM_NONE;
        u8 editedBy = PLAYER_ANY;
        bool readOnly = false;
        bool selected = false;
        bool boundOpacity = false;
        bool boundFill = false;
        bool contentValid = false;
        std::array<bool, 2> measured = {};                  // on x and y: its size, or an ancestor's, is its content's
    };

    /// <summary>
    /// What layout works in while it places one container's children. Its room is taken once, for the container with
    /// the most children, so a layout allocates nothing.
    /// </summary>
    struct layout_scratch {
        std::vector<u16> children = {};
        std::vector<axis_item> items = {};
        std::vector<axis_span> spans = {};
    };

    /// <summary>
    /// The elements of one instance, in the program's pre-order (index = node index; 0 is the root). Authored nodes
    /// live as long as the tree, so an element handle is its node index with generation 1. Not copyable; movable.
    /// </summary>
    class element_tree {
        private:
            std::shared_ptr<const ui_program> mProgram = nullptr;
            std::vector<element> mElements = {};
            layout_scratch mScratch = {};
            math::rect mLaidOutSurface = {};
            math::rect mLaidOutRoot = {};                   // the part of it the root stands in
            insets mLaidOutSafeArea = {};
            instance_handle mInstance = {};
            f32 mLaidOutScale = 0.0f;
            bool mLayoutDirty = true;
            bool mPaintDirty = true;
            bool mAwaitingImages = false;                   // an image had no metrics at the last layout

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
            /// <summary>
            /// The same resolved properties with independent measurements and placement for another surface.
            /// </summary>
            [[nodiscard]] element_tree copy_for_layout() const {
                element_tree copy(mInstance, mProgram);
                copy.mElements = mElements;
                copy.invalidate_content();
                return copy;
            }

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

            [[nodiscard]] layout_scratch &scratch() noexcept {
                return mScratch;
            }

            /// <summary>
            /// Sets a node property (4.2) from a value of its kind; an equal value changes nothing. A text, image or
            /// placement change marks layout, and so does showing or hiding an element whose parent's size or places
            /// follow it (a hidden one takes no space, 11.5); any change marks paint. A node outside the tree, a
            /// property the node's type lacks, an anchor of an axis placed the other way or a value of another kind
            /// asserts (a decoded program's bindings never write one) and returns INVALID_ARGUMENT. An opacity and a
            /// split's ratio are clamped to 0 and 1, a NaN to 0.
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
            /// True when layout must run: a change marked it, the surface, its safe area or the scale moved since the
            /// last layout, or an image is waiting for its metrics.
            /// </summary>
            [[nodiscard]] bool needs_layout(
              const math::rect &surface,
              f32 scale,
              const insets &safeArea = {}
            ) const noexcept;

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
            /// Where the root stood at the last layout: the surface, or the document's aspect frame in it (11.3), past
            /// which only full-bleed elements are drawn.
            /// </summary>
            [[nodiscard]] const math::rect &laid_out_root() const noexcept {
                return mLaidOutRoot;
            }

            /// <summary>
            /// Layout records the surface, the root's part of it, the scale and the safe area it ran at, and whether an
            /// image waits; it marks paint.
            /// </summary>
            void finish_layout(
              const math::rect &surface,
              const math::rect &root,
              f32 scale,
              const insets &safeArea,
              bool awaitingImages
            ) noexcept;

            /// <summary>
            /// Paint clears the paint mark.
            /// </summary>
            void finish_paint() noexcept {
                mPaintDirty = false;
            }

        private:
            // Whether the node's parent has a size or places its children by what they take.
            [[nodiscard]] bool parent_follows(u16 node) const noexcept;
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
