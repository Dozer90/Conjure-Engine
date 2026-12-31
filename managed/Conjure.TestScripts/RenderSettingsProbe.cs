using System;
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Threading.Tasks;
using Conjure;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Runtime;

namespace Conjure.TestScripts;

// Probes of the rendering-settings mirrors and of RenderSettings.Resolve (render-settings design 3.5, 8 [dotnet]),
// driven by tests/bindings/test_bindings_managed.cpp inside a headless application. Numbers are reported in
// thousandths (ProbeSupport.Join), sources by name and exceptions by type name (ProbeSupport.Catch). Each probe
// works once, in its first update.

/// <summary>
/// The layouts the native test compares with the reflection registry: the layout hash of each nested settings
/// mirror without its Pad fields ("registered name=hash;" in 16 hex digits), each mirrored enum as
/// "registered name=size:name=value,...;" with the names lower case and without underscores, the component
/// ids of the component mirrors (0 when their layout does not match the native one), and the managed size of
/// RenderSettingsData with the offsets of its anti-aliasing flag and group.
/// </summary>
public sealed class RenderSettingsLayoutProbe : ScriptBehaviour
{
    public string Structs = "";
    public string Enums = "";
    public long RenderSettingsDataId = -1;
    public long PostProcessDataId = -1;
    public long VolumeId = -1;
    public long VolumeSize = -1;
    public string VolumeShapeEnum = "";
    public long RenderSettingsDataSize = -1;
    public long OverrideAntiAliasingOffset = -1;
    public long AntiAliasingOffset = -1;
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Structs = Hash(typeof(PostProcessSettings)) + Hash(typeof(ShadowSettings)) + Hash(typeof(SsaoSettings)) +
                Hash(typeof(AntiAliasingSettings));
            Enums = Describe(typeof(ExposureMode), "conjure.renderer.exposure_mode") +
                Describe(typeof(TonemapOperator), "conjure.renderer.tonemap_operator") +
                Describe(typeof(AgxLook), "conjure.renderer.agx_look") +
                Describe(typeof(ShadowFilter), "conjure.renderer.shadow_filter") +
                Describe(typeof(PostAntiAliasing), "conjure.renderer.post_anti_aliasing");
            RenderSettingsDataId = ComponentType<RenderSettingsData>.Id;
            PostProcessDataId = ComponentType<PostProcessData>.Id;
            VolumeId = ComponentType<PostProcessVolumeData>.Id;
            VolumeSize = LayoutHash.ManagedSizeOf(typeof(PostProcessVolumeData));
            VolumeShapeEnum = Describe(typeof(VolumeShape), "conjure.renderer.volume_shape");
            RenderSettingsDataSize = LayoutHash.ManagedSizeOf(typeof(RenderSettingsData));
            foreach (ComponentFieldLayout field in LayoutHash.Describe(typeof(RenderSettingsData)))
            {
                if (field.Name == "overrideAntiAliasing")
                {
                    OverrideAntiAliasingOffset = field.Offset;
                }
                else if (field.Name == "antiAliasing")
                {
                    AntiAliasingOffset = field.Offset;
                }
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private static string Hash(Type mirror)
    {
        NativeStructAttribute attribute = mirror.GetCustomAttribute<NativeStructAttribute>()!;
        ulong hash = LayoutHash.ComputeFor(mirror);
        return attribute.RegisteredName + "=" + hash.ToString("x16", CultureInfo.InvariantCulture) + ";";
    }

    private static string Describe(Type mirror, string registeredName)
    {
        int size = LayoutHash.ManagedSizeOf(Enum.GetUnderlyingType(mirror));
        string text = registeredName + "=" + size + ":";
        Array values = Enum.GetValuesAsUnderlyingType(mirror);
        string[] names = Enum.GetNames(mirror);
        for (int index = 0; index < names.Length; ++index)
        {
            long value = Convert.ToInt64(values.GetValue(index), CultureInfo.InvariantCulture);
            text += (index > 0 ? "," : "") + names[index].ToLowerInvariant() + "=" + value;
        }
        return text + ";";
    }
}

/// <summary>
/// Adds RenderSettingsData.Default and PostProcessData.Default to the two entities the native test passes in,
/// which compares each with its default-constructed native component, and resolves the scene level before
/// anything overrides it: the resolved groups are added to ResolvedEntity as a RenderSettingsData (no override
/// flag), which the test compares with the project defaults.
/// </summary>
public sealed class RenderSettingsDefaultsProbe : ScriptBehaviour
{
    public Entity SettingsEntity;
    public Entity PostProcessEntity;
    public Entity ResolvedEntity;
    public string Sources = "";
    public string Flags = "";
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            ResolvedRenderSettings resolved = RenderSettings.Resolve();
            Sources = RenderSettingsReport.SourcesOf(resolved);
            Flags = RenderSettingsReport.FlagsOf(resolved);
            RenderSettingsData seen = RenderSettingsData.Default;
            seen.PostProcess = resolved.PostProcess;
            seen.Shadows = resolved.Shadows;
            seen.Ssao = resolved.Ssao;
            seen.AntiAliasing = resolved.AntiAliasing;
            ResolvedEntity.AddComponent(seen);
            SettingsEntity.AddComponent(RenderSettingsData.Default);
            PostProcessEntity.AddComponent(PostProcessData.Default);
            PostProcessEntity.AddComponent(PostProcessVolumeData.Default);
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// The scene and camera layers through C#. The probe's own entity gets RenderSettingsData.Default and then, by
/// SetComponent, only OverrideShadows with a 40 m distance. Camera (a camera entity the test made) gets a
/// PostProcessData overriding the post-process group with an exposure compensation of 2 EV; NoPostCamera (a camera
/// with PostProcess off) one overriding the ambient occlusion group with a 2 m radius. Then the probe's own
/// component also overrides the post-process group (bloom intensity 0.3), and clearing OverridePostProcess on
/// Camera's PostProcessData hands that group back to the scene. Then the probe's own component overrides the
/// anti-aliasing group alone (4 samples, FXAA, sub-pixel 0.25), resolved at the scene level and for Camera, which has
/// no anti-aliasing of its own. Last, TieA and TieB get a RenderSettingsData each, both priority 3, and tie on one
/// group at a time (post-process, shadows, ambient occlusion, anti-aliasing), each resolved on its own. Every
/// resolution is reported as sources and flags, with the values that show which layer won.
/// </summary>
public sealed class RenderSettingsOverrideProbe : ScriptBehaviour
{
    public Entity Camera;
    public Entity NoPostCamera;
    public Entity TieA;
    public Entity TieB;
    public string SceneSources = "";
    public int SceneShadowDistance = -1;
    public int ScenePostProcessUnchanged = -1;
    public string CameraSources = "";
    public int CameraExposureCompensation = -1;
    public string CameraFlags = "";
    public string SceneAfterCameraSources = "";
    public string NoPostSources = "";
    public string NoPostFlags = "";
    public int NoPostSsaoRadius = -1;
    public int NoPostBloomEnabled = -1;
    public string CameraOverSceneSources = "";
    public string ClearedSources = "";
    public int ClearedBloomIntensity = -1;
    public string AntiAliasingSources = "";
    public string AntiAliasingValue = "";
    public string AntiAliasingCameraSources = "";
    public string AntiAliasingCameraValue = "";
    public string TiePostProcessSources = "";
    public string TiePostProcessFlags = "";
    public int TieBloomIntensity = -1;
    public string TieShadowsSources = "";
    public string TieShadowsFlags = "";
    public int TieShadowDistance = -1;
    public string TieSsaoSources = "";
    public string TieSsaoFlags = "";
    public int TieSsaoRadius = -1;
    public string TieAntiAliasingSources = "";
    public string TieAntiAliasingFlags = "";
    public int TieMsaaSampleCount = -1;
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            SceneLayer();
            CameraLayer();
            CameraCleared();
            AntiAliasingLayer();
            Ties();
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void SceneLayer()
    {
        ResolvedRenderSettings before = RenderSettings.Resolve();
        AddComponent(RenderSettingsData.Default);
        RenderSettingsData settings = RenderSettingsData.Default;
        settings.OverrideShadows = true;
        settings.Shadows.Distance = 40.0f;
        SetComponent(settings);
        ResolvedRenderSettings after = RenderSettings.Resolve();
        SceneSources = RenderSettingsReport.SourcesOf(after);
        SceneShadowDistance = ProbeSupport.Thousandths(after.Shadows.Distance);
        ScenePostProcessUnchanged = before.PostProcess.Equals(after.PostProcess) ? 1 : 0;
    }

    private void CameraLayer()
    {
        ResolvedRenderSettings now = RenderSettings.Resolve(Camera);
        PostProcessData overrides = new PostProcessData { PostProcess = now.PostProcess, Ssao = now.Ssao };
        overrides.OverridePostProcess = true;
        overrides.PostProcess.ExposureCompensation = 2.0f;
        Camera.AddComponent(overrides);
        ResolvedRenderSettings resolved = RenderSettings.Resolve(Camera);
        CameraSources = RenderSettingsReport.SourcesOf(resolved);
        CameraFlags = RenderSettingsReport.FlagsOf(resolved);
        CameraExposureCompensation = ProbeSupport.Thousandths(resolved.PostProcess.ExposureCompensation);
        SceneAfterCameraSources = RenderSettingsReport.SourcesOf(RenderSettings.Resolve());

        PostProcessData noPost = PostProcessData.Default;
        noPost.OverrideSsao = true;
        noPost.Ssao.Radius = 2.0f;
        NoPostCamera.AddComponent(noPost);
        ResolvedRenderSettings disabled = RenderSettings.Resolve(NoPostCamera);
        NoPostSources = RenderSettingsReport.SourcesOf(disabled);
        NoPostFlags = RenderSettingsReport.FlagsOf(disabled);
        NoPostSsaoRadius = ProbeSupport.Thousandths(disabled.Ssao.Radius);
        NoPostBloomEnabled = disabled.PostProcess.BloomEnabled ? 1 : 0;
    }

    private void CameraCleared()
    {
        RenderSettingsData settings = GetComponent<RenderSettingsData>();
        settings.OverridePostProcess = true;
        settings.PostProcess.BloomIntensity = 0.3f;
        SetComponent(settings);
        CameraOverSceneSources = RenderSettingsReport.SourcesOf(RenderSettings.Resolve(Camera));

        PostProcessData overrides = Camera.GetComponent<PostProcessData>();
        overrides.OverridePostProcess = false;
        Camera.SetComponent(overrides);
        ResolvedRenderSettings cleared = RenderSettings.Resolve(Camera);
        ClearedSources = RenderSettingsReport.SourcesOf(cleared);
        ClearedBloomIntensity = ProbeSupport.Thousandths(cleared.PostProcess.BloomIntensity);
    }

    private void AntiAliasingLayer()
    {
        RenderSettingsData settings = GetComponent<RenderSettingsData>();
        settings.OverrideAntiAliasing = true;
        settings.AntiAliasing = new AntiAliasingSettings
        {
            MsaaSampleCount = 4,
            Post = PostAntiAliasing.Fxaa,
            FxaaSubpixel = 0.25f,
        };
        SetComponent(settings);
        ResolvedRenderSettings scene = RenderSettings.Resolve();
        AntiAliasingSources = RenderSettingsReport.SourcesOf(scene);
        AntiAliasingValue = RenderSettingsReport.AntiAliasingOf(scene);
        ResolvedRenderSettings camera = RenderSettings.Resolve(Camera);
        AntiAliasingCameraSources = RenderSettingsReport.SourcesOf(camera);
        AntiAliasingCameraValue = RenderSettingsReport.AntiAliasingOf(camera);

        // Off again, so the ties below compete for the anti-aliasing group on their own.
        settings.OverrideAntiAliasing = false;
        SetComponent(settings);
    }

    private void Ties()
    {
        RenderSettingsData first = RenderSettingsData.Default;
        first.Priority = 3;
        first.PostProcess.BloomIntensity = 0.5f;
        first.Shadows.Distance = 30.0f;
        first.Ssao.Radius = 0.5f;
        first.AntiAliasing.MsaaSampleCount = 2;
        RenderSettingsData second = first;
        second.PostProcess.BloomIntensity = 0.75f;
        second.Shadows.Distance = 45.0f;
        second.Ssao.Radius = 0.75f;
        second.AntiAliasing.MsaaSampleCount = 8;
        TieA.AddComponent(first);
        TieB.AddComponent(second);

        first.OverridePostProcess = true;
        second.OverridePostProcess = true;
        ResolvedRenderSettings postProcess = ResolveTie(first, second);
        TiePostProcessSources = RenderSettingsReport.SourcesOf(postProcess);
        TiePostProcessFlags = RenderSettingsReport.FlagsOf(postProcess);
        TieBloomIntensity = ProbeSupport.Thousandths(postProcess.PostProcess.BloomIntensity);

        first.OverridePostProcess = false;
        second.OverridePostProcess = false;
        first.OverrideShadows = true;
        second.OverrideShadows = true;
        ResolvedRenderSettings shadows = ResolveTie(first, second);
        TieShadowsSources = RenderSettingsReport.SourcesOf(shadows);
        TieShadowsFlags = RenderSettingsReport.FlagsOf(shadows);
        TieShadowDistance = ProbeSupport.Thousandths(shadows.Shadows.Distance);

        first.OverrideShadows = false;
        second.OverrideShadows = false;
        first.OverrideSsao = true;
        second.OverrideSsao = true;
        ResolvedRenderSettings ssao = ResolveTie(first, second);
        TieSsaoSources = RenderSettingsReport.SourcesOf(ssao);
        TieSsaoFlags = RenderSettingsReport.FlagsOf(ssao);
        TieSsaoRadius = ProbeSupport.Thousandths(ssao.Ssao.Radius);

        first.OverrideSsao = false;
        second.OverrideSsao = false;
        first.OverrideAntiAliasing = true;
        second.OverrideAntiAliasing = true;
        ResolvedRenderSettings antiAliasing = ResolveTie(first, second);
        TieAntiAliasingSources = RenderSettingsReport.SourcesOf(antiAliasing);
        TieAntiAliasingFlags = RenderSettingsReport.FlagsOf(antiAliasing);
        TieMsaaSampleCount = (int)antiAliasing.AntiAliasing.MsaaSampleCount;
    }

    private ResolvedRenderSettings ResolveTie(in RenderSettingsData first, in RenderSettingsData second)
    {
        TieA.SetComponent(first);
        TieB.SetComponent(second);
        return RenderSettings.Resolve();
    }
}

/// <summary>
/// Every refusal of RenderSettings.Resolve(camera) by exception type: a dead camera, the null entity, an entity
/// without CameraSettings (the probe's own) and a call off the main thread. SceneLevel is Resolve() (NotSupported
/// in a build without the renderer, "none" otherwise).
/// </summary>
public sealed class RenderSettingsErrorsProbe : ScriptBehaviour
{
    public string SceneLevel = "";
    public string DeadCamera = "";
    public string NullCamera = "";
    public string NotACamera = "";
    public string OffThread = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        Entity self = Entity;
        SceneLevel = ProbeSupport.Catch(() => RenderSettings.Resolve());
        DeadCamera = ProbeSupport.Catch(() => RenderSettings.Resolve(ProbeSupport.Dead));
        NullCamera = ProbeSupport.Catch(() => RenderSettings.Resolve(default(Entity)));
        NotACamera = ProbeSupport.Catch(() => RenderSettings.Resolve(self));
        Task<string> task = Task.Run(() => ProbeSupport.Catch(() => RenderSettings.Resolve()));
        task.Wait();
        OffThread = task.Result;
    }
}

/// <summary>
/// Every observation is made in one Play update, before the renderer can extract another frame.
/// </summary>
public sealed class VolumeSettingsProbe : ScriptBehaviour
{
    public Entity Eye;
    public string Outside = "";
    public string Inside = "";
    public string SceneOnly = "";
    public string SwitchedOff = "";
    public string SwitchedOn = "";
    public string CameraTie = "";
    public string StrongerVolume = "";
    public string Removed = "";
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            PostProcessVolumeData cave = PostProcessVolumeData.Default;
            cave.Shape = VolumeShape.Sphere;
            cave.Offset = new Vector3(3.0f, 0.0f, 0.0f);
            cave.OverrideExposureCompensation = true;
            cave.ExposureCompensation = -2.0f;
            AddComponent(cave);
            Outside = Read();

            cave = GetComponent<PostProcessVolumeData>();
            cave.Offset = Vector3.Zero;
            cave.OverrideSsaoEnabled = true;
            cave.SsaoEnabled = false;
            SetComponent(cave);
            Inside = Read();
            SceneOnly = RenderSettingsReport.SourcesOf(RenderSettings.Resolve());
            SetComponentEnabled<PostProcessVolumeData>(false);
            SwitchedOff = Read();
            SetComponentEnabled<PostProcessVolumeData>(true);
            cave.ExposureCompensation = -3.0f;
            SetComponent(cave);
            SwitchedOn = Read();
            PostProcessData look = PostProcessData.Default;
            look.OverridePostProcess = true;
            look.OverrideSsao = true;
            look.PostProcess.ExposureCompensation = 2.0f;
            look.Priority = 1;
            Eye.AddComponent(look);
            cave.Priority = 1;
            SetComponent(cave);
            CameraTie = Read();
            look.Priority = -1;
            Eye.SetComponent(look);
            StrongerVolume = Read();
            Eye.RemoveComponent<PostProcessData>();
            RemoveComponent<PostProcessVolumeData>();
            Removed = Read();
        }
        catch (Exception exception)
        {
            Errors = exception.ToString();
        }
    }

    private string Read()
    {
        ResolvedRenderSettings view = RenderSettings.Resolve(Eye);
        return RenderSettingsReport.SourcesOf(view) + " " +
            ProbeSupport.Thousandths(view.PostProcess.ExposureCompensation).ToString(CultureInfo.InvariantCulture) +
            (view.Ssao.Enabled ? " on" : " off");
    }
}

/// <summary>
/// How the probes print a resolution: "PostProcessSource,ShadowsSource,SsaoSource,AntiAliasingSource",
/// "disabled=0 ambiguous=0000" (post-process, shadows, ambient occlusion, anti-aliasing) and the anti-aliasing group
/// as "samples,post,sub-pixel in thousandths".
/// </summary>
internal static class RenderSettingsReport
{
    public static string SourcesOf(in ResolvedRenderSettings resolved) =>
        resolved.PostProcessSource + "," + resolved.ShadowsSource + "," + resolved.SsaoSource + "," +
        resolved.AntiAliasingSource;

    public static string FlagsOf(in ResolvedRenderSettings resolved) =>
        "disabled=" + Bit(resolved.PostProcessDisabled) + " ambiguous=" + Bit(resolved.PostProcessAmbiguous) +
        Bit(resolved.ShadowsAmbiguous) + Bit(resolved.SsaoAmbiguous) + Bit(resolved.AntiAliasingAmbiguous);

    public static string AntiAliasingOf(in ResolvedRenderSettings resolved) =>
        resolved.AntiAliasing.MsaaSampleCount + "," + (int)resolved.AntiAliasing.Post + "," +
        ProbeSupport.Thousandths(resolved.AntiAliasing.FxaaSubpixel);

    private static string Bit(bool value) => value ? "1" : "0";
}
