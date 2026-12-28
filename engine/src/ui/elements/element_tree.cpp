#include "ui/elements/elements.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/slot_map.h"
#include "conjure/core/error.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        // Authored nodes never leave their tree, so every element key is issued once, at generation 1.
        constexpr u32 ELEMENT_TREE_GENERATION = 1;

        f32 element_tree_unit(f32 value) noexcept {
            return value > 0.0f ? std::min(value, 1.0f) : 0.0f;
        }

        // Whether a node's size on an axis (0 for x) follows what it holds, so that its text, image and children are
        // measured there. 'above' says it of the parent.
        bool element_tree_measured(const ui_program &program, const program_node &node, usize axis, bool above) {
            using size_mode = axis_placement::size_mode;
            const axis_placement &placement = axis == 0 ? node.x : node.y;
            const container_layout around =
              node.parent != PROGRAM_NONE ? program.nodes[node.parent].container : container_layout{};
            if (!arranges_children(around.kind)) {
                // A stretched element has its parent's size, so what it holds counts only where that is measured; a
                // full-bleed one has the surface's.
                return placement.placement == axis_placement::mode::POINT ? placement.size == size_mode::FIT
                                                                          : above && !bleeds(program.nodes, node);
            }
            if (placement.size == size_mode::FIXED) {
                return false;
            }
            const container_axis which = axis == 0 ? container_axis::ROW : container_axis::COLUMN;
            if (runs_along_an_axis(around.kind) && running_axis(around) == which) {
                // Lines break by what the children hold, a FILL one too.
                return placement.size == size_mode::FIT || around.kind == container_kind::WRAP || above;
            }
            const bool tallest = around.kind == container_kind::WRAP ||
              (around.kind == container_kind::GRID && around.columns > 0);
            if (axis == 1 && tallest) {
                return true;        // a line or a row is as high as its tallest child
            }
            const child_align align = placement.align == child_align::INHERIT ? around.alignItems : placement.align;
            return above || (placement.size == size_mode::FIT && align != child_align::STRETCH);
        }

        core::error element_tree_refused(u16 node, node_property property) {
            CONJURE_ASSERT(false, "element {} cannot take property {}", node, static_cast<u32>(property));
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "element {} cannot take property {}",
              node,
              static_cast<u32>(property)
            );
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Font resolution

    const text::font_family &resolve_family(const font_provider *fonts, assets::asset_id family) noexcept {
        static const text::font_family tofu = {};
        if (fonts == nullptr) {
            return tofu;
        }
        const text::font_family *found = fonts->find_family(family);
        return found != nullptr ? *found : tofu;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    element_tree::element_tree(instance_handle instance, std::shared_ptr<const ui_program> program) :
        mProgram(std::move(program)),
        mInstance(instance) {
        if (mProgram == nullptr) {
            return;
        }
        mElements.resize(mProgram->nodes.size());
        for (usize index = 0; index < mElements.size(); ++index) {
            const program_node &node = mProgram->nodes[index];
            element &seeded = mElements[index];
            seeded.type = node.type;
            seeded.visible = node.visible;
            seeded.enabled = node.enabled;
            seeded.colour = math::vec4(node.colour[0], node.colour[1], node.colour[2], node.colour[3]);
            seeded.text = node.text;
            seeded.image = node.image.asset;
            seeded.font = node.font.asset;
            seeded.anchorX = node.x.anchor;
            seeded.anchorY = node.y.anchor;
            seeded.anchorEndX = node.x.anchorEnd;
            seeded.anchorEndY = node.y.anchorEnd;
            seeded.opacity = node.opacity;
            if (node.slider) {
                seeded.sliderValue = node.slider->value;
            }
            seeded.splitRatio = node.container.ratio;
            for (usize axis = 0; axis < seeded.measured.size(); ++axis) {
                const bool above = node.parent != PROGRAM_NONE && mElements[node.parent].measured[axis];
                seeded.measured[axis] = element_tree_measured(*mProgram, node, axis, above);
            }
        }
        for (const auto &binding : mProgram->bindings) {
            auto &control = mElements[binding.node];
            if (binding.property == node_property::COLOUR) {
                control.boundFill = true;
            } else if (binding.property == node_property::OPACITY) {
                control.boundOpacity = true;
            } else if (binding.property == node_property::VALUE) {
                control.sliderSource = binding.source;
                control.readOnly = !binding.twoWay;
            }
        }
        usize most = 0;
        for (const program_node &node : mProgram->nodes) {
            usize children = 0;
            for (u16 child = node.firstChild; child != PROGRAM_NONE; child = mProgram->nodes[child].nextSibling) {
                ++children;
            }
            most = std::max(most, children);
        }
        mScratch.children.reserve(most);
        mScratch.items.reserve(most);
        mScratch.spans.reserve(most);
    }

    element_tree::~element_tree() = default;

    element_tree::element_tree(element_tree &&) noexcept = default;

    element_tree &element_tree::operator=(element_tree &&) noexcept = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    core::result<void> element_tree::apply(u16 node, node_property property, const value_view &value) {
        if (node >= mElements.size()) {
            return element_tree_refused(node, property);
        }
        element &target = mElements[node];
        bool layout = false;
        bool changed = false;
        switch (property) {
            case node_property::VISIBLE:
                if (value.kind() != value_kind::BOOL) {
                    return element_tree_refused(node, property);
                }
                changed = target.visible != value.as_bool();
                target.visible = value.as_bool();
                layout = changed && parent_follows(node);
                break;
            case node_property::ENABLED:
                if (target.type != node_type::BUTTON || value.kind() != value_kind::BOOL) {
                    return element_tree_refused(node, property);
                }
                changed = target.enabled != value.as_bool();
                target.enabled = value.as_bool();
                break;
            case node_property::COLOUR:
                if (value.kind() != value_kind::COLOUR) {
                    return element_tree_refused(node, property);
                }
                changed = target.colour != value.as_colour();
                target.colour = value.as_colour();
                break;
            case node_property::LABEL_TEXT:
                if (target.type != node_type::LABEL || value.kind() != value_kind::STRING) {
                    return element_tree_refused(node, property);
                }
                changed = target.text != value.as_string();
                if (changed) {
                    target.text.assign(value.as_string());
                    target.contentValid = false;
                    layout = true;
                }
                break;
            case node_property::IMAGE:
                if (target.type != node_type::IMAGE || value.kind() != value_kind::ASSET) {
                    return element_tree_refused(node, property);
                }
                changed = target.image != value.as_asset();
                if (changed) {
                    target.image = value.as_asset();
                    target.contentValid = false;
                    layout = true;
                }
                break;
            case node_property::FONT:
                if (target.type != node_type::LABEL || value.kind() != value_kind::ASSET) {
                    return element_tree_refused(node, property);
                }
                changed = target.font != value.as_asset();
                if (changed) {
                    target.font = value.as_asset();
                    target.contentValid = false;
                    layout = true;
                }
                break;
            case node_property::ANCHOR_END_X:
            case node_property::ANCHOR_END_Y:
            case node_property::ANCHOR_START_X:
            case node_property::ANCHOR_START_Y:
            case node_property::ANCHOR_X:
            case node_property::ANCHOR_Y: {
                const bool end = property == node_property::ANCHOR_END_X || property == node_property::ANCHOR_END_Y;
                const bool point = property == node_property::ANCHOR_X || property == node_property::ANCHOR_Y;
                const bool alongX = property == node_property::ANCHOR_END_X ||
                  property == node_property::ANCHOR_START_X || property == node_property::ANCHOR_X;
                const axis_placement &axis = alongX ? mProgram->nodes[node].x : mProgram->nodes[node].y;
                const bool isPoint = axis.placement == axis_placement::mode::POINT;
                if (isPoint != point || value.kind() != value_kind::FLOAT) {
                    return element_tree_refused(node, property);
                }
                f32 &start = alongX ? target.anchorX : target.anchorY;
                f32 &bound = !end ? start : alongX ? target.anchorEndX : target.anchorEndY;
                changed = bound != element_tree_unit(value.as_float());
                bound = element_tree_unit(value.as_float());
                layout = changed;
                break;
            }
            case node_property::OPACITY:
                if (value.kind() != value_kind::FLOAT) {
                    return element_tree_refused(node, property);
                }
                changed = target.opacity != element_tree_unit(value.as_float());
                target.opacity = element_tree_unit(value.as_float());
                break;
            case node_property::VALUE: {
                const auto &spec = mProgram->nodes[node].slider;
                if (!spec || value.kind() != value_kind::FLOAT) {
                    return element_tree_refused(node, property);
                }
                const f32 level = spec->clamp(value.as_float());
                changed = target.sliderValue != level;
                target.sliderValue = level;
                break;
            }
            case node_property::SPLIT_RATIO:
                if (mProgram->nodes[node].container.kind != container_kind::SPLIT ||
                    value.kind() != value_kind::FLOAT) {
                    return element_tree_refused(node, property);
                }
                changed = target.splitRatio != element_tree_unit(value.as_float());
                target.splitRatio = element_tree_unit(value.as_float());
                layout = changed;
                break;
        }
        mLayoutDirty = mLayoutDirty || layout;
        mPaintDirty = mPaintDirty || changed;
        return {};
    }

    bool element_tree::parent_follows(u16 node) const noexcept {
        const u16 parent = mProgram->nodes[node].parent;
        if (parent == PROGRAM_NONE) {
            return false;
        }
        const std::array<bool, 2> &measured = mElements[parent].measured;
        return measured[0] || measured[1] || arranges_children(mProgram->nodes[parent].container.kind);
    }

    element_handle element_tree::handle_of(u16 node) const noexcept {
        CONJURE_ASSERT(node < mElements.size(), "element_tree::handle_of: node {} is outside the tree", node);
        return element_handle{mInstance, core::slot_key{node, ELEMENT_TREE_GENERATION}.to_u64()};
    }

    core::result<u16> element_tree::node_of(element_handle handle) const {
        const core::slot_key key = core::slot_key::from_u64(handle.element);
        if (handle.instance != mInstance || key.generation != ELEMENT_TREE_GENERATION ||
            key.index >= mElements.size()) {
            return core::make_error(ui_error::ELEMENT_NOT_ALIVE, "element {:#x} is not alive", handle.element);
        }
        return static_cast<u16>(key.index);
    }

    void element_tree::invalidate_content() noexcept {
        for (element &each : mElements) {
            each.contentValid = false;
        }
        mLayoutDirty = true;
    }

    bool element_tree::needs_layout(const math::rect &surface, f32 scale, const insets &safeArea) const noexcept {
        return mLayoutDirty || mAwaitingImages || surface != mLaidOutSurface || scale != mLaidOutScale ||
          safeArea != mLaidOutSafeArea;
    }

    void element_tree::finish_layout(
      const math::rect &surface,
      const math::rect &root,
      f32 scale,
      const insets &safeArea,
      bool awaitingImages
    ) noexcept {
        mLaidOutSafeArea = safeArea;
        mLaidOutSurface = surface;
        mLaidOutRoot = root;
        mLaidOutScale = scale;
        mAwaitingImages = awaitingImages;
        mLayoutDirty = false;
        mPaintDirty = true;
    }
}
