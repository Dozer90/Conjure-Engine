namespace Game;

/// <summary>
/// On HotReloadProbe: a public serialised counter the hot reload test reads. Counter goes up by one every update and
/// Reloads by one in every OnReload; both are serialised, so a reload carries them over to the reloaded instance and
/// Counter keeps matching Frame, which frame 300 checks.
/// </summary>
public sealed class HotReloadProbe : FeatureScript
{
    private const int ReportFrame = 300;

    /// <summary>
    /// The number of updates this script has run, kept across reloads.
    /// </summary>
    public int Counter;

    /// <summary>
    /// The number of hot reloads this instance has been through.
    /// </summary>
    public int Reloads;

    protected override void OnReload()
    {
        ++Reloads;
    }

    protected override void Tick(int frame, float deltaTime)
    {
        ++Counter;
        if (frame != ReportFrame)
        {
            return;
        }
        int counter = Counter;
        int reloads = Reloads;
        FeatureCheck.Run("HotReloadProbe.counter_persisted", () =>
            FeatureCheck.Equal("counter after " + reloads + " reload(s)", counter, frame));
    }
}
