using System.Collections.Generic;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On LayerA_Body, a dynamic sphere on layer LayerA that falls through LayerB_Body (project.json makes LayerA and
/// LayerB ignore each other) onto Ground. Frame 1 checks the layer table (physics_layer_index, physics_layer_name,
/// physics_layers_collide) and the body's layer; frame 300 checks the collisions heard: at least one, never with
/// LayerB_Body.
/// </summary>
public sealed class LayerAsserter : FeatureScript
{
    private const int CollisionReportFrame = 300;
    private const string LayerBBodyName = "LayerB_Body";

    private readonly List<Entity> _touched = new List<Entity>();

    [SerializeField]
    [HideInInspector]
    private int _collisions;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame == 1)
        {
            ReportLayerTable();
        }
        if (frame != CollisionReportFrame)
        {
            return;
        }
        Entity layerB = Entity.Find(LayerBBodyName);
        int collisions = _collisions;
        bool touchedB = _touched.Contains(layerB);
        FeatureCheck.Run("LayerAsserter.collides", () => FeatureCheck.AtLeast("collisions heard", collisions, 1));
        FeatureCheck.Run("LayerAsserter.a_b_filtered", () => FeatureCheck.All(
            FeatureCheck.Alive(layerB, LayerBBodyName),
            FeatureCheck.Equal("collided with LayerB_Body", touchedB, false)));
    }

    protected override void OnCollisionEnter(in Collision collision)
    {
        ++_collisions;
        if (!_touched.Contains(collision.Other))
        {
            _touched.Add(collision.Other);
        }
    }

    private void ReportLayerTable()
    {
        Entity self = Entity;
        FeatureCheck.Run("LayerAsserter.layer_index", () => FeatureCheck.All(
            FeatureCheck.Equal("index of Default", Physics.LayerIndex("Default"), 0),
            FeatureCheck.Equal("index of LayerA", Physics.LayerIndex("LayerA"), 3),
            FeatureCheck.Equal("index of LayerB", Physics.LayerIndex("LayerB"), 4),
            FeatureCheck.Equal("index of LayerC", Physics.LayerIndex("LayerC"), 5)));
        FeatureCheck.Run("LayerAsserter.layer_name", () => FeatureCheck.All(
            FeatureCheck.Equal("name of 2", Physics.LayerName(2), "UI2D"),
            FeatureCheck.Equal("name of 3", Physics.LayerName(3), "LayerA")));
        FeatureCheck.Run("LayerAsserter.layers_collide", () => FeatureCheck.All(
            FeatureCheck.Equal("LayerA with LayerB", Physics.LayersCollide(3, 4), false),
            FeatureCheck.Equal("LayerB with LayerA", Physics.LayersCollide(4, 3), false),
            FeatureCheck.Equal("LayerA with LayerC", Physics.LayersCollide(3, 5), true),
            FeatureCheck.Equal("LayerA with Default", Physics.LayersCollide(3, 0), true)));
        FeatureCheck.Run("LayerAsserter.unknown_layer", () => FeatureCheck.Throws<KeyNotFoundException>(
            "LayerIndex of an unknown name", () => Physics.LayerIndex("NoSuchLayer")));
        FeatureCheck.Run("LayerAsserter.body_layer", () => FeatureCheck.Equal(
            "rigid body layer", (int)self.Rigidbody.Data.Layer, Physics.LayerIndex("LayerA")));
    }
}
