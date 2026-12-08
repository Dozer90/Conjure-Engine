using System;
using System.Collections.Generic;
using Conjure;

namespace Game;

/// <summary>
/// A game's own custom events: the managed API has no event API of its own, so the sample keeps a static typed bus.
/// Each event type has its own list of handlers; Send delivers the payload to every handler subscribed at the time of
/// the call, synchronously and in subscription order, and returns how many it reached. A handler is subscribed at most
/// once (a second Subscribe of an equal delegate is ignored). The lists are static, so a hot reload, which loads the
/// game assembly again, starts them empty: a subscriber subscribes again after one (EventReceiver does so on every
/// update until its event arrived).
/// </summary>
public static class EventBus<TEvent> where TEvent : struct
{
    private static readonly List<Action<TEvent>> Handlers = new List<Action<TEvent>>();

    /// <summary>
    /// Adds 'handler' unless an equal delegate is already subscribed; true when it was added.
    /// </summary>
    public static bool Subscribe(Action<TEvent> handler)
    {
        if (Handlers.Contains(handler))
        {
            return false;
        }
        Handlers.Add(handler);
        return true;
    }

    /// <summary>
    /// Removes 'handler'; true when it was subscribed.
    /// </summary>
    public static bool Unsubscribe(Action<TEvent> handler)
    {
        return Handlers.Remove(handler);
    }

    /// <summary>
    /// Delivers 'payload' to every handler subscribed when the call starts (a handler that subscribes or unsubscribes
    /// during the delivery changes the next one) and returns the number of handlers it reached.
    /// </summary>
    public static int Send(TEvent payload)
    {
        Action<TEvent>[] current = Handlers.ToArray();
        foreach (Action<TEvent> handler in current)
        {
            handler(payload);
        }
        return current.Length;
    }
}

/// <summary>
/// The event EventSender sends and EventReceiver receives: who sent it, on which of its updates, and a text.
/// </summary>
public readonly struct BeaconEvent
{
    public readonly Entity Sender;
    public readonly int Frame;
    public readonly string Message;

    public BeaconEvent(Entity sender, int frame, string message)
    {
        Sender = sender;
        Frame = frame;
        Message = message;
    }
}
