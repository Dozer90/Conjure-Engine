using System;
using Conjure;
using Conjure.Components;
using Conjure.Interop;

namespace Game;

/// <summary>
/// On RenderingProbe: the renderer's run-time anti-aliasing and the resolved render settings. Frame 3 reads the MSAA
/// counts the GPU supports (rendering_supported_msaa_sample_counts), sets 4x MSAA with FXAA and reads it back
/// (rendering_set_anti_aliasing, rendering_get_anti_aliasing), checks that an invalid sample count is refused and
/// changes nothing, and puts the value it found back. It then resolves the settings of MainCamera's view and of the
/// scene level (render_resolve_settings): MainCamera's post_process overrides the post-processing group (ACES,
/// bloom, fixed exposure) and the SSAO group (on), and nothing at the scene level comes from a camera. The round trip
/// needs a renderer: without one, a set has no effect and the read answers the defaults.
/// </summary>
public sealed class RenderingProbe : FeatureScript
{
    private const string CameraName = "MainCamera";
    private const int ReportFrame = 3;
    private const int AllSampleCounts = 1 | 2 | 4 | 8;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame != ReportFrame)
        {
            return;
        }
        FeatureCheck.Run("RenderingProbe.supported_msaa", () =>
        {
            int mask = Rendering.SupportedMsaaSampleCounts;
            return FeatureCheck.All(
                FeatureCheck.Equal("one sample supported", mask & 1, 1),
                FeatureCheck.Equal("bits beyond 1, 2, 4 and 8", mask & ~AllSampleCounts, 0));
        });
        FeatureCheck.Run("RenderingProbe.mesh_renderer", () =>
        {
            MeshRenderer sphere = new(Entity.Find("Sphere_0_0"));
            if (!sphere.Exists)
            {
                return "Sphere_0_0 has no Mesh Renderer";
            }
            AssetRef<MeshAsset> mesh = sphere.Mesh;
            AssetRef<MaterialAsset> material = sphere.GetMaterial(0);
            sphere.Mesh = mesh;
            sphere.SetMaterial(0, material);
            bool casts = sphere.CastsShadows;
            bool receives = sphere.ReceivesShadows;
            var colour = sphere.Colour;
            sphere.CastsShadows = casts;
            sphere.ReceivesShadows = receives;
            sphere.Colour = colour;
            return FeatureCheck.All(
                FeatureCheck.Equal("mesh retained", sphere.Mesh == mesh, true),
                FeatureCheck.Equal("material retained", sphere.GetMaterial(0) == material, true));
        });
        ReportAntiAliasing();
        ReportResolve();
    }

    private static void ReportAntiAliasing()
    {
        FeatureCheck.Run("RenderingProbe.anti_aliasing_round_trip", () =>
        {
            AntiAliasingSettings before = Rendering.AntiAliasing;
            AntiAliasingSettings wanted = AntiAliasingSettings.Default;
            wanted.MsaaSampleCount = 4;
            wanted.Post = PostAntiAliasing.Fxaa;
            wanted.FxaaSubpixel = 0.5f;
            try
            {
                Rendering.AntiAliasing = wanted;
                AntiAliasingSettings read = Rendering.AntiAliasing;
                return FeatureCheck.All(
                    FeatureCheck.Equal("MSAA sample count", read.MsaaSampleCount, wanted.MsaaSampleCount),
                    FeatureCheck.Equal("post filter", read.Post, wanted.Post),
                    FeatureCheck.Equal("FXAA sub-pixel", read.FxaaSubpixel, wanted.FxaaSubpixel));
            }
            finally
            {
                Rendering.AntiAliasing = before;
            }
        });
        FeatureCheck.Run("RenderingProbe.invalid_anti_aliasing", () =>
        {
            AntiAliasingSettings before = Rendering.AntiAliasing;
            AntiAliasingSettings invalid = before;
            invalid.MsaaSampleCount = 3;
            string? refused = FeatureCheck.Throws<ArgumentOutOfRangeException>(
                "a sample count of 3", () => Rendering.AntiAliasing = invalid);
            AntiAliasingSettings after = Rendering.AntiAliasing;
            return FeatureCheck.All(
                refused,
                FeatureCheck.Equal(
                    "MSAA sample count after the refusal", after.MsaaSampleCount, before.MsaaSampleCount));
        });
    }

    private void ReportResolve()
    {
        Entity camera = Entity.Find(CameraName);
        Entity self = Entity;
        FeatureCheck.Run("RenderingProbe.camera_settings", () =>
        {
            if (!camera.IsAlive)
            {
                return "entity '" + CameraName + "' not found";
            }
            ResolvedRenderSettings resolved = RenderSettings.Resolve(camera);
            PostProcessSettings post = resolved.PostProcess;
            return FeatureCheck.All(
                FeatureCheck.Equal("post-processing source", resolved.PostProcessSource, RenderSettingsSource.Camera),
                FeatureCheck.Equal("post-processing disabled", resolved.PostProcessDisabled, false),
                FeatureCheck.Equal("tonemap", post.Tonemap, TonemapOperator.AcesFitted),
                FeatureCheck.Equal("bloom", (bool)post.BloomEnabled, true),
                FeatureCheck.Equal("exposure", post.Exposure, ExposureMode.Manual),
                FeatureCheck.Equal("SSAO source", resolved.SsaoSource, RenderSettingsSource.Camera),
                FeatureCheck.Equal("SSAO", (bool)resolved.Ssao.Enabled, true));
        });
        FeatureCheck.Run("RenderingProbe.scene_settings", () =>
        {
            ResolvedRenderSettings resolved = RenderSettings.Resolve();
            return FeatureCheck.All(
                FeatureCheck.That(
                    resolved.PostProcessSource != RenderSettingsSource.Camera,
                    "post-processing source: actual Camera, expected Project or Scene"),
                FeatureCheck.That(
                    resolved.ShadowsSource != RenderSettingsSource.Camera,
                    "shadows source: actual Camera, expected Project or Scene"),
                FeatureCheck.That(
                    resolved.SsaoSource != RenderSettingsSource.Camera,
                    "SSAO source: actual Camera, expected Project or Scene"),
                FeatureCheck.That(
                    resolved.AntiAliasingSource != RenderSettingsSource.Camera,
                    "anti-aliasing source: actual Camera, expected Project or Scene"));
        });
        FeatureCheck.Run("RenderingProbe.resolve_refusals", () => FeatureCheck.All(
            FeatureCheck.Throws<EntityNotAliveException>(
                "Resolve of the null entity", () => RenderSettings.Resolve(Entity.Null)),
            FeatureCheck.Throws<InvalidOperationException>(
                "Resolve of an entity without a camera", () => RenderSettings.Resolve(self))));
    }
}
