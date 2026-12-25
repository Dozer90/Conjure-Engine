using Conjure;

namespace Game;

/// <summary>
/// On EventBus, beside EventReceiver: frame 5 sends one BeaconEvent through the sample's EventBus and checks that it
/// reached exactly one handler, the receiver's ('EventBus.send').
/// </summary>
public sealed class EventSender : FeatureScript
{
    /// <summary>
    /// The update on which the event is sent.
    /// </summary>
    public const int SendFrame = 5;

    /// <summary>
    /// The text the event carries.
    /// </summary>
    public const string Message = "beacon";

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame != SendFrame)
        {
            return;
        }
        BeaconEvent beacon = new BeaconEvent(Entity, frame, Message);
        FeatureCheck.Run("EventBus.send", () =>
            FeatureCheck.Equal("handlers reached", EventBus<BeaconEvent>.Send(beacon), 1));
    }
}
