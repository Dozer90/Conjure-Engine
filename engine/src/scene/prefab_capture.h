#pragma once

#include "conjure/scene/prefab_nested.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"

#include <functional>
#include <span>
#include <string_view>
#include <vector>

// Writing connected prefabs (docs/design/13_scene.md): a tree as it is shown becomes the text of its file again,
// and Apply and Create are planned, which means every text they will write is worked out and nothing is written.
//
// One rule stands behind every text: old text first. If the entries a file had, joined again, give what is shown,
// they stay as they are, byte for byte, and only otherwise new ones are made. It is asked per unit: one component
// of a part, the list of a part, the children of one parent, one moved part, one reference, one own part, one row
// of "guids". So a change that happens to equal the inner prefab's value stays a change, a reference whose part is
// missing keeps its number, and a file that nobody changed is written with the same bytes.
//
// The tree that is shown is a joined_tree whose table whoever shows it keeps up to date: a part somebody adds
// gets a path of one id and no owner, a part somebody moves keeps its path, and a part that leaves its place for
// good is taken out of 'waiting'.

namespace conjure::scene::detail {

    /// <summary>
    /// What a writer is given about one file.
    /// </summary>
    struct shown_file {
        prefab_file_kind kind = prefab_file_kind::PREFAB;
        std::string_view name = {};
        const joined_tree *tree = nullptr;                 // what is shown: a prefab's root is entry 0
        std::span<const prefab_path> wentWithRemoved = {}; // parts that are not shown because what they hung on was
                                                           // removed (join_result::wentWithRemoved): no entry
                                                           // removes them by themselves
        const prefab_file *old = nullptr;                  // the text the tree was read from or last written as
        std::span<const old_name> rows = {};               // the file's "oldIds": a prefab's own, or the rows an
                                                           // open scene holds until an Apply writes them
        std::span<const kept_switch> switches = {};        // off keys of 'old' that the tree does not show, because
                                                           // their component could not be switched when the tree
                                                           // was made (scene_text::switches): each stays while its
                                                           // part holds the component switched on
        std::span<const std::string> released = {};        // scene_text::released: for a part of a copy whose
        std::span<const joined_version> versions = {};     // prefab's version is marked bare here, 'old' keeps
                                                           // its word about these components
    };

    /// <summary>
    /// The text of a tree, old text first. 'inner' finds the prefabs the tree holds, as they are published now.
    /// BAD_FORMAT when the tree shows a part of a prefab that the prefab does not have (its table is not kept),
    /// and whatever join returns for the text that is made.
    ///
    /// Own parts and instances are written with their place (4.4: after a sibling that keeps the inner prefab's
    /// order, or at the start), every part of an inner prefab that differs with an entry in "changes" (4.3), and
    /// every entity field as a number of "references" (4.5: a row is never moved, used again or deleted). A scene
    /// lists in "guids" each part whose guid is not the one its path derives. What 'old' says about a part that is
    /// not there stays, unless the part was removed here.
    /// </summary>
    [[nodiscard]] core::result<prefab_file> capture_file(
      const shown_file &shown,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Where a plan finds the text of a prefab: nullptr while it is missing. A plan joins the prefabs itself, as it
    /// needs each of them before and after the file it writes.
    /// </summary>
    using file_lookup = prefab_texts;

    /// <summary>
    /// A part of the open scene that was a part of a copy until that copy's prefab lost it: when an Apply on the
    /// copy takes it along, it gets that id back.
    /// </summary>
    struct lost_part {
        u32 entry = NO_ENTRY;                              // the part, in the shown tree
        u32 copy = NO_ENTRY;                               // the root of the copy it belonged to
        core::uuid id = {};                                // the id it had there
    };

    /// <summary>
    /// What Apply and Create are asked about.
    /// </summary>
    struct plan_request {
        const copy_change *only = nullptr;
        bool insidePrefab = false;                         // a draft places its inner copy like an enclosing file
        shown_file scene = {};                             // the open scene; 'old' is its text, 'rows' the rows it
                                                           // holds
        u32 part = NO_ENTRY;                               // Apply: the root of the copy. Create: the part that
                                                           // becomes the new prefab's first instance
        assets::asset_id created = {};                     // Create: the id of the new prefab
        std::string_view createdName = {};                 // Create: its name
        std::span<const lost_part> lost = {};
        std::function<core::uuid()> newId = {};            // an id for each part that goes into a prefab
        prefab_lookup shown = {};                          // Revert, Unpack, taking out: the prefabs as the scene
                                                           // shows them, which are the versions its text was joined
                                                           // with. Without one they are put together from the files
        assets::asset_id *stoppedBy = nullptr;             // Revert, Unpack: when given, the prefab that is missing
                                                           // when the answer is PREFAB_NOT_LOADED
        bool recursive = false;                            // Unpack: every copy inside the copy, and every copy that
                                                           // hangs below it, is taken apart with it
        bool lifting = false;                             // take out as if lifted clear of the old parent
        std::span<const u32> parts = {};                   // taking out: the other parts that were moved, beside
                                                           // 'part'. Unpack: the other copies that are taken
                                                           // apart in the same plan
    };

    /// <summary>
    /// An entry of the shown tree that belongs to another file from now on, and its name there.
    /// </summary>
    struct renamed_part {
        u32 entry = NO_ENTRY;
        prefab_path path = {};                             // its path in the scene
        u32 owner = NO_ENTRY;                              // the root of the copy it belongs to; itself for a root
    };

    /// <summary>
    /// Every text an Apply or a Create will write, and what changes for the open scene. Nothing is written.
    /// Revert, Unpack and taking a part out write no prefab: 'prefab' is null and 'file' is empty for them.
    /// </summary>
    struct prefab_plan {
        assets::asset_id prefab = {};                      // the file that is written
        prefab_file file = {};                             // its new text
        prefab_file scene = {};                            // the scene's text once the file is published
        std::vector<renamed_part> renamed = {};            // parts that changed hands, sorted by entry
        std::vector<old_name> rows = {};                   // the rows the scene holds from now on
        std::vector<prefab_path> wentWithRemoved = {};     // the scene's, from now on
        std::vector<u32> stoppedWaiting = {};              // entries that are at home where they are seen now
    };

    /// <summary>
    /// Plans Apply on a copy in the open scene (4.6, 4.14): the prefab's file takes what the scene says about this
    /// copy, never what a prefab around it says, and the parts that hang in it: its own, those the scene put there
    /// and what hangs below them, with instances among them as "instances". A part that waits there by the scene's
    /// word is written where it is seen. A part that got a new path inside the copy gets a row in "oldIds" when
    /// the new file gives the old name to nothing and the new name is new to it, and a copy that ends in the file
    /// leaves its prefab's rows there.
    ///
    /// Refused, with what a person can do about it in the message: PREFAB_NOT_LOADED (the copy's prefab is missing),
    /// HIERARCHY_CYCLE (a prefab that goes along holds the applied one), and BAD_FORMAT when the new file joined
    /// again would not show what the copy shows (a prefab around the copy says something about a part that the
    /// applied file now treats otherwise; the message names the part).
    /// </summary>
    [[nodiscard]] core::result<prefab_plan> plan_apply(
      const plan_request &request,
      const file_lookup &files,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Plans Create on a part of the open scene (4.11): what one sees below the part becomes the new prefab's
    /// file, and the part its first instance. A part of a copy becomes a "prefab" entry of the scene, which the
    /// copy's own Apply takes later. Every part below that had another path gets a row the scene holds, and the
    /// guid of each part below that a row leads back is listed in the scene's "guids" at once (4.14, point 10).
    /// PREFAB_NOT_LOADED when a prefab inside the part is missing.
    /// </summary>
    [[nodiscard]] core::result<prefab_plan> plan_create(
      const plan_request &request,
      const file_lookup &files,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Plans Revert on a copy in the open scene (4.9): the scene's text without what it says about the copy. Values,
    /// switches, added parts, and moves into it and out of it go, also a move into it whose place is only waited
    /// for. Parts of the copy that hang elsewhere come home, and parts of other copies that hung in it go to theirs.
    /// The copy keeps name, transform, and its place. A part that was taken out of the copy stays the scene's own,
    /// so the prefab's part is there beside it afterwards. The rows the scene held for the copy's parts end: their
    /// old names are the names again. Whoever asked joins the text and brings the scene to it; 'renamed' and
    /// 'stoppedWaiting' are empty.
    ///
    /// The plan compares the scene with the prefabs it shows (plan_request::shown) and reads no file: a prefab
    /// whose file changed since, or cannot be read, changes nothing for a copy the step does not touch.
    ///
    /// NOT_A_PREFAB_INSTANCE when the part is no root of a copy, PREFAB_NOT_LOADED while the copy's prefab is
    /// missing: the scene shows a placeholder for it.
    /// </summary>
    [[nodiscard]] core::result<prefab_plan> plan_revert(
      const plan_request &request,
      const file_lookup &files,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Plans Unpack on a copy in the open scene, or in a file that is joined for it (4.9, 4.13): what one sees
    /// stays. Every part of the copy becomes the file's own, named by the guid it has, a prefab inside it stays
    /// connected under its new name, and the file holds a row from each old name to the new one: a scene for the
    /// next Apply on a prefab around them, a prefab for every file that names its parts (4.14). No guid
    /// changes: the guids below a prefab that stays connected are the derived ones as before. The root of a copy
    /// inside another copy stays that copy's part, and the scene says that it is no copy any more. The entries
    /// below the copy that were kept but not applied end, and so does waiting for a place in it, whichever file
    /// named the place; only a wait inside a prefab that stays connected goes on, by that prefab's word or the
    /// scene's.
    ///
    /// The plan compares the scene with the prefabs it shows (plan_request::shown). It reads a file only while a
    /// prefab inside the copy is missing, for the changes that file holds.
    ///
    /// NOT_A_PREFAB_INSTANCE when the part is no root of a copy. PREFAB_NOT_LOADED while the copy's own prefab is
    /// missing, and while a prefab inside it is missing and the copy's file, a file around it, or the scene holds
    /// changes for that prefab's parts: nobody could turn them into the scene's. The same while a prefab inside is
    /// missing and the copy's own file, which holds prefabs, cannot be read: nobody knows what it changes.
    ///
    /// With plan_request::recursive every copy inside the copy, and every copy that hangs below it, is taken apart
    /// in the same plan: nothing in there stays connected, and the scene is compared once however many copies
    /// there are. PREFAB_NOT_LOADED then also while the prefab of any of those copies is missing.
    ///
    /// Each of plan_request::parts is a copy that is taken apart in the same plan, as 'part' is: the file is
    /// compared once however many copies were asked for.
    /// </summary>
    [[nodiscard]] core::result<prefab_plan> plan_unpack(
      const plan_request &request,
      const file_lookup &files,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Asks whether 'now' shows what 'was' shows: the same parts under the same names, each on the same parent
    /// with its children in the same order, a copy of the same prefab where the other is one, and with the same
    /// components and values. A scene's parts have the same guids too. A prefab's are not compared: its file lists
    /// none. The root of a copy that had no transform may have the default one, as every copy's root has one in a
    /// file of today. BAD_FORMAT with 'name' and the first part that differs.
    /// </summary>
    [[nodiscard]] core::result<void> check_same_look(
      const joined_tree &was,
      const joined_tree &now,
      prefab_file_kind kind,
      std::string_view name,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// How many changes the shown scene holds for the copy rooted at 'part', as the banner of the copy says it
    /// (4.9): a component of a part that differs counts once, with its switch; a part that was removed, moved, or
    /// made a copy of another prefab counts once more; and so does each part the scene added below the copy, and
    /// each part of another copy that hangs in it. Name, transform, and place of the copy's own root are no
    /// changes. What the text keeps for a part that is not shown is not counted. NOT_A_PREFAB_INSTANCE when
    /// 'part' is no root of a copy.
    /// </summary>
    [[nodiscard]] core::result<u32> count_changes(
      const shown_file &scene,
      u32 part,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      copy_comparison *details = nullptr
    );

    /// <summary>
    /// Plans what follows when 'part' was hung somewhere else in the shown tree: each part at or below it that
    /// now hangs outside the copy it belongs to, while that copy did not come along, becomes the scene's own,
    /// named by the guid it has, with a row from its old name. The copy it left shows it as removed. A prefab
    /// that leaves stays connected, and what waited inside it goes on waiting under the new name. When nothing
    /// leaves its copy, the plan is empty: no text, no part in 'renamed'. Each of plan_request::parts was moved
    /// too: it is looked at as 'part' is, and all that leave change hands in the one plan, so the scene is compared
    /// once however many parts were moved.
    /// </summary>
    [[nodiscard]] core::result<prefab_plan> plan_take_out(
      const plan_request &request,
      const file_lookup &files,
      const ecs::component_registry &registry
    );
}
