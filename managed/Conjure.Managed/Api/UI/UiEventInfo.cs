namespace Conjure;

/// <summary>
/// What every UI event handler receives about the occurrence: the instance that raised it, the player and how it
/// came about.
/// </summary>
public readonly struct UiEventInfo
{
    internal UiEventInfo(UiInstance instance, int player, UiChangeMethod method)
    {
        Instance = instance;
        Player = player;
        Method = method;
    }

    /// <summary>
    /// The instance that raised the event.
    /// </summary>
    public UiInstance Instance { get; }

    /// <summary>
    /// The index of the player whose UI raised the event (0 to 3), or 255 when no one player's did: a change a Game
    /// script wrote carries 255.
    /// </summary>
    public int Player { get; }

    /// <summary>
    /// How the event came about: DIRECT for a click, SCRIPT for a change a Game script wrote.
    /// </summary>
    public UiChangeMethod Method { get; }
}
