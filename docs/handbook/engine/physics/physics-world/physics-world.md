---
kind: class
---

[Engine](../../../engine.md) → [Physics](../../physics.md) → [physics_world.h](../physics-world.md)

# physics_world
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::physics` |
| Include File Path | `engine/include/conjure/physics/physics_world.h` |
| Source File Path | `engine/src/physics/physics_world.cpp` |
| C++ guides | [Physics](../guides/index.md), [The physics world and queries](../guides/physics-world-and-queries.md) |

## Syntax

```cpp
class CONJURE_API physics_world
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">physics_world(
    <span class="k">const</span> <a href="../physics-settings/physics-settings.html">physics_settings</a> &amp;settings,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></td><td>Builds the Jolt system from validated settings (<code>physics_settings::validate</code> first; an invalid value is clamped with one ERROR) and sizes every buffer from them. Never fails.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~physics_world();</code></td><td>Detaches when attached, destroys every body and releases the process-wide Jolt state.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../core/event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `active_body_count` {#function-active-body-count}

<div class="function-declaration" id="function-active-body-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> active_body_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The dynamic and kinematic bodies that are awake, the inner bodies of characters among them. Static bodies never count, although every static trigger costs the step what an awake body costs: Jolt keeps it active so that it sees sleeping bodies (<code>contact_events.h</code>).</p>

#### `add_acceleration` {#function-add-acceleration}

<div class="function-declaration" id="function-add-acceleration-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_acceleration(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;acceleration,
    std::optional&lt;<a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt; point = {});</code></pre></div>

<p>Accelerate a <code>DYNAMIC</code> body for one fixed step (m/s^2), at its centre of mass or a world point. The push converts to force using the mass after creation or a collider edit. If the result is non-finite the command is dropped and counted in <code>physics_stats::droppedCommands</code>.</p>

#### `add_angular_impulse` {#function-add-angular-impulse}

<div class="function-declaration" id="function-add-angular-impulse-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_angular_impulse(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;impulse);</code></pre></div>

<p>An angular impulse. <code>DYNAMIC</code> bodies only, as <code>add_force</code>.</p>

#### `add_force` {#function-add-force}

<div class="function-declaration" id="function-add-force-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_force(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;force);</code></pre></div>

<p>A force at the centre of mass for the next fixed step. <code>DYNAMIC</code> bodies only: <code>WRONG_BODY_KIND</code> for a static or kinematic body and for a character.</p>

#### `add_force_at` {#function-add-force-at}

<div class="function-declaration" id="function-add-force-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_force_at(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;force,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;point);</code></pre></div>

<p>A force at a world point for the next fixed step. <code>DYNAMIC</code> bodies only, as <code>add_force</code>.</p>

#### `add_impulse` {#function-add-impulse}

<div class="function-declaration" id="function-add-impulse-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_impulse(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;impulse);</code></pre></div>

<p>An impulse at the centre of mass. <code>DYNAMIC</code> bodies only, as <code>add_force</code>.</p>

#### `add_impulse_at` {#function-add-impulse-at}

<div class="function-declaration" id="function-add-impulse-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_impulse_at(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;impulse,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;point);</code></pre></div>

<p>An impulse at a world point. <code>DYNAMIC</code> bodies only, as <code>add_force</code>.</p>

#### `add_torque` {#function-add-torque}

<div class="function-declaration" id="function-add-torque-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_torque(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;torque);</code></pre></div>

<p>A torque for the next fixed step. <code>DYNAMIC</code> bodies only, as <code>add_force</code>.</p>

#### `add_velocity_change` {#function-add-velocity-change}

<div class="function-declaration" id="function-add-velocity-change-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_velocity_change(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;velocityChange,
    std::optional&lt;<a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt; point = {});</code></pre></div>

<p>Change a <code>DYNAMIC</code> body&#x27;s velocity (m/s) at its centre of mass or a world point. The push converts to an impulse using the same mass and overflow rules as <code>add_acceleration</code>.</p>

#### `attach` {#function-attach}

<div class="function-declaration" id="function-attach-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; attach(
    <a href="../../ecs/world/world.html">ecs::world</a> &amp;target);</code></pre></div>

<p>Installs the component observers and queues every entity that already carries a body component. <code>ALREADY_ATTACHED</code>; <code>INVALID_STATE</code> when the registry lacks the physics or scene components (<code>register_components</code> / <code>scene::register_components</code> first); <code>WRONG_THREAD</code> (and an assert) off the owner thread.</p>

#### `body_count` {#function-body-count}

<div class="function-declaration" id="function-body-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> body_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `body_placement` {#function-body-placement}

<div class="function-declaration" id="function-body-placement-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt; body_placement(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> std::variant&lt;math::vec3, <a href="../queries/raycast-hit.html">raycast_hit</a>&gt; &amp;destination) <span class="k">const</span>;</code></pre></div>

<p>A clear spawn position for a solid dynamic body in its current orientation. Pass a world position to check it as given, or a floor ray hit to stand the body 2 mm above that surface along +Y. Uses the whole installed shape, including child colliders, and the body&#x27;s collision mask. Returns no position if the body is unavailable, obstructed or lacks the requested support. Does not move or wake the body.</p>

#### `body_pose` {#function-body-pose}

<div class="function-declaration" id="function-body-pose-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/math/transform/transform.html">math::transform</a>&gt; body_pose(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The body&#x27;s pose straight from Jolt (unit scale), nullopt without a body or while a push, step or pull runs.</p>

#### `bounds` {#function-bounds}

<div class="function-declaration" id="function-bounds-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/aabb/aabb.html">math::aabb</a> bounds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Bounds of every body (<code>PhysicsSystem::GetBounds</code>; invalid when empty).</p>

#### `character_ground` {#function-character-ground}

<div class="function-declaration" id="function-character-ground-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../character-controller.html#symbol-ground-state">ground_state</a>&gt; character_ground(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ground state of a character, nullopt for anything else.</p>

#### `character_move` {#function-character-move}

<div class="function-declaration" id="function-character-move-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; character_move(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;velocity);</code></pre></div>

<p>Sets the desired velocity of a character for the next step (it replaces the component&#x27;s velocity for that step; the pull then writes the achieved velocity back). Like the component&#x27;s velocity it is the character&#x27;s own. The step adds the horizontal speed gained from the ground, limited by friction when sliding (<code><a href="../character-controller/character-controller.html">character_controller</a>.h</code>). <code>NOT_A_CHARACTER</code>, in place of <code>NO_BODY</code> and <code>WRONG_BODY_KIND</code>, when the entity has no body and is not pending or has a body that is no character; the other refusals are those of the body commands, in their order.</p>

#### `character_try_jump` {#function-character-try-jump}

<div class="function-declaration" id="function-character-try-jump-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> character_try_jump(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <a href="../../core/types.html#symbol-f32">f32</a> speed) <span class="k">noexcept</span>;</code></pre></div>

<p>Requests an upward speed in m/s for the next character sweep. Owner thread only. Returns <code>false</code> for a non-positive or non-finite speed, a duplicate, or no live, grounded character. A <code>true</code> result reserves the request. Losing support, dropping through, switching off, or teleporting cancels it. Steering still comes from <code>character_move</code> or the component. Platform speed at take-off depends on riding, sliding and whenLeavingAPlatform.</p>

#### `collect_contact_events` {#function-collect-contact-events}

<div class="function-declaration" id="function-collect-contact-events-1"><pre><code><span class="k">void</span> collect_contact_events();</code></pre></div>

<p>Merges and sorts the step&#x27;s raw contacts into <code><a href="#function-contact-events-1">contact_events</a>()</code>.</p>

#### `collect_shapes` {#function-collect-shapes}

<div class="function-declaration" id="function-collect-shapes-1"><pre><code><span class="k">void</span> collect_shapes();</code></pre></div>

<p>Drops cached shapes no body references.</p>

#### `contact_events` {#function-contact-events}

<div class="function-declaration" id="function-contact-events-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../contact-events/contact-event.html">contact_event</a>&gt; contact_events() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The events of the last step, valid until the next <code>push_transforms</code>.</p>

#### `contact_step_end` {#function-contact-step-end}

<div class="function-declaration" id="function-contact-step-end-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> contact_step_end() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Completed step count of the latest sample, including trigger stays without a contact event.</p>

#### `debug_draw` {#function-debug-draw}

<div class="function-declaration" id="function-debug-draw-1"><pre><code><span class="k">void</span> debug_draw(
    <a href="../physics-debug-draw/physics-debug-draw.html">physics_debug_draw</a> &amp;sink,
    <a href="../physics-debug-draw.html#symbol-physics-debug-draw-flags">physics_debug_draw_flags</a> flags) <span class="k">const</span>;</code></pre></div>

<p>Draws the bodies into the sink. Draws nothing when Jolt was built without its debug renderer (Distribution).</p>

#### `detach` {#function-detach}

<div class="function-declaration" id="function-detach-1"><pre><code><span class="k">void</span> detach();</code></pre></div>

<p>Removes the observers, destroys every body and removes the <code><a href="../../scene/components/interpolated-transform.html">interpolated_transform</a></code> components physics added; pending synthesised exits are discarded. The ECS world must not be locked.</p>

#### `drop_through` {#function-drop-through}

<div class="function-declaration" id="function-drop-through-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> drop_through(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> actor,
    <a href="../../ecs/entity/entity.html">ecs::entity</a> platform);</code></pre></div>

<p>Lets one supported character or dynamic body pass through this platform&#x27;s one-way pieces until clear. A joined child selects only its pieces. Owner thread, between steps. Returns <code>true</code> for an existing grant and <code>false</code> without a matching support. Gravity or the actor&#x27;s own movement supplies the descent. A lower shelf still catches the actor, even on the same mesh. The grant ends early after half a second in which something else held the actor up, and after two seconds at the latest.</p>

#### `first_dropped_request` {#function-first-dropped-request}

<div class="function-declaration" id="function-first-dropped-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> first_dropped_request(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <a href="../physics-world.html#symbol-switched-off-part">switched_off_part</a> part);</code></pre></div>

<p>For a caller that drops what is asked of an entity because <code>part</code> of it is switched off: <code>true</code> when the log should say so, which is once until the part was on again or the entity is gone. A script may ask in every fixed step.</p>

#### `gravity` {#function-gravity}

<div class="function-declaration" id="function-gravity-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> gravity() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The gravity in effect (after the last applied <code>set_gravity</code>, else <code><a href="#function-settings-1">settings</a>()</code>.gravity).</p>

#### `has_body` {#function-has-body}

<div class="function-declaration" id="function-has-body-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_body(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the entity has a body or a character now; <code>false</code> while it is still pending.</p>

#### `ignore_collision` {#function-ignore-collision}

<div class="function-declaration" id="function-ignore-collision-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> ignore_collision(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> a,
    <a href="../../ecs/entity/entity.html">ecs::entity</a> b,
    <span class="k">bool</span> ignore = true);</code></pre></div>

<p>Excludes a pair from simulation until restored, destroyed, or detached. A joined child names its pieces. A parent includes its descendants. Queries are unaffected. Returns <code>false</code> for invalid or equal handles, or during simulation.</p>

#### `is_attached` {#function-is-attached}

<div class="function-declaration" id="function-is-attached-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_attached() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_sleeping` {#function-is-sleeping}

<div class="function-declaration" id="function-is-sleeping-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_sleeping(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the body is inactive, which a static body always is (a static trigger too); <code>false</code> when the entity has no body.</p>

#### `joint_pose` {#function-joint-pose}

<div class="function-declaration" id="function-joint-pose-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="joint-placement.html">joint_placement</a>&gt; joint_pose(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> holder) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Read the current joint ends and neutral axes between steps on the owner thread. Empty while busy or when the holder has no live constraint.</p>

#### `layers` {#function-layers}

<div class="function-declaration" id="function-layers-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../physics-layers/physics-layer-table.html">physics_layer_table</a> &amp;layers() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `move_kinematic` {#function-move-kinematic}

<div class="function-declaration" id="function-move-kinematic-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; move_kinematic(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/transform/transform.html">math::transform</a> &amp;pose);</code></pre></div>

<p>MoveKinematic towards the pose over the next fixed step. The body stops there: the push after that step zeroes the velocity the move gave it. A velocity set after the move is kept, and so is the velocity of a body made dynamic before that push. <code>KINEMATIC</code> bodies without <code>KINEMATIC_MOVES_WITH_TRANSFORM</code> only: <code>WRONG_BODY_KIND</code> for a static or dynamic body, for a character, and for a kinematic body that follows its transform (write its <code><a href="../../scene/components/local-transform.html">local_transform</a></code>).</p>

#### `on_asset_reloaded` {#function-on-asset-reloaded}

<div class="function-declaration" id="function-on-asset-reloaded-1"><pre><code><span class="k">void</span> on_asset_reloaded(
    <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> id,
    std::optional&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; version = {});</code></pre></div>

<p>Marks bodies whose colliders reference the asset for a shape rebuild. Pass the published slot version to skip bodies that already used it or a later publish. Omit it to force a rebuild.</p>

#### `overlap_box` {#function-overlap-box}

<div class="function-declaration" id="function-overlap-box-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> overlap_box(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;center,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;halfExtents,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-quat">math::quat</a> &amp;rotation,
    std::span&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; out,
    <span class="k">const</span> <a href="../queries/query-filter.html">query_filter</a> &amp;filter = {},
    std::span&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; parts = {}) <span class="k">const</span>;</code></pre></div>

<p>Entities whose bodies overlap the oriented box, one entry per body. Returns the number written, at most <code>out.size()</code>; a result equal to <code>out.size()</code> may be truncated. An optional parallel span receives the first overlapping part for each owner that fits, preferring the owner&#x27;s own collider, then the lowest child entity handle.</p>

#### `overlap_sphere` {#function-overlap-sphere}

<div class="function-declaration" id="function-overlap-sphere-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> overlap_sphere(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;center,
    <a href="../../core/types.html#symbol-f32">f32</a> radius,
    std::span&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; out,
    <span class="k">const</span> <a href="../queries/query-filter.html">query_filter</a> &amp;filter = {},
    std::span&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; parts = {}) <span class="k">const</span>;</code></pre></div>

<p>Entities whose bodies overlap the sphere, one entry per body. Returns the number written, at most <code>out.size()</code>; a result equal to <code>out.size()</code> may be truncated. An optional parallel span receives the first overlapping part for each owner that fits, preferring the owner&#x27;s own collider, then the lowest child entity handle.</p>

#### `pull_transforms` {#function-pull-transforms}

<div class="function-declaration" id="function-pull-transforms-1"><pre><code><span class="k">void</span> pull_transforms(
    <a href="../../ecs/system/system-context.html">ecs::system_context</a> *context = nullptr);</code></pre></div>

<p>Writes Jolt poses and velocities into <code><a href="../../scene/components/local-transform.html">local_transform</a></code>, <code><a href="../../scene/components/interpolated-transform.html">interpolated_transform</a></code>, <code><a href="../components/rigid-body.html">rigid_body</a></code> and <code><a href="../character-controller/character-controller.html">character_controller</a></code>. A <code><a href="../components/rigid-body.html">rigid_body</a></code> shows the velocity its body has after it: a <code>KINEMATIC</code> body that follows its transform the velocity of its last move, a <code>STATIC</code> body none, also when one was written to it. With a <code><a href="../../ecs/system/system-context.html">system_context</a></code> the chunks run through <code>parallel_for_chunks</code>; <code>nullptr</code> runs the loop inline on the caller.</p>

#### `push_transforms` {#function-push-transforms}

<div class="function-declaration" id="function-push-transforms-1"><pre><code><span class="k">void</span> push_transforms(
    <a href="../../core/types.html#symbol-f32">f32</a> fixedDeltaTime,
    <a href="../../ecs/command-buffer/command-buffer.html">ecs::command_buffer</a> *deferred = nullptr);</code></pre></div>

<p>Clears the previous step&#x27;s events, creates pending bodies, applies rebuilds, pushes changed components and transforms into Jolt and applies the queued commands. <code>deferred</code> receives the <code><a href="../../scene/components/interpolated-transform.html">interpolated_transform</a></code> add/remove of bodies that are created, that go or whose motion type changed; <code>nullptr</code> uses an internal buffer flushed when the world is unlocked. An entity whose <code><a href="../components/rigid-body.html">rigid_body</a></code> finds no body here (no usable collider, an asset that is not loaded, the body limit) loses its <code><a href="../../scene/components/interpolated-transform.html">interpolated_transform</a></code>, and gets it back with the body. It ends by waking the <code>DYNAMIC</code> bodies that rest on, or inside, a solid body it changed: one that was teleported, reshaped (a collider or the scale), made a trigger or solid again, put on another layer or removed, and a <code>KINEMATIC</code> body that starts to move. Without that they would hang where they rested: a body that is asleep, or awake with a sleep timer that has run out, falls only when a contact with a moving body wakes it. The bodies within the bounding box of the body before or after the change that collide with its layer are woken, so what sleeps on a floor that is edited in place reports its contacts again: <code>ENTER</code> when it wakes, <code>EXIT</code> when it sleeps. A body or entity removed outside this call wakes them at once. A character&#x27;s own body is no such support. A <code>DYNAMIC</code> body is also woken when its own layer, gravityFactor or lock flags change.</p>

#### `query_snapshot` {#function-query-snapshot}

<div class="function-declaration" id="function-query-snapshot-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::unique_ptr&lt;<span class="k">const</span> <a href="physics-world.html">physics_world</a>&gt;&gt; query_snapshot() <span class="k">const</span>;</code></pre></div>

<p>Builds an independent, read-only query world from the attached scene&#x27;s current components and available shapes. Does not step, register observers, or write interpolation data. Call on the owner thread between steps. Discard the snapshot after edits or asset changes, before jobs stop.</p>

<div class="function-declaration" id="function-query-snapshot-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::unique_ptr&lt;<span class="k">const</span> <a href="physics-world.html">physics_world</a>&gt;&gt; query_snapshot(
    <span class="k">const</span> <a href="../physics-layers/physics-layer-table.html">physics_layer_table</a> &amp;queryLayers) <span class="k">const</span>;</code></pre></div>

<p>Builds the same read-only snapshot using the supplied layers for both body creation and queries. The simulation keeps its own layers and pending commands. Rejects an invalid table.</p>

#### `raycast` {#function-raycast}

<div class="function-declaration" id="function-raycast-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../queries/raycast-hit.html">raycast_hit</a>&gt; raycast(
    <span class="k">const</span> <a href="../../core/math/ray/ray.html">math::ray</a> &amp;ray,
    <a href="../../core/types.html#symbol-f32">f32</a> maxDistance,
    <span class="k">const</span> <a href="../queries/query-filter.html">query_filter</a> &amp;filter = {}) <span class="k">const</span>;</code></pre></div>

<p>Closest hit along the ray within <code>maxDistance</code>. <code>maxDistance</code> is clamped to 1e6 m (infinity means unlimited); a non-finite origin or direction hits nothing.</p>

#### `raycast_all` {#function-raycast-all}

<div class="function-declaration" id="function-raycast-all-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> raycast_all(
    <span class="k">const</span> <a href="../../core/math/ray/ray.html">math::ray</a> &amp;ray,
    <a href="../../core/types.html#symbol-f32">f32</a> maxDistance,
    std::span&lt;<a href="../queries/raycast-hit.html">raycast_hit</a>&gt; out,
    <span class="k">const</span> <a href="../queries/query-filter.html">query_filter</a> &amp;filter = {}) <span class="k">const</span>;</code></pre></div>

<p>The nearest hit per part, including triangle back faces, sorted by distance. Returns the number written. A result equal to <code>out.size()</code> may be truncated. <code>maxDistance</code> is clamped to 1e6 m (infinity means unlimited). A non-finite origin or direction hits nothing.</p>

#### `replace_layers` {#function-replace-layers}

<div class="function-declaration" id="function-replace-layers-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; replace_layers(
    <span class="k">const</span> <a href="../physics-layers/physics-layer-table.html">physics_layer_table</a> &amp;layers,
    <a href="../../core/types.html#symbol-f32">f32</a> fixedDeltaTime);</code></pre></div>

<p>Between sessions on the owner thread, rebuild an attached world&#x27;s filters and bodies before gameplay starts. Drops queued commands and old contacts. An unchanged table does nothing.</p>

#### `set_angular_velocity` {#function-set-angular-velocity}

<div class="function-declaration" id="function-set-angular-velocity-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_angular_velocity(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;velocity);</code></pre></div>

<p>Sets the angular velocity. <code>DYNAMIC</code> and <code>KINEMATIC</code> bodies, as <code>set_linear_velocity</code>.</p>

#### `set_gravity` {#function-set-gravity}

<div class="function-declaration" id="function-set-gravity-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_gravity(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;gravity);</code></pre></div>

<p>Queued <code>PhysicsSystem::SetGravity</code> at the next push. When the gravity that a push&#x27;s calls leave differs from the one before them, that push wakes every <code>DYNAMIC</code> body, so that what sleeps falls the new way; a body that <code><a href="#function-sleep-1">sleep</a>()</code> was called for in the same frame is woken with the rest. <code>INVALID_ARGUMENT</code> for a vector longer than <code>MAX_GRAVITY_MAGNITUDE</code>; the gravity stays.</p>

#### `set_linear_velocity` {#function-set-linear-velocity}

<div class="function-declaration" id="function-set-linear-velocity-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_linear_velocity(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;velocity);</code></pre></div>

<p>Sets the linear velocity. <code>DYNAMIC</code> and <code>KINEMATIC</code> bodies: <code>WRONG_BODY_KIND</code> for a static body and for a character (<code>character_move</code> sets a character&#x27;s velocity). A kinematic body that follows its transform takes it for one step: the next push moves it back to its <code><a href="../../scene/components/local-transform.html">local_transform</a></code>.</p>

#### `settings` {#function-settings}

<div class="function-declaration" id="function-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../physics-settings/physics-settings.html">physics_settings</a> &amp;settings() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `shape_cast` {#function-shape-cast}

<div class="function-declaration" id="function-shape-cast-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../queries/shape-cast-hit.html">shape_cast_hit</a>&gt; shape_cast(
    <span class="k">const</span> <a href="../queries.html#symbol-cast-shape-desc">cast_shape_desc</a> &amp;shape,
    <span class="k">const</span> <a href="../../core/math/transform/transform.html">math::transform</a> &amp;start,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;direction,
    <a href="../../core/types.html#symbol-f32">f32</a> maxDistance,
    <span class="k">const</span> <a href="../queries/query-filter.html">query_filter</a> &amp;filter = {}) <span class="k">const</span>;</code></pre></div>

<p>Sweeps the shape from start along direction for <code>maxDistance</code> metres, as raycast casts its ray; the closest hit, with <code>hit.distance</code> = <code>hit.fraction</code> * <code>maxDistance</code>. direction is normalised (its length does not matter; a nearly zero one sweeps along -z, <code><a href="../../core/math/ray/ray.html">math::ray</a></code>&#x27;s default direction) and <code>maxDistance</code> is clamped to 1e6 m (infinity means unlimited). A <code>maxDistance</code> that is not positive (zero, negative, or NaN) and a non-finite start or direction hit nothing. Touching the surface at the start of a sweep into it counts as a hit at distance zero. For initial overlaps the normal and penetration depth are approximate. A sweep away from the surface may miss it. Use <code>overlap_sphere</code> or <code>overlap_box</code> to test a starting position.</p>

#### `shape_cast_all` {#function-shape-cast-all}

<div class="function-declaration" id="function-shape-cast-all-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> shape_cast_all(
    <span class="k">const</span> <a href="../queries.html#symbol-cast-shape-desc">cast_shape_desc</a> &amp;shape,
    <span class="k">const</span> <a href="../../core/math/transform/transform.html">math::transform</a> &amp;start,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;direction,
    <a href="../../core/types.html#symbol-f32">f32</a> maxDistance,
    std::span&lt;<a href="../queries/shape-cast-hit.html">shape_cast_hit</a>&gt; out,
    <span class="k">const</span> <a href="../queries/query-filter.html">query_filter</a> &amp;filter = {}) <span class="k">const</span>;</code></pre></div>

<p>Sweeps as <code>shape_cast</code> does. For hits at distance zero, asks for the penetration depth separately and keeps the original hit when no depth is available. One nearest hit per part, ordered by distance, then greater penetration, full handles, and contact geometry. Returns the number written.</p>

#### `sleep` {#function-sleep}

<div class="function-declaration" id="function-sleep-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; sleep(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target);</code></pre></div>

<p>Puts a body to sleep at the next push. Every kind of body takes it; it does nothing on a static body, which is never awake, and on a character, which never sleeps. A support that changes in the same push wakes the body again, and so does a new gravity. A change to the body itself in that push (a teleport, a new shape or layer) does not.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="physics-stats.html">physics_stats</a> stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `step` {#function-step}

<div class="function-declaration" id="function-step-1"><pre><code><span class="k">void</span> step(
    <a href="../../core/types.html#symbol-f32">f32</a> fixedDeltaTime);</code></pre></div>

<p>Updates the characters, then <code>PhysicsSystem::Update</code> once. Owner thread.</p>

<div class="function-declaration" id="function-step-2"><pre><code><span class="k">void</span> step(
    <a href="../../core/types.html#symbol-f32">f32</a> fixedDeltaTime,
    <a href="../../core/types.html#symbol-u64">u64</a> stepEnd);</code></pre></div>

<p>As above, dating contacts by the application&#x27;s completed step count including this step. Zero or the one-argument overload advances the world&#x27;s own count by one.</p>

#### `teleport` {#function-teleport}

<div class="function-declaration" id="function-teleport-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; teleport(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target,
    <span class="k">const</span> <a href="../../core/math/transform/transform.html">math::transform</a> &amp;pose);</code></pre></div>

<p>Moves the body instantly; scale is ignored, velocities and the interpolated pose are reset. The entity&#x27;s <code><a href="../../scene/components/local-transform.html">local_transform</a></code> follows: at the next pull for bodies the pull writes, at the push that applies the command for static and <code>KINEMATIC_MOVES_WITH_TRANSFORM</code> bodies. Every kind of body takes it, characters included. A character keeps its own velocity (its component&#x27;s) and loses what moving ground carried it with; the step after the teleport adds no horizontal ground velocity. The vertical part of that velocity is the ground&#x27;s while it stands (<code><a href="../character-controller/character-controller.html">character_controller</a>.h</code>), so a character teleported off ground that moves vertically takes that vertical velocity along.</p>

#### `trigger_stays` {#function-trigger-stays}

<div class="function-declaration" id="function-trigger-stays-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::pair&lt;ecs::entity, <a href="../../ecs/entity/entity.html">ecs::entity</a>&gt;&gt; trigger_stays();</code></pre></div>

<p>After collection, continuing trigger pairs in body order, including sleeping overlaps. Enter and Exit steps are excluded. Has its own maxContactEventsPerStep limit. Read on the owner thread. The view expires at the next call or push.</p>

#### `validate` {#function-validate}

<div class="function-declaration" id="function-validate-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; validate() <span class="k">const</span>;</code></pre></div>

<p>Checks that rows, entities and Jolt agree; the message names the first violated invariant. <code>UNKNOWN_LAYER</code> for a body whose component names a missing layer.</p>

#### `wake` {#function-wake}

<div class="function-declaration" id="function-wake-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; wake(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> target);</code></pre></div>

<p>Wakes a sleeping body at the next push. Every kind of body takes it; it does nothing on a static body, which is never awake (<code>is_sleeping</code> is <code>true</code> for it), and on a character, which never sleeps.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
