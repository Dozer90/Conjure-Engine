using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On Sun: turns the sun about the X axis by DegreesPerSecond and edits its native light component through
/// component_get and component_set. Frame 2 checks the light is directional, halves its intensity and reads it back;
/// frame 3 checks the halved intensity is still there and restores it; frame 120 checks the sun turned by the sum of
/// the turns this script applied. The state the checks compare is serialised, so a hot reload keeps it.
/// </summary>
public sealed class DayCycle : FeatureScript
{
    private const int EditFrame = 2;
    private const int TurnReportFrame = 120;

    public float DegreesPerSecond = 2.0f;

    [SerializeField]
    [HideInInspector]
    private float _originalIntensity;

    [SerializeField]
    [HideInInspector]
    private float _turnedRadians;

    [SerializeField]
    [HideInInspector]
    private Quaternion _startRotation = Quaternion.Identity;

    protected override void Tick(int frame, float deltaTime)
    {
        Entity self = Entity;
        if (frame == 1)
        {
            _startRotation = Transform.Rotation;
        }
        if (frame == EditFrame)
        {
            FeatureCheck.Run("DayCycle.light_type", () =>
                FeatureCheck.Equal("type", self.GetComponent<Light>().LightData.Type, LightType.Directional));
            FeatureCheck.Run("DayCycle.intensity_round_trip", () =>
            {
                Light light = self.GetComponent<Light>();
                _originalIntensity = light.LightData.Intensity;
                light.LightData.Intensity = _originalIntensity * 0.5f;
                self.SetComponent(light);
                return FeatureCheck.Near(
                    "intensity read back", self.GetComponent<Light>().LightData.Intensity, _originalIntensity * 0.5f,
                    1e-6f);
            });
        }
        if (frame == EditFrame + 1)
        {
            FeatureCheck.Run("DayCycle.intensity_persists", () =>
            {
                Light light = self.GetComponent<Light>();
                float kept = light.LightData.Intensity;
                light.LightData.Intensity = _originalIntensity;
                self.SetComponent(light);
                return FeatureCheck.Near("intensity one frame later", kept, _originalIntensity * 0.5f, 1e-6f);
            });
        }
        if (frame == TurnReportFrame)
        {
            Quaternion now = Transform.Rotation;
            float turned = _turnedRadians;
            FeatureCheck.Run("DayCycle.turns", () => FeatureCheck.Near(
                "angle turned", FeatureCheck.AngleBetween(_startRotation, now), turned, 2e-3f));
        }
        float step = DegreesPerSecond * MathF.PI / 180.0f * deltaTime;
        Transform.Rotate(Quaternion.CreateFromAxisAngle(Vector3.UnitX, step));
        _turnedRadians += step;
    }
}
