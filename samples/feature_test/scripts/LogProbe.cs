using Conjure;

namespace Game;

/// <summary>
/// On Logger: frame 1 writes one message at each level a script may use in a passing run (log_write: Trace, Debug,
/// Info, Warn), one check per level. The check passes when the write returns; the messages themselves land in the
/// engine log (the WARN is expected there), where the level filter may drop Trace and Debug. Error is left out: the
/// feature test allows no ERROR.
/// </summary>
public sealed class LogProbe : FeatureScript
{
    private const int ReportFrame = 1;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame != ReportFrame)
        {
            return;
        }
        FeatureCheck.Run("LogProbe.trace", () =>
        {
            Log.Trace("LogProbe: trace message");
            return null;
        });
        FeatureCheck.Run("LogProbe.debug", () =>
        {
            Log.Debug("LogProbe: debug message");
            return null;
        });
        FeatureCheck.Run("LogProbe.info", () =>
        {
            Log.Info("LogProbe: info message");
            return null;
        });
        FeatureCheck.Run("LogProbe.warn", () =>
        {
            Log.Warn("LogProbe: an expected warning from the feature_test sample");
            return null;
        });
    }
}
