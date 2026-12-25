using Conjure;

namespace Game;

/// <summary>
/// On EventBus, beside EventSender: subscribes to BeaconEvent on every update until one arrived (subscribing again is
/// ignored, and after a hot reload, which empties the bus, it subscribes anew), keeps what arrived in serialised
/// fields, and on frame EventSender.SendFrame + 1 checks that exactly one event arrived, from the sender's entity
/// (this one), sent on its frame EventSender.SendFrame with its text ('EventBus.receive'). It unsubscribes when it is
/// destroyed.
/// </summary>
public sealed class EventReceiver : FeatureScript
{
    private const int ReportFrame = EventSender.SendFrame + 1;

    [SerializeField]
    [HideInInspector]
    private int _received;

    [SerializeField]
    [HideInInspector]
    private Entity _sender;

    [SerializeField]
    [HideInInspector]
    private int _sentFrame;

    [SerializeField]
    [HideInInspector]
    private string _message = "";

    protected override void Tick(int frame, float deltaTime)
    {
        if (_received == 0)
        {
            EventBus<BeaconEvent>.Subscribe(OnBeacon);
        }
        if (frame != ReportFrame)
        {
            return;
        }
        Entity self = Entity;
        FeatureCheck.Run("EventBus.receive", () => FeatureCheck.All(
            FeatureCheck.Equal("events received", _received, 1),
            FeatureCheck.Equal("sender", _sender, self),
            FeatureCheck.Equal("frame sent", _sentFrame, EventSender.SendFrame),
            FeatureCheck.Equal("message", _message, EventSender.Message)));
    }

    protected override void OnDestroy()
    {
        EventBus<BeaconEvent>.Unsubscribe(OnBeacon);
    }

    private void OnBeacon(BeaconEvent beacon)
    {
        ++_received;
        _sender = beacon.Sender;
        _sentFrame = beacon.Frame;
        _message = beacon.Message;
    }
}
