using System;
using System.Collections.Generic;

namespace Game;

internal enum Tile { Unknown, Broken, Clear, Relic, Dock }
internal enum Result { Flying, Docked, Stranded }

// The map answers the drone's sensor. Movement, deductions and drawing use only what it has revealed.
internal sealed class Survey
{
    public const int Side = 6;
    public const int Cells = Side * Side;
    public const int PingCost = 3;

    private static readonly (string Name, int Charge, string Map)[] Routes =
    {
        ("Relay", 16,
            ".....D" +
            "......" +
            "....*." +
            ".#.#.#" +
            "..*..." +
            "S.##.."),
        ("Spur", 20,
            ".#..D#" +
            "#..#.." +
            ".#...*" +
            "*....." +
            ".#.##." +
            "..S..#"),
        ("Crossing", 31,
            "#..*.." +
            ".#.##." +
            "*....#" +
            "##.#.*" +
            "...#.." +
            "..S.#D")
    };

    private readonly Tile[] _tiles = new Tile[Cells];
    private readonly int[] _readings = new int[Cells];

    public int Route { get; }
    public string Name => Routes[Route].Name;
    public int Position { get; private set; }
    public int Charge { get; private set; }
    public int Collected { get; private set; }
    public int Total { get; }
    public Result State { get; private set; }

    public static int Column(int cell) => cell % Side;
    public static int Row(int cell) => cell / Side;
    public static string Label(int cell) => $"{(char)('A' + Column(cell))}{Row(cell) + 1}";
    public Tile At(int cell) => _tiles[cell];
    public int Reading(int cell) => _readings[cell];

    // Check the column and row before flattening so walking off an edge never wraps to another row.
    public static int Index(int column, int row) =>
        column >= 0 && column < Side && row >= 0 && row < Side ? row * Side + column : -1;

    public static bool Adjacent(int a, int b) =>
        Math.Abs(Column(a) - Column(b)) + Math.Abs(Row(a) - Row(b)) == 1;

    private static readonly int[][] Neighbours = FindNeighbours();

    private static int[][] FindNeighbours()
    {
        var result = new int[Cells][];
        for (int cell = 0; cell < Cells; ++cell)
        {
            var sides = new List<int>(4);
            for (int other = 0; other < Cells; ++other)
            {
                if (Adjacent(cell, other))
                {
                    sides.Add(other);
                }
            }
            result[cell] = sides.ToArray();
        }
        return result;
    }

    public Survey(int route)
    {
        Route = route;
        int relics = 0;
        Charge = Routes[route].Charge;
        for (int cell = 0; cell < Cells; ++cell)
        {
            _readings[cell] = -1;
            switch (Routes[route].Map[cell])
            {
                case 'S':
                    Position = cell;
                    _tiles[cell] = Tile.Clear;
                    break;
                case '*':
                    _tiles[cell] = Tile.Relic;
                    ++relics;
                    break;
                case 'D':
                    _tiles[cell] = Tile.Dock;
                    break;
            }
        }
        Total = relics;
        Visit();
    }

    public bool CanStep(int cell) =>
        State == Result.Flying && Charge > 0 && cell >= 0 && cell < Cells && Adjacent(Position, cell)
        && At(cell) != Tile.Unknown && At(cell) != Tile.Broken;

    public bool CanPing => State == Result.Flying && Charge >= PingCost && Count(Position, Tile.Unknown) > 0;

    public bool Step(int cell)
    {
        if (!CanStep(cell))
        {
            return false;
        }
        --Charge;
        Position = cell;
        Visit();
        return true;
    }

    public bool Ping()
    {
        if (!CanPing)
        {
            return false;
        }
        Charge -= PingCost;
        foreach (int side in Neighbours[Position])
        {
            if (At(side) == Tile.Unknown)
            {
                _tiles[side] = Routes[Route].Map[side] == '#' ? Tile.Broken : Tile.Clear;
            }
        }
        Resolve();
        return true;
    }

    private void Visit()
    {
        if (At(Position) == Tile.Relic)
        {
            _tiles[Position] = Tile.Clear;
            ++Collected;
        }

        int broken = 0;
        foreach (int side in Neighbours[Position])
        {
            if (Routes[Route].Map[side] == '#')
            {
                ++broken;
            }
        }
        _readings[Position] = broken;
        Resolve();
    }

    private int Count(int cell, Tile kind)
    {
        int count = 0;
        foreach (int side in Neighbours[cell])
        {
            if (At(side) == kind)
            {
                ++count;
            }
        }
        return count;
    }

    private void Resolve()
    {
        // A mark can finish a clue we visited many turns ago. Each change removes an unknown.
        bool changed;
        do
        {
            changed = false;
            for (int cell = 0; cell < Cells; ++cell)
            {
                if (Reading(cell) < 0)
                {
                    continue;
                }
                int unknown = Count(cell, Tile.Unknown);
                int missing = Reading(cell) - Count(cell, Tile.Broken);
                if (unknown == 0 || (missing != 0 && missing != unknown))
                {
                    continue;
                }
                foreach (int side in Neighbours[cell])
                {
                    if (At(side) == Tile.Unknown)
                    {
                        _tiles[side] = missing == 0 ? Tile.Clear : Tile.Broken;
                        changed = true;
                    }
                }
            }
        } while (changed);

        // A flight can spend its last charge docking.
        if (At(Position) == Tile.Dock && Collected == Total)
        {
            State = Result.Docked;
            return;
        }
        if (CanPing)
        {
            return;
        }
        foreach (int side in Neighbours[Position])
        {
            if (CanStep(side))
            {
                return;
            }
        }
        State = Result.Stranded;
    }
}
