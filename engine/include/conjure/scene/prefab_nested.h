#pragma once

#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/containers/small_vector.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"

#include <compare>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Connected prefabs: a prefab or scene file that holds another prefab names it and says what it changed, and no
// longer carries a copy of its parts. This header is the shared vocabulary of that work and is declared ahead of
// it: the types are final, the functions have no definition yet, and nothing in the engine calls them.
//
// A file that holds no prefab stays as it is today (version 1, scene_serializer). One that does is version 2:
//
//   entities    own parts                              instances   the prefabs inside, with name, transform and place
//   changes     what the file says about inner parts   references  number -> path, for entity fields
//   oldIds      old name -> the path a part has now    guids       scenes only: guids that are not the derived ones
//
// A part is named by its path: the ids from the outermost owner inwards. Reading a file gives a prefab_file, joining
// it with the prefabs inside gives a joined_tree (an archive plus one table row per entry), and a value is changed and
// compared a whole part at a time (apply_part, diff_part).
//
// Errors, all through the "scene" category unless said otherwise:
//   BAD_FORMAT            the text contradicts itself or is not the format; the message names file, field and part
//   UNSUPPORTED_VERSION   the file is newer than NESTED_FORMAT_VERSION
//   DUPLICATE_GUID        one guid twice among entities and instances
//   HIERARCHY_TOO_DEEP    a prefab joined deeper than MAX_HIERARCHY_DEPTH; the message names the inner prefab
//   PREFAB_TOO_LARGE      a prefab joined to more than MAX_PREFAB_PARTS parts (the code arrives with the file reader)
//   PREFAB_NOT_LOADED     a function that needs a prefab was given a lookup that does not find it
//   SERIALIZATION_FAILED  (ecs) a component of a known type does not read

namespace conjure::scene {

    /// <summary>
    /// The version a file is written with once it holds a prefab. SCENE_FORMAT_VERSION stays the version of all others.
    /// </summary>
    inline constexpr u32 NESTED_FORMAT_VERSION = 2;

    /// <summary>
    /// The most ids a path holds: one per level of prefabs inside each other, plus the part.
    /// </summary>
    inline constexpr u32 MAX_PREFAB_PATH_LENGTH = MAX_HIERARCHY_DEPTH;

    /// <summary>
    /// The most parts one prefab has when it is joined. Counted per prefab, never per scene.
    /// </summary>
    inline constexpr u32 MAX_PREFAB_PARTS = 250000;

    /// <summary>
    /// The first number of 'references'. Smaller ones are the places of a version 1 file.
    /// </summary>
    inline constexpr u32 FIRST_REFERENCE_NUMBER = u32{1} << 20;

    /// <summary>
    /// One past the largest number of 'references': a path's number is FIRST_REFERENCE_NUMBER plus its hash modulo the
    /// span up to here, and the next free one when that is taken.
    /// </summary>
    inline constexpr u32 REFERENCE_NUMBER_END = u32{1} << 31;

    /// <summary>
    /// The distance between the 'order' values a writer gives neighbours, so that a part put between two of them
    /// changes one line.
    /// </summary>
    inline constexpr u32 ORDER_STEP = 1024;

    /// <summary>
    /// "No entry" in a table that names archive entries.
    /// </summary>
    inline constexpr u32 NO_ENTRY = 0xFFFFFFFFu;

    /// <summary>
    /// Joins the ids of an old name that is a path, as a key of 'oldIds'.
    /// </summary>
    inline constexpr char OLD_NAME_SEPARATOR = '/';

    /// <summary>
    /// The name of a part inside a file: 1 to MAX_PREFAB_PATH_LENGTH ids from the outermost owner inwards. One id names
    /// an own part or an instance of the file, each further id a part of the prefab the id before it names. Empty where
    /// a field says "none" (no parent, at the start). Ordered id by id, which is the order files are sorted in.
    /// </summary>
    struct prefab_path {
        core::small_vector<core::uuid, 3> ids = {};        // a scene with a prefab inside a prefab needs three

        [[nodiscard]] bool operator==(const prefab_path &) const = default;
        [[nodiscard]] auto operator<=>(const prefab_path &) const = default;

        /// <summary>
        /// True for "none".
        /// </summary>
        [[nodiscard]] bool empty() const noexcept {
            return ids.empty();
        }

        /// <summary>
        /// Number of ids.
        /// </summary>
        [[nodiscard]] usize size() const noexcept {
            return ids.size();
        }

        /// <summary>
        /// True when the first ids of this path are exactly those of 'prefix' (a path starts with itself, and every
        /// path with the empty one).
        /// </summary>
        [[nodiscard]] bool starts_with(const prefab_path &prefix) const noexcept {
            if (prefix.ids.size() > ids.size()) {
                return false;
            }
            for (usize index = 0; index < prefix.ids.size(); ++index) {
                if (ids[index] != prefix.ids[index]) {
                    return false;
                }
            }
            return true;
        }
    };

    /// <summary>
    /// What an entity field means where a value is compared or written.
    /// </summary>
    enum class prefab_reference_kind : u8 {
        NONE,       // the field is empty
        PART,       // a part of the file the value stands in
        OUTSIDE     // something that file does not hold: an entity of the scene around a copy
    };

    /// <summary>
    /// The target of one entity field. Two are the same reference when kind, path and entity agree. An OUTSIDE one
    /// is never written into a prefab file: there the field is empty for a new part and left out for one the prefab
    /// already has.
    /// </summary>
    struct prefab_reference {
        prefab_reference_kind kind = prefab_reference_kind::NONE;
        prefab_path part = {};                             // PART only
        ecs::entity outside = {};                          // OUTSIDE only

        [[nodiscard]] bool operator==(const prefab_reference &) const = default;
    };

    /// <summary>
    /// What one number in the entity fields of a text stands for. An entity field holds its number the way files
    /// write an entity today: as the archive-local entity with that index (ecs::entity::archive_local).
    /// </summary>
    struct numbered_reference {
        u32 number = 0;
        prefab_reference target = {};
        bool present = true;    // PART only. False while the part is not there: the field then counts as empty when it
                                // is compared, and its text stays as it is
    };

    /// <summary>
    /// Where a part hangs.
    /// </summary>
    struct part_place {
        prefab_path parent = {};                           // empty: a root
        prefab_path after = {};                            // the sibling it follows; empty: at the start
        u32 order = 0;                                     // sorts parts with the same 'after', then the id

        [[nodiscard]] bool operator==(const part_place &) const = default;
    };

    /// <summary>
    /// An own part of a file ("entities"). 'components' is the object a version 1 file has for an entity, without
    /// prefab_instance, prefab_link and parent; an off key ("name:off") stands beside its component.
    /// </summary>
    struct file_entity {
        core::uuid guid = {};
        part_place place = {};
        core::json::document components = core::json::document::object();
    };

    /// <summary>
    /// A prefab inside a file ("instances"). Name and transform of its root are said here and nowhere else.
    /// </summary>
    struct file_instance {
        core::uuid guid = {};
        assets::asset_id prefab = {};
        std::string name = {};
        core::json::document transform = core::json::document::object();   // local_transform as its type writes it
        part_place place = {};
    };

    /// <summary>
    /// What a file says about one part of a prefab inside it ("changes"). 'components' has one member per component
    /// or off key, each holding exactly one of "set" (the fields that differ), "add" (the whole component, which
    /// the inner prefab does not have), "removed" (true) and "list" (the entries of a keyed list, see
    /// ecs::keyed_list_hook). An off key only takes "add" (off here) or "removed" (on here).
    /// </summary>
    struct file_change {
        prefab_path part = {};
        bool removed = false;                              // the part is not there; nothing else counts then
        std::optional<part_place> place = {};              // moved
        std::optional<assets::asset_id> prefab = {};       // from here on an instance of that prefab, or of none (null)
        core::json::document components = core::json::document::object();
    };

    /// <summary>
    /// One row of "references": the number an entity field holds, and the part it names. A row is never moved, used
    /// for another part or deleted, and two numbers may name one part.
    /// </summary>
    struct file_reference {
        u32 number = 0;
        prefab_path part = {};
    };

    /// <summary>
    /// One row of "oldIds": a name a part had, and the path it got then. 'was' of one id is an id of a file from
    /// before version 2 or an own part that went into a prefab, a longer one a path inside this file that a part had
    /// before it got a new one. Whoever names a part of this prefab by an old name is led to it (lead_path). A row
    /// is never changed once it is written: a part that got a new path twice has two rows, and a name is led from
    /// one to the next. An old name that has a row gets no second one. 'now' is the name as the prefabs inside
    /// knew the part before their own rows, so each file's rows are steps of its own. A copy that ends in a file
    /// (unpacked, another prefab, removed) leaves its prefab's rows there, under its path.
    /// </summary>
    struct old_name {
        prefab_path was = {};
        prefab_path now = {};
    };

    /// <summary>
    /// One row of "guids": the guid of a part whose guid is not the derived one (derived_member_guid).
    /// </summary>
    struct listed_guid {
        prefab_path part = {};
        core::uuid guid = {};
    };

    /// <summary>
    /// Which of the two formats a file is.
    /// </summary>
    enum class prefab_file_kind : u8 {
        PREFAB,     // "conjure.prefab": the first of 'entities' is the root, the only part without a parent
        SCENE       // "conjure.scene": 'settings' and 'guids', and every part without a parent is a root
    };

    /// <summary>
    /// A version 2 file in memory, as it is read and written. Every list is sorted (entities and instances by guid
    /// with a prefab's root first, changes and guids by path, references by number, oldIds by old name), so the same
    /// content always gives the same text.
    /// </summary>
    struct prefab_file {
        prefab_file_kind kind = prefab_file_kind::PREFAB;
        u32 version = NESTED_FORMAT_VERSION;
        std::string name = {};
        core::json::document settings = core::json::document::object();    // SCENE only
        std::vector<file_entity> entities = {};
        std::vector<file_instance> instances = {};
        std::vector<file_change> changes = {};
        std::vector<file_reference> references = {};
        std::vector<old_name> oldIds = {};
        std::vector<listed_guid> guids = {};                               // SCENE only
    };

    /// <summary>
    /// One row of a joined tree's table, for the archive entry with the same index.
    /// </summary>
    struct joined_entry {
        prefab_path path = {};                             // the part's name in the file the tree was joined for
        u32 owner = NO_ENTRY;                              // the entry of the root of the instance the part belongs to:
                                                           // its own entry for that root, NO_ENTRY for an own part
        assets::asset_id originPrefab = {};                // the prefab the part comes from; null for an own part
        prefab_path originPath = {};                       // the part's path in that prefab
        bool placeholder = false;                          // stands for a copy whose prefab is missing, failed or
                                                           // would lie too deep
    };

    /// <summary>
    /// A part of a joined tree that hangs at the nearest place that is left, because the parent a text gives it is
    /// not there at the moment. It goes home when that parent is back, also when a file around this tree brings it
    /// back (a copy inside gets another prefab there).
    /// </summary>
    struct waiting_part {
        u32 entry = NO_ENTRY;                              // the entry that waits
        prefab_path place = {};                            // the parent it waits for, as the tree's file names it
        u32 frame = 0;                                     // how many ids at the start of 'place' name the copy whose
                                                           // file gives the place; 0: the tree's own file does
    };

    /// <summary>
    /// A file joined with the prefabs inside it: every part as an archive entry, and the table that says whose each
    /// one is. 'oldIds' are the file's rows, which whoever joins around this tree leads names through. 'waiting'
    /// is sorted by entry. 'madeFrom' is one number for what the tree was made from: the text of its file, and
    /// the same number of every prefab inside. Two trees of one prefab with the same number say the same while
    /// the component types are the same, so a prefab that is merely loaded again is no new version to its copies.
    /// 0 means that nobody knows, and is the same as nothing: a tree made in memory, or one with a prefab inside
    /// that is missing.
    /// </summary>
    struct joined_tree {
        std::shared_ptr<const ecs::entity_archive> archive = nullptr;
        std::vector<joined_entry> table = {};
        std::vector<old_name> oldIds = {};
        std::vector<waiting_part> waiting = {};
        u64 madeFrom = 0;
    };

    /// <summary>
    /// Where a function finds the prefabs a file names. 'find' returns the tree the prefab is published with at the
    /// moment, or nullptr while it is missing or failed. Tests hand in prefabs that exist only in memory.
    /// </summary>
    struct prefab_lookup {
        std::shared_ptr<const joined_tree> (*find)(void *user, const assets::asset_id &prefab) = nullptr;
        void *user = nullptr;
    };

    /// <summary>
    /// Finds a prefab as the asset manager has it published at the moment: its last good version, or none while it
    /// is not loaded. Without a manager it finds nothing. This is what a writer of the open scene's text hands to
    /// write_scene_text.
    /// </summary>
    [[nodiscard]] CONJURE_API prefab_lookup published_prefabs(assets::asset_manager *assets) noexcept;

    /// <summary>
    /// An off key a text gives a part that holds the component, while the component's type cannot be switched
    /// (ecs::component_info::is_switchable): the part shows the component on, and the key waits in the text.
    /// </summary>
    struct kept_switch {
        prefab_path part = {};                             // the part, as the joined table names it
        std::string key = {};                              // the off key, "<component>:off"

        [[nodiscard]] bool operator==(const kept_switch &) const = default;
        [[nodiscard]] auto operator<=>(const kept_switch &) const = default;
    };

    /// <summary>
    /// A joined file, and what its text says that could not be done at the moment.
    /// </summary>
    struct join_result {
        joined_tree tree = {};
        std::vector<prefab_path> unapplied = {};           // changes whose part or place is not there: kept as text
        std::vector<kept_switch> switches = {};            // off keys of own parts and of changes that wait, sorted
        std::vector<prefab_path> wentWithRemoved = {};     // parts that are gone because what they hang on was removed
        std::vector<assets::asset_id> missing = {};        // prefabs 'find' did not return, sorted, each once
        bool led = false;                                  // a path was led through an inner prefab's oldIds: the
                                                           // file has old names until it is next written
    };

    /// <summary>
    /// How an entry of a file from before version 2 was tied to the prefabs it holds. For matching only, the
    /// caller omits a legacy prefab's own root marker, keeping its link and the source file intact. That root
    /// is OWN. A placed root with a marker starts a copy as BY_LINK, in a scene or inside a prefab. Each starts
    /// with its own single id.
    /// </summary>
    enum class older_tie : u8 {
        BY_LINK,    // placed root, or a link to a part of an instance above it, directly or through oldIds
        BY_NAME,    // below a tied part, where equally many children of that name and kind are left on both sides
        OWN         // neither: the file's own part
    };

    /// <summary>
    /// The result of match_older_file for one archive entry.
    /// </summary>
    struct older_match {
        older_tie tie = older_tie::OWN;
        prefab_path path = {};                             // the part's name in the version 2 form of the file
    };

    /// <summary>
    /// One version of a prefab that copies in a scene were joined with.
    /// </summary>
    struct joined_version {
        assets::asset_id prefab = {};
        std::shared_ptr<const joined_tree> tree = nullptr;
        bool bare = false;                                 // the tree let go of the values of scene_text::released
    };

    /// <summary>
    /// A part made since a scene's text was taken that waits for a place (the duplicate of a part that waits). The
    /// text does not know the part yet, so nothing else says where it wants to be.
    /// </summary>
    struct kept_wait {
        core::uuid part = {};                              // the guid of the part that waits
        core::uuid above = {};                             // of the part it hangs on meanwhile; null for a root
        prefab_path place = {};                            // the parent it waits for, as the scene's text names it
        u32 frame = 0;                                     // as waiting_part::frame: 0 when the scene says the place
    };

    /// <summary>
    /// What stays with an opened scene so that it can be written again without losing what its text said. Every
    /// reader and writer of a scene's text goes through open_scene_text and write_scene_text, or these are lost.
    /// </summary>
    struct scene_text {
        prefab_file file = {};                             // the text as it was opened or last written
        std::vector<prefab_path> unapplied = {};           // its entries that are not applied at the moment
        // Off keys of the text that the scene does not show: their component could not be switched when the scene
        // was last brought to its text. Such a key stays in the text while its part holds the component switched
        // on, and the part is off again when the scene next follows and the component can be switched.
        std::vector<kept_switch> switches = {};
        std::vector<prefab_path> wentWithRemoved = {};     // parts that went with a removed one
        std::vector<old_name> pendingNames = {};           // parts that got a new path which no file records yet
        // The prefab versions the copies were joined with. One without a tree was not found then: its copies are
        // placeholders, and stay so until follow_scene finds it.
        std::vector<joined_version> joinedWith = {};
        std::vector<kept_wait> waiting = {};               // parts the text does not know yet that wait for a place
        // Components whose values the versions above that are marked bare no longer hold, by name: a module that
        // made them closed (without_component_values). What a part of a copy of such a version holds of them is
        // compared with nothing: the text's own word about it stays, and the part keeps what it has, until the
        // scene follows a version that holds the values again. Empty when no version is bare.
        std::vector<std::string> released = {};
    };

    /// <summary>
    /// The same text with prefab versions that hold no value of 'components': a module whose code made those values
    /// is about to close, and the versions an open scene was joined with are shared with nobody else by then, so
    /// they would be destroyed by code that is gone. The caller swaps the result in and drops 'kept' while the
    /// binary is still mapped. The versions that held such a value are marked bare. nullopt when none did.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<scene_text> without_component_values(
      const scene_text &kept,
      std::span<const ecs::component_id> components,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// A scene's text, and what stays with the scene after it.
    /// </summary>
    struct written_scene {
        std::string text = {};
        scene_text kept = {};
    };

    /// <summary>
    /// A prefab open for editing. 'bytes' and 'tree' are the source as read or last saved. Instantiate its
    /// archive once in an empty scene with guid_policy::KEEP. 'kept' is the private scene's working text,
    /// including the versions of its nested copies. Following a copy may change it without changing 'bytes'.
    /// </summary>
    struct prefab_draft {
        assets::asset_id id = {};
        std::string bytes = {};
        std::shared_ptr<const joined_tree> tree = {};
        scene_text kept = {};
        std::string normalised = {};       // only when the source differs from the current writer's spelling
    };

    /// <summary>
    /// The "version" of a scene or prefab text, after its "format" was checked. BAD_FORMAT, UNSUPPORTED_VERSION.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<u32> read_file_version(const core::json::value &in);

    /// <summary>
    /// Reads a version 2 text. 'fileName' is only used in messages. BAD_FORMAT for a contradiction (one guid twice is
    /// DUPLICATE_GUID): none or two of set, add, removed and list for one component, the same component in two
    /// entries for one part, set or list on an off key, one number with two paths, an old name twice, a path that is
    /// empty or longer than MAX_PREFAB_PATH_LENGTH. Read with one WARN and without failing: an unknown key, two entries
    /// for one part that name different components (read as one), a change for an own part (kept, ignored), keys
    /// beside "removed" (dropped), the same number with the same path twice (counts once). A component of an unknown
    /// type is kept as text. A reader never returns an empty file for a shape it does not know.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file> read_prefab_file(
      const core::json::value &in,
      std::string_view fileName
    );

    /// <summary>
    /// Writes the file: one entry of each list on a line of its own, every list sorted, the same bytes for the same
    /// content whoever calls. BAD_FORMAT when the file breaks a rule read_prefab_file would refuse.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::string> write_prefab_file(const prefab_file &file);

    /// <summary>
    /// Every asset a version 2 file names itself, sorted, each once: the prefabs of its instances and of its "prefab"
    /// entries, and each asset field of a component it gives a part (in "entities", and in the "set" and "add" of
    /// "changes") whose type can be read at the moment. What the prefabs inside it name is theirs. The fields of a
    /// keyed list (a script's) are not followed, as a version 1 file's are not: the importer lists none of them as a
    /// dependency (docs/design/05_assets.md 3.8).
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<assets::asset_id> file_asset_ids(
      const prefab_file &file,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// The components of a part of the inner prefab with one entry of "changes" applied. 'inner' and the result are
    /// objects as file_entity::components, 'change' is the object of file_change::components. It takes the whole part
    /// because an entry for an off key depends on the component beside it: one whose component the part does not hold,
    /// or that cannot be switched at the moment (ecs::component_info::is_switchable), is not applied. An entry of a
    /// keyed list is matched by its key and its place among equal keys. Every member that could not be applied is
    /// named in 'unapplied' when given; such an entry is kept by its file and is no error.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<core::json::document> apply_part(
      const core::json::value &inner,
      const core::json::value &change,
      const ecs::component_registry &registry,
      std::vector<std::string> *unapplied = nullptr
    );

    /// <summary>
    /// The entry to write for a part that holds 'now' where the inner prefab holds 'inner' and the file said 'old'
    /// (an empty object for nothing). Old text first: a member of 'old' that still gives what is there stays exactly
    /// as it is, and only otherwise a new one is made, in which a "set" names nothing but the fields that differ from
    /// the inner prefab or that 'old' named and that still fit. A component both sides have and 'old' added stays
    /// "add". An entry for an off key that cannot apply now stays, unless 'old' applied to 'inner' would hold the
    /// component and it can be switched: then it goes. A field a known class of a keyed list leaves out is its class
    /// default on both sides. Values are compared as JSON with every entity field looked up in 'references' (sorted by
    /// number, one row for every number the three texts hold): equal targets are equal whatever their numbers, and a
    /// target that is not present counts as empty. A component of an unknown type is compared as whole text. The
    /// result is an empty object when nothing has to be written.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<core::json::document> diff_part(
      const core::json::value &now,
      const core::json::value &inner,
      const core::json::value &old,
      std::span<const numbered_reference> references,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Joins a file with the prefabs inside it, on the calling thread. A prefab 'inner' does not find gets one
    /// placeholder entry with name, transform and prefab_instance, and what the file says about its parts is kept.
    /// HIERARCHY_TOO_DEEP and PREFAB_TOO_LARGE for a prefab; in a scene a copy that would lie too deep becomes a
    /// placeholder and the rest is joined.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<join_result> join(
      const prefab_file &file,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// The name a text around a copy of 'prefab' has to use for what it calls 'path' (both below the copy): the
    /// longest start of 'path' that is an old name of the prefab and names no part of it is replaced by the path
    /// its row gives, and again until the name names a part or no row fits. A name that names a part of the copy
    /// is never led, since another copy can have given those ids to another part. Nothing is led through a
    /// placeholder: nobody knows the names below a copy whose prefab is missing. 'path' itself when no row fits.
    /// Whoever leads a name through several copies goes from the outermost inwards, and again from the top until
    /// nothing changes: the name an inner prefab leads to can be one that the prefab around it has a row for.
    /// </summary>
    [[nodiscard]] CONJURE_API prefab_path lead_path(const prefab_path &path, const joined_tree &prefab);

    /// <summary>
    /// The first name of what 'path' names below a copy of 'prefab': 'path' led backwards through the prefab's
    /// rows, from row to row, whether or not an old name names a part again (the part that was led away keeps the
    /// first name, and a part that is put there anew takes the next free guid). A part's derived guid comes from
    /// this name (derived_member_guid). Whoever asks takes one step at a time: of all rows that fit, in the
    /// prefabs on the path and among the rows the open scene still holds, one whose new name reaches the end
    /// of the name goes first (it is about the part itself). Then a row of the scene before a row of a prefab,
    /// then the row that reaches furthest along the name, and among equal ones the innermost prefab's. When
    /// several rows of one file give the same new name, the one with the greatest old name counts. Today's name
    /// is led back only by a row whose new name the prefab gives a part today: the rows a copy left behind when
    /// it ended name parts that are gone.
    /// </summary>
    [[nodiscard]] CONJURE_API prefab_path first_path(const prefab_path &path, const joined_tree &prefab);

    /// <summary>
    /// The guid of the part an instance holds for the entry 'link' of its prefab, where 'root' is the guid of the
    /// instance's root: a name-based identifier (version 8), the same on every run. 'ordinal' tells apart several
    /// parts with one link in a file from before version 2, and is 0 for a part named by a path.
    /// </summary>
    [[nodiscard]] CONJURE_API core::uuid instance_member_guid(
      const core::uuid &root,
      const core::uuid &link,
      u32 ordinal
    );

    /// <summary>
    /// The first guid no entity of 'target' carries in the chain instance_member_guid(root, link, ordinal),
    /// instance_member_guid(that, link, ordinal) and so on. The same scene gives the same guid on every run.
    /// </summary>
    [[nodiscard]] CONJURE_API core::uuid free_member_guid(
      const scene &target,
      const core::uuid &root,
      const core::uuid &link,
      u32 ordinal
    );

    /// <summary>
    /// The derived guid of the part 'firstName' names below an owner with the guid 'owner': instance_member_guid from
    /// owner to owner along the path. A part keeps the guid of its first name when it gets a new path, so a part
    /// whose name was led is asked by the name it had first (first_path). An entity never changes its guid while it
    /// lives: where its path no longer derives the guid it has, the scene's "guids" list it.
    /// </summary>
    [[nodiscard]] CONJURE_API core::uuid derived_member_guid(const core::uuid &owner, const prefab_path &firstName);

    /// <summary>
    /// Ties a file from before version 2 to the prefabs it holds: for each entry of 'flat' the part it is in the
    /// version 2 form of the file. Three rules in this order, from the outermost instance inwards. By link: the entry's
    /// prefab_link names a part of an instance above it, directly or through that prefab's oldIds; when several entries
    /// carry one link, the one in the part's own place is tied, or none of them. By name: below a tied part, when
    /// equally many children of that name and kind are left on both sides. Else the entry is the file's own part.
    /// PREFAB_NOT_LOADED when 'inner' does not find a prefab the file names; the caller decides what a missing one
    /// means.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<older_match>> match_older_file(
      const ecs::entity_archive &flat,
      const prefab_lookup &inner
    );

    /// <summary>
    /// The version 2 text of a file from before version 2 (docs/design/13_scene.md): its entries tied by
    /// match_older_file, each copy written as an instance, and for each tied part what it lacks as removed and what
    /// differs from its prefab as set. So the text joined with 'inner' shows what the file showed, which is
    /// checked part by part before the text is returned. 'flat' is the file as its reader gave it, with the links
    /// and markers it has; 'kind' and 'name' are the file's. PREFAB_NOT_LOADED when 'inner' does not find a prefab
    /// the file names, BAD_FORMAT naming the first part that would not look as it does in the file, and what the
    /// join of the new text returns.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file> older_file_text(
      std::shared_ptr<const ecs::entity_archive> flat,
      prefab_file_kind kind,
      std::string_view name,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// The text of a prefab file of either version: read_prefab_file for version 2, and older_file_text for a file
    /// from before it, whose own root is read without the marker of the copy it was made from. 'fileName' is only
    /// used in messages. What those two and the older format's reader return.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file> read_prefab_text(
      const core::json::value &in,
      std::string_view fileName,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Joins a source of either version, keeping the exact bytes for conflict detection and Undo. The lookup
    /// supplies complete, acyclic dependencies. A missing or circular copy cannot stand in for an editable part.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_draft> read_prefab_draft(
      const assets::asset_id &id,
      std::string bytes,
      std::string_view fileName,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Captures the isolated scene as one prefab and checks the result by joining it again. The original root
    /// must still be the sole root. Adopt the returned draft only after its bytes have been saved successfully.
    /// No file or live entity changes here.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_draft> write_prefab_draft(
      const scene &source,
      const prefab_draft &draft,
      const prefab_lookup &inner
    );

    /// <summary>
    /// The text of a scene file of either version, for whoever writes an older scene as a file of today without
    /// opening it: read_prefab_file for version 2, and older_file_text for a file from before it, with the file's
    /// settings. 'fileName' is only used in messages. What those two and the older format's reader return.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file> read_scene_file_text(
      const core::json::value &in,
      std::string_view fileName,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Opens a scene's text of either version into 'target' (one copy, owned by 'owner') and returns what has to
    /// stay with the scene. 'fileName' is only used in messages. A copy whose prefab 'prefabs' does not find is a
    /// placeholder, and its text is kept.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<scene_text> open_scene_text(
      scene &target,
      const core::json::value &in,
      std::string_view fileName,
      const prefab_lookup &prefabs,
      scene_id owner,
      guid_policy guids
    );

    /// <summary>
    /// Gives a guid to every entity of the scene that has none, which is one a script or the raw ECS created. A
    /// scene's text names every entity by its guid, so whoever writes the text of a scene that was played calls this
    /// first. Two entities with one guid stay as they are, and writing the text refuses them: a new guid for either
    /// could break the references to it.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> name_entities(scene &target);

    /// <summary>
    /// A scene ready for a group edit. The names pair each live guid with its address in the file, including
    /// parts whose guid is derived. A part lifted without its owner becomes independent in this snapshot only.
    /// </summary>
    struct prefab_file_snapshot {
        prefab_file file = {};
        std::vector<listed_guid> names = {};
        bool detached = false;
    };

    /// <summary>
    /// Captures the scene as the writer does, as if the subtrees in lift had left their parents.
    /// No live object, prefab or retained text is changed.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file_snapshot> snapshot_scene(
      const scene &source,
      const scene_text &kept,
      const prefab_lookup &prefabs,
      std::span<const ecs::entity> lift = {}
    );

    /// <summary>
    /// Rewrites only typed entity fields in a file, including script list edits. A missing number clears the field.
    /// </summary>
    CONJURE_API void map_file_links(
      prefab_file &file,
      const ecs::component_registry &registry,
      const std::function<std::optional<u32>(const prefab_path &, u32, std::string_view)> &map
    );

    /// <summary>
    /// Checks the hierarchy of a proposed addition before loading components. A new copy must fit at its
    /// destination without turning into a placeholder. The existing scene does not count against the paste limit.
    /// </summary>
    [[nodiscard]] CONJURE_API core::status check_scene_addition(
      const prefab_file &file,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      usize existing
    );

    /// <summary>
    /// The text of 'source' as a file, old text first against 'kept', and what stays with the scene once that text
    /// is its file. A scene that holds no prefab and was not version 2 is written as version 1, byte for byte as
    /// save_scene writes it. A caller that writes a copy beside the file (the automatic copy) drops the returned
    /// 'kept'.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<written_scene> write_scene_text(
      const scene &source,
      const scene_text &kept,
      const prefab_lookup &prefabs
    );

    /// <summary>
    /// Says in 'kept' what a duplicate takes over from its original: 'twin' is what scene::duplicate_subtree made
    /// of 'original', and nothing has changed below either since. A part of a copy that went along and waits for a
    /// place waits in the duplicate for the same place there, under the duplicate's name: by the word of the same
    /// prefab's file when that prefab's copy was duplicated too, and by the scene's own word otherwise (the scene
    /// said it, or a copy that is not around the duplicate). A part that lost its tie, because its copy stayed
    /// behind, waits no longer: the duplicate is where it is seen. What went with a removed part of the original
    /// went with the duplicate's too. BAD_FORMAT when the two subtrees do not have the same shape.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> note_duplicate(
      scene_text &kept,
      const scene &source,
      ecs::entity original,
      ecs::entity twin,
      const prefab_lookup &prefabs
    );

    /// <summary>
    /// Records all twins made by one Duplicate together, reading the scene once. No rows change on failure.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> note_duplicate(
      scene_text &kept,
      const scene &source,
      ecs::entity original,
      std::span<const ecs::entity> copies,
      const prefab_lookup &prefabs
    );

    /// <summary>
    /// Finds the text of a prefab's file: nullptr while the file is missing or cannot be read. A step that is
    /// planned on texts (plan_scene_step) joins the prefabs itself, so it asks for their texts and not their trees.
    /// </summary>
    struct prefab_texts {
        const prefab_file *(*find)(void *user, const assets::asset_id &prefab) = nullptr;
        void *user = nullptr;
    };

    /// <summary>
    /// The part of a comparison to publish or discard. A field addresses one leaf of a set, including
    /// an entire list value. For keyed components entry identifies the edit within that same comparison.
    /// Resolve a display key again against the current comparison before planning.
    /// </summary>
    struct copy_change {
        enum class operation : u8 { ADD_PART, REMOVE_PART, MOVE, MOVE_OUT, SOURCE, COMPONENT, FIELD, ENABLED };

        prefab_path part = {};
        operation action = operation::COMPONENT;
        std::string component = {};
        std::string field = {};
        std::optional<usize> entry = {};
        // ADD_PART and REMOVE_PART: the parts below it that came or went with it (part_difference::below).
        std::vector<prefab_path> below = {};
    };

    /// <summary>
    /// A step on a copy in an open scene that changes only the scene's text.
    /// </summary>
    enum class scene_step : u8 {
        REVERT,                   // the scene stops saying anything about the copy but its name, transform, and place
        UNPACK,                   // every part of the copy becomes the scene's own; a prefab inside stays connected
        UNPACK_ALL                // the same, and every copy inside it and every copy that hangs below it is taken
                                  // apart with it: nothing in there is a copy of a prefab afterwards
    };

    /// <summary>
    /// The scene's text after 'step' on the copy rooted at 'root' (docs/design/13_scene.md). Nothing changes here:
    /// whoever asked brings the scene to the text (bring_scene_to_text), and back to the text of before for an
    /// Undo. The step is planned against the prefabs the scene shows, which are the versions its text was joined
    /// with: a prefab whose file changed since, or cannot be read any more, changes nothing for the other copies.
    /// 'prefabs' finds a prefab the scene was not joined with. 'texts' finds the files of the prefabs, and is asked
    /// only by an Unpack while a prefab inside the copy is missing, for what the files change there.
    ///
    /// BAD_FORMAT for a scene whose text is from before version 2, INVALID_ENTITY when 'root' is no entity of the
    /// scene, NOT_A_PREFAB_INSTANCE when it is no root of a copy, and PREFAB_NOT_LOADED while the copy's prefab is
    /// missing (the scene shows a placeholder); an Unpack also while a prefab inside the copy is missing and a file
    /// or the scene holds changes for its parts, or the copy's own file cannot be read then; and an Unpack of all
    /// while the prefab of any copy that is taken apart is missing. 'stoppedBy', when given, is set to the prefab
    /// that is missing for a PREFAB_NOT_LOADED. HIERARCHY_TOO_DEEP for a Revert that would bring back parts for
    /// which the scene has no room where the copy hangs: joined, such a copy would be shown as a missing prefab.
    /// A step is planned in one comparison of the scene, however many copies it takes apart.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file> plan_scene_step(
      const scene &source,
      const scene_text &kept,
      ecs::entity root,
      scene_step step,
      const prefab_texts &texts,
      const prefab_lookup &prefabs,
      assets::asset_id *stoppedBy = nullptr,
      const copy_change *only = nullptr
    );

    /// <summary>
    /// What an Apply or a Create writes: a prefab's file, and the open scene's text once that file is published.
    /// </summary>
    struct planned_prefab {
        assets::asset_id prefab = {};                      // the file that is written
        prefab_file file = {};                             // its new text
        prefab_file scene = {};                            // the scene's text from then on
        std::vector<ecs::entity> handed = {};              // the scene's own parts that the prefab takes: until
                                                           // the scene is saved, its file has them as its own
    };

    /// <summary>
    /// Plans Apply on the copy rooted at 'root' (docs/design/13_scene.md): the prefab's file takes what the scene
    /// says about this copy and the parts that hang in it, and the scene's text stops saying it. Nothing changes
    /// here. Whoever asked writes the file, publishes it, and brings the scene to the text (bring_scene_to_text): a
    /// part that changed hands keeps its guid, so it stays the same entity. A part the prefab lost while the scene
    /// kept it gets the id it had there. 'texts' finds the files of the prefabs as they are now, which the scene
    /// should show: let it follow first.
    ///
    /// BAD_FORMAT for a scene whose text is from before version 2, and when the new file would not show what the
    /// copy shows (the message names the part), INVALID_ENTITY when 'root' is no entity of the scene,
    /// NOT_A_PREFAB_INSTANCE when it is no root of a copy, PREFAB_NOT_LOADED while the copy's prefab is missing, and
    /// HIERARCHY_CYCLE when a prefab that goes along holds the applied one.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<planned_prefab> plan_scene_apply(
      const scene &source,
      const scene_text &kept,
      ecs::entity root,
      const prefab_texts &texts,
      const prefab_lookup &prefabs,
      const copy_change *only = nullptr,
      bool insidePrefab = false
    );

    /// <summary>
    /// Plans Create on 'part' of the open scene: what one sees below the part becomes the file of the new prefab
    /// 'created', named 'name', and the part its first instance. A part of a copy becomes a prefab the scene put
    /// into that copy, which the copy's own Apply takes later. Nothing changes here, as for plan_scene_apply.
    ///
    /// BAD_FORMAT for a scene whose text is from before version 2, INVALID_ENTITY when 'part' is no entity of the
    /// scene, and PREFAB_NOT_LOADED when a prefab inside the part is missing.
    /// </summary>
    // The ids of the new prefab's parts derive from 'created' and their order, so planning the same scene again
    // gives the same file, also once that file is published.
    [[nodiscard]] CONJURE_API core::result<planned_prefab> plan_scene_create(
      const scene &source,
      const scene_text &kept,
      ecs::entity part,
      const assets::asset_id &created,
      std::string_view name,
      const prefab_texts &texts,
      const prefab_lookup &prefabs
    );

    /// <summary>
    /// The text of a file after the copies at 'copies' are taken apart in it, each as the Unpack of
    /// plan_scene_step does it: what the file shows stays, every part of such a copy becomes the file's own, and
    /// a prefab inside it stays connected. A prefab's file gets a row in "oldIds" from each old name to the new
    /// one, so whoever names a part of the prefab by its old name is led to it (lead_path). 'copies' names each
    /// copy as the file does: the id of an instance, or the path of a part that a change makes a copy. The file
    /// is joined once, with the prefabs 'prefabs' finds, and compared once, however many copies there are.
    /// 'texts' is asked as plan_scene_step asks it.
    ///
    /// BAD_FORMAT for a file from before version 2, NOT_A_PREFAB_INSTANCE when the file shows no copy at one of
    /// the paths, and PREFAB_NOT_LOADED as an Unpack answers it. Nothing is taken apart then.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<prefab_file> unpack_in_file(
      const prefab_file &file,
      std::span<const prefab_path> copies,
      const prefab_texts &texts,
      const prefab_lookup &prefabs,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// How many changes the open scene holds for the copy rooted at 'root', as the banner of the copy says it: a
    /// component of a part that differs counts once, with its switch; a part that was removed, moved, or made a copy
    /// of another prefab counts once more; and so does each part the scene added below the copy, and each part of
    /// another copy that hangs in it. Name, transform, and place of the copy's own root are no changes. The errors
    /// are plan_scene_step's, without the ones for a missing prefab: a placeholder has no changes to count.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<u32> count_scene_changes(
      const scene &source,
      const scene_text &kept,
      ecs::entity root,
      const prefab_lookup &prefabs
    );

    /// <summary>
    /// One end of a comparison. The parent identity distinguishes a reorder from a move between
    /// equally named parents. Positions start at one. Component entity fields use the comparison's links.
    /// </summary>
    struct compared_part {
        std::string name = {};
        std::string hierarchy = {};
        prefab_path parent = {};
        std::string parentName = {};
        std::string parentHierarchy = {};
        assets::asset_id prefab = {};
        u32 position = 0;
        core::json::document components = {};
    };

    /// <summary>
    /// One part mentioned by the copy. The edit identifies the changed fields, including explicit
    /// choices that equal the default. An absent side distinguishes an addition from a removal.
    /// An added or removed part speaks for everything below it that came or went with it: those parts have no
    /// difference of their own. 'below' names them, without what comes with the prefab of an added copy.
    /// </summary>
    struct part_difference {
        file_change edit = {};
        std::vector<prefab_path> below = {};
        std::optional<compared_part> inherited = {};
        std::optional<compared_part> current = {};
        bool movedOut = false;
    };

    /// <summary>
    /// A reference number common to both sides of the comparison, with its stable path and display name.
    /// </summary>
    struct comparison_link {
        u32 number = 0;
        prefab_path path = {};
        std::string hierarchy = {};
        bool local = false;
    };

    /// <summary>
    /// The copy against its joined defaults. The count is the banner's. Root placement and names are
    /// shown separately and inactive changes have no live values to compare.
    /// </summary>
    struct copy_comparison {
        prefab_path root = {};
        std::string sourceName = {};
        u32 count = 0;
        std::vector<part_difference> parts = {};
        std::vector<comparison_link> links = {};
    };

    /// <summary>
    /// Inspect one connected copy, using the source versions the scene actually shows. No file is read
    /// or changed. A missing prefab cannot supply a baseline.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<copy_comparison> compare_scene_copy(
      const scene &source,
      const scene_text &kept,
      ecs::entity root,
      const prefab_lookup &prefabs
    );

    /// <summary>
    /// What bring_scene_to_text did.
    /// </summary>
    struct brought_scene {
        scene_text kept = {};                              // what stays beside the scene from now on
        std::vector<ecs::entity> entities = {};            // the entity of every part the text names, in its order
        std::vector<ecs::entity> created = {};             // those among them that were made for it
        std::vector<core::uuid> destroyed = {};            // the guids of the entities that are gone
        std::vector<ecs::entity> gone = {};                // those entities, in the same order
        std::vector<assets::asset_id> missing = {};        // prefabs the text holds that were not found
        std::vector<assets::asset_id> bound = {};          // the assets the entities refer to, when 'assets' was given
    };

    /// <summary>
    /// Brings a scene's entities to what 'text' says. The text is joined with the prefab versions 'kept' was
    /// joined with, and 'prefabs' is asked only for a prefab that is not among them: a caller that wants the
    /// copies to follow today's prefabs hands in a 'kept' without versions.
    ///
    /// Parts are matched by the name the text has for them (their path), and a part that got a new name by its guid,
    /// which no step changes. So an entity whose part the text still names stays the same entity: it gets the
    /// components, the parent, and the place among its siblings that the text gives it, and a reference to it, a
    /// selection, or an undo step goes on working. A part without an entity gets one, with the guid the text gives
    /// it. An entity whose part the text no longer names is destroyed, with what hangs below it and is not named
    /// either. The roots stand in the text's order. The scene's name and settings stay as they are. With 'assets',
    /// the asset references of the entities are bound as at loading.
    ///
    /// 'text' is a version 2 scene text (BAD_FORMAT otherwise). That, an entity the text cannot name, and the
    /// errors of the join are returned before anything changes but the guids that name_entities gives. An error
    /// after that leaves the scene in between: the caller reads the scene again.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<brought_scene> bring_scene_to_text(
      scene &target,
      const scene_text &kept,
      const prefab_file &text,
      const prefab_lookup &prefabs,
      assets::asset_manager *assets = nullptr
    );

    /// <summary>
    /// Lets every copy in an open scene follow its prefab as 'prefabs' publishes it now, all in one go. The scene
    /// is a file too: its text is taken against the versions the copies show ('kept'), so it says what the scene
    /// changed itself and nothing a prefab had; then it is joined with today's prefabs and the entities are brought
    /// to the result (bring_scene_to_text). An entity whose part is still there stays the same entity, with the
    /// scene's own changes; a part a prefab got is made, and one it lost is destroyed.
    ///
    /// Names are led at once: where a prefab arrives with old names (old_name), the scene's text and the rows the
    /// scene still holds are led through them, on both sides, and the entity of a part that got a new path stays
    /// that entity. A prefab that publishes nothing at the moment keeps the version its copies show. A copy that
    /// would lie too deep becomes a placeholder, as at opening.
    ///
    /// The text says the same before and after: following is no change of the scene. Whoever asked keeps the
    /// returned 'kept' beside the scene. BAD_FORMAT for a scene whose text is from before version 2, whose copies
    /// are not tied to their prefabs. Otherwise the errors of bring_scene_to_text, with the same promise: one that
    /// is returned before anything changes leaves the scene as it was.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<brought_scene> follow_scene(
      scene &target,
      const scene_text &kept,
      const prefab_lookup &prefabs,
      assets::asset_manager *assets = nullptr
    );

    /// <summary>
    /// What 'kept' says about the entities below 'roots' (each with its subtree): every entry of the text, and of
    /// the lists beside it, whose name starts with one of those entities, and the versions of the prefabs they are
    /// copies of. Whoever takes entities out of an open version 2 scene and may put them back (the Undo of a
    /// Delete) keeps this with them: the next text of the scene no longer holds it.
    /// </summary>
    [[nodiscard]] CONJURE_API scene_text said_about(
      const scene &source,
      const scene_text &kept,
      std::span<const ecs::entity> roots
    );

    /// <summary>
    /// Puts back into 'kept' what 'said' holds (said_about) about entities that are in the scene again: every
    /// entry 'kept' has none for under the same name, and the version of every prefab 'kept' has none of. Where
    /// both speak, 'kept' is the newer word and stays. The entities must show the versions 'kept' holds: see
    /// shows_other_versions.
    /// </summary>
    CONJURE_API void say_again(scene_text &kept, const scene_text &said);

    /// <summary>
    /// True when 'said' holds a version of a prefab that is not the one 'kept' holds of it: entities that are
    /// put back as 'said' knew them would stand beside copies of the same prefab in another version, and a scene
    /// shows one version of each prefab.
    /// </summary>
    [[nodiscard]] CONJURE_API bool shows_other_versions(const scene_text &kept, const scene_text &said);

    /// <summary>
    /// follow_scene towards the versions 'said' holds: the copies of those prefabs are led to them, and every
    /// other copy stays as it is. So entities can be put back among copies of their own versions, and all of
    /// them follow to today's prefabs afterwards.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<brought_scene> show_versions_of(
      scene &target,
      const scene_text &kept,
      const scene_text &said,
      const prefab_lookup &prefabs,
      assets::asset_manager *assets = nullptr
    );

    /// <summary>
    /// Says in 'kept' that a copy of 'prefab' made from 'tree' came into the scene: the version is recorded when
    /// 'kept' has none of that prefab. False when it has another one; the caller lets the scene follow before the
    /// copy is made, so that every copy of a prefab shows the same version.
    /// </summary>
    CONJURE_API bool note_version(
      scene_text &kept,
      const assets::asset_id &prefab,
      std::shared_ptr<const joined_tree> tree
    );
}
