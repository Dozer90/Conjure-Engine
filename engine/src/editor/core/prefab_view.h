#pragma once

#include "editor/core/prefab_follow.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/scene_assets.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/transform_system.h"

#include <memory>
#include <string>
#include <string_view>

namespace conjure::editor {
    class command_registry;
    class editor_context;

    // A token alone cannot protect work parked across a save, a reload, or an Undo.
    struct prefab_address {
        assets::asset_id id = {};
        u64 token = 0;
        u64 revision = 0;
        bool operator==(const prefab_address &) const = default;
    };

    // A snapshot of the source, independent of both the level and the copy that led here. Release the
    // world before its asset handles. Nothing from this document ever enters the level's history.
    struct prefab_view {
        assets::asset_id id = {};
        u64 token = 0;
        core::uuid clipboardId = core::uuid::generate();
        std::shared_ptr<held_objects> transfer = {};
        std::string name = {};
        std::string path = {};
        std::string previousTitle = {};
        bool fromModel = false;
        bool writable = false;
        bool dirty = false;
        bool humanEdits = false;
        bool agent = false;   // only during dispatch to this document, including batch children
        bool conflict = false;
        bool separate = false;       // a recovery whose base no longer matches
        std::string sourcePath = {};
        u64 databaseRevision = 0;
        u64 revision = 0;
        scene::prefab_draft draft = {};
        draft_watch watch = {};
        std::shared_ptr<const scene::scene_text> text = {};
        scene_assets assets = {};
        ecs::world world;
        scene::scene scene;
        scene::transform_system transforms;
        ecs::scheduler scheduler;
        editor_camera camera = {};
        f32 aspect = editor_context::DEFAULT_VIEWPORT_ASPECT;
        u32 height = 720;
        f32 scale = 1.0f;
        editor_context::view_mode mode = editor_context::view_mode::THREE_D;
        editor_context::shading_mode shading = editor_context::shading_mode::LIT;
        editor_context::debug_draw_flags flags = {};
        editor_user_settings options = {};
        selection_set selection = {};
        core::event_subscription bound = {};
        event_broadcaster events = {};
        undo_stack history = {};
        command_dispatcher commands;
        ecs::entity root = {};
        ecs::entity selected = {};
        core::uuid openChild = {};

        explicit prefab_view(editor_context &context);
        ~prefab_view();
        prefab_view(const prefab_view &) = delete;
        prefab_view &operator=(const prefab_view &) = delete;

        [[nodiscard]] prefab_address address() const { return {id, token, revision}; }
        [[nodiscard]] core::json::document describe() const;
        [[nodiscard]] bool agent_can_replay(bool undo, u64 count) const;
        void mark_saved();
        void locate(editor_context &context, const std::string &file);
        [[nodiscard]] bool can_edit(editor_context &context) const;
        void update_mark();
        void refresh();
        void focus(ecs::entity entity);
    };

    // Only the local command or panel in this scope sees the private document. Check the address
    // before entering, including when an import or a dialog has delayed the action.
    class prefab_target {
        private:
            editor_context *mContext = nullptr;
            bool mWasDirty = false;
            u64 mHistory = 0;
            u64 mRevision = 0;
        public:
            // During an inner Apply, only the source transaction belongs to the parked project.
            // Rejoin runs synchronously and the outer target resumes before its reply is delivered.
            class project_scope {
                private:
                    editor_context &mOwner;
                    prefab_view *mDraft;
                    bool mAgent = false;

                public:
                    explicit project_scope(editor_context &context) :
                        mOwner(context), mDraft(context.mEditingPrefab), mAgent(mDraft && mDraft->agent) {
                        mOwner.mEditingPrefab = nullptr;
                    }
                    ~project_scope() {
                        mOwner.mEditingPrefab = mDraft;
                        if (mDraft) {
                            mDraft->agent = mAgent;
                        }
                    }
                    project_scope(const project_scope &) = delete;
                    project_scope &operator=(const project_scope &) = delete;
            };

            prefab_target(editor_context &context, const prefab_address &address, bool agent = false);
            ~prefab_target();
            prefab_target(const prefab_target &) = delete;
            prefab_target &operator=(const prefab_target &) = delete;
            [[nodiscard]] explicit operator bool() const { return mContext != nullptr; }
    };

    namespace support {
        [[nodiscard]] bool draft_command(std::string_view name);
        [[nodiscard]] core::result<void> save_view(
          editor_context &context,
          const prefab_address &address,
          std::string_view saveAs = {},
          u32 clientId = 0
        );
        [[nodiscard]] core::result<std::shared_ptr<prefab_view>> prepare_view(
          editor_context &context,
          scene::prefab_draft draft,
          const std::string &path
        );

        // Apply the same boundary before deferring an incoming request and at the point of dispatch.
        [[nodiscard]] bool blocked_in_prefab(
          const command_registry &registry,
          std::string_view name,
          const core::json::value &args
        );
    }
}
