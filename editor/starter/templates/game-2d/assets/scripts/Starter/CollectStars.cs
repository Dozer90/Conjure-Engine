using System.Numerics;
using Conjure;

namespace Game.Starter;

// Use the arrow keys to collect all three stars. Press R to play again.
public sealed class CollectStars : ScriptBehaviour
{
    [Range(1, 12), Tooltip("How fast Player moves across the screen.")]
    public float Speed = 5;

    private readonly Entity[] _stars = new Entity[3];

    protected override void OnStart()
    {
        // The stars are ordinary objects in the Hierarchy.
        for (int i = 0; i < _stars.Length; i++)
        {
            _stars[i] = Conjure.Entity.Find($"Star {i + 1}");
        }
    }

    protected override void OnReload()
    {
        OnStart();
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (Input.IsKeyPressed(Key.R))
        {
            string path = Scene.ActivePath;
            if (path.Length != 0)
            {
                Scene.Load(path);
                return;
            }
            Log.Warn("Save the scene before pressing R to restart it.");
        }

        // Use a unit direction so moving diagonally is no faster.
        Vector3 direction = Vector3.Zero;
        if (Input.IsKeyDown(Key.Right))
        {
            direction.X++;
        }
        if (Input.IsKeyDown(Key.Left))
        {
            direction.X--;
        }
        if (Input.IsKeyDown(Key.Up))
        {
            direction.Y++;
        }
        if (Input.IsKeyDown(Key.Down))
        {
            direction.Y--;
        }
        if (direction == Vector3.Zero)
        {
            return;
        }

        // Stay inside the camera's 16 by 9 playing area.
        Transform player = Transform;
        Vector3 next = player.Position + Vector3.Normalize(direction) * Speed * deltaTime;
        Vector3 limit = new Vector3(7.5f, 4, 0);
        player.Position = Vector3.Clamp(next, -limit, limit);

        // A star disappears when Player gets close enough to touch it.
        foreach (Entity star in _stars)
        {
            if (star.IsAlive && Vector3.Distance(player.Position, star.Transform.Position) < 0.8f)
            {
                star.Destroy();
            }
        }
    }
}
