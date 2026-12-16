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
    // font_source

    font_source::font_source() = default;

    font_source::~font_source() = default;

    const text::font_family &resolve_family(const font_source *fonts, assets::asset_id family) noexcept {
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
            seeded.anchorEndX = node.x.anchorEnd;
            seeded.anchorEndY = node.y.anchorEnd;
        }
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
            case node_property::ANCHOR_END_X:
            case node_property::ANCHOR_END_Y: {
                const bool alongX = property == node_property::ANCHOR_END_X;
                const axis_placement &axis = alongX ? mProgram->nodes[node].x : mProgram->nodes[node].y;
                if (axis.placement != axis_placement::mode::STRETCH || value.kind() != value_kind::FLOAT) {
                    return element_tree_refused(node, property);
                }
                f32 &end = alongX ? target.anchorEndX : target.anchorEndY;
                changed = end != value.as_float();
                end = value.as_float();
                layout = changed;
                break;
            }
        }
        mLayoutDirty = mLayoutDirty || layout;
        mPaintDirty = mPaintDirty || changed;
        return {};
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

    bool element_tree::needs_layout(const math::rect &surface, f32 scale) const noexcept {
        return mLayoutDirty || mAwaitingImages || surface != mLaidOutSurface || scale != mLaidOutScale;
    }

    void element_tree::finish_layout(const math::rect &surface, f32 scale, bool awaitingImages) noexcept {
        mLaidOutSurface = surface;
        mLaidOutScale = scale;
        mAwaitingImages = awaitingImages;
        mLayoutDirty = false;
        mPaintDirty = true;
    }
}
