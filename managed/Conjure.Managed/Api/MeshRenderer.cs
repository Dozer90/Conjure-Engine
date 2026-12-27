using System;
using System.Numerics;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The mesh, material slots, and shadow switches of one object. Setters on an entity reserved in a query
/// run in call order when the query closes. A wrong asset type raises a ConjureNativeException.
/// A replacement loads in the background. Getters return the old asset until the latest request for that
/// slot can draw. Clearing a slot cancels its request immediately. Switching the component off cancels
/// outstanding requests and keeps the current look.
/// </summary>
public readonly unsafe struct MeshRenderer
{
    /// <summary>How many material slots an object has.</summary>
    public const int MaterialSlotCount = 8;
    private const int MeshSlot = -1;
    private const int Cast = 0;
    private const int Receive = 1;

    /// <summary>The entity whose Mesh Renderer this is.</summary>
    public readonly Entity Entity;

    /// <summary>The Mesh Renderer of an entity. Check Exists where the entity may have none.</summary>
    public MeshRenderer(Entity entity)
    {
        Entity = entity;
    }

    /// <summary>True if this entity has a Mesh Renderer, even when switched off.</summary>
    public bool Exists
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderMeshExists, NativeFunction.RenderMeshExists);
            int status = api->RenderMeshExists(Entity.Id);
            NativeCheck.ThrowIfFailed(status, NativeFunction.RenderMeshExists);
            return status != 0;
        }
    }

    /// <summary>The current mesh. Assign default to clear it.</summary>
    public AssetRef<MeshAsset> Mesh
    {
        get => new(GetAsset(MeshSlot));
        set => SetAsset(MeshSlot, value.Id);
    }

    /// <summary>Gets the current material of slot 0 through 7, or a null reference for the default material.</summary>
    public AssetRef<MaterialAsset> GetMaterial(int slot)
    {
        CheckSlot(slot);
        return new AssetRef<MaterialAsset>(GetAsset(slot));
    }

    /// <summary>Sets one material slot. Assign default to use the default material.</summary>
    public void SetMaterial(int slot, AssetRef<MaterialAsset> material)
    {
        CheckSlot(slot);
        SetAsset(slot, material.Id);
    }

    /// <summary>Whether this object casts shadows.</summary>
    public bool CastsShadows
    {
        get => GetShadow(Cast);
        set => SetShadow(Cast, value);
    }

    /// <summary>Whether this object receives shadows.</summary>
    public bool ReceivesShadows
    {
        get => GetShadow(Receive);
        set => SetShadow(Receive, value);
    }

    /// <summary>Linear RGBA multiplied into each material on this object. White keeps the original colour.</summary>
    public Vector4 Colour
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderMeshGetColour, NativeFunction.RenderMeshGetColour);
            Vector4 colour = default;
            NativeCheck.ThrowIfFailed(api->RenderMeshGetColour(Entity.Id, &colour), NativeFunction.RenderMeshGetColour);
            return colour;
        }
        set
        {
            if (ReservedWrites.TryDefer(Entity, (this, value), static state => state.Item1.Colour = state.Item2))
            {
                return;
            }
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderMeshSetColour, NativeFunction.RenderMeshSetColour);
            Vector4 colour = value;
            NativeCheck.ThrowIfFailed(api->RenderMeshSetColour(Entity.Id, &colour), NativeFunction.RenderMeshSetColour);
        }
    }

    private static void CheckSlot(int slot)
    {
        if (slot < 0 || slot >= MaterialSlotCount)
        {
            throw new ArgumentOutOfRangeException(nameof(slot));
        }
    }

    private UuidData GetAsset(int slot)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderMeshGetAsset, NativeFunction.RenderMeshGetAsset);
        UuidData id = default;
        NativeCheck.ThrowIfFailed(api->RenderMeshGetAsset(Entity.Id, slot, &id), NativeFunction.RenderMeshGetAsset);
        return id;
    }

    private void SetAsset(int slot, UuidData id)
    {
        if (ReservedWrites.TryDefer(Entity, (this, slot, id),
            static state => state.Item1.SetAsset(state.slot, state.id)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderMeshSetAsset, NativeFunction.RenderMeshSetAsset);
        NativeCheck.ThrowIfFailed(api->RenderMeshSetAsset(Entity.Id, slot, &id), NativeFunction.RenderMeshSetAsset);
    }

    private bool GetShadow(int shadow)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderMeshGetShadow, NativeFunction.RenderMeshGetShadow);
        int status = api->RenderMeshGetShadow(Entity.Id, shadow);
        NativeCheck.ThrowIfFailed(status, NativeFunction.RenderMeshGetShadow);
        return status != 0;
    }

    private void SetShadow(int shadow, bool value)
    {
        if (ReservedWrites.TryDefer(Entity, (this, shadow, value),
            static state => state.Item1.SetShadow(state.shadow, state.value)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderMeshSetShadow, NativeFunction.RenderMeshSetShadow);
        int status = api->RenderMeshSetShadow(Entity.Id, shadow, value ? 1 : 0);
        NativeCheck.ThrowIfFailed(status, NativeFunction.RenderMeshSetShadow);
    }
}
