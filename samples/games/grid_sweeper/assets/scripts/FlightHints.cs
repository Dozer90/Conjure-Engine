using System.Collections.Generic;

namespace Game;

internal static class FlightHints
{
    // Name only breaks already marked on the board, even when the sensor knows there are more.
    public static string Reading(Survey board)
    {
        int count = board.Reading(board.Position);
        if (count == 0)
        {
            return "No broken squares beside you. Follow the white tabs to step.";
        }

        var known = new List<string>(4);
        for (int cell = 0; cell < Survey.Cells; ++cell)
        {
            if (Survey.Adjacent(board.Position, cell) && board.At(cell) == Tile.Broken)
            {
                known.Add(Survey.Label(cell));
            }
        }
        string reading = count == 1
            ? "1 of the squares beside you is broken"
            : $"{count} of the squares beside you are broken";
        if (known.Count < count)
        {
            return reading + (board.CanPing
                ? ". Ping to reveal the unknown squares beside you."
                : ". A ping costs 3 charge.");
        }

        string last = known[^1];
        known.RemoveAt(known.Count - 1);
        string names = known.Count switch
        {
            0 => last,
            1 => known[0] + " and " + last,
            _ => string.Join(", ", known) + ", and " + last
        };
        return $"{reading}: {names}.";
    }

    public static string Blocked(Survey board, int target)
    {
        if (target < 0 || !Survey.Adjacent(board.Position, target))
        {
            return "Step one square up, down, left, or right. Follow a white tab.";
        }
        return board.At(target) == Tile.Broken
            ? $"{Survey.Label(target)} is broken. Choose a square with a white tab."
            : $"{Survey.Label(target)} is unknown. Try another route or ping for 3 charge.";
    }
}
