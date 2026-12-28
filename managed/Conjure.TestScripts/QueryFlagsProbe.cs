using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Conjure.TestScripts;

/// <summary>Use the controller's real ground handle, including its null value while airborne.</summary>
public sealed class AirborneDropProbe : ScriptBehaviour
{
    public int Refused;

    protected override void OnUpdate(float deltaTime)
    {
        Entity floor = GetComponent<CharacterControllerData>().GroundEntity.Entity;
        Refused = Physics.DropThrough(Entity, floor) ? -1 : 1;
    }
}

/// <summary>Report the underlying byte observed for each named direction, in order.</summary>
public sealed class OneWayFieldsProbe : ScriptBehaviour
{
    public int ReadBack;

    protected override void OnUpdate(float deltaTime)
    {
        ReadOnlySpan<OneWayFace> sides = stackalloc OneWayFace[]
        {
            OneWayFace.Off, OneWayFace.Up, OneWayFace.Down, OneWayFace.Right,
            OneWayFace.Left, OneWayFace.Forward, OneWayFace.Back,
        };
        BoxColliderData box = GetComponent<BoxColliderData>();
        ReadBack = 0;
        foreach (OneWayFace side in sides)
        {
            box.OneWay = side;
            SetComponent(in box);
            ReadBack = ReadBack * 8 + (byte)GetComponent<BoxColliderData>().OneWay;
        }
    }
}

/// <summary>A rider can request a drop through the floor found by a normal ray.</summary>
public sealed class DropThroughProbe : ScriptBehaviour
{
    public int Dropped;

    protected override void OnUpdate(float deltaTime)
    {
        if (Dropped == 0 && Physics.Raycast(Entity.Transform.World.Position, -Vector3.UnitY, 2.0f,
                out RaycastHit hit, ignore: Entity) && Physics.DropThrough(Entity, hit.Part))
        {
            Dropped = 1;
        }
    }
}

/// <summary>
/// A script on a joined child casts past its solid piece and its own sensor.
/// </summary>
public sealed class IgnoreChildProbe : ScriptBehaviour
{
    public long First;
    public long Swept;
    public int Rays;
    public int Sphere = -1;
    public int Box = -1;

    protected override void OnUpdate(float deltaTime)
    {
        const QueryFlags flags = QueryFlags.IncludeTriggers;
        Vector3 origin = new Vector3(0.0f, 10.0f, 0.0f);
        Vector3 down = -Vector3.UnitY;
        if (Physics.Raycast(origin, down, 12.0f, out RaycastHit hit, flags, ignore: Entity))
        {
            First = (long)hit.Part.Id;
        }
        Span<RaycastHit> hits = stackalloc RaycastHit[4];
        Rays = Physics.RaycastAll(origin, down, 12.0f, hits, flags, ignore: Entity);
        if (Physics.SphereCast(origin, 0.25f, down, 12.0f, out RaycastHit sweep, flags, ignore: Entity))
        {
            Swept = (long)sweep.Part.Id;
        }
        Span<Entity> found = stackalloc Entity[4];
        Vector3 centre = new Vector3(0.0f, 3.0f, 0.0f);
        Sphere = Physics.OverlapSphere(centre, 0.2f, found, flags, ignore: Entity);
        Box = Physics.OverlapBox(centre, new Vector3(0.2f), Quaternion.Identity, found, flags, ignore: Entity);
    }
}

/// <summary>
/// The Physics query overloads with and without QueryFlags over a ground plane and a trigger volume centred at
/// (0, 3, 0): what a ray straight down from (0, 10, 0) and a small sphere at the volume's centre find.
/// </summary>
public sealed class QueryFlagsProbe : ScriptBehaviour
{
    public long DefaultHit;
    public int DefaultHitIsTrigger = -1;
    public long TriggerHit;
    public int TriggerHitIsTrigger = -1;
    public int DefaultCastHitIsTrigger = -1;
    public int TriggerCastHitIsTrigger = -1;
    public int DefaultOverlaps = -1;
    public int TriggerOverlaps = -1;
    public int IgnoredOverlaps = -1;
    public int DefaultBoxOverlaps = -1;
    public int TriggerBoxOverlaps = -1;
    public int IgnoredBoxOverlaps = -1;
    public int StaticExcludedOverlaps = -1;
    public string UnknownFlagThrows = "";
    public int Ran;
    public bool ReadParts;
    public long RayPart;
    public long CastPart;
    public long SpherePart;
    public long BoxPart;
    public bool ShortPartsRefused;
    public bool AliasRefused;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        Vector3 origin = new Vector3(0.0f, 10.0f, 0.0f);
        Vector3 down = new Vector3(0.0f, -1.0f, 0.0f);
        Vector3 centre = new Vector3(0.0f, 3.0f, 0.0f);

        if (Physics.Raycast(origin, down, 100.0f, out RaycastHit hit))
        {
            DefaultHit = (long)hit.Entity.Id;
            RayPart = (long)hit.Part.Id;
            DefaultHitIsTrigger = hit.IsTrigger ? 1 : 0;
        }
        if (Physics.Raycast(origin, down, 100.0f, out RaycastHit triggerHit, QueryFlags.IncludeTriggers))
        {
            TriggerHit = (long)triggerHit.Entity.Id;
            TriggerHitIsTrigger = triggerHit.IsTrigger ? 1 : 0;
        }
        if (Physics.SphereCast(origin, 0.25f, down, 100.0f, out RaycastHit castHit))
        {
            DefaultCastHitIsTrigger = castHit.IsTrigger ? 1 : 0;
            CastPart = (long)castHit.Part.Id;
        }
        if (Physics.SphereCast(origin, 0.25f, down, 100.0f, out RaycastHit triggerCastHit, QueryFlags.IncludeTriggers))
        {
            TriggerCastHitIsTrigger = triggerCastHit.IsTrigger ? 1 : 0;
        }

        Span<Entity> found = stackalloc Entity[4];
        if (ReadParts)
        {
            Span<Entity> parts = stackalloc Entity[4];
            if (Physics.OverlapSphere(centre, 0.2f, found, parts, QueryFlags.None) == 1
                && (long)found[0].Id == DefaultHit)
            {
                SpherePart = (long)parts[0].Id;
            }
            parts.Clear();
            if (Physics.OverlapBox(centre, new Vector3(0.2f), Quaternion.Identity, found, parts, QueryFlags.None) == 1
                && (long)found[0].Id == DefaultHit)
            {
                BoxPart = (long)parts[0].Id;
            }
            try
            {
                Physics.OverlapSphere(centre, 0.2f, found, parts[..1], QueryFlags.None);
            }
            catch (ArgumentException)
            {
                ShortPartsRefused = true;
            }
            try
            {
                Physics.OverlapBox(centre, new Vector3(0.2f), Quaternion.Identity, found, found, QueryFlags.None);
            }
            catch (ArgumentException)
            {
                AliasRefused = true;
            }
            return;
        }

        DefaultOverlaps = Physics.OverlapSphere(centre, 0.2f, found);
        TriggerOverlaps = Physics.OverlapSphere(centre, 0.2f, found, QueryFlags.IncludeTriggers);
        Entity trigger = TriggerOverlaps > 0 ? found[0] : default;
        IgnoredOverlaps = Physics.OverlapSphere(centre, 0.2f, found, QueryFlags.IncludeTriggers, null, trigger);
        Vector3 boxHalfExtents = new Vector3(0.2f);
        DefaultBoxOverlaps = Physics.OverlapBox(centre, boxHalfExtents, Quaternion.Identity, found);
        TriggerBoxOverlaps = Physics.OverlapBox(
            centre, boxHalfExtents, Quaternion.Identity, found, QueryFlags.IncludeTriggers);
        IgnoredBoxOverlaps = Physics.OverlapBox(
            centre, boxHalfExtents, Quaternion.Identity, found, QueryFlags.IncludeTriggers, null, trigger);
        StaticExcludedOverlaps = Physics.OverlapBox(
            centre, boxHalfExtents, Quaternion.Identity, found,
            QueryFlags.IncludeTriggers | QueryFlags.ExcludeStatic);

        try
        {
            Physics.Raycast(origin, down, 100.0f, out _, (QueryFlags)8);
            UnknownFlagThrows = "none";
        }
        catch (Exception exception)
        {
            UnknownFlagThrows = exception.GetType().Name;
        }
    }
}
