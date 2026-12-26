using System;
using System.Numerics;
using Conjure;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure.TestScripts;

/// <summary>
/// A pickup pulses between dim and full brightness without changing other pickups using the same material.
/// </summary>
public sealed class PickupFlash : ScriptBehaviour
{
    private float _time;

    protected override void OnUpdate(float deltaTime)
    {
        _time += deltaTime;
        float brightness = 0.6f + 0.4f * MathF.Sin(_time * 6.0f);
        MeshRenderer pickup = new(Entity);
        pickup.Colour = new Vector4(brightness, brightness, brightness, 1.0f);
    }
}

/// <summary>
/// A door that starts unlocked shows green as soon as play starts.
/// </summary>
public sealed class GreenDoor : ScriptBehaviour
{
    protected override void OnStart()
    {
        MeshRenderer door = new(Entity);
        door.Colour = new Vector4(0.0f, 1.0f, 0.0f, 1.0f);
    }
}

public sealed class MeshAccessProbe : ScriptBehaviour
{
    public int Present;
    public int CorrectSlots;
    public int Cleared;
    public int Switches;
    public int White;
    public string NonFinite = "";
    public string Negative = "";
    public string PastEnd = "";
    public string WrongMesh = "";
    public string WrongMaterial = "";

    protected override void OnStart()
    {
        MeshRenderer mesh = new(Entity);
        Present = mesh.Exists && !new MeshRenderer(Conjure.Entity.Null).Exists ? 1 : 0;
        NonFinite = ProbeSupport.Catch(() => mesh.Colour = new Vector4(float.NaN));
        White = mesh.Colour == Vector4.One ? 1 : 0;
        Negative = ProbeSupport.Catch(() => mesh.SetMaterial(-1, default));
        PastEnd = ProbeSupport.Catch(() => mesh.GetMaterial(8));
        AssetId clip = AssetRef<AudioClipAsset>.Find("assets://audio/tone.wav").Id;
        WrongMesh = RejectType(() => mesh.Mesh = new AssetRef<MeshAsset>(clip));
        WrongMaterial = RejectType(() => mesh.SetMaterial(0, new AssetRef<MaterialAsset>(clip)));
        if (mesh.Mesh.Id == new AssetId(10, 11))
        {
            for (int i = 0; i < MeshRenderer.MaterialSlotCount; ++i)
            {
                if (mesh.GetMaterial(i).Id == new AssetId(20, (ulong)i))
                {
                    ++CorrectSlots;
                }
            }
        }
        mesh.SetMaterial(7, default);
        mesh.Mesh = default;
        Cleared = mesh.Mesh.IsNull && mesh.GetMaterial(7).IsNull && !mesh.GetMaterial(6).IsNull ? 1 : 0;
        mesh.CastsShadows = false;
        if (!mesh.CastsShadows && mesh.ReceivesShadows)
        {
            ++Switches;
        }
        mesh.CastsShadows = true;
        mesh.ReceivesShadows = false;
        if (mesh.CastsShadows && !mesh.ReceivesShadows)
        {
            ++Switches;
        }
    }

    private static string RejectType(Action write)
    {
        try
        {
            write();
            return "";
        }
        catch (ConjureNativeException error) when (error.Status == BindingStatus.AssetTypeMismatch)
        {
            return error.Message;
        }
    }
}

public sealed class MeshSwitchProbe : ScriptBehaviour
{
    public int Kept;
    public int Landed;
    private AssetRef<MeshAsset> _mesh;
    private AssetRef<MaterialAsset> _material;

    protected override void OnStart()
    {
        MeshRenderer look = new(Entity);
        AssetRef<MeshAsset> oldMesh = look.Mesh;
        AssetRef<MaterialAsset> oldMaterial = look.GetMaterial(7);
        _mesh = AssetRef<MeshAsset>.Find("assets://replacement.mesh");
        _material = AssetRef<MaterialAsset>.Find("assets://replacement.cmat");
        look.Mesh = _mesh;
        look.SetMaterial(7, _material);
        Kept = look.Mesh == oldMesh && look.GetMaterial(7) == oldMaterial ? 1 : 0;
    }

    protected override void OnUpdate(float deltaTime)
    {
        MeshRenderer look = new(Entity);
        if (look.Mesh == _mesh && look.GetMaterial(7) == _material && _mesh.IsLoaded && _material.IsLoaded)
        {
            Landed = 1;
        }
    }
}

public sealed class ReservedMeshProbe : ScriptBehaviour
{
    public int Applied;

    protected override void OnUpdate(float deltaTime)
    {
        if (Applied != 0)
        {
            return;
        }
        MeshRenderer mesh;
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            mesh = new MeshRenderer(Prefab.Find("assets://prefabs/lamp.prefab").Instantiate());
            mesh.Colour = Vector4.Zero;
            mesh.Mesh = default;
            mesh.SetMaterial(7, default);
            mesh.ReceivesShadows = false;
            mesh.Colour = Vector4.UnitW;
        }
        Applied = mesh.Exists && !mesh.ReceivesShadows && mesh.Colour == Vector4.UnitW ? 1 : -1;
    }
}

public sealed class MeshColourLoop : ScriptBehaviour
{
    private readonly MeshRenderer[] _objects = new MeshRenderer[1000];
    public int Frames;
    public long Bytes;

    protected override void OnStart()
    {
        for (int i = 0; i < _objects.Length; ++i)
        {
            _objects[i] = new MeshRenderer(Conjure.Entity.Find("Tint" + i));
        }
        Paint(Vector4.One);
        _ = GC.GetAllocatedBytesForCurrentThread();
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Frames;
        Vector4 colour = new((Frames & 1) * 0.5f, 0.25f, 0.75f, 1.0f);
        long start = GC.GetAllocatedBytesForCurrentThread();
        Paint(colour);
        Bytes += GC.GetAllocatedBytesForCurrentThread() - start;
    }

    private void Paint(Vector4 colour)
    {
        for (int i = 0; i < _objects.Length; ++i)
        {
            _objects[i].Colour = colour;
        }
    }
}
