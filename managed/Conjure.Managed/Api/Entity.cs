using System;
using System.Diagnostics.CodeAnalysis;
using System.Runtime.CompilerServices;
using System.Text;
using Conjure.Dod;
using Conjure.Interop;
using Conjure.Runtime;

namespace Conjure;

/// <summary>
/// An entity handle: the packed 64-bit id (index | generation &lt;&lt; 32) and nothing else. Every member calls native
/// on the main thread. One failure convention: predicates, finders and getters of identity (IsAlive, HasComponent,
/// TryGetComponent, Name, Tag, GetScript) answer false / "" / null for a dead entity; GetComponent, AddComponent,
/// SetComponent, AddScript and every setter throw, EntityNotAliveException for a dead entity and
/// InvalidOperationException when the component is missing or already present (or the world refuses the change);
/// RemoveComponent and Destroy return false when there was nothing to do (the List.Remove idiom). An entity Create (or
/// CreateMany, or Prefab.Instantiate) reserved inside a ComponentQuery scope is not alive until the scope closes:
/// IsAlive, HasComponent, TryGetComponent, Name, Tag and the other getters answer as for a dead entity and GetComponent
/// throws EntityNotAliveException. AddComponent, SetComponent, SetComponentEnabled, RemoveComponent, AddScript,
/// Destroy, and the Name, Tag, Layer, and Enabled setters apply at scope close (the component requests in call
/// order, Enabled once the entity exists), so the entity exists with its components then; Destroy on a
/// Prefab.Instantiate root cancels the instantiation. The writes of the component facades (Transform, Rigidbody,
/// CharacterController, AudioSource) on a reserved entity are kept and made in call order right after the scope closed,
/// and their reads throw EntityNotAliveException until then.
/// </summary>
public readonly partial struct Entity : IEquatable<Entity>
{
    /// <summary>
    /// A reference to no entity. An Entity field holds this until you set it.
    /// </summary>
    public static readonly Entity Null = default;

    /// <summary>
    /// The number that identifies this entity. A new entity never gets the number of a destroyed one. Zero means no
    /// entity.
    /// </summary>
    public readonly ulong Id;

    public Entity(ulong id)
    {
        Id = id;
    }

    public bool IsNull => Id == 0;

    public uint Index => (uint)(Id & 0xFFFFFFFFu);

    public uint Generation => (uint)(Id >> 32);

    /// <summary>
    /// True when the entity exists. False for a dead entity and for one Create reserved inside the current
    /// ComponentQuery scope, which exists once the scope closes.
    /// </summary>
    public unsafe bool IsAlive
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            return api->EntityIsAlive(Id) != 0;
        }
    }

    /// <summary>
    /// The name given at creation (Entity.Create), by the scene or by this setter; "" when none and for a dead
    /// entity. Setting it renames the entity (the Name component; "" or null clears it) and throws
    /// EntityNotAliveException for a dead entity. On an entity Create reserved in the current ComponentQuery scope
    /// the rename is recorded: the getter answers "" until the scope closes and the entity is created named.
    /// </summary>
    [AllowNull]
    public unsafe string Name
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            byte* stack = stackalloc byte[256];
            int needed = api->EntityGetName(Id, stack, 256);
            if (needed <= 0)
            {
                return "";
            }
            if (needed <= 256)
            {
                return Encoding.UTF8.GetString(stack, needed);
            }
            byte[] heap = new byte[needed];
            fixed (byte* pinned = heap)
            {
                api->EntityGetName(Id, pinned, needed);
            }
            return Encoding.UTF8.GetString(heap);
        }
        set => WriteName(value);
    }

    /// <summary>
    /// Creates an entity now. Inside a ComponentQuery scope the id is reserved and the entity exists once the
    /// scope closes: until then it is not alive (IsAlive, HasComponent and GetComponent answer as for a dead
    /// entity), and AddComponent, SetComponent, RemoveComponent, AddScript and Destroy on it are recorded and
    /// applied in call order when the scope closes, so the entity is created with its components and scripts. The
    /// facade writes (Transform, Rigidbody, CharacterController, AudioSource) on it are kept and made in call order
    /// right after that, once the scope closed; the facade reads throw EntityNotAliveException until then.
    /// </summary>
    public static unsafe Entity Create(string name = "")
    {
        NativeApi* api = NativeBridge.RequireApi();
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? "");
        Entity created;
        fixed (byte* pinned = bytes)
        {
            created = new Entity(api->EntityCreate(pinned, bytes.Length));
        }
        ReservedWrites.NoteCreated(created);
        return created;
    }

    /// <summary>
    /// A live entity with this name, or Null ("" finds nothing). While a scene is active its names answer, the
    /// authored ones included: when several entities carry the name, the first in world order (the order the
    /// scene's entities sit in the world, not the hierarchy or the scene file). Without an active scene, any one
    /// of the entities a script named.
    /// </summary>
    public static unsafe Entity Find(string name)
    {
        NativeApi* api = NativeBridge.RequireApi();
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? "");
        fixed (byte* pinned = bytes)
        {
            return new Entity(api->EntityFindByName(pinned, bytes.Length));
        }
    }

    /// <summary>
    /// Destroys the entity: at once when it has no live scripts (inside a ComponentQuery scope, once the scope
    /// closes), otherwise at the end of the phase after their OnDestroy ran with the entity alive. An entity Create
    /// (or CreateMany) reserved in the current scope is never created: the destroy wins over everything recorded
    /// on it. On the root of a Prefab.Instantiate reserved in the current scope it cancels the instantiation, so
    /// neither the root nor any entity of the prefab is created. False when there was nothing to destroy (a dead
    /// entity); it never throws for that.
    /// </summary>
    public unsafe bool Destroy()
    {
        NativeApi* api = NativeBridge.RequireApi();
        return api->EntityDestroy(Id) != 0;
    }

    /// <summary>
    /// Queues a script of class T on the entity; the instance exists after the current phase's flush. On an entity
    /// Create reserved in the current ComponentQuery scope the script is recorded and the entity is created with it
    /// when the scope closes (a later Destroy, or a removal of its scripts, drops it). Inside a ComponentQuery scope
    /// the first script of a live entity is recorded too and added when the scope closes, like the other structural
    /// requests; until then GetScript does not see it. Throws EntityNotAliveException for a dead entity and
    /// InvalidOperationException if the entity already has this exact class, has eight scripts, or the script
    /// runtime is unavailable. A queued, missing or switched-off script counts. Use GetScript&lt;T&gt;() to
    /// change the existing instance once created. If a prefab created inside a query already supplies T,
    /// Conjure keeps the prefab's script and reports the duplicate when the query closes.
    /// </summary>
    public unsafe void AddScript<T>() where T : ScriptBehaviour
    {
        NativeApi* api = NativeBridge.RequireApi();
        string fullName = typeof(T).FullName ?? typeof(T).Name;
        int status = api->ScriptAdd(Id, NameHash.Fnv1a64(fullName));
        if (status >= 0)
        {
            return;
        }
        if (status == ScriptStatus.ScriptAlreadyAttached)
        {
            string name = Name;
            throw new InvalidOperationException(
                $"'{(name.Length == 0 ? ToString() : name)}' already has the script '{fullName}'. " +
                $"Use GetScript<{fullName}>() to change it.");
        }
        throw ScriptAddFailure(
            status,
            "cannot take " + typeof(T).Name + ": it carries the maximum of scripts");
    }

    /// <summary>
    /// The first live script of type T on the entity, or null (also for a dead entity, and for a script AddScript
    /// recorded inside a ComponentQuery scope until the scope closes and the phase's flush creates it).
    /// </summary>
    public unsafe T? GetScript<T>() where T : ScriptBehaviour
    {
        NativeApi* api = NativeBridge.RequireApi();
        int* slots = stackalloc int[8];
        int count = api->ScriptGetSlots(Id, slots, 8);
        int limit = count < 8 ? count : 8;
        for (int index = 0; index < limit; ++index)
        {
            if (ScriptRuntime.InstanceAt(slots[index]) is T match)
            {
                return match;
            }
        }
        return null;
    }

    /// <summary>
    /// True when the entity carries a T; false for a dead entity (a predicate never throws for that), and for one
    /// Create reserved inside the current ComponentQuery scope even after an AddComponent of T: the component exists
    /// once the scope closes. Throws InvalidOperationException when T does not resolve to a registered component.
    /// </summary>
    public unsafe bool HasComponent<T>() where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        return api->ComponentHas(Id, ComponentType<T>.RequireId()) != 0;
    }

    /// <summary>
    /// True when this entity has a switchable T and its own switch is on, even under a disabled parent.
    /// Returns false for a dead entity, a missing component, or a type without a switch. Inside a query,
    /// reads the state from before the query opened.
    /// </summary>
    public unsafe bool IsComponentEnabled<T>() where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        uint type = ComponentType<T>.Id;
        return type != 0 && api->ComponentIsEnabled(Id, type) != 0;
    }

    /// <summary>
    /// Turns T on or off without removing its data. HasComponent, GetComponent, and SetComponent still work
    /// when T is off. Inside a query this takes effect when the outermost scope closes, in call order with
    /// AddComponent, including on a newly created entity. Throws EntityNotAliveException for a dead entity,
    /// or InvalidOperationException if T is missing or has no switch.
    /// </summary>
    public unsafe void SetComponentEnabled<T>(bool enabled) where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        uint type = ComponentType<T>.Id;
        if (type != 0 && api->ComponentSetEnabled(Id, type, enabled ? 1 : 0) != 0)
        {
            return;
        }
        string prefix = FailurePrefix(NativeFunction.ComponentSetEnabled);
        if (!IsAlive && !ReservedWrites.IsReserved(this))
        {
            throw new EntityNotAliveException(prefix + " is not alive");
        }
        throw new InvalidOperationException(prefix + " has no switchable " + typeof(T).Name);
    }

    /// <summary>
    /// A copy of the component. Throws EntityNotAliveException for a dead entity (also for one Create reserved
    /// inside the current ComponentQuery scope, until the scope closes) and InvalidOperationException when the
    /// entity lacks it.
    /// </summary>
    public unsafe T GetComponent<T>() where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        T value = default;
        if (api->ComponentGet(Id, ComponentType<T>.RequireId(), &value) != 0)
        {
            return value;
        }
        throw ComponentFailure<T>(NativeFunction.ComponentGet);
    }

    /// <summary>
    /// Copies the component into 'value' and returns true; false (and default) when the entity lacks it or is
    /// dead, or was Create reserved inside the current ComponentQuery scope.
    /// </summary>
    public unsafe bool TryGetComponent<T>(out T value) where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        T local = default;
        bool found = api->ComponentGet(Id, ComponentType<T>.RequireId(), &local) != 0;
        value = local;
        return found;
    }

    /// <summary>
    /// Adds the component with 'value' (its AssetRef fields bound first). Throws EntityNotAliveException for a
    /// dead entity and InvalidOperationException when the entity already has it (or, with it absent, when the
    /// world refuses the structural change). Inside a ComponentQuery scope the add is deferred to the scope end
    /// even on an entity Create reserved in that scope, which is then created with
    /// the component: at the flush the add writes its whole value over a component the entity holds by then (a
    /// second add of T in the scope included), the fields the engine keeps for itself (AudioSourceData's
    /// PlaybackRequest, IsPlaying and Handle) too, where SetComponent keeps their live values; one the flush cannot
    /// apply (the entity died meanwhile) is skipped with a DEBUG count; after a Destroy recorded in the scope the add
    /// is dropped with the entity, without a count.
    /// An invalid LocalTransform throws InvalidOperationException at the call, even inside a scope.
    /// Use finite values and a rotation longer than 1e-6. Rotations outside the unit tolerance are normalised.
    /// </summary>
    public unsafe void AddComponent<T>(in T value) where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        T bound = value;
        AssetRefBinder<T>.Bind(ref bound);
        if (api->ComponentAdd(Id, ComponentType<T>.RequireId(), &bound) != 0)
        {
            ComponentType<T>.ReportWrite(this);
            return;
        }
        throw ComponentFailure<T>(NativeFunction.ComponentAdd);
    }

    /// <summary>
    /// Overwrites the component with 'value' (its AssetRef fields bound first). Throws EntityNotAliveException
    /// for a dead entity and InvalidOperationException when the entity lacks it. On an entity Create reserved in
    /// the current ComponentQuery scope a valid write is recorded and applied in call order when the
    /// scope closes, after the AddComponent calls before it, and skipped with a DEBUG count when no AddComponent of
    /// T is left on the entity at the scope end (none was made, or a later RemoveComponent took it). On a live
    /// entity, fields the engine keeps for itself (AudioSourceData's PlaybackRequest, IsPlaying and Handle) keep
    /// their live values.
    /// Writing Parent keeps the local transform. The hierarchy updates before transforms are drawn, and an
    /// invalid parent makes the entity a root. Use Transform.SetParent to choose which pose to keep.
    /// An invalid LocalTransform throws InvalidOperationException at the call, even inside a scope.
    /// Use finite values and a rotation longer than 1e-6. Rotations outside the unit tolerance are normalised.
    /// </summary>
    public unsafe void SetComponent<T>(in T value) where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        T bound = value;
        AssetRefBinder<T>.Bind(ref bound);
        if (api->ComponentSet(Id, ComponentType<T>.RequireId(), &bound) != 0)
        {
            ComponentType<T>.ReportWrite(this);
            return;
        }
        throw ComponentFailure<T>(NativeFunction.ComponentSet);
    }

    /// <summary>
    /// Removes the component (inside a ComponentQuery scope, at the scope end) and returns true; false when there
    /// was nothing to remove, because the entity lacks it or is dead. It never throws for that. On an entity
    /// Create reserved in the current scope it removes, in call order, what AddComponent recorded before it: true
    /// after an AddComponent of T (the entity is then created without it), false when none was recorded. On the
    /// root of a Prefab.Instantiate reserved in the scope it is always recorded and returns true, since the
    /// prefab's components are not known before the scope closes.
    /// </summary>
    public unsafe bool RemoveComponent<T>() where T : unmanaged
    {
        NativeApi* api = NativeBridge.RequireApi();
        if (api->ComponentRemove(Id, ComponentType<T>.RequireId()) == 0)
        {
            return false;
        }
        ComponentType<T>.ReportWrite(this);
        return true;
    }

    /// <summary>
    /// A failed component read or write on a dead entity gives EntityNotAliveException. When an add or set
    /// of LocalTransform (including a custom mirror) rejects a pose on a live or reserved entity, the
    /// InvalidOperationException names the rejected value and includes the native reason. Other failures
    /// report a duplicate or missing component when HasComponent confirms it, or say the operation failed
    /// when the component is in the expected state. Only a failure needs these extra checks.
    /// </summary>
    internal Exception ComponentFailure<T>(NativeFunction function) where T : unmanaged
    {
        string prefix = FailurePrefix(function);
        // A script can declare another mirror with the same native id as LocalTransform.
        bool poseWrite = (function is NativeFunction.ComponentAdd or NativeFunction.ComponentSet) &&
            ComponentType<T>.RequireId() == ComponentType<Components.LocalTransform>.Id;
        bool reserved = poseWrite && ReservedWrites.IsReserved(this);
        if (!IsAlive && !reserved)
        {
            return new EntityNotAliveException(prefix + " is not alive");
        }
        string name = typeof(T).Name;
        if (poseWrite)
        {
            // Most core entries leave the previous error in place, even when they fail.
            string detail = NativeCheck.ReadLastError(out int status);
            string entry = NativeFunctionNames.Of(function) + ": ";
            if (status == -(int)BindingStatus.InvalidArgument && detail.StartsWith(entry, StringComparison.Ordinal))
            {
                string hint = reserved ? ". The entity will exist when the query closes. Supply a valid pose." : "";
                return new InvalidOperationException(prefix + " rejected " + name + ": " + detail[entry.Length..] + hint);
            }
        }
        bool held = HasComponent<T>();
        if (function == NativeFunction.ComponentAdd)
        {
            return new InvalidOperationException(prefix + (held ? " already has " : " could not add ") + name);
        }
        if (!held)
        {
            return new InvalidOperationException(prefix + " has no " + name);
        }
        string verb = function == NativeFunction.ComponentGet ? " could not read " : " could not write ";
        return new InvalidOperationException(prefix + verb + name);
    }

    /// <summary>
    /// The exception of a failed script_add: EntityNotAliveException for INSTANCE_NOT_FOUND (no entity, neither
    /// alive nor reserved in the current scope), InvalidOperationException saying the script runtime is not
    /// running for NOT_INITIALISED, otherwise InvalidOperationException saying "script_add: entity &lt;id&gt;
    /// &lt;detail&gt;". The status picks the type: IsAlive answers false for a reserved entity, which is not dead.
    /// </summary>
    private Exception ScriptAddFailure(int status, string detail)
    {
        string prefix = FailurePrefix(NativeFunction.ScriptAdd);
        if (status == ScriptStatus.InstanceNotFound)
        {
            return new EntityNotAliveException(prefix + " is not alive");
        }
        if (status == ScriptStatus.NotInitialised)
        {
            return new InvalidOperationException(prefix + ": the script runtime is not running");
        }
        return new InvalidOperationException(prefix + " " + detail);
    }

    /// <summary>
    /// "&lt;entry&gt;: entity &lt;index:generation&gt;", the start of every failure message.
    /// </summary>
    private string FailurePrefix(NativeFunction function)
    {
        return NativeFunctionNames.Of(function) + ": entity " + ToString();
    }

    public bool Equals(Entity other) => Id == other.Id;

    public override bool Equals(object? obj) => obj is Entity other && Equals(other);

    public override int GetHashCode() => Id.GetHashCode();

    public override string ToString() => Index + ":" + Generation;

    public static bool operator ==(Entity left, Entity right) => left.Id == right.Id;

    public static bool operator !=(Entity left, Entity right) => left.Id != right.Id;
}
