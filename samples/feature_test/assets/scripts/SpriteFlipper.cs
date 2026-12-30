using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On AnimatedSprite, a sprite showing sprites.jxl (a sheet of 4 x 4 frames): plays the sheet by writing the sprite's
/// UV rectangle every FramesPerCell updates (component_get and component_set; writing the sprite back binds its
/// texture reference again, asset_ref_bind) and mirrors it horizontally every FlipEvery updates by swapping the
/// rectangle's u bounds. Sprite Animation is switched off so this script still controls the UVs. Frame 1 checks
/// the texture and the empty pose, plays and stops the clip, and asks each time whether it plays.
/// Frames 30 and 90 check the cell and the mirroring.
/// </summary>
public sealed class SpriteFlipper : FeatureScript
{
    private const int SheetColumns = 4;
    private const int SheetCells = 16;
    private const int CellReportFrame = 30;
    private const int FlipReportFrame = 90;

    public int FramesPerCell = 6;
    public int FlipEvery = 60;

    protected override void Tick(int frame, float deltaTime)
    {
        Entity self = Entity;
        if (frame == 1)
        {
            FeatureCheck.Run("SpriteFlipper.sprite", () =>
            {
                Sprite sprite = self.GetComponent<Sprite>();
                SpriteFrame pose = default;
                self.SpriteAnimation.ReadFrame(ref pose);
                bool started = true;
                bool stopped = true;
                if (self.HasComponent<SpriteAnimationData>())
                {
                    self.SpriteAnimation.Play("Flip");
                    started = self.SpriteAnimation.IsPlaying;
                    self.SpriteAnimation.Stop();
                    stopped = !self.SpriteAnimation.IsPlaying;
                }
                return FeatureCheck.All(
                    FeatureCheck.That(sprite.Texture.IsValid, "the sprite has no texture"),
                    FeatureCheck.That(pose.Name.IsEmpty && pose.Index == 0, "a disabled clip reported a pose"),
                    FeatureCheck.That(started, "the clip does not play after Play"),
                    FeatureCheck.That(stopped, "the clip still plays after Stop"));
            });
        }
        Vector4 written = CellRect(frame);
        if (self.HasComponent<Sprite>())
        {
            Sprite sprite = self.GetComponent<Sprite>();
            sprite.UvRect = written;
            self.SetComponent(sprite);
        }
        if (frame == CellReportFrame)
        {
            FeatureCheck.Run("SpriteFlipper.cell", () => FeatureCheck.Equal(
                "uv rectangle of cell " + Cell(frame), self.GetComponent<Sprite>().UvRect, written));
        }
        if (frame == FlipReportFrame)
        {
            FeatureCheck.Run("SpriteFlipper.flipped", () =>
            {
                Vector4 rect = self.GetComponent<Sprite>().UvRect;
                return FeatureCheck.All(
                    FeatureCheck.Equal("mirrored", Mirrored(frame), true),
                    FeatureCheck.That(rect.X > rect.Z, "min u " + FeatureCheck.Text(rect.X) + " not above max u "
                        + FeatureCheck.Text(rect.Z)),
                    FeatureCheck.Equal("uv rectangle", rect, written));
            });
        }
    }

    private int Cell(int frame)
    {
        return (frame - 1) / System.Math.Max(1, FramesPerCell) % SheetCells;
    }

    private bool Mirrored(int frame)
    {
        return (frame - 1) / System.Math.Max(1, FlipEvery) % 2 == 1;
    }

    /// <summary>
    /// The UV rectangle (min u, min v, max u, max v) of the cell shown on 'frame', with the u bounds swapped while
    /// mirrored.
    /// </summary>
    private Vector4 CellRect(int frame)
    {
        int cell = Cell(frame);
        float size = 1.0f / SheetColumns;
        float u = cell % SheetColumns * size;
        float v = cell / SheetColumns * size;
        if (Mirrored(frame))
        {
            return new Vector4(u + size, v, u, v + size);
        }
        return new Vector4(u, v, u + size, v + size);
    }
}
