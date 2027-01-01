#pragma once

#include "conjure/editor/protocol/protocol_message.h"

#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    inline constexpr std::string_view SINGLE_OBJECT_HINT = "Select one object to use this action.";
    inline constexpr std::string_view SCRIPT_SECTION = "conjure.scripting.script_component";

    [[nodiscard]] bool entity_level_component(const scene::scene &scene, ecs::component_id id) noexcept;

    // A single row may have several representations (for example, angles and the raw quaternion).
    // The drawer chooses the comparison and the patch together, in the units on screen.
    struct inspector_difference {
        bool mixed = false;
        bool missing = false;
        std::optional<std::string> form = {};       // the one the axes and the memories were worked out for
        std::optional<u8> axes = {};
        std::optional<i64> flags = {};
        std::optional<bool> visible = {};
    };

    // What an object's own row knows beyond its value: the angles typed for a rotation, of which many give the same
    // one, and the hue and saturation a grey or black no longer holds.
    struct inspector_memory {
        std::optional<math::quat> rotation = {};    // the one the angles gave: they count while it stands
        std::array<f32, 3> degrees = {};            // as short as the row shows them
        std::array<f32, 3> values = {};             // with every digit
        f32 hue = 0.0f;
        f32 saturation = 0.0f;
    };

    struct inspector_write {
        std::string path = {};
        std::string pointer = {};
        core::json::document value = {};
        std::function<bool(core::json::document &, inspector_memory &)> patch = {};
        // A list with an item added, taken out, or moved. 'value' was made of the list on screen, so an object whose
        // list is another one by now would lose its own items to it.
        bool madeOfShown = false;
    };

    struct inspector_draft {
        std::string path = {};
        core::json::document value = {};
        u64 frame = 0;
        std::optional<std::array<f32, 4>> pickerStart = {};
    };

    struct inspector_values {
        struct list_picture {
            core::json::document items = {};
            u64 version = 0;
        };

        std::map<std::string, list_picture, std::less<>> lists = {};
        std::vector<core::json::document> samples = {};
        std::vector<core::uuid> objects = {};       // whose samples they are
        usize primary = 0;                          // the last selected one's sample
        usize base = 0;                             // how long the part of a pointer is that leads to the samples: 0
                                                    // for a component, "/scripts/1/fields" for a script's fields
        std::map<std::string, inspector_difference, std::less<>> fields = {};
        std::map<std::string, std::vector<inspector_memory>, std::less<>> memories = {};    // in the samples' order,
                                                                                            // until others are selected
        std::vector<inspector_write> writes = {};
        inspector_draft draft = {};

        // What a sample holds at the pointer of a row.
        [[nodiscard]] core::json::value stored(usize object, std::string_view pointer) const;
        [[nodiscard]] inspector_difference &difference(std::string_view pointer);
        // Whether the row at the pointer is for every object. 'shows' is asked about each sample, once until the values
        // are read anew.
        template <typename Shows>
        [[nodiscard]] bool shown_by_all(std::string_view pointer, const Shows &shows) {
            auto &visible = difference(pointer).visible;
            if (!visible.has_value()) {
                visible = std::ranges::all_of(samples, shows);
            }
            return *visible;
        }
        // A field without memories gives an empty one, and keeps none.
        [[nodiscard]] inspector_memory memory(std::string_view pointer, usize object) const;
        void replace(std::string_view path, std::string_view pointer, const core::json::document &value);
    };

    // A script the selected objects share: the same class, and the same turn among an object's scripts of that class,
    // the first with the first. It stands at another place on each object, and the game can move it. So no place is
    // kept here, where the last object's could be taken for all: script_index looks it up on the object it is for.
    struct script_key {
        u64 hash = 0;
        usize turn = 0;     // 0 for the first of its class on the object

        [[nodiscard]] bool operator==(const script_key &) const noexcept = default;
    };

    void remove_play_scripts(
      editor_context &context,
      const script_key &script,
      std::span<const core::uuid> objects,
      std::span<const u64> expected = {}
    );

    // The rows of a shared script as the last selected object drew them, and how they were edited.
    struct script_edit {
        script_key script = {};
        core::json::document shown = {};    // before the edit
        std::string resetField = {};        // the field whose own value should be removed in Edit
    };

    // One Inspector's selection. Handles are checked as well as guids, including on a return from Play.
    class inspector_selection {
        private:
            struct target {
                core::uuid guid = {};
                ecs::entity entity = {};

                [[nodiscard]] bool operator==(const target &) const noexcept = default;
            };

            struct section {
                usize count = 0;
                usize enabled = 0;
                bool wasCommon = false;
                inspector_values values = {};
            };

            struct script_group {
                script_key key = {};
                std::string name = {};      // the class's, where an object stores it
                usize count = 0;
                usize enabled = 0;
                usize running = 0;
                std::vector<u64> identities = {};     // exact attachments in target order while common
                usize place = 0;            // on the last selected object, for the order of the sections alone
                bool wasCommon = false;
                bool followsCode = false;   // the samples have the code's values where an object holds none
                std::map<std::string, u32, std::less<>> kinds = {};     // of the class's fields, with the samples
                inspector_values values = {};
            };

            core::event_subscription mSubscription = {};
            const editor_context *mOwner = nullptr;
            scene_moment mMoment = {};
            u64 mRevision = 0;
            u64 mStructure = 0;
            u64 mSimulation = 0;        // the game's frame in which all values were last compared
            u64 mClasses = 0;       // of the scripts: a build loads without a new revision of the scene
            // What the samples of the scripts were read at. Most revisions of the scene leave them as they are.
            u64 mScriptValues = 0;
            u64 mScriptStructure = 0;
            bool mStale = true;
            core::uuid mPrimary = {};
            ecs::component_mask mShared = {};
            std::vector<target> mTargets = {};
            std::vector<target> mResolved = {};
            std::map<u16, section> mSections = {};
            std::vector<script_group> mScripts = {};
            usize mEnabled = 0;
            bool mMixedLayer = false;
            bool mPrefab = false;
            std::string mOmitted = {};
            std::string mNames = {};

        public:
            // Increment the id scope only when a gesture must end. Simulation changes refresh the
            // values without taking the active field away from someone editing during Play.
            [[nodiscard]] bool prepare(editor_context &context, u64 &scope);
            [[nodiscard]] core::uuid primary() const noexcept { return mPrimary; }
            [[nodiscard]] usize size() const noexcept { return mTargets.size(); }
            [[nodiscard]] bool common(ecs::component_id id) const;
            [[nodiscard]] bool ready(editor_context &context, ecs::component_id id = {}) const;
            [[nodiscard]] bool partly_enabled(ecs::component_id id = {}) const;
            [[nodiscard]] bool mixed_layer() const noexcept { return mMixedLayer; }
            [[nodiscard]] bool has_prefab() const noexcept { return mPrefab; }      // the root of an instance
            // Objects inside an instance count too: they hold only a link.
            [[nodiscard]] bool any_sprite(editor_context &context) const;
            [[nodiscard]] bool any_in_prefab(const scene::scene &scene) const;
            [[nodiscard]] std::string_view omitted() const noexcept { return mOmitted; }
            // Of the components among them. omitted_names has the scripts as well: a script's title changes with its
            // file, without anything in the scene, so it is worked out when it is asked for, on hover.
            [[nodiscard]] std::string_view names() const noexcept { return mNames; }
            [[nodiscard]] std::string omitted_names(editor_context &context) const;

            [[nodiscard]] inspector_values *read(editor_context &context, ecs::component_id id);
            void apply(editor_context &context, ecs::component_id id);
            void set_layer(editor_context &context, u8 layer);
            void set_enabled(editor_context &context, bool enabled, ecs::component_id id = {});
            void remove(editor_context &context, ecs::component_id id);

            // The scripts every selected object has, in the last one's order.
            [[nodiscard]] std::vector<script_key> scripts() const;
            [[nodiscard]] bool partly_enabled(const script_key &script) const;
            // During Play. False as soon as one object's does not run, which then lists its own values alone.
            [[nodiscard]] bool runs_on_all(const script_key &script) const;
            // The place of the script among those the object has now; nullopt when it has it no longer.
            [[nodiscard]] std::optional<usize> script_index(
              editor_context &context,
              const core::uuid &object,
              const script_key &script
            ) const;
            // 'base' is how long the pointer to the script's fields is (inspector_values::base).
            [[nodiscard]] inspector_values *read_script(editor_context &context, const script_key &script, usize base);
            // True when the edit changed an object and is in the history.
            [[nodiscard]] bool apply_script(editor_context &context, const script_edit &edit);
            void set_script_enabled(editor_context &context, bool enabled, const script_key &script);
            void remove_script(editor_context &context, const script_key &script);

        private:
            void count_scripts(editor_context &context, u64 &scope);
            // False once a build that loaded has taken the field of the held edit away, or given it another type.
            [[nodiscard]] static bool keeps_draft(editor_context &context, const script_group &group);
            [[nodiscard]] script_group *group_of(const script_key &script);
            // The targets still stand and hold scripts. Other than ready() it lets a write of this frame pass: what
            // it guards looks at each object again and trusts no sample.
            [[nodiscard]] bool scripts_present(editor_context &context) const;
            [[nodiscard]] bool present(editor_context &context, ecs::component_id id) const;
    };
}
