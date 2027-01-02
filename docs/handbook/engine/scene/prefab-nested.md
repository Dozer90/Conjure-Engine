---
kind: header
---

[Engine](../../engine.md) → [Scene](../scene.md)

# prefab_nested.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/scene/prefab_nested.h` |
| C++ guides | [Scene files, prefabs and snapshots](guides/scene-files-and-prefabs.md) |

<p>Connected prefabs: a prefab or scene file that holds another prefab names it and says what it changed, and no longer carries a copy of its parts. This header is the shared vocabulary of that work and is declared ahead of it: the types are final, the functions have no definition yet, and nothing in the engine calls them.</p>

## Structs

| File | Description |
|---|---|
| [`brought_scene`](prefab-nested/brought-scene.md) | What <code>bring_scene_to_text</code> did. |
| [`compared_part`](prefab-nested/compared-part.md) | One end of a comparison. The parent identity distinguishes a reorder from a move between equally named parents. Positions start at one. Component entity fields use the comparison&#x27;s links. |
| [`comparison_link`](prefab-nested/comparison-link.md) | A reference number common to both sides of the comparison, with its stable path and display name. |
| [`copy_change`](prefab-nested/copy-change.md) | The part of a comparison to publish or discard. A field addresses one leaf of a set, including an entire list value. For keyed components entry identifies the edit within that same comparison. Resolve a display key again against the current comparison before planning. |
| [`copy_comparison`](prefab-nested/copy-comparison.md) | The copy against its joined defaults. The count is the banner&#x27;s. Root placement and names are shown separately and inactive changes have no live values to compare. |
| [`file_change`](prefab-nested/file-change.md) | What a file says about one part of a prefab inside it (&quot;changes&quot;). <code>components</code> has one member per component or off key, each holding exactly one of &quot;set&quot; (the fields that differ), &quot;add&quot; (the whole component, which the inner prefab does not have), &quot;removed&quot; (<code>true</code>) and &quot;list&quot; (the entries of a keyed list, see <code><a href="../ecs/component/keyed-list-hook.html">ecs::keyed_list_hook</a></code>). An off key only takes &quot;add&quot; (off here) or &quot;removed&quot; (on here). |
| [`file_entity`](prefab-nested/file-entity.md) | An own part of a file (&quot;entities&quot;). <code>components</code> is the object a version 1 file has for an entity, without <code><a href="components/prefab-instance.html">prefab_instance</a></code>, <code><a href="components/prefab-link.html">prefab_link</a></code> and parent; an off key (&quot;name:off&quot;) stands beside its component. |
| [`file_instance`](prefab-nested/file-instance.md) | A prefab inside a file (&quot;instances&quot;). Name and transform of its root are said here and nowhere else. |
| [`file_reference`](prefab-nested/file-reference.md) | One row of &quot;references&quot;: the number an entity field holds, and the part it names. A row is never moved, used for another part or deleted, and two numbers may name one part. |
| [`join_result`](prefab-nested/join-result.md) | A joined file, and what its text says that could not be done at the moment. |
| [`joined_entry`](prefab-nested/joined-entry.md) | One row of a joined tree&#x27;s table, for the archive entry with the same index. |
| [`joined_tree`](prefab-nested/joined-tree.md) | A file joined with the prefabs inside it: every part as an archive entry, and the table that says whose each one is. <code>oldIds</code> are the file&#x27;s rows, which whoever joins around this tree leads names through. <code>waiting</code> is sorted by entry. <code>madeFrom</code> is one number for what the tree was made from: the text of its file, and the same number of every prefab inside. Two trees of one prefab with the same number say the same while the component types are the same, so a prefab that is merely loaded again is no new version to its copies. 0 means that nobody knows, and is the same as nothing: a tree made in memory, or one with a prefab inside that is missing. |
| [`joined_version`](prefab-nested/joined-version.md) | One version of a prefab that copies in a scene were joined with. |
| [`kept_switch`](prefab-nested/kept-switch.md) | An off key a text gives a part that holds the component, while the component&#x27;s type cannot be switched (<code>ecs::component_info::is_switchable</code>): the part shows the component on, and the key waits in the text. |
| [`kept_wait`](prefab-nested/kept-wait.md) | A part made since a scene&#x27;s text was taken that waits for a place (the duplicate of a part that waits). The text does not know the part yet, so nothing else says where it wants to be. |
| [`listed_guid`](prefab-nested/listed-guid.md) | One row of &quot;guids&quot;: the guid of a part whose guid is not the derived one (<code>derived_member_guid</code>). |
| [`numbered_reference`](prefab-nested/numbered-reference.md) | What one number in the entity fields of a text stands for. An entity field holds its number the way files write an entity today: as the archive-local entity with that index (<code>ecs::entity::archive_local</code>). |
| [`old_name`](prefab-nested/old-name.md) | One row of &quot;<code>oldIds</code>&quot;: a name a part had, and the path it got then. <code>was</code> of one id is an id of a file from before version 2 or an own part that went into a prefab, a longer one a path inside this file that a part had before it got a new one. Whoever names a part of this prefab by an old name is led to it (<code>lead_path</code>). A row is never changed once it is written: a part that got a new path twice has two rows, and a name is led from one to the next. An old name that has a row gets no second one. <code>now</code> is the name as the prefabs inside knew the part before their own rows, so each file&#x27;s rows are steps of its own. A copy that ends in a file (unpacked, another prefab, removed) leaves its prefab&#x27;s rows there, under its path. |
| [`older_match`](prefab-nested/older-match.md) | The result of <code>match_older_file</code> for one archive entry. |
| [`part_difference`](prefab-nested/part-difference.md) | One part mentioned by the copy. The edit identifies the changed fields, including explicit choices that equal the default. An absent side distinguishes an addition from a removal. An added or removed part speaks for everything below it that came or went with it: those parts have no difference of their own. <code>below</code> names them, without what comes with the prefab of an added copy. |
| [`part_place`](prefab-nested/part-place.md) | Where a part hangs. |
| [`planned_prefab`](prefab-nested/planned-prefab.md) | What an Apply or a Create writes: a prefab&#x27;s file, and the open scene&#x27;s text once that file is published. |
| [`prefab_draft`](prefab-nested/prefab-draft.md) | A prefab open for editing. <code>bytes</code> and <code>tree</code> are the source as read or last saved. Instantiate its archive once in an empty scene with <code>guid_policy::KEEP</code>. <code>kept</code> is the private scene&#x27;s working text, including the versions of its nested copies. Following a copy may change it without changing <code>bytes</code>. |
| [`prefab_file`](prefab-nested/prefab-file.md) | A version 2 file in memory, as it is read and written. Every list is sorted (entities and instances by guid with a prefab&#x27;s root first, changes and guids by path, references by number, <code>oldIds</code> by old name), so the same content always gives the same text. |
| [`prefab_file_snapshot`](prefab-nested/prefab-file-snapshot.md) | A scene ready for a group edit. The names pair each live guid with its address in the file, including parts whose guid is derived. A part lifted without its owner becomes independent in this snapshot only. |
| [`prefab_lookup`](prefab-nested/prefab-lookup.md) | Where a function finds the prefabs a file names. <code>find</code> returns the tree the prefab is published with at the moment, or <code>nullptr</code> while it is missing or failed. Tests hand in prefabs that exist only in memory. |
| [`prefab_path`](prefab-nested/prefab-path.md) | The name of a part inside a file: 1 to <code>MAX_PREFAB_PATH_LENGTH</code> ids from the outermost owner inwards. One id names an own part or an instance of the file, each further id a part of the prefab the id before it names. Empty where a field says &quot;none&quot; (no parent, at the start). Ordered id by id, which is the order files are sorted in. |
| [`prefab_reference`](prefab-nested/prefab-reference.md) | The target of one entity field. Two are the same reference when kind, path and entity agree. An <code>OUTSIDE</code> one is never written into a prefab file: there the field is empty for a new part and left out for one the prefab already has. |
| [`prefab_texts`](prefab-nested/prefab-texts.md) | Finds the text of a prefab&#x27;s file: <code>nullptr</code> while the file is missing or cannot be read. A step that is planned on texts (<code>plan_scene_step</code>) joins the prefabs itself, so it asks for their texts and not their trees. |
| [`scene_text`](prefab-nested/scene-text.md) | What stays with an opened scene so that it can be written again without losing what its text said. Every reader and writer of a scene&#x27;s text goes through <code>open_scene_text</code> and <code>write_scene_text</code>, or these are lost. |
| [`waiting_part`](prefab-nested/waiting-part.md) | A part of a joined tree that hangs at the nearest place that is left, because the parent a text gives it is not there at the moment. It goes home when that parent is back, also when a file around this tree brings it back (a copy inside gets another prefab there). |
| [`written_scene`](prefab-nested/written-scene.md) | A scene&#x27;s text, and what stays with the scene after it. |

## Enumerations

### `copy_change::operation` {#symbol-copy-change-operation}

```cpp
enum class operation : u8 { ADD_PART, REMOVE_PART, MOVE, MOVE_OUT, SOURCE, COMPONENT, FIELD, ENABLED };
```

### `older_tie` {#symbol-older-tie}

```cpp
enum class older_tie : u8 {
    BY_LINK,    // placed root, or a link to a part of an instance above it, directly or through oldIds
    BY_NAME,    // below a tied part, where equally many children of that name and kind are left on both sides
    OWN         // neither: the file's own part
};
```

How an entry of a file from before version 2 was tied to the prefabs it holds. For matching only, the caller omits a legacy prefab&#x27;s own root marker, keeping its link and the source file intact. That root is <code>OWN</code>. A placed root with a marker starts a copy as <code>BY_LINK</code>, in a scene or inside a prefab. Each starts with its own single id.

### `prefab_file_kind` {#symbol-prefab-file-kind}

```cpp
enum class prefab_file_kind : u8 {
    PREFAB,     // "conjure.prefab": the first of 'entities' is the root, the only part without a parent
    SCENE       // "conjure.scene": 'settings' and 'guids', and every part without a parent is a root
};
```

Which of the two formats a file is.

### `prefab_reference_kind` {#symbol-prefab-reference-kind}

```cpp
enum class prefab_reference_kind : u8 {
    NONE,       // the field is empty
    PART,       // a part of the file the value stands in
    OUTSIDE     // something that file does not hold: an entity of the scene around a copy
};
```

What an entity field means where a value is compared or written.

### `scene_step` {#symbol-scene-step}

```cpp
enum class scene_step : u8 {
    REVERT,                   // the scene stops saying anything about the copy but its name, transform, and place
    UNPACK,                   // every part of the copy becomes the scene's own; a prefab inside stays connected
    UNPACK_ALL                // the same, and every copy inside it and every copy that hangs below it is taken
                              // apart with it: nothing in there is a copy of a prefab afterwards
};
```

A step on a copy in an open scene that changes only the scene&#x27;s text.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-FIRST_REFERENCE_NUMBER"></a><code>FIRST_REFERENCE_NUMBER</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><a href="../core/types.html#symbol-u32">u32</a>{<span class="mi">1</span>} &lt;&lt; <span class="mi">20</span></code> | The first number of <code>references</code>. Smaller ones are the places of a version 1 file. |
| <a id="variable-MAX_PREFAB_PARTS"></a><code>MAX_PREFAB_PARTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">250000</span></code> | The most parts one prefab has when it is joined. Counted per prefab, never per scene. |
| <a id="variable-MAX_PREFAB_PATH_LENGTH"></a><code>MAX_PREFAB_PATH_LENGTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature">MAX_HIERARCHY_DEPTH</code> | The most ids a path holds: one per level of prefabs inside each other, plus the part. |
| <a id="variable-NESTED_FORMAT_VERSION"></a><code>NESTED_FORMAT_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">2</span></code> | The version a file is written with once it holds a prefab. <code>SCENE_FORMAT_VERSION</code> stays the version of all others. |
| <a id="variable-NO_ENTRY"></a><code>NO_ENTRY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>xFFFFFFFFu</code> | &quot;No entry&quot; in a table that names archive entries. |
| <a id="variable-OLD_NAME_SEPARATOR"></a><code>OLD_NAME_SEPARATOR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <span class="k">char</span></code> | <code class="signature"><span class="s">'/'</span></code> | Joins the ids of an old name that is a path, as a key of <code>oldIds</code>. |
| <a id="variable-ORDER_STEP"></a><code>ORDER_STEP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1024</span></code> | The distance between the <code>order</code> values a writer gives neighbours, so that a part put between two of them changes one line. |
| <a id="variable-REFERENCE_NUMBER_END"></a><code>REFERENCE_NUMBER_END</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><a href="../core/types.html#symbol-u32">u32</a>{<span class="mi">1</span>} &lt;&lt; <span class="mi">31</span></code> | One past the largest number of <code>references</code>: a path&#x27;s number is <code>FIRST_REFERENCE_NUMBER</code> plus its hash modulo the span up to here, and the next free one when that is taken. |

## Functions

### Public

#### `apply_part` {#function-apply-part}

<div class="function-declaration" id="function-apply-part-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../core/json/document/json-document.html">core::json::document</a>&gt; apply_part(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;inner,
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;change,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry,
    std::vector&lt;std::string&gt; *unapplied = nullptr);</code></pre></div>

<p>The components of a part of the inner prefab with one entry of &quot;changes&quot; applied. <code>inner</code> and the result are objects as <code>file_entity::components</code>, <code>change</code> is the object of <code>file_change::components</code>. It takes the whole part because an entry for an off key depends on the component beside it: one whose component the part does not hold, or that cannot be switched at the moment (<code>ecs::component_info::is_switchable</code>), is not applied. An entry of a keyed list is matched by its key and its place among equal keys. Every member that could not be applied is named in <code>unapplied</code> when given; such an entry is kept by its file and is no error.</p>

#### `bring_scene_to_text` {#function-bring-scene-to-text}

<div class="function-declaration" id="function-bring-scene-to-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/brought-scene.html">brought_scene</a>&gt; bring_scene_to_text(
    <a href="scene/scene.html">scene</a> &amp;target,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;text,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <a href="../assets/asset-manager/asset-manager.html">assets::asset_manager</a> *assets = nullptr);</code></pre></div>

<p>Brings a scene&#x27;s entities to what <code>text</code> says. The text is joined with the prefab versions <code>kept</code> was joined with, and <code>prefabs</code> is asked only for a prefab that is not among them: a caller that wants the copies to follow today&#x27;s prefabs hands in a <code>kept</code> without versions. Parts are matched by the name the text has for them (their path), and a part that got a new name by its guid, which no step changes. So an entity whose part the text still names stays the same entity: it gets the components, the parent, and the place among its siblings that the text gives it, and a reference to it, a selection, or an undo step goes on working. A part without an entity gets one, with the guid the text gives it. An entity whose part the text no longer names is destroyed, with what hangs below it and is not named either. The roots stand in the text&#x27;s order. The scene&#x27;s name and settings stay as they are. With <code>assets</code>, the asset references of the entities are bound as at loading. <code>text</code> is a version 2 scene text (<code>BAD_FORMAT</code> otherwise). That, an entity the text cannot name, and the errors of the join are returned before anything changes but the guids that <code>name_entities</code> gives. An error after that leaves the scene in between: the caller reads the scene again.</p>

#### `check_scene_addition` {#function-check-scene-addition}

<div class="function-declaration" id="function-check-scene-addition-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result.html#symbol-status">core::status</a> check_scene_addition(
    <span class="k">const</span> <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;file,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry,
    <a href="../core/types.html#symbol-usize">usize</a> existing);</code></pre></div>

<p>Checks the hierarchy of a proposed addition before loading components. A new copy must fit at its destination without turning into a placeholder. The existing scene does not count against the paste limit.</p>

#### `compare_scene_copy` {#function-compare-scene-copy}

<div class="function-declaration" id="function-compare-scene-copy-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/copy-comparison.html">copy_comparison</a>&gt; compare_scene_copy(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <a href="../ecs/entity/entity.html">ecs::entity</a> root,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs);</code></pre></div>

<p>Inspect one connected copy, using the source versions the scene actually shows. No file is read or changed. A missing prefab cannot supply a baseline.</p>

#### `count_scene_changes` {#function-count-scene-changes}

<div class="function-declaration" id="function-count-scene-changes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../core/types.html#symbol-u32">u32</a>&gt; count_scene_changes(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <a href="../ecs/entity/entity.html">ecs::entity</a> root,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs);</code></pre></div>

<p>How many changes the open scene holds for the copy rooted at <code>root</code>, as the banner of the copy says it: a component of a part that differs counts once, with its switch; a part that was removed, moved, or made a copy of another prefab counts once more; and so does each part the scene added below the copy, and each part of another copy that hangs in it. Name, transform, and place of the copy&#x27;s own root are no changes. The errors are <code>plan_scene_step</code>&#x27;s, without the ones for a missing prefab: a placeholder has no changes to count.</p>

#### `derived_member_guid` {#function-derived-member-guid}

<div class="function-declaration" id="function-derived-member-guid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/uuid/uuid.html">core::uuid</a> derived_member_guid(
    <span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a> &amp;owner,
    <span class="k">const</span> <a href="prefab-nested/prefab-path.html">prefab_path</a> &amp;firstName);</code></pre></div>

<p>The derived guid of the part <code>firstName</code> names below an owner with the guid <code>owner</code>: <code>instance_member_guid</code> from owner to owner along the path. A part keeps the guid of its first name when it gets a new path, so a part whose name was led is asked by the name it had first (<code>first_path</code>). An entity never changes its guid while it lives: where its path no longer derives the guid it has, the scene&#x27;s &quot;guids&quot; list it.</p>

#### `diff_part` {#function-diff-part}

<div class="function-declaration" id="function-diff-part-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../core/json/document/json-document.html">core::json::document</a>&gt; diff_part(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;now,
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;inner,
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;old,
    std::span&lt;<span class="k">const</span> <a href="prefab-nested/numbered-reference.html">numbered_reference</a>&gt; references,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>The entry to write for a part that holds <code>now</code> where the inner prefab holds <code>inner</code> and the file said <code>old</code> (an empty object for nothing). Old text first: a member of <code>old</code> that still gives what is there stays exactly as it is, and only otherwise a new one is made, in which a &quot;set&quot; names nothing but the fields that differ from the inner prefab or that <code>old</code> named and that still fit. A component both sides have and <code>old</code> added stays &quot;add&quot;. An entry for an off key that cannot apply now stays, unless <code>old</code> applied to <code>inner</code> would hold the component and it can be switched: then it goes. A field a known class of a keyed list leaves out is its class default on both sides. Values are compared as JSON with every entity field looked up in <code>references</code> (sorted by number, one row for every number the three texts hold): equal targets are equal whatever their numbers, and a target that is not present counts as empty. A component of an unknown type is compared as whole text. The result is an empty object when nothing has to be written.</p>

#### `file_asset_ids` {#function-file-asset-ids}

<div class="function-declaration" id="function-file-asset-ids-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;<a href="../assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; file_asset_ids(
    <span class="k">const</span> <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;file,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>Every asset a version 2 file names itself, sorted, each once: the prefabs of its instances and of its &quot;prefab&quot; entries, and each asset field of a component it gives a part (in &quot;entities&quot;, and in the &quot;set&quot; and &quot;add&quot; of &quot;changes&quot;) whose type can be read at the moment. What the prefabs inside it name is theirs. The fields of a keyed list (a script&#x27;s) are not followed, as a version 1 file&#x27;s are not: the importer lists none of them as a dependency.</p>

#### `first_path` {#function-first-path}

<div class="function-declaration" id="function-first-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prefab-nested/prefab-path.html">prefab_path</a> first_path(
    <span class="k">const</span> <a href="prefab-nested/prefab-path.html">prefab_path</a> &amp;path,
    <span class="k">const</span> <a href="prefab-nested/joined-tree.html">joined_tree</a> &amp;prefab);</code></pre></div>

<p>The first name of what <code>path</code> names below a copy of <code>prefab</code>: <code>path</code> led backwards through the prefab&#x27;s rows, from row to row, whether or not an old name names a part again (the part that was led away keeps the first name, and a part that is put there anew takes the next free guid). A part&#x27;s derived guid comes from this name (<code>derived_member_guid</code>). Whoever asks takes one step at a time: of all rows that fit, in the prefabs on the path and among the rows the open scene still holds, one whose new name reaches the end of the name goes first (it is about the part itself). Then a row of the scene before a row of a prefab, then the row that reaches furthest along the name, and among equal ones the innermost prefab&#x27;s. When several rows of one file give the same new name, the one with the greatest old name counts. Today&#x27;s name is led back only by a row whose new name the prefab gives a part today: the rows a copy left behind when it ended name parts that are gone.</p>

#### `follow_scene` {#function-follow-scene}

<div class="function-declaration" id="function-follow-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/brought-scene.html">brought_scene</a>&gt; follow_scene(
    <a href="scene/scene.html">scene</a> &amp;target,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <a href="../assets/asset-manager/asset-manager.html">assets::asset_manager</a> *assets = nullptr);</code></pre></div>

<p>Lets every copy in an open scene follow its prefab as <code>prefabs</code> publishes it now, all in one go. The scene is a file too: its text is taken against the versions the copies show (<code>kept</code>), so it says what the scene changed itself and nothing a prefab had; then it is joined with today&#x27;s prefabs and the entities are brought to the result (<code>bring_scene_to_text</code>). An entity whose part is still there stays the same entity, with the scene&#x27;s own changes; a part a prefab got is made, and one it lost is destroyed. Names are led at once: where a prefab arrives with old names (<code><a href="prefab-nested/old-name.html">old_name</a></code>), the scene&#x27;s text and the rows the scene still holds are led through them, on both sides, and the entity of a part that got a new path stays that entity. A prefab that publishes nothing at the moment keeps the version its copies show. A copy that would lie too deep becomes a placeholder, as at opening. The text says the same before and after: following is no change of the scene. Whoever asked keeps the returned <code>kept</code> beside the scene. <code>BAD_FORMAT</code> for a scene whose text is from before version 2, whose copies are not tied to their prefabs. Otherwise the errors of <code>bring_scene_to_text</code>, with the same promise: one that is returned before anything changes leaves the scene as it was.</p>

#### `free_member_guid` {#function-free-member-guid}

<div class="function-declaration" id="function-free-member-guid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/uuid/uuid.html">core::uuid</a> free_member_guid(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;target,
    <span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a> &amp;root,
    <span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a> &amp;link,
    <a href="../core/types.html#symbol-u32">u32</a> ordinal);</code></pre></div>

<p>The first guid no entity of <code>target</code> carries in the chain <code><a href="#function-instance-member-guid-1">instance_member_guid</a>(root, link, ordinal)</code>, <code><a href="#function-instance-member-guid-1">instance_member_guid</a>(that, link, ordinal)</code> and so on. The same scene gives the same guid on every run.</p>

#### `instance_member_guid` {#function-instance-member-guid}

<div class="function-declaration" id="function-instance-member-guid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/uuid/uuid.html">core::uuid</a> instance_member_guid(
    <span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a> &amp;root,
    <span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a> &amp;link,
    <a href="../core/types.html#symbol-u32">u32</a> ordinal);</code></pre></div>

<p>The guid of the part an instance holds for the entry <code>link</code> of its prefab, where <code>root</code> is the guid of the instance&#x27;s root: a name-based identifier (version 8), the same on every run. <code>ordinal</code> tells apart several parts with one link in a file from before version 2, and is 0 for a part named by a path.</p>

#### `join` {#function-join}

<div class="function-declaration" id="function-join-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/join-result.html">join_result</a>&gt; join(
    <span class="k">const</span> <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;file,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>Joins a file with the prefabs inside it, on the calling thread. A prefab <code>inner</code> does not find gets one placeholder entry with name, transform and <code><a href="components/prefab-instance.html">prefab_instance</a></code>, and what the file says about its parts is kept. <code>HIERARCHY_TOO_DEEP</code> and <code>PREFAB_TOO_LARGE</code> for a prefab; in a scene a copy that would lie too deep becomes a placeholder and the rest is joined.</p>

#### `lead_path` {#function-lead-path}

<div class="function-declaration" id="function-lead-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prefab-nested/prefab-path.html">prefab_path</a> lead_path(
    <span class="k">const</span> <a href="prefab-nested/prefab-path.html">prefab_path</a> &amp;path,
    <span class="k">const</span> <a href="prefab-nested/joined-tree.html">joined_tree</a> &amp;prefab);</code></pre></div>

<p>The name a text around a copy of <code>prefab</code> has to use for what it calls <code>path</code> (both below the copy): the longest start of <code>path</code> that is an old name of the prefab and names no part of it is replaced by the path its row gives, and again until the name names a part or no row fits. A name that names a part of the copy is never led, since another copy can have given those ids to another part. Nothing is led through a placeholder: nobody knows the names below a copy whose prefab is missing. <code>path</code> itself when no row fits. Whoever leads a name through several copies goes from the outermost inwards, and again from the top until nothing changes: the name an inner prefab leads to can be one that the prefab around it has a row for.</p>

#### `map_file_links` {#function-map-file-links}

<div class="function-declaration" id="function-map-file-links-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> map_file_links(
    <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;file,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry,
    <span class="k">const</span> std::function&lt;std::optional&lt;<a href="../core/types.html#symbol-u32">u32</a>&gt;(<span class="k">const</span> <a href="prefab-nested/prefab-path.html">prefab_path</a> &amp;, u32, std::string_view)&gt; &amp;map);</code></pre></div>

<p>Rewrites only typed entity fields in a file, including script list edits. A missing number clears the field.</p>

#### `match_older_file` {#function-match-older-file}

<div class="function-declaration" id="function-match-older-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="prefab-nested/older-match.html">older_match</a>&gt;&gt; match_older_file(
    <span class="k">const</span> <a href="../ecs/entity-archive/entity-archive.html">ecs::entity_archive</a> &amp;flat,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner);</code></pre></div>

<p>Ties a file from before version 2 to the prefabs it holds: for each entry of <code>flat</code> the part it is in the version 2 form of the file. Three rules in this order, from the outermost instance inwards. By link: the entry&#x27;s <code><a href="components/prefab-link.html">prefab_link</a></code> names a part of an instance above it, directly or through that prefab&#x27;s <code>oldIds</code>; when several entries carry one link, the one in the part&#x27;s own place is tied, or none of them. By name: below a tied part, when equally many children of that name and kind are left on both sides. Else the entry is the file&#x27;s own part. <code>PREFAB_NOT_LOADED</code> when <code>inner</code> does not find a prefab the file names; the caller decides what a missing one means.</p>

#### `name_entities` {#function-name-entities}

<div class="function-declaration" id="function-name-entities-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; name_entities(
    <a href="scene/scene.html">scene</a> &amp;target);</code></pre></div>

<p>Gives a guid to every entity of the scene that has none, which is one a script or the raw ECS created. A scene&#x27;s text names every entity by its guid, so whoever writes the text of a scene that was played calls this first. Two entities with one guid stay as they are, and writing the text refuses them: a new guid for either could break the references to it.</p>

#### `note_duplicate` {#function-note-duplicate}

<div class="function-declaration" id="function-note-duplicate-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; note_duplicate(
    <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <a href="../ecs/entity/entity.html">ecs::entity</a> original,
    <a href="../ecs/entity/entity.html">ecs::entity</a> twin,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs);</code></pre></div>

<p>Says in <code>kept</code> what a duplicate takes over from its original: <code>twin</code> is what <code>scene::duplicate_subtree</code> made of <code>original</code>, and nothing has changed below either since. A part of a copy that went along and waits for a place waits in the duplicate for the same place there, under the duplicate&#x27;s name: by the word of the same prefab&#x27;s file when that prefab&#x27;s copy was duplicated too, and by the scene&#x27;s own word otherwise (the scene said it, or a copy that is not around the duplicate). A part that lost its tie, because its copy stayed behind, waits no longer: the duplicate is where it is seen. What went with a removed part of the original went with the duplicate&#x27;s too. <code>BAD_FORMAT</code> when the two subtrees do not have the same shape.</p>

<div class="function-declaration" id="function-note-duplicate-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; note_duplicate(
    <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <a href="../ecs/entity/entity.html">ecs::entity</a> original,
    std::span&lt;<span class="k">const</span> <a href="../ecs/entity/entity.html">ecs::entity</a>&gt; copies,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs);</code></pre></div>

<p>Records all twins made by one Duplicate together, reading the scene once. No rows change on failure.</p>

#### `note_version` {#function-note-version}

<div class="function-declaration" id="function-note-version-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> note_version(
    <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;prefab,
    std::shared_ptr&lt;<span class="k">const</span> <a href="prefab-nested/joined-tree.html">joined_tree</a>&gt; tree);</code></pre></div>

<p>Says in <code>kept</code> that a copy of <code>prefab</code> made from <code>tree</code> came into the scene: the version is recorded when <code>kept</code> has none of that prefab. False when it has another one; the caller lets the scene follow before the copy is made, so that every copy of a prefab shows the same version.</p>

#### `older_file_text` {#function-older-file-text}

<div class="function-declaration" id="function-older-file-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file.html">prefab_file</a>&gt; older_file_text(
    std::shared_ptr&lt;<span class="k">const</span> <a href="../ecs/entity-archive/entity-archive.html">ecs::entity_archive</a>&gt; flat,
    <a href="prefab-nested.html#symbol-prefab-file-kind">prefab_file_kind</a> kind,
    std::string_view name,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>The version 2 text of a file from before version 2: its entries tied by <code>match_older_file</code>, each copy written as an instance, and for each tied part what it lacks as removed and what differs from its prefab as set. So the text joined with <code>inner</code> shows what the file showed, which is checked part by part before the text is returned. <code>flat</code> is the file as its reader gave it, with the links and markers it has; <code>kind</code> and <code>name</code> are the file&#x27;s. <code>PREFAB_NOT_LOADED</code> when <code>inner</code> does not find a prefab the file names, <code>BAD_FORMAT</code> naming the first part that would not look as it does in the file, and what the join of the new text returns.</p>

#### `open_scene_text` {#function-open-scene-text}

<div class="function-declaration" id="function-open-scene-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/scene-text.html">scene_text</a>&gt; open_scene_text(
    <a href="scene/scene.html">scene</a> &amp;target,
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;in,
    std::string_view fileName,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <a href="scene/scene-id.html">scene_id</a> owner,
    <a href="scene.html#symbol-guid-policy">guid_policy</a> guids);</code></pre></div>

<p>Opens a scene&#x27;s text of either version into <code>target</code> (one copy, owned by <code>owner</code>) and returns what has to stay with the scene. <code>fileName</code> is only used in messages. A copy whose prefab <code>prefabs</code> does not find is a placeholder, and its text is kept.</p>

#### `plan_scene_apply` {#function-plan-scene-apply}

<div class="function-declaration" id="function-plan-scene-apply-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/planned-prefab.html">planned_prefab</a>&gt; plan_scene_apply(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <a href="../ecs/entity/entity.html">ecs::entity</a> root,
    <span class="k">const</span> <a href="prefab-nested/prefab-texts.html">prefab_texts</a> &amp;texts,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <span class="k">const</span> <a href="prefab-nested/copy-change.html">copy_change</a> *only = nullptr,
    <span class="k">bool</span> insidePrefab = false);</code></pre></div>

<p>Plans Apply on the copy rooted at <code>root</code>: the prefab&#x27;s file takes what the scene says about this copy and the parts that hang in it, and the scene&#x27;s text stops saying it. Nothing changes here. Whoever asked writes the file, publishes it, and brings the scene to the text (<code>bring_scene_to_text</code>): a part that changed hands keeps its guid, so it stays the same entity. A part the prefab lost while the scene kept it gets the id it had there. <code>texts</code> finds the files of the prefabs as they are now, which the scene should show: let it follow first. <code>BAD_FORMAT</code> for a scene whose text is from before version 2, and when the new file would not show what the copy shows (the message names the part), <code>INVALID_ENTITY</code> when <code>root</code> is no entity of the scene, <code>NOT_A_PREFAB_INSTANCE</code> when it is no root of a copy, <code>PREFAB_NOT_LOADED</code> while the copy&#x27;s prefab is missing, and <code>HIERARCHY_CYCLE</code> when a prefab that goes along holds the applied one.</p>

#### `plan_scene_create` {#function-plan-scene-create}

<div class="function-declaration" id="function-plan-scene-create-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/planned-prefab.html">planned_prefab</a>&gt; plan_scene_create(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <a href="../ecs/entity/entity.html">ecs::entity</a> part,
    <span class="k">const</span> <a href="../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;created,
    std::string_view name,
    <span class="k">const</span> <a href="prefab-nested/prefab-texts.html">prefab_texts</a> &amp;texts,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs);</code></pre></div>

<p>Plans Create on <code>part</code> of the open scene: what one sees below the part becomes the file of the new prefab <code>created</code>, named <code>name</code>, and the part its first instance. A part of a copy becomes a prefab the scene put into that copy, which the copy&#x27;s own Apply takes later. Nothing changes here, as for <code>plan_scene_apply</code>. <code>BAD_FORMAT</code> for a scene whose text is from before version 2, <code>INVALID_ENTITY</code> when <code>part</code> is no entity of the scene, and <code>PREFAB_NOT_LOADED</code> when a prefab inside the part is missing.</p>

#### `plan_scene_step` {#function-plan-scene-step}

<div class="function-declaration" id="function-plan-scene-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file.html">prefab_file</a>&gt; plan_scene_step(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <a href="../ecs/entity/entity.html">ecs::entity</a> root,
    <a href="prefab-nested.html#symbol-scene-step">scene_step</a> step,
    <span class="k">const</span> <a href="prefab-nested/prefab-texts.html">prefab_texts</a> &amp;texts,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <a href="../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> *stoppedBy = nullptr,
    <span class="k">const</span> <a href="prefab-nested/copy-change.html">copy_change</a> *only = nullptr);</code></pre></div>

<p>The scene&#x27;s text after <code>step</code> on the copy rooted at <code>root</code>. Nothing changes here: whoever asked brings the scene to the text (<code>bring_scene_to_text</code>), and back to the text of before for an Undo. The step is planned against the prefabs the scene shows, which are the versions its text was joined with: a prefab whose file changed since, or cannot be read any more, changes nothing for the other copies. <code>prefabs</code> finds a prefab the scene was not joined with. <code>texts</code> finds the files of the prefabs, and is asked only by an Unpack while a prefab inside the copy is missing, for what the files change there. <code>BAD_FORMAT</code> for a scene whose text is from before version 2, <code>INVALID_ENTITY</code> when <code>root</code> is no entity of the scene, <code>NOT_A_PREFAB_INSTANCE</code> when it is no root of a copy, and <code>PREFAB_NOT_LOADED</code> while the copy&#x27;s prefab is missing (the scene shows a placeholder); an Unpack also while a prefab inside the copy is missing and a file or the scene holds changes for its parts, or the copy&#x27;s own file cannot be read then; and an Unpack of all while the prefab of any copy that is taken apart is missing. <code>stoppedBy</code>, when given, is set to the prefab that is missing for a <code>PREFAB_NOT_LOADED</code>. <code>HIERARCHY_TOO_DEEP</code> for a Revert that would bring back parts for which the scene has no room where the copy hangs: joined, such a copy would be shown as a missing prefab. A step is planned in one comparison of the scene, however many copies it takes apart.</p>

#### `published_prefabs` {#function-published-prefabs}

<div class="function-declaration" id="function-published-prefabs-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> published_prefabs(
    <a href="../assets/asset-manager/asset-manager.html">assets::asset_manager</a> *assets) <span class="k">noexcept</span>;</code></pre></div>

<p>Finds a prefab as the asset manager has it published at the moment: its last good version, or none while it is not loaded. Without a manager it finds nothing. This is what a writer of the open scene&#x27;s text hands to <code>write_scene_text</code>.</p>

#### `read_file_version` {#function-read-file-version}

<div class="function-declaration" id="function-read-file-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../core/types.html#symbol-u32">u32</a>&gt; read_file_version(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;in);</code></pre></div>

<p>The &quot;version&quot; of a scene or prefab text, after its &quot;format&quot; was checked. <code>BAD_FORMAT</code>, <code>UNSUPPORTED_VERSION</code>.</p>

#### `read_prefab_draft` {#function-read-prefab-draft}

<div class="function-declaration" id="function-read-prefab-draft-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-draft.html">prefab_draft</a>&gt; read_prefab_draft(
    <span class="k">const</span> <a href="../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    std::string bytes,
    std::string_view fileName,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>Joins a source of either version, keeping the exact bytes for conflict detection and Undo. The lookup supplies complete, acyclic dependencies. A missing or circular copy cannot stand in for an editable part.</p>

#### `read_prefab_file` {#function-read-prefab-file}

<div class="function-declaration" id="function-read-prefab-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file.html">prefab_file</a>&gt; read_prefab_file(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;in,
    std::string_view fileName);</code></pre></div>

<p>Reads a version 2 text. <code>fileName</code> is only used in messages. <code>BAD_FORMAT</code> for a contradiction (one guid twice is <code>DUPLICATE_GUID</code>): none or two of set, add, removed and list for one component, the same component in two entries for one part, set or list on an off key, one number with two paths, an old name twice, a path that is empty or longer than <code>MAX_PREFAB_PATH_LENGTH</code>. Read with one <code>WARN</code> and without failing: an unknown key, two entries for one part that name different components (read as one), a change for an own part (kept, ignored), keys beside &quot;removed&quot; (dropped), the same number with the same path twice (counts once). A component of an unknown type is kept as text. A reader never returns an empty file for a shape it does not know.</p>

#### `read_prefab_text` {#function-read-prefab-text}

<div class="function-declaration" id="function-read-prefab-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file.html">prefab_file</a>&gt; read_prefab_text(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;in,
    std::string_view fileName,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>The text of a prefab file of either version: <code>read_prefab_file</code> for version 2, and <code>older_file_text</code> for a file from before it, whose own root is read without the marker of the copy it was made from. <code>fileName</code> is only used in messages. What those two and the older format&#x27;s reader return.</p>

#### `read_scene_file_text` {#function-read-scene-file-text}

<div class="function-declaration" id="function-read-scene-file-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file.html">prefab_file</a>&gt; read_scene_file_text(
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;in,
    std::string_view fileName,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>The text of a scene file of either version, for whoever writes an older scene as a file of today without opening it: <code>read_prefab_file</code> for version 2, and <code>older_file_text</code> for a file from before it, with the file&#x27;s settings. <code>fileName</code> is only used in messages. What those two and the older format&#x27;s reader return.</p>

#### `said_about` {#function-said-about}

<div class="function-declaration" id="function-said-about-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prefab-nested/scene-text.html">scene_text</a> said_about(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    std::span&lt;<span class="k">const</span> <a href="../ecs/entity/entity.html">ecs::entity</a>&gt; roots);</code></pre></div>

<p>What <code>kept</code> says about the entities below <code>roots</code> (each with its subtree): every entry of the text, and of the lists beside it, whose name starts with one of those entities, and the versions of the prefabs they are copies of. Whoever takes entities out of an open version 2 scene and may put them back (the Undo of a Delete) keeps this with them: the next text of the scene no longer holds it.</p>

#### `say_again` {#function-say-again}

<div class="function-declaration" id="function-say-again-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> say_again(
    <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;said);</code></pre></div>

<p>Puts back into <code>kept</code> what <code>said</code> holds (<code>said_about</code>) about entities that are in the scene again: every entry <code>kept</code> has none for under the same name, and the version of every prefab <code>kept</code> has none of. Where both speak, <code>kept</code> is the newer word and stays. The entities must show the versions <code>kept</code> holds: see <code>shows_other_versions</code>.</p>

#### `show_versions_of` {#function-show-versions-of}

<div class="function-declaration" id="function-show-versions-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/brought-scene.html">brought_scene</a>&gt; show_versions_of(
    <a href="scene/scene.html">scene</a> &amp;target,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;said,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <a href="../assets/asset-manager/asset-manager.html">assets::asset_manager</a> *assets = nullptr);</code></pre></div>

<p><code>follow_scene</code> towards the versions <code>said</code> holds: the copies of those prefabs are led to them, and every other copy stays as it is. So entities can be put back among copies of their own versions, and all of them follow to today&#x27;s prefabs afterwards.</p>

#### `shows_other_versions` {#function-shows-other-versions}

<div class="function-declaration" id="function-shows-other-versions-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> shows_other_versions(
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;said);</code></pre></div>

<p>True when <code>said</code> holds a version of a prefab that is not the one <code>kept</code> holds of it: entities that are put back as <code>said</code> knew them would stand beside copies of the same prefab in another version, and a scene shows one version of each prefab.</p>

#### `snapshot_scene` {#function-snapshot-scene}

<div class="function-declaration" id="function-snapshot-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file-snapshot.html">prefab_file_snapshot</a>&gt; snapshot_scene(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    std::span&lt;<span class="k">const</span> <a href="../ecs/entity/entity.html">ecs::entity</a>&gt; lift = {});</code></pre></div>

<p>Captures the scene as the writer does, as if the subtrees in lift had left their parents. No live object, prefab or retained text is changed.</p>

#### `unpack_in_file` {#function-unpack-in-file}

<div class="function-declaration" id="function-unpack-in-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-file.html">prefab_file</a>&gt; unpack_in_file(
    <span class="k">const</span> <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;file,
    std::span&lt;<span class="k">const</span> <a href="prefab-nested/prefab-path.html">prefab_path</a>&gt; copies,
    <span class="k">const</span> <a href="prefab-nested/prefab-texts.html">prefab_texts</a> &amp;texts,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>The text of a file after the copies at <code>copies</code> are taken apart in it, each as the Unpack of <code>plan_scene_step</code> does it: what the file shows stays, every part of such a copy becomes the file&#x27;s own, and a prefab inside it stays connected. A prefab&#x27;s file gets a row in &quot;<code>oldIds</code>&quot; from each old name to the new one, so whoever names a part of the prefab by its old name is led to it (<code>lead_path</code>). <code>copies</code> names each copy as the file does: the id of an instance, or the path of a part that a change makes a copy. The file is joined once, with the prefabs <code>prefabs</code> finds, and compared once, however many copies there are. <code>texts</code> is asked as <code>plan_scene_step</code> asks it. <code>BAD_FORMAT</code> for a file from before version 2, <code>NOT_A_PREFAB_INSTANCE</code> when the file shows no copy at one of the paths, and <code>PREFAB_NOT_LOADED</code> as an Unpack answers it. Nothing is taken apart then.</p>

#### `without_component_values` {#function-without-component-values}

<div class="function-declaration" id="function-without-component-values-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="prefab-nested/scene-text.html">scene_text</a>&gt; without_component_values(
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    std::span&lt;<span class="k">const</span> <a href="../ecs/component/component-id.html">ecs::component_id</a>&gt; components,
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry);</code></pre></div>

<p>The same text with prefab versions that hold no value of <code>components</code>: a module whose code made those values is about to close, and the versions an open scene was joined with are shared with nobody else by then, so they would be destroyed by code that is gone. The caller swaps the result in and drops <code>kept</code> while the binary is still mapped. The versions that held such a value are marked bare. nullopt when none did.</p>

#### `write_prefab_draft` {#function-write-prefab-draft}

<div class="function-declaration" id="function-write-prefab-draft-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/prefab-draft.html">prefab_draft</a>&gt; write_prefab_draft(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/prefab-draft.html">prefab_draft</a> &amp;draft,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;inner);</code></pre></div>

<p>Captures the isolated scene as one prefab and checks the result by joining it again. The original root must still be the sole root. Adopt the returned draft only after its bytes have been saved successfully. No file or live entity changes here.</p>

#### `write_prefab_file` {#function-write-prefab-file}

<div class="function-declaration" id="function-write-prefab-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::string&gt; write_prefab_file(
    <span class="k">const</span> <a href="prefab-nested/prefab-file.html">prefab_file</a> &amp;file);</code></pre></div>

<p>Writes the file: one entry of each list on a line of its own, every list sorted, the same bytes for the same content whoever calls. <code>BAD_FORMAT</code> when the file breaks a rule <code>read_prefab_file</code> would refuse.</p>

#### `write_scene_text` {#function-write-scene-text}

<div class="function-declaration" id="function-write-scene-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab-nested/written-scene.html">written_scene</a>&gt; write_scene_text(
    <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source,
    <span class="k">const</span> <a href="prefab-nested/scene-text.html">scene_text</a> &amp;kept,
    <span class="k">const</span> <a href="prefab-nested/prefab-lookup.html">prefab_lookup</a> &amp;prefabs);</code></pre></div>

<p>The text of <code>source</code> as a file, old text first against <code>kept</code>, and what stays with the scene once that text is its file. A scene that holds no prefab and was not version 2 is written as version 1, <code><a href="../core/types.html#symbol-byte">byte</a></code> for <code><a href="../core/types.html#symbol-byte">byte</a></code> as <code>save_scene</code> writes it. A caller that writes a copy beside the file (the automatic copy) drops the returned <code>kept</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
