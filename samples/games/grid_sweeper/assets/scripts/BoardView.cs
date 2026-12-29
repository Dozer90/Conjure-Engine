using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

internal sealed class BoardView
{
    private readonly Entity[] _cells = new Entity[Survey.Cells];
    private readonly int[] _frames = new int[Survey.Cells];
    private readonly Entity _drone;

    public BoardView(Entity drone)
    {
        _drone = drone;
        for (int cell = 0; cell < Survey.Cells; ++cell)
        {
            _cells[cell] = Entity.Find(Survey.Label(cell));
            _frames[cell] = -1;
        }
    }

    public static int Pick()
    {
        if (Screen.Width == 0 || Screen.Height == 0)
        {
            return -1;
        }
        Camera camera = Camera.Main;
        if (!camera.Exists)
        {
            return -1;
        }
        Vector2 point = camera.ScreenToWorld2D(Input.MouseScreenPosition);
        return Survey.Index((int)MathF.Floor(point.X + 3), (int)MathF.Floor(3 - point.Y));
    }

    public void Draw(Survey board)
    {
        for (int cell = 0; cell < Survey.Cells; ++cell)
        {
            int frame = Frame(board, cell);
            if (_frames[cell] == frame)
            {
                continue;
            }

            int column = frame % 8;
            int row = frame / 8;
            Sprite sprite = _cells[cell].GetComponent<Sprite>();
            sprite.UvRect = new Vector4(column, row, column + 1, row + 1) / 8;
            _cells[cell].SetComponent(sprite);
            _frames[cell] = frame;
        }

        // Leave room for the reading at the top left of the drone's square.
        Transform drone = _drone.Transform;
        drone.Position = new Vector3(Survey.Column(board.Position) - 2.45f, 2.425f - Survey.Row(board.Position), 0);
    }

    private static int Frame(Survey board, int cell)
    {
        Tile tile = board.At(cell);
        if (tile == Tile.Unknown)
        {
            return 0;
        }
        if (tile == Tile.Broken)
        {
            return 1;
        }

        // After the first eight icons, each group has five frames. The tab points back to the drone.
        int first = tile switch
        {
            Tile.Relic => 13,
            Tile.Dock => 18,
            _ => 8
        };
        int reading = board.Reading(cell);
        if (reading >= 0)
        {
            first = (tile == Tile.Dock ? 43 : 23) + 5 * reading;
        }
        if (!board.CanStep(cell))
        {
            return first;
        }
        int delta = board.Position - cell;
        return first + (delta switch { -Survey.Side => 1, 1 => 2, Survey.Side => 3, _ => 4 });
    }
}
