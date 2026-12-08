using System;
using System.Collections.Generic;
using System.Numerics;
using Conjure;
using Conjure.Interop;

namespace Game;

/// <summary>
/// On FieldZoo: one serialised field of every kind a script can save. The initialisers are the types' empty values and
/// the scene stores the Expected* values (Link names Sun, Texture texcoord_test.jxl, Sprites sprites.jxl), so frame 1,
/// which compares each field with its expected value, proves the scene round-trips every kind. Frames 2, 60 and 61 work
/// the asset entries on the two texture references: asset_find and asset_path_of (the one probe that finds an asset by
/// path; a cooked project, which has no path table, records the informational 'FieldZoo.path_lookups_not_supported'
/// instead), asset_type_id, asset_ref_get, asset_load and asset_release, then asset_load_blocking.
/// </summary>
public sealed class FieldZoo : FeatureScript
{
    private const string ExpectedLabel = "feature_test";
    private const string ExpectedLinkName = "Sun";
    private const string TexturePath = "assets://textures/texcoord_test.jxl";
    private const int LoadReportFrame = 60;

    private static readonly Vector2 ExpectedPlanar = new Vector2(1.0f, 2.0f);
    private static readonly Vector3 ExpectedSpatial = new Vector3(1.0f, 2.0f, 3.0f);
    private static readonly Vector4 ExpectedHomogeneous = new Vector4(1.0f, 2.0f, 3.0f, 4.0f);
    private static readonly Quaternion ExpectedOrientation = new Quaternion(0.0f, 0.70710677f, 0.0f, 0.70710677f);
    private static readonly Color ExpectedTint = new Color(1.0f, 0.5f, 0.25f, 1.0f);

    public bool Flag;
    public int Count;
    public long Big;
    public float Ratio;
    public double Precise;
    public string Label = "";
    public Vector2 Planar;
    public Vector3 Spatial;
    public Vector4 Homogeneous;
    public Quaternion Orientation;
    public Color Tint;
    public Entity Link;
    public AssetRef<TextureAsset> Texture;
    public AssetRef<TextureAsset> Sprites;
    public FieldZooMode Mode;
    public List<int> Numbers = new List<int>();
    public List<string> Words = new List<string>();
    public float[] Weights = Array.Empty<float>();
    public List<Entity> Links = new List<Entity>();

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame == 1)
        {
            ReportFields();
        }
        if (frame == 2)
        {
            ReportLookups();
            if (Texture.IsValid)
            {
                Texture.Load();
            }
        }
        if (frame == LoadReportFrame)
        {
            AssetRef<TextureAsset> texture = Texture;
            FeatureCheck.Run("FieldZoo.load", () => FeatureCheck.All(
                FeatureCheck.Equal("state", texture.State, AssetState.Loaded),
                FeatureCheck.Equal("IsLoaded", texture.IsLoaded, true)));
            FeatureCheck.Run("FieldZoo.release", () =>
            {
                bool first = texture.Release();
                bool second = texture.Release();
                return FeatureCheck.All(
                    FeatureCheck.Equal("first release dropped a hold", first, true),
                    FeatureCheck.Equal("second release dropped a hold", second, false));
            });
        }
        if (frame == LoadReportFrame + 1)
        {
            AssetRef<TextureAsset> sprites = Sprites;
            FeatureCheck.Run("FieldZoo.load_blocking", () =>
            {
                sprites.LoadBlocking();
                AssetState state = sprites.State;
                bool released = sprites.Release();
                return FeatureCheck.All(
                    FeatureCheck.Equal("state after LoadBlocking", state, AssetState.Loaded),
                    FeatureCheck.Equal("release dropped the hold", released, true));
            });
        }
    }

    private void ReportFields()
    {
        FeatureCheck.Run("FieldZoo.bool", () => FeatureCheck.Equal("Flag", Flag, true));
        FeatureCheck.Run("FieldZoo.int", () => FeatureCheck.Equal("Count", Count, 42));
        FeatureCheck.Run("FieldZoo.long", () => FeatureCheck.Equal("Big", Big, 1L << 40));
        FeatureCheck.Run("FieldZoo.float", () => FeatureCheck.Equal("Ratio", Ratio, 1.5f));
        FeatureCheck.Run("FieldZoo.double", () => FeatureCheck.Equal("Precise", Precise, 2.25));
        FeatureCheck.Run("FieldZoo.string", () => FeatureCheck.Equal("Label", Label, ExpectedLabel));
        FeatureCheck.Run("FieldZoo.vector2", () => FeatureCheck.Equal("Planar", Planar, ExpectedPlanar));
        FeatureCheck.Run("FieldZoo.vector3", () => FeatureCheck.Equal("Spatial", Spatial, ExpectedSpatial));
        FeatureCheck.Run("FieldZoo.vector4", () =>
            FeatureCheck.Equal("Homogeneous", Homogeneous, ExpectedHomogeneous));
        FeatureCheck.Run("FieldZoo.quaternion", () =>
            FeatureCheck.Equal("Orientation", Orientation, ExpectedOrientation));
        FeatureCheck.Run("FieldZoo.color", () => FeatureCheck.Equal("Tint", Tint, ExpectedTint));
        FeatureCheck.Run("FieldZoo.entity", () => FeatureCheck.All(
            FeatureCheck.Equal("Link", Link, Entity.Find(ExpectedLinkName)),
            FeatureCheck.Equal("name of Link", Link.Name, ExpectedLinkName)));
        FeatureCheck.Run("FieldZoo.asset_ref", () => FeatureCheck.All(
            FeatureCheck.Equal("Texture", Texture.Id, ExpectedTexture()),
            FeatureCheck.Equal("Sprites", Sprites.Id, ExpectedSprites())));
        FeatureCheck.Run("FieldZoo.enum", () => FeatureCheck.Equal("Mode", Mode, FieldZooMode.Jump));
        FeatureCheck.Run("FieldZoo.list_int", () =>
            FeatureCheck.Equal("Numbers", string.Join(",", Numbers), "1,2,3"));
        FeatureCheck.Run("FieldZoo.list_string", () =>
            FeatureCheck.Equal("Words", string.Join(",", Words), "a,bc"));
        FeatureCheck.Run("FieldZoo.array_float", () => FeatureCheck.All(
            FeatureCheck.Equal("Weights length", Weights.Length, 2),
            Weights.Length == 2 ? FeatureCheck.Equal("Weights[0]", Weights[0], 0.5f) : null,
            Weights.Length == 2 ? FeatureCheck.Equal("Weights[1]", Weights[1], 1.5f) : null));
        FeatureCheck.Run("FieldZoo.list_entity", () => FeatureCheck.All(
            FeatureCheck.Equal("Links count", Links.Count, 1),
            Links.Count == 1 ? FeatureCheck.Equal("Links[0]", Links[0], Entity.Find(ExpectedLinkName)) : null));
    }

    private void ReportLookups()
    {
        AssetRef<TextureAsset> texture = Texture;
        ReportPathLookups(texture);
        FeatureCheck.Run("FieldZoo.type_id", () => FeatureCheck.All(
            FeatureCheck.That(AssetRef<TextureAsset>.TypeId != 0, "the texture type id is 0"),
            FeatureCheck.Equal("AssetRef TypeId", AssetRef<TextureAsset>.TypeId, AssetTypeId<TextureAsset>.Value),
            FeatureCheck.That(
                AssetTypeId<TextureAsset>.Value != AssetTypeId<MeshAsset>.Value, "texture and mesh share a type id")));
        FeatureCheck.Run("FieldZoo.null_reference", () =>
        {
            AssetRef<TextureAsset> empty = default;
            return FeatureCheck.All(
                FeatureCheck.Equal("IsValid", empty.IsValid, false),
                FeatureCheck.Equal("State", empty.State, AssetState.Unloaded));
        });
        FeatureCheck.Run("FieldZoo.type_mismatch", () => FeatureCheck.Throws<ConjureNativeException>(
            "State of a texture read as a mesh", () => _ = new AssetRef<MeshAsset>(texture.Id).State));
    }

    /// <summary>
    /// The checks FieldZoo.find and FieldZoo.path_of, or, in a project without a path table (a cooked or exported one,
    /// where asset_find and asset_path_of answer NOT_SUPPORTED), only the informational record
    /// 'FieldZoo.path_lookups_not_supported' in their place. The table is probed once, outside every check, so a
    /// NotSupportedException in a project that has one fails FieldZoo.find instead of passing it.
    /// </summary>
    private static void ReportPathLookups(AssetRef<TextureAsset> texture)
    {
        if (!HasPathTable())
        {
            FeatureCheck.Info("FieldZoo.path_lookups_not_supported", "no path table in a cooked project");
            return;
        }
        FeatureCheck.Run("FieldZoo.find", () =>
            FeatureCheck.Equal("found id", AssetRef<TextureAsset>.Find(TexturePath).Id, texture.Id));
        FeatureCheck.Run("FieldZoo.path_of", () => FeatureCheck.Equal("path", texture.Path, TexturePath));
    }

    /// <summary>
    /// False only when asset_find answers NOT_SUPPORTED. Any other exception counts as a table being there, so that
    /// FieldZoo.find repeats the call and fails with it rather than the exception reaching the script guard.
    /// </summary>
    private static bool HasPathTable()
    {
        try
        {
            _ = AssetRef<TextureAsset>.Find(TexturePath);
            return true;
        }
        catch (NotSupportedException)
        {
            return false;
        }
        catch (Exception)
        {
            return true;
        }
    }

    private static AssetId ExpectedTexture()
    {
        AssetId.TryParse("4c492360-bfbf-430f-b8f9-8c730ca4ad62", out AssetId id);
        return id;
    }

    private static AssetId ExpectedSprites()
    {
        AssetId.TryParse("9dda2d2e-b1b3-4ad1-9370-86f3278a8dc9", out AssetId id);
        return id;
    }
}
