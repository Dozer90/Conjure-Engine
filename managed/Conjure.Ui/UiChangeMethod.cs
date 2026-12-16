namespace Conjure;

/// <summary>
/// How a UI change or event came about, shared by Game code and UI scripts.
/// </summary>
public enum UiChangeMethod : byte
{
    /// <summary>
    /// The player's input.
    /// </summary>
    DIRECT = 0,

    /// <summary>
    /// A Game script's write or call.
    /// </summary>
    SCRIPT = 1,

    /// <summary>
    /// The UI reacting to a change elsewhere.
    /// </summary>
    INDIRECT = 2,

    /// <summary>
    /// The editor or an agent.
    /// </summary>
    TOOL = 3,

    /// <summary>
    /// A reset to the document's default.
    /// </summary>
    RESET = 4,
}
