#pragma once

#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/reflection_path.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene.h"

#include <cstddef>
#include <ctime>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Shared helpers of the command implementations (engine/src/editor/core/commands/*.cpp): argument readers
// with INVALID_ARGS messages naming the path, math <-> JSON conversions, entity resolution that fills the
// invocation's error details, subtree capture and restore for inverses, and the registration entry points
// of every command group.

namespace conjure::editor::support {

    /*-----------------------------------------------------------------------*/
    // Errors

    [[nodiscard]] core::error invalid_args(std::string message);
    [[nodiscard]] core::error not_available(std::string message);
    [[nodiscard]] core::error io_error(std::string message);
    [[nodiscard]] core::error path_not_found(std::string message);
    [[nodiscard]] core::error internal(std::string message);

    /// <summary>
    /// Wraps a foreign error: classify_error for the code, the message kept.
    /// </summary>
    [[nodiscard]] core::error wrap(const core::error &failure);

    /// <summary>
    /// The error for a file or folder on disk that a command needs and cannot use, the one place that tells a
    /// missing path from an unreadable one (code sweep F656): PATH_NOT_FOUND when nothing exists at 'path',
    /// IO_ERROR when something does. 'reason' ends the IO_ERROR message ("not a regular file"); when the path
    /// cannot even be examined (a denied access) the system's own text is used instead.
    /// </summary>
    [[nodiscard]] core::error unusable_path(const std::filesystem::path &path, std::string_view reason = {});

    /// <summary>
    /// The error for a failed read through the virtual file system: PATH_NOT_FOUND when the failure is core
    /// NOT_FOUND (the file or its mount is missing), IO_ERROR for anything else. The message names 'path' and
    /// keeps the failure's text.
    /// </summary>
    [[nodiscard]] core::error read_failure(std::string_view path, const core::error &failure);

    /// <summary>
    /// Where the file of a registered asset is.
    /// </summary>
    enum class source_presence : u8 {
        THERE,          // something is at its path, or the path cannot be examined
        GONE,           // nothing is
        TAKEN           // the file is gone and another asset has its path now (asset_database::is_shadowed)
    };

    /// <summary>
    /// The one test, by the disk and not by the record's status, that asset.delete applies to tell a missing asset
    /// from one with a file, and the asset browser before it asks about one. It reads the disk: not for every frame.
    /// </summary>
    [[nodiscard]] source_presence presence_of(editor_context &context, const assets::asset_id &id);

    /// <summary>
    /// Whether the file of an asset, or of the asset it is a part of, is there. One that is gone uses no other asset,
    /// whatever its record still lists.
    /// </summary>
    [[nodiscard]] bool has_source(editor_context &context, const assets::asset_id &id);

    /// <summary>
    /// The on-disk path an argument names (docs/design/04_editor.md D24, code sweep F187). An absolute path is
    /// taken as it is. A relative one is joined to the root of the open project, never left to the editor's
    /// working directory, which a protocol client neither chose nor knows. Two cases stay as given: an empty
    /// text, so each command keeps its own answer for it, and any path while no project is open, which the
    /// operating system then resolves against the working directory. The join is lexical: nothing is looked
    /// up, ".." is kept, and the result may lie outside the project (a client has the user's reach, D24). On
    /// Windows a path that starts with a separator but names no drive is not absolute and lands on the
    /// project's drive.
    /// </summary>
    [[nodiscard]] std::filesystem::path project_relative_path(
      const editor_context &context,
      std::filesystem::path path
    );

    /// <summary>
    /// project_relative_path for the text of a string argument.
    /// </summary>
    [[nodiscard]] std::filesystem::path project_relative_path(const editor_context &context, std::string_view text);

    /// <summary>
    /// First unused leaf for this local second. The pipeline still reserves it exclusively.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> timecoded_export_directory(
      const std::filesystem::path &folder,
      std::string_view stem,
      const std::tm &local
    );

    /*-----------------------------------------------------------------------*/
    // Arguments

    [[nodiscard]] core::result<std::string_view> require_string(const core::json::value &args, std::string_view key);
    [[nodiscard]] std::string_view string_or(
      const core::json::value &args,
      std::string_view key,
      std::string_view fallback
    );
    [[nodiscard]] bool bool_or(const core::json::value &args, std::string_view key, bool fallback);
    [[nodiscard]] core::result<u32> u32_or(const core::json::value &args, std::string_view key, u32 fallback);

    /// <summary>
    /// The number at args[key], or the fallback when the key is absent; INVALID_ARGS for anything that is not a
    /// finite number within the f32 range (1e39 is refused rather than read as 0).
    /// </summary>
    [[nodiscard]] core::result<f32> f32_or(const core::json::value &args, std::string_view key, f32 fallback);

    /// <summary>
    /// [x, y, z] of finite numbers within the f32 range.
    /// </summary>
    [[nodiscard]] core::result<math::vec3> read_vec3(const core::json::value &value, std::string_view name);

    /// <summary>
    /// [x, y, z, w] as a quaternion or [pitch, yaw, roll] in degrees, every component a finite number within the
    /// f32 range.
    /// </summary>
    [[nodiscard]] core::result<math::quat> read_rotation(
      const core::json::value &value,
      std::string_view name,
      bool restoring = false
    );

    /// <summary>
    /// {position?, rotation?, scale?} over a base transform.
    /// </summary>
    [[nodiscard]] core::result<math::transform> read_transform(
      const core::json::value &value,
      std::string_view name,
      const math::transform &base,
      bool restoring = false
    );

    [[nodiscard]] core::json::document vec3_json(const math::vec3 &value);
    [[nodiscard]] core::json::document quat_json(const math::quat &value);
    [[nodiscard]] core::json::document transform_json(const math::transform &value);
    [[nodiscard]] core::json::document aabb_json(const math::aabb &value);
    [[nodiscard]] core::json::document string_array(std::span<const std::string> values);
    [[nodiscard]] core::json::document guid_array(std::span<const core::uuid> values);

    /*-----------------------------------------------------------------------*/
    // Entities

    /// <summary>
    /// entity_ref::resolve over the invocation's scene, filling errorDetails with the candidates.
    /// </summary>
    [[nodiscard]] core::result<ecs::entity> resolve_entity(
      command_invocation &invocation,
      const core::json::value &reference
    );

    /// <summary>
    /// INVALID_ARGS (naming 'argument') for an entity name a hierarchy path cannot address: the empty name, or one
    /// holding '/', the path separator. Identical sibling names stay allowed (an ambiguous path answers with
    /// details.candidates).
    /// </summary>
    [[nodiscard]] core::result<void> check_entity_name(std::string_view name, std::string_view argument);

    /// <summary>
    /// The guid of a live entity as a string (generated when missing).
    /// </summary>
    [[nodiscard]] core::result<std::string> guid_string(scene::scene &scene, ecs::entity entity);

    /// <summary>
    /// The guid of a possibly dead or null entity: "" when it has none.
    /// </summary>
    [[nodiscard]] std::string guid_or_empty(const scene::scene &scene, ecs::entity entity);

    /// <summary>
    /// {guid, name, path} of an entity.
    /// </summary>
    [[nodiscard]] core::json::document entity_summary(scene::scene &scene, ecs::entity entity);

    /// <summary>
    /// Saves archive identities and keeps plain reflected references in private inverses.
    /// </summary>
    [[nodiscard]] std::shared_ptr<entity_links> capture_links(
      editor_context &context,
      std::span<const ecs::entity> roots,
      std::span<command_inverse> archives,
      bool reverting = false
    );
    void remember_revert(editor_context &context, const std::shared_ptr<entity_links> &links, ecs::entity root);
    // A step brought the open scene to a text: 'gone' (with their guids) were destroyed for it and 'created' made.
    // The entities that went can be led to their successors from now on. With 'links' the step's record gets
    // them too (made when it is null): its Undo gives an entity that comes back the identity it had, and its Redo
    // the one this run made. Publish them with restore_links(links, false) once the step is through.
    void note_brought(
      editor_context &context,
      std::span<const core::uuid> guids,
      std::span<const ecs::entity> gone,
      std::span<const ecs::entity> created,
      std::shared_ptr<entity_links> *links
    );
    // The record of a step that took no entity away and made none yet. A step that brings the scene to a text
    // carries one from the start: its replay says what changed and not what is, so History keeps it as a pair of
    // its own, and a later step under the same key never stands in for it.
    [[nodiscard]] std::shared_ptr<entity_links> no_links();
    void remember_creation(editor_context &context, command_inverse &inverse);
    // Duplicate replays a private archive. Its members are creations, not former identities.
    void keep_replay_links(const scene::scene &scene, ecs::entity root, command_inverse &restore);
    void restore_links(editor_context &context, const std::shared_ptr<entity_links> &links, bool undo);
    // A step that takes 'roots' out of the open scene, or puts them back from an archive, in a scene that goes by
    // its text: the record keeps what the text says about them and which versions of their prefabs they show
    // (scene::said_about). Call it when the archive of the entities is taken: the two belong together. Nothing
    // for a scene from before version 2, and without a record.
    void carry_scene_text(
      editor_context &context,
      const std::shared_ptr<entity_links> &links,
      std::span<const ecs::entity> roots
    );
    // History is about to run a step with this record. Entities the record carries text for that are gone are
    // about to come back from their archive: the text says again what it said about them, and the copies in the
    // scene are led to the versions the entities show when they show others. restore_links lets all of them
    // follow to the prefabs of today once the step is through.
    void prepare_copies(editor_context &context, const std::shared_ptr<entity_links> &links);
    // Copies of prefabs came into the open scene below 'root', made from the prefabs as they are published now:
    // the scene's text records that version of every prefab it has none of. False when the scene shows another
    // version of one of them: the caller takes the entities out again, lets the scene follow, and puts them in
    // anew. Always true for a scene from before version 2.
    [[nodiscard]] bool admit_copies(editor_context &context, ecs::entity root);
    // True when a copy of 'prefab' made from 'tree' may be put into the open scene as it is: its text has no
    // other version of that prefab.
    [[nodiscard]] bool shows_version(
      editor_context &context,
      const assets::asset_id &prefab,
      const std::shared_ptr<const scene::joined_tree> &tree
    );
    void repair_links(editor_context &context);
    void freeze_links(editor_context &context, bool frozen, bool edited);
    [[nodiscard]] usize link_bytes(const std::shared_ptr<entity_links> &links) noexcept;
    // About what 'root' would take as JSON text, without writing that text (the measure History uses for a step).
    [[nodiscard]] usize json_bytes(const core::json::value &root);
    [[nodiscard]] usize history_bytes(const std::shared_ptr<link_history> &history) noexcept;

    /// <summary>
    /// No saved owner means an implicit v1 link. A dead explicit owner leaves a null guid instead.
    /// </summary>
    [[nodiscard]] std::optional<core::uuid> saved_prefab_owner(const scene::scene &scene, ecs::entity owner);

    /// <summary>
    /// A null entity keeps a v1 link implicit. No result means the link must be dropped.
    /// </summary>
    [[nodiscard]] std::optional<ecs::entity> restored_prefab_owner(
      const scene::scene &scene, ecs::entity member, std::optional<core::uuid> guid
    );

    /// <summary>
    /// The subtree in the prefab file format (guids kept), the payload of entity.restore.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> capture_subtree(const scene::scene &scene, ecs::entity root);

    /// <summary>
    /// The entity alone, without its children, in the prefab file format (guid kept): the entity.restore payload of
    /// a play-created entity that play-mode persist keeps (04_editor.md 3.13).
    /// </summary>
    [[nodiscard]] core::result<core::json::document> capture_entity(const scene::scene &scene, ecs::entity entity);

    /// <summary>
    /// Instantiates a capture_subtree() payload with its guids under 'parent' at 'index'.
    /// </summary>
    [[nodiscard]] core::result<ecs::entity> restore_subtree(
      scene::scene &scene,
      const core::json::value &archive,
      ecs::entity parent,
      u32 index
    );

    /// <summary>
    /// Keeps the entities none of whose ancestors are also in the list (outermost subtrees), in the order
    /// given, each once. Linear in the list times the hierarchy depth.
    /// </summary>
    [[nodiscard]] std::vector<ecs::entity> outermost(const scene::scene &scene, std::span<const ecs::entity> entities);

    /// <summary>
    /// The position of an entity among its siblings: the index in its parent's child list, or among the scene
    /// roots for a root. APPEND_CHILD when the entity is not in the tree.
    /// </summary>
    [[nodiscard]] u32 tree_position(const scene::scene &scene, ecs::entity entity) noexcept;

    /// <summary>
    /// An entity.restore request for the subtree, the inverse of destroying it, at its current tree_position().
    /// </summary>
    [[nodiscard]] core::result<command_inverse> restore_inverse(scene::scene &scene, ecs::entity root);

    /// <summary>
    /// restore_inverse() at a sibling position the caller already knows (a bulk destroy computes every root's
    /// position in one pass instead of one scene-roots scan per root).
    /// </summary>
    [[nodiscard]] core::result<command_inverse> restore_inverse(scene::scene &scene, ecs::entity root, u32 position);

    /// <summary>
    /// The world box of a subtree and where it came from.
    /// </summary>
    struct subtree_box {
        math::aabb bounds = {};
        bool fromRenderBounds = false;                      // false: the 1 m boxes around the members
    };

    /// <summary>
    /// The world bounds of a subtree: its render bounds when any member has them, otherwise the union of a 1 m
    /// box around every member's world position (so a parent without render bounds still covers its children).
    /// Invalid bounds for a dead entity.
    /// </summary>
    [[nodiscard]] subtree_box subtree_bounds_or_boxes(const scene::scene &scene, ecs::entity root);

    /// <summary>
    /// An editor.batch request of the given children.
    /// </summary>
    [[nodiscard]] core::json::document batch_args(std::span<const command_inverse> children, std::string_view label);

    /// <summary>
    /// Applies the sets of component.set_many as one edit, with its validation, rollback and inverse. A command
    /// that derives its own sets from the scene can use the same path without dispatching a nested batch.
    /// </summary>
    [[nodiscard]] core::result<command_outcome> set_component_values(
      command_invocation &invocation,
      const core::json::value &sets
    );

    /// <summary>
    /// Applies an entity.restore inverse made by restore_inverse() (rollback inside a handler, before any
    /// response leaves).
    /// </summary>
    [[nodiscard]] core::result<ecs::entity> apply_restore_inverse(scene::scene &scene, const command_inverse &inverse);

    /// <summary>
    /// How many overrides a prefab instance holds: what prefab.revert would put back from its asset
    /// (scene::prefab::diff), one for each entity added to or removed from the instance and one for each component
    /// that differs on an entity, the instance root's name, local transform and parent link left out (revert keeps
    /// them: they say where the instance is, not how it differs). The diff's errors (NOT_A_PREFAB_INSTANCE,
    /// PREFAB_NOT_LOADED) otherwise.
    /// </summary>
    [[nodiscard]] core::result<u32> prefab_override_count(const scene::scene &scene, ecs::entity root);

    /// <summary>
    /// Whether a step on a copy goes by the scene's text: the open scene has a text that names its parts, and is
    /// not being played (the text is the edited scene's). Until every scene has such a text (#395), the others
    /// keep the route they had.
    /// </summary>
    [[nodiscard]] bool steps_go_by_text(const editor_context &context);

    /// <summary>
    /// Whether the open scene has a text that names its parts and is being played. The text is the one of the scene
    /// of before Play, and no copy follows a prefab until Stop. An Apply writes its file all the same, and Stop
    /// gives the scene of before what it did to the text (rows_after_play).
    /// </summary>
    [[nodiscard]] bool plays_by_text(const editor_context &context);

    /// <summary>
    /// What differs between two texts of a scene, as the rows scene.restore_text takes: one for each entry, with
    /// the section it is in, its key there, and what it "was" and is "now".
    /// </summary>
    [[nodiscard]] core::result<core::json::document> scene_text_rows(std::string_view before, std::string_view after);

    /// <summary>
    /// The rows that take 'rows' back: each entry's "was" and "now" change places.
    /// </summary>
    [[nodiscard]] core::json::document turned_rows(const core::json::value &rows);

    /// <summary>
    /// What rows_after_play found beside the rows.
    /// </summary>
    struct play_fit {
        std::vector<core::uuid> handed = {};   // the own parts of the scene of before Play that the prefab takes
        u32 lost = 0;                           // parts the prefab took while playing and no longer has
    };

    /// <summary>
    /// The rows of an Apply that was made while the game played, fitted to the open scene, which is the one of
    /// before Play again: the rows that bring_scene_rows takes now. An entry the scene of before says as the game's
    /// scene said it becomes what the Apply left of it, so the copy follows its prefab there. One it says otherwise
    /// stays the copy's own change. A part of its own that the prefab took goes to the prefab, and what it had
    /// before Play stays as the copy's change on it. Two kinds of part stay the scene's own instead: one that hung
    /// outside that copy before Play (the game hung it in; the copy gets its own from the file), and one the
    /// published prefab no longer has (another program wrote the file since). Nothing is said about a copy that
    /// only the game had. 'found' says what was handed and what stayed. STALE_STATE when the two scenes cannot be
    /// compared.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> rows_after_play(
      editor_context &context,
      const core::json::value &rows,
      play_fit &found
    );

    /// <summary>
    /// Which version of each prefab a scene's text is joined with when the open scene is brought to it.
    /// </summary>
    enum class text_versions : u8 {
        SHOWN,      // the versions the open copies show: the step changes the scene, and no copy follows by it
        TODAY,      // the versions that are published now: the step changed a prefab's file as well
    };

    /// <summary>
    /// Puts 'rows' into the text the open scene has now and brings the scene to it. An entity whose part the text
    /// still names stays the same entity. STALE_STATE when an entry is not what its row says it was. When it fails
    /// the scene is as before, and 'command' names who asked in the ERROR about a scene that could not be put back.
    /// 'links' is the record of a step, as for capture_links. 'refusedAtOnce' is set when the rows were refused
    /// before anything of the scene was touched, as for a stale entry.
    /// </summary>
    [[nodiscard]] core::result<void> bring_scene_rows(
      editor_context &context,
      const core::json::value &rows,
      std::string_view command,
      std::shared_ptr<entity_links> *links = nullptr,
      text_versions versions = text_versions::SHOWN,
      bool *refusedAtOnce = nullptr
    );

    /// <summary>
    /// Whether a copy of 'prefab' can be taken apart now: the prefab reads. For a copy in the open scene it is
    /// enough that the scene shows it with its parts. Loads the prefab when it is not loaded.
    /// </summary>
    [[nodiscard]] bool prefab_can_be_unpacked(editor_context &context, const assets::asset_id &prefab, bool openScene);

    /// <summary>
    /// One copy a text names: the n-th of its "instances", or the part its n-th entry of "changes" makes a copy.
    /// </summary>
    struct text_copy {
        bool change = false;
        usize index = 0;
    };

    /// <summary>
    /// 'text' as the writer of texts that name their prefabs writes it, after each of 'copies' is taken apart in
    /// it as prefab.unpack takes a copy apart (scene::unpack_in_file). 'text' is a prefab's file or a scene's, or
    /// the open scene's own text ('openScene'), which is joined with the prefabs its copies show. STALE_STATE when
    /// 'copies' names an entry the text does not have, and the errors of an Unpack. 'name' is the file's.
    /// </summary>
    [[nodiscard]] core::result<std::string> nested_text_after(
      editor_context &context,
      const core::json::value &text,
      std::string_view name,
      std::span<const text_copy> copies,
      bool openScene
    );

    /// <summary>
    /// The number on the banner of the copy rooted at 'root' in the open scene: counted from the scene's text where
    /// steps go by it (scene::count_scene_changes), and as prefab_override_count(scene, root) elsewhere.
    /// </summary>
    [[nodiscard]] core::result<u32> prefab_override_count(editor_context &context, ecs::entity root);

    /*-----------------------------------------------------------------------*/
    // The open scene

    /// <summary>
    /// The guard of every command that replaces or closes the open scene (scene.new, scene.open, scene.close,
    /// project.open, project.close; code sweep F103, the owner's 'prompt' ruling of 2026-12-10): INVALID_ARGS "the
    /// scene has unsaved changes: save it or pass discard: true" while a scene is open with unsaved changes and
    /// args.discard is not true, or does not count (require_current_discard). A scene with no unsaved changes passes,
    /// the fresh untitled scene of a new session among them.
    /// </summary>
    [[nodiscard]] core::result<void> require_clean_or_discard(const command_invocation &invocation);

    /// <summary>
    /// Only project.open, project.close, and editor.quit abandon a project's waiting import settings.
    /// </summary>
    [[nodiscard]] core::result<void> require_applied_imports_or_discard(const command_invocation &invocation);

    /// <summary>
    /// A write, including a history or scene change without a MUTATES flag, must wait for a person's drag.
    /// </summary>
    [[nodiscard]] bool waits_for_drag(const command_descriptor &descriptor) noexcept;

    /// <summary>
    /// Split other clients' groups for the person. A program must wait until no active group remains.
    /// </summary>
    [[nodiscard]] core::result<void> require_no_transaction(
      const command_invocation &invocation,
      std::string_view command
    );

    /// <summary>
    /// A failing history step or batch child tells its caller whether all files are back where they
    /// started (details.unchanged). A standalone client request needs no rollback report.
    /// </summary>
    void tell_history(command_invocation &invocation, bool unchanged);

    /// <summary>
    /// Refuses, INVALID_ARGS, to discard changes that were made while the request waited for an export or the imports
    /// (command_invocation::mayDiscard): whoever sent it did not know of them.
    /// </summary>
    [[nodiscard]] core::result<void> require_current_discard(const command_invocation &invocation);

    /*-----------------------------------------------------------------------*/
    // Component paths

    /// <summary>
    /// A property path resolved the way component.set resolves it: the parsed path (its first segment folded into
    /// the type name when that was written in full), the component it names, the reference inside the component
    /// and the component's registered name.
    /// </summary>
    struct resolved_path {
        reflection_path path = {};
        ecs::component_id component = {};
        field_ref reference = {};
        std::string typeName = "";
    };

    /// <summary>
    /// A type name written in full is several path segments: the longest leading run that names a registered
    /// component wins ("conjure.renderer.sprite.size"), and the path's first segments are folded into it. An
    /// invalid id, and no change, when none does.
    /// </summary>
    [[nodiscard]] ecs::component_id qualified_component(const ecs::component_registry &registry, reflection_path &path);

    /// <summary>
    /// The path rules of component.set, shared by every command that names a property (component.*, play.persist):
    /// INVALID_ARGS for a malformed path, the component resolved from its full registered name first, then an alias,
    /// a short name or a unique suffix (TYPE_NOT_FOUND, or INVALID_ARGS with outDetails.candidates when ambiguous),
    /// then PATH_NOT_FOUND naming the first field segment the component's reflection does not have. An unreflected
    /// component (the script component) accepts any field segments: only its JSON can prove they exist.
    /// </summary>
    [[nodiscard]] core::result<resolved_path> resolve_path(
      editor_context &context,
      std::string_view pathText,
      core::json::document *outDetails = nullptr
    );

    /// <summary>
    /// resolve_path() for a command: the candidates of an ambiguous type name go to the invocation's errorDetails.
    /// </summary>
    [[nodiscard]] core::result<resolved_path> resolve_path(command_invocation &invocation, std::string_view pathText);

    /// <summary>
    /// True for a member of a script entry that is the state of a running script, not a value: the script runtime's
    /// "started" (OnStart was attempted) and "created" (OnCreate returned this session) flags.
    /// </summary>
    [[nodiscard]] bool is_script_runtime_state(std::string_view key) noexcept;

    /// <summary>
    /// Removes the script runtime's state (is_script_runtime_state) from every script of a script component's JSON;
    /// the JSON of any other component ('component' is the registered name) is left as it is. The flags are the state
    /// of a running script, absent from a play snapshot's form, and written back while editing they would make the
    /// next play session skip the script's OnStart and run OnReload in place of OnCreate (play-mode persist,
    /// 04_editor.md 3.13).
    /// </summary>
    void strip_script_runtime_state(std::string_view component, core::json::document &value);

    /*-----------------------------------------------------------------------*/
    // Assets

    /// <summary>
    /// The relative part of an asset path in canonical spelling (forward slashes, no "." or resolvable ".."
    /// segments). INVALID_ARGS when it leaves its mount ("..", "../x", an absolute path) or names the mount root
    /// itself: the file system below would otherwise write next to project.json or outside the project. 'text' is
    /// the spelling the messages quote.
    /// </summary>
    [[nodiscard]] core::result<std::string> contained_relative_path(
      std::string_view text,
      const assets::asset_path_parts &parts
    );

    /// <summary>
    /// An asset path as a client may write it: a path with no scheme is relative to assets://, a leading separator
    /// and backslashes included ("/ui\hud.ui.json" -> "assets://ui/hud.ui.json"). Lookups use this spelling.
    /// </summary>
    [[nodiscard]] std::string normalise_asset_path(std::string_view text);

    /// <summary>
    /// Looks up an asset by uuid or by a path, relative to assets:// unless qualified.
    /// </summary>
    [[nodiscard]] core::result<assets::asset_id> resolve_asset(assets::asset_database &database, std::string_view text);

    /// <summary>
    /// normalise_asset_path() for a path a command writes or registers: the relative part is canonical and must stay
    /// inside its mount (contained_relative_path).
    /// </summary>
    [[nodiscard]] core::result<std::string> checked_asset_path(std::string_view text);

    /// <summary>
    /// Which existing names a command may reuse. Only source files can have a sidecar.
    /// </summary>
    enum class asset_write_target : u8 {
        SOURCE,
        NEW_SOURCE,
        NEW_FOLDER
    };

    /// <summary>
    /// Whether 'text' is a prefab or a scene that names the prefabs inside it (a text of today).
    /// </summary>
    [[nodiscard]] bool names_its_prefabs(std::string_view text);

    /// <summary>
    /// The net below every route that writes a prefab's file: INVALID_ARGS when 'text' is a prefab file from before
    /// prefabs stayed connected and the file at 'filePath' names the prefabs inside it. Written over it, the file
    /// would lose those names, the ids its parts had before, and the changes that wait in it. Success for any
    /// other file or text. The message names the file by 'assetPath' and what would replace it by 'replacement'
    /// ("the file you're importing"). A step of history does not ask: it puts back what stood there.
    /// </summary>
    [[nodiscard]] core::result<void> keep_prefab_names(
      core::vfs::file_system &files,
      std::string_view filePath,
      std::string_view assetPath,
      std::string_view text,
      std::string_view replacement
    );

    /// <summary>
    /// Checks a validated path for a writable mount and updates it to the spelling of the entries already on
    /// disk. A new asset must have both its names free. Save and import have their own replacement rules.
    /// </summary>
    [[nodiscard]] core::result<void> prepare_asset_write(
      editor_context &context,
      std::string &path,
      asset_write_target target = asset_write_target::SOURCE
    );

    /// <summary>
    /// Adds a scene file that was just written to the asset database and imports it. A problem is only logged: the
    /// file itself is saved.
    /// </summary>
    void register_scene_file(editor_context &context, std::string_view path);

    /// <summary>
    /// File replay never regenerates prefab ids. Restore the corresponding scene markers by entity guid,
    /// including the links that belonged to nested instances before Create.
    /// </summary>
    struct prefab_history {
        struct link_change {
            core::uuid entity = {};
            std::optional<core::uuid> before = std::nullopt;
            core::uuid after = {};
            std::optional<core::uuid> beforeOwner = std::nullopt;
            std::optional<core::uuid> afterOwner = std::nullopt;
        };

        core::uuid root = {};
        assets::asset_id asset = {};
        std::optional<assets::asset_id> previous = std::nullopt;
        std::vector<link_change> links = {};
        // Create in a scene whose text names its parts: what the step changed in that text (scene_text_rows).
        // The scene is brought to the rows, and no marker is written by hand.
        std::shared_ptr<const core::json::document> rows = nullptr;
        usize rowsBytes = 0;    // what the rows take, for undo's room: they hold every part the prefab took
        bool create = false;
        bool duringPlay = false;

        [[nodiscard]] core::result<void> check_apply(editor_context &context) const;
        bool restore(editor_context &context, bool undo) const;
    };

    /// <summary>
    /// A copy may create its sibling. In place only a verified sibling can change. A request for a
    /// new prefab must always find a free name, even if the model already has a generated prefab.
    /// </summary>
    enum class model_prefab_action : u8 {
        COPY,
        RENEW,
        CREATE
    };

    /// <summary>
    /// A bounded list for a model import warning, even when a whole branch goes away.
    /// </summary>
    struct model_part_names {
        usize count = 0;
        std::vector<std::string> first = {};

        void add(std::string_view name, const core::uuid &id) {
            ++count;
            if (first.size() < 5) {
                first.emplace_back(name.empty() ? id.to_string() : std::string(name));
            }
        }
    };

    /// <summary>
    /// A staged replacement. The previous bytes let the writer reject a change during conversion.
    /// </summary>
    struct model_prefab_write {
        std::string path = "";
        std::string text = "";
        std::string meta = "";
        std::optional<std::vector<std::byte>> previous = std::nullopt;
        std::optional<std::vector<std::byte>> previousMeta = std::nullopt;
        usize conflicts = 0;
        model_part_names lost = {};
        model_part_names moved = {};
    };

    /// <summary>
    /// Only regular files and free names are safe. Refuse dangling links and special entries before reading.
    /// </summary>
    [[nodiscard]] core::result<bool> model_path_blocked(editor_context &context, std::string_view path);

    [[nodiscard]] std::string model_prefab_path(std::string_view modelPath);

    /// <summary>Fit only omitted values when adding a collider to a mesh object, before recording the edit.</summary>
    [[nodiscard]] core::result<void> fit_model_collider(
      editor_context &context,
      ecs::entity entity,
      std::string_view type,
      core::json::document &value
    );

    /// <summary>
    /// Find a placed model's sibling or its one custom prefab by the two stamped identities.
    /// Edits and moves do not break this association. No match means the drop can try prefab.create.
    /// </summary>
    [[nodiscard]] core::result<std::optional<assets::asset_id>> find_model_prefab(
      editor_context &context,
      const assets::asset_database &database,
      const assets::asset_id &model
    );

    /// <summary>
    /// Return no write when a renewal has no generated sibling or nothing changed. An error leaves
    /// the model intact and gives the caller a reason to display alongside the destination path.
    /// </summary>
    [[nodiscard]] core::result<std::optional<model_prefab_write>> prepare_model_prefab(
      editor_context &context,
      assets::asset_database &database,
      const assets::asset_record &model,
      std::string_view modelPath,
      std::string path,
      model_prefab_action action
    );

    /// <summary>
    /// Verify the next file of a UI creation or model pair. A previously removed model member may
    /// have nothing left to undo. Other batches dispatch normally.
    /// </summary>
    [[nodiscard]] core::result<std::optional<file_history_step>> batch_history_member(
      editor_context &context,
      file_history_step files,
      usize index
    );

    /// <summary>
    /// Create a new prefab asset from a cooked model without touching the open scene.
    /// </summary>
    [[nodiscard]] core::result<command_outcome> create_model_prefab(
      command_invocation &invocation,
      std::string path
    );

    /// <summary>
    /// Notes the source at the asset path 'path' as written by the editor with the contents 'written'
    /// (undo_payload_store::note_placed). For each write that history can undo, right after it: what another program
    /// writes while the file is imported is not the editor's.
    /// </summary>
    void note_asset_write(editor_context &context, std::string_view path, std::span<const std::byte> written);

    /// <summary>
    /// Record both versions of a file. A command that writes several files checks all of them together.
    /// </summary>
    void guard_asset_write(
      editor_context &context,
      command_inverse &inverse,
      const assets::asset_id &id,
      std::string_view path,
      std::string_view written,
      std::optional<std::string_view> previous = std::nullopt,
      std::unique_ptr<prefab_history> prefab = {}
    );

    void guard_native_file(
      command_inverse &inverse,
      const std::filesystem::path &file,
      std::string_view written,
      std::optional<std::string_view> previous = std::nullopt,
      bool removal = false,
      bool restoreProject = true
    );

    /// <summary>
    /// Undoing a script deletion may create the project template only when the step removed it.
    /// </summary>
    [[nodiscard]] bool restores_script_project(file_history_step files);

    /// <summary>
    /// Keep the original deletion step in sync with the project file it actually removed on redo.
    /// </summary>
    void note_script_project_removal(const std::shared_ptr<asset_edit> &edit, bool removed);

    /// <summary>Folder records retained once by the inverse and its replay.</summary>
    [[nodiscard]] usize folder_memory(const std::shared_ptr<asset_edit> &edit) noexcept;

    /// <summary>
    /// Lets go of the older files a model's prefab converted and that 'inverse' holds for its Undo, with one
    /// WARN: Undo leaves them converted from then on. For a step that does not fit undo's room with them. False,
    /// with nothing done, when the record holds none.
    /// </summary>
    bool drop_held_files(command_inverse &inverse);

    /// <summary>
    /// Whether a redo of 'entry', which has just been undone, would miss a file: the undo could not keep one that the
    /// step had brought (undo_payload_store.h), or it was gone by then.
    /// </summary>
    [[nodiscard]] bool lacks_redo_files(const undo_entry &entry);

    /// <summary>
    /// A coalesced drag keeps the first inverse and the final replay. They must still guard the same file.
    /// </summary>
    void name_file_edit(const std::shared_ptr<asset_edit> &edit, std::string_view command);
    [[nodiscard]] bool merge_file_edits(const command_request &first, command_request &next);

    /// <summary>
    /// Lets the undo files of a change that is kept without an undo record be deleted: the request allowed that.
    /// </summary>
    void expire_undo_files(const command_outcome &outcome) noexcept;

    /// <summary>
    /// A refusal shared by the Assets panel and asset.delete_folder, before interpreting a sub-asset separator.
    /// </summary>
    [[nodiscard]] std::string folder_delete_restriction(editor_context &context, std::string_view path);

    /// <summary>
    /// Whether an undo or redo left the files of 'edit' as they were, because something else had changed them.
    /// </summary>
    [[nodiscard]] bool was_left_alone(const std::shared_ptr<asset_edit> &edit);

    /// <summary>
    /// Takes out of 'entry', which was undone, the deletions whose restore something else in the place still blocks:
    /// they are in effect, and hold the only copies of their files. An entry without requests when there are none.
    /// </summary>
    [[nodiscard]] undo_entry take_blocked_restores(undo_entry &entry);

    /// <summary>
    /// One exclusive owner from the first project.json read to the atomic replacement, including history checks.
    /// </summary>
    [[nodiscard]] core::result<core::file_lock> lock_project_settings(const std::filesystem::path &root);

    /// <summary>
    /// Records progress through one undo, redo or rollback so a read failure before the first change
    /// can be retried. A later failure skips just that file.
    /// </summary>
    struct history_step {
        core::file_lock projectLock = {};
        bool isProjectLocked = false;   // an undo or redo around this one already owns project.json's lock
        bool applied = false;
        bool outsideSettings = false;
        bool modelGone = false;
        bool prefabGone = false;
        bool modelFree = false;         // the file was gone and its place free, so its undo went ahead (is_place_free)
        bool prefabFree = false;

        /// <summary>
        /// A failed model import can be retried if both files and records are still as they were before replay.
        /// No value for a step without a generated prefab.
        /// </summary>
        [[nodiscard]] std::optional<bool> model_files_unchanged(
          editor_context &context,
          const std::shared_ptr<asset_edit> &edit,
          bool undo
        ) const;

        [[nodiscard]] core::result<bool> prepare(
          editor_context &context,
          const std::shared_ptr<asset_edit> &edit,
          bool undo,
          protocol_request &request,
          std::span<const command_inverse> independent = {},
          const core::json::value &opposite = {}
        );

        void complete(editor_context &context, const std::shared_ptr<asset_edit> &edit, bool undo);
    };

    /// <summary>
    /// The database-relative file path of an asset path ("assets://a/b.png" -> "<mount root>/a/b.png");
    /// INVALID_ARGS when the path leaves its mount, ASSET_NOT_FOUND for an unknown mount. The path lies in the file
    /// system of its mount (asset_mount::fileSystem), which is the database's own for every mount but the engine's.
    /// </summary>
    [[nodiscard]] core::result<std::string> file_path_for(assets::asset_database &database, std::string_view assetPath);

    /// <summary>
    /// The file system that holds the source of a record: its mount's (the engine's content lies in a file system of
    /// its own), the database's when the record is unknown.
    /// </summary>
    [[nodiscard]] core::vfs::file_system &source_files(
      const assets::asset_database &database, const assets::asset_id &id
    );

    /// <summary>
    /// The code of a command refused because its write set names a path in a mount no command writes to.
    /// </summary>
    inline constexpr protocol_error_code READ_ONLY_MOUNT_CODE = protocol_error_code::READ_ONLY_MOUNT;

    /// <summary>
    /// The code of a UI contract name another project document, the generated code or the UI library takes.
    /// </summary>
    inline constexpr protocol_error_code CONTRACT_NAME_TAKEN_CODE = protocol_error_code::UI_CONTRACT_NAME_TAKEN;

    /// <summary>
    /// The engine's content is read-only (docs/design/19_ui_system.md 20.1), and a module's content is edited in the
    /// module's folder: READ_ONLY_MOUNT_CODE naming 'assetPath' when it lies in a read-only mount of the asset database
    /// or in one over another file system than the project's, success otherwise (a path of no known mount included: the
    /// command's own checks answer for it). The ui.* and asset.* commands that write, prefab.create, prefab.apply,
    /// scene.save and scene.save_as call it before their first write.
    /// </summary>
    [[nodiscard]] core::result<void> require_writable(editor_context &context, std::string_view assetPath);

    /// <summary>
    /// For an asset whose file is there again after its record was marked MISSING_SOURCE (deleted outside the
    /// editor, or by an undo): marks the source present, so an import takes it up instead of passing it over. A
    /// .meta that went with the file is written again with the record's uuid, its importer (default settings) and
    /// its sub-assets' uuids, which the scenes name. Nothing for any other record.
    /// </summary>
    [[nodiscard]] core::result<void> take_up_returned_source(
      assets::asset_database &database,
      const assets::asset_id &id
    );

    /// <summary>
    /// Refreshes a slot after a successful import. Retries a failed load even when its type is unchanged.
    /// </summary>
    void refresh_imported_asset(editor_context &context, const assets::asset_id &id);

    /// <summary>
    /// Imports synchronously, refreshes other changed IDs and retries failed children even for identical blobs.
    /// Refreshing 'id' is the caller's choice.
    /// Returns NOT_AVAILABLE without a job system or INVALID_ARGS with the importer's failure message.
    /// </summary>
    [[nodiscard]] core::result<void> import_now(
      editor_context &context,
      assets::asset_database &database,
      const assets::asset_id &id
    );

    /*-----------------------------------------------------------------------*/
    // Project settings

    /// <summary>
    /// After a successful scene write, set an empty startup_scene to that asset without a history step.
    /// Warn on a failed settings write. The saved scene is already durable and remains the active file.
    /// </summary>
    void set_first_startup_scene(editor_context &context, std::string_view path);

    /// <summary>
    /// 'project' with the "extensions" its file holds now. A person edits those in the file, and the texts about the
    /// build of a C++ add-on say to try again after that. A file that can't be read or parsed changes nothing.
    /// </summary>
    [[nodiscard]] engine::project with_extensions_on_disk(engine::project project);

    /// <summary>
    /// The verified disk contents to edit, and the request that restores them on undo.
    /// </summary>
    struct project_settings_file {
        core::file_lock lock = {};
        core::json::document settings = {};
        engine::project loaded = {};
        core::json::document inverse = {};
        std::string text = {};
    };

    /// <summary>
    /// Keep raw settings (including extension fields and precise numbers) alongside the project's defaults.
    /// </summary>
    [[nodiscard]] core::json::document project_settings_for_write(
      const engine::project &project,
      const core::json::value &raw
    );

    /// <summary>
    /// Compare known settings as the project reader sees them and unrecognised members as written.
    /// </summary>
    [[nodiscard]] core::json::document project_settings_for_comparison(
      const engine::project &project,
      const core::json::value &raw
    );

    /// <summary>
    /// The first edited setting, including a full replacement made by undo or redo.
    /// </summary>
    [[nodiscard]] std::string project_setting_label(
      const core::json::value &patch,
      const core::json::value &before = {}
    );

    /// <summary>
    /// Check a write against the file on disk. A history step already checked both versions before dispatch.
    /// </summary>
    [[nodiscard]] core::result<project_settings_file> read_project_settings(
      const engine::project &project,
      const core::json::value &patch,
      bool replace,
      bool replay = false
    );

    /// <summary>
    /// Prepare just the changed keys of a history pair on top of a newer file. A conflict skips both directions.
    /// </summary>
    [[nodiscard]] core::result<bool> prepare_project_settings(
      const engine::project &project,
      const core::json::value &opposite,
      core::json::document &args
    );

    /*-----------------------------------------------------------------------*/
    // Encodings and tool output

    /// <summary>
    /// Standard base64 with padding (the payload of asset.restore).
    /// </summary>
    [[nodiscard]] std::string base64_encode(std::span<const std::byte> bytes);

    /// <summary>
    /// Decodes standard padded base64; whitespace is skipped. INVALID_ARGS for a foreign character, '=' anywhere
    /// but at the end or more than two of them, a length that is not a multiple of 4 and non-zero bits after the
    /// last byte, so a truncated or corrupted payload never decodes silently.
    /// </summary>
    [[nodiscard]] core::result<std::vector<std::byte>> base64_decode(std::string_view text);

    /// <summary>
    /// One diagnostic line of a build tool.
    /// </summary>
    struct tool_diagnostic {
        std::string file = "";
        std::string code = "";                              // "C2065", "LNK1104", "" for GCC/Clang and CMake
        std::string message = "";
        u32 line = 0;
        u32 column = 0;
        bool isError = false;
    };

    /// <summary>
    /// Recognises the MSVC ("file(12,3): error C2065: ..."), GCC/Clang ("file:12:3: error: ...") and CMake
    /// ("CMake Error at ...") diagnostic formats, including "fatal error"; anything else (a path or a message
    /// that happens to contain the word) is nullopt.
    /// </summary>
    [[nodiscard]] std::optional<tool_diagnostic> parse_tool_diagnostic(std::string_view line);

    using engine::is_safe_tool_argument;

    /*-----------------------------------------------------------------------*/
    // Rendering settings

    /// <summary>
    /// The value component.add, entity.create and entity.create_many give a new render_settings, post_process or
    /// post_process_volume component that came without one ('registeredName' is the registered name), so
    /// adding it never changes the picture and ticking a flag later does not make it jump (render-settings design
    /// 2.5): every group a render_settings component holds, and the post-process and SSAO groups of a post_process
    /// component or their values in a volume, are the scene-level resolution (the project's defaults with each scene
    /// winner, the project's alone without a scene), with every override flag false and priority 0, in reflection
    /// JSON. nullopt for any other type, in a build without the renderer and while the engine has published no
    /// rendering defaults (engine_context::renderDefaults null).
    /// </summary>
    [[nodiscard]] std::optional<core::json::document> seed_render_settings_value(
      editor_context &context,
      std::string_view registeredName
    );

    /*-----------------------------------------------------------------------*/
    // The installed editor's player (ticket #101)

    /// <summary>
    /// What a player folder holds, in the order missing_player_entry() looks for it: the Distribution runtime an
    /// installed editor carries as player/ (cmake/ConjurePackaging.cmake), which export step 5 copies into a game. The
    /// runtime executable (engine::export_pipeline::runtime_executable_name()), the conjure_shared library
    /// (core::dynamic_library::decorate_name()), nethost.dll in an MSVC build with scripting (conjure_shared imports it
    /// when it loads), the shader index shaders/index.json, the third-party notices
    /// (engine::export_pipeline::NOTICES_FILE_NAME) and, for each runtime component, its library and notices fragment
    /// (engine::export_pipeline::runtime_component_files(), conjure_freetype for DYNAMIC text): step 5 copies those
    /// into any game whose cook needs them, so a folder without one would fail only that export, late.
    /// </summary>
    [[nodiscard]] std::vector<std::string> player_entries();

    /// <summary>
    /// The first entry of player_entries() that 'directory' lacks, named as player_entries() names it: one that is no
    /// regular file (links followed). Empty when the folder holds them all.
    /// </summary>
    [[nodiscard]] std::string missing_player_entry(const std::filesystem::path &directory);

    /// <summary>
    /// The graphics APIs with a complete set of shaders in this player. Unlike the command's graphicsBackend
    /// argument, this list is for someone exporting from an installed editor. It has no automatic or null choice.
    /// </summary>
    [[nodiscard]] std::vector<engine::rhi_backend_choice> player_backends(const std::filesystem::path &directory);

    /// <summary>
    /// Whether 'directory' holds a player that export step 5 can copy into a game: every entry of player_entries().
    /// A folder this accepts becomes the default distribution directory, so a game exported from it is expected to
    /// start.
    /// </summary>
    [[nodiscard]] bool holds_player(const std::filesystem::path &directory);

    /// <summary>
    /// Where an installed editor keeps the player: the player/ folder beside the executable
    /// (cmake/ConjurePackaging.cmake). A build tree has none.
    /// </summary>
    [[nodiscard]] std::filesystem::path player_directory(const editor_context &context);

    /// <summary>
    /// The folder export step 5 copies the runtime from when a request names none, given the editor's player folder
    /// 'player' (player_directory()): that folder when holds_player() accepts it, and an empty path when nothing is
    /// there (a build tree), which exports the pack and project files only. A player folder that is there but lacks
    /// an entry is a broken install that cannot start every game (the runtime components serve only the games that use
    /// them): PATH_NOT_FOUND naming the first missing entry and asking for a reinstall.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> default_distribution_directory(
      const std::filesystem::path &player
    );

    /*-----------------------------------------------------------------------*/
    // Registration

    [[nodiscard]] command_descriptor make_command(
      std::string name,
      std::string title,
      std::string summary,
      std::string argsSchema,
      std::string resultSchema,
      command_flags flags,
      command_handler handler
    );

    /// <summary>
    /// Registers a descriptor; a failure is a programmer error (asserted and logged).
    /// </summary>
    void add_command(command_registry &registry, command_descriptor descriptor);

    void register_session_commands(command_registry &registry);
    void register_editor_commands(command_registry &registry);
    void register_history_commands(command_registry &registry);
    void register_console_commands(command_registry &registry);
    void register_project_commands(command_registry &registry);
    void register_scene_commands(command_registry &registry);
    void register_entity_commands(command_registry &registry);
    /// <summary>
    /// The off components by registered name and off scripts by entry index, as entity.create accepts them.
    /// </summary>
    [[nodiscard]] core::json::document switched_off(editor_context &context, ecs::entity entity);

    /// <summary>
    /// Switches one entry as part of entity.create or a component.set_enabled edit.
    /// </summary>
    [[nodiscard]] core::result<bool> switch_script(
      editor_context &context, ecs::entity entity, const core::json::value &index, bool enabled
    );

    void register_component_commands(command_registry &registry);
    void register_asset_commands(command_registry &registry);

    /// <summary>
    /// What asset.unload_unused does, where the scene is gone through anyway (a save, the start of play): lets go of
    /// the assets that edits brought in and the scene names no longer, and unloads what nothing holds. Nothing while
    /// the game plays or files are being imported.
    /// </summary>
    void release_unreferenced_assets(editor_context &context);
    void register_prefab_commands(command_registry &registry);
    void register_script_commands(command_registry &registry);
    /// <summary>
    /// What can be known before Play. Count attachments without a usable C# host or class, not sleeping objects.
    /// </summary>
    struct script_availability {
        std::string_view host = "NONE";
        usize nonRunning = 0;

        void describe(core::json::document &result) const;
    };

    [[nodiscard]] script_availability check_scripts(editor_context &context);

    void register_play_commands(command_registry &registry);
    void register_input_commands(command_registry &registry);
    void register_view_commands(command_registry &registry);
    void register_render_commands(command_registry &registry);
    void register_physics_commands(command_registry &registry);
    void register_selection_commands(command_registry &registry);
    void register_reflection_commands(command_registry &registry);
    void register_module_commands(command_registry &registry);
    void register_profiler_commands(command_registry &registry);
    void register_theme_commands(command_registry &registry);
    void register_preference_commands(command_registry &registry);
    struct ui_registry_view {
        std::string revision = {};
        std::string startScreen = {};
        std::vector<std::string> screens = {};
        std::string missing = {};
    };

    [[nodiscard]] core::result<ui_registry_view> read_ui_registry(editor_context &context);
    [[nodiscard]] bool ui_names_current(editor_context &context);

    void register_game_ui_commands(command_registry &registry);

    /*-----------------------------------------------------------------------*/
    // Schema fragments shared by several commands

    inline constexpr std::string_view ENTITY_REF_SCHEMA = R"({"type":"string","description":"guid or hierarchy path"})";
    inline constexpr std::string_view OPTIONAL_ENTITY_REF_SCHEMA =
      R"({"type":["string","null"],"description":"guid or hierarchy path; null = scene root"})";
    inline constexpr std::string_view EMPTY_SCHEMA = "{\"type\":\"object\"}";
    inline constexpr std::string_view ANY_OBJECT_SCHEMA = "{\"type\":\"object\",\"additionalProperties\":true}";
}
