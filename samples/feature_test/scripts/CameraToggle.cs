using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// Finds OrthoCamera2D by name and toggles it (entity_find_by_name, entity_is_enabled, entity_set_enabled). It sits
/// on an enabled entity (MainCamera), since the script of a disabled entity never updates. OrthoCamera2D starts
/// disabled; frame 5 checks that and enables it, frame 6 checks it is active and disables it again, frame 7 checks it
/// is disabled once more. Frame 5 also checks its camera: orthographic and drawing the UI2D layer only.
/// </summary>
public sealed class CameraToggle : FeatureScript
{
    private const string OrthoName = "OrthoCamera2D";
    private const string Ui2dLayer = "UI2D";
    private const int FirstFrame = 5;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame < FirstFrame || frame > FirstFrame + 2)
        {
            return;
        }
        Entity ortho = Entity.Find(OrthoName);
        if (frame == FirstFrame)
        {
            FeatureCheck.Run("CameraToggle.find", () => FeatureCheck.Alive(ortho, OrthoName));
            FeatureCheck.Run("CameraToggle.starts_disabled", () => FeatureCheck.All(
                FeatureCheck.Alive(ortho, OrthoName),
                FeatureCheck.Equal("Enabled", ortho.Enabled, false),
                FeatureCheck.Equal("IsActiveInHierarchy", ortho.IsActiveInHierarchy, false)));
            FeatureCheck.Run("CameraToggle.ortho_camera", () =>
            {
                CameraSettings settings = ortho.GetComponent<CameraSettings>();
                uint expectedMask = 1u << Physics.LayerIndex(Ui2dLayer);
                return FeatureCheck.All(
                    FeatureCheck.Equal("projection", settings.CameraData.Projection, ProjectionType.Orthographic),
                    FeatureCheck.Equal("layer mask", settings.LayerMask, expectedMask));
            });
            if (ortho.IsAlive)
            {
                ortho.Enabled = true;
            }
            return;
        }
        if (frame == FirstFrame + 1)
        {
            FeatureCheck.Run("CameraToggle.enabled", () => FeatureCheck.All(
                FeatureCheck.Alive(ortho, OrthoName),
                FeatureCheck.Equal("Enabled", ortho.Enabled, true),
                FeatureCheck.Equal("IsActiveInHierarchy", ortho.IsActiveInHierarchy, true)));
            if (ortho.IsAlive)
            {
                ortho.Enabled = false;
            }
            return;
        }
        FeatureCheck.Run("CameraToggle.disabled_again", () => FeatureCheck.All(
            FeatureCheck.Alive(ortho, OrthoName),
            FeatureCheck.Equal("Enabled", ortho.Enabled, false)));
    }
}
