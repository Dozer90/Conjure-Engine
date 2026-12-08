using System;
using Conjure;
using Conjure.Components;
using Conjure.Dod;

namespace Game;

/// <summary>
/// On QueryUser: frame 3 finds entities by name, tag, layer and guid and through a ComponentQuery over the tag
/// column. TaggedOnly (tag Pickup, layer Gameplay) is the entity every finder must return (entity_find_by_name,
/// entity_find_by_tag, entity_get_tag_text, entity_find_by_layer, entity_get_layer, entity_get_guid,
/// entity_find_by_guid). QueryUser then tags, renames and moves itself to the Gameplay layer, finds itself under the
/// new tag, name and layer, and restores each (entity_set_tag, entity_set_name, entity_get_name, entity_set_layer).
/// </summary>
public sealed class QueryApi : FeatureScript
{
    private const string TaggedName = "TaggedOnly";
    private const string PickupTag = "Pickup";
    private const string GameplayLayer = "Gameplay";
    private const string ProbeTag = "QueryProbe";
    private const string ProbeName = "QueryUserRenamed";
    private const int ReportFrame = 3;
    private const int FindCapacity = 64;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame != ReportFrame)
        {
            return;
        }
        Entity tagged = Entity.Find(TaggedName);
        Entity self = Entity;
        FeatureCheck.Run("QueryApi.find_by_name", () => FeatureCheck.All(
            FeatureCheck.Alive(tagged, TaggedName),
            FeatureCheck.Equal("name", tagged.Name, TaggedName)));
        FeatureCheck.Run("QueryApi.tag", () => FeatureCheck.All(
            FeatureCheck.Alive(tagged, TaggedName),
            FeatureCheck.Equal("tag text", tagged.Tag, PickupTag),
            FeatureCheck.Equal("tag id", tagged.TagId, StringId.Of(PickupTag)),
            FeatureCheck.Equal("HasTag", tagged.HasTag(PickupTag), true)));
        FeatureCheck.Run("QueryApi.find_by_tag", () =>
        {
            Span<Entity> found = stackalloc Entity[FindCapacity];
            int count = Entity.FindByTag(PickupTag, found);
            return FeatureCheck.All(
                FeatureCheck.AtLeast("entities tagged " + PickupTag, count, 1.0f),
                FeatureCheck.Equal("TaggedOnly among them", Contains(found, count, tagged), true));
        });
        FeatureCheck.Run("QueryApi.layer", () =>
        {
            int gameplay = Physics.LayerIndex(GameplayLayer);
            Span<Entity> found = stackalloc Entity[FindCapacity];
            int count = Entity.FindByLayer(gameplay, found);
            return FeatureCheck.All(
                FeatureCheck.Equal("layer", tagged.Layer, gameplay),
                FeatureCheck.Equal("TaggedOnly among the layer's entities", Contains(found, count, tagged), true));
        });
        FeatureCheck.Run("QueryApi.guid", () =>
        {
            AssetId guid = tagged.Guid;
            return FeatureCheck.All(
                FeatureCheck.Equal("guid is null", guid.IsNull, false),
                FeatureCheck.Equal("FindByGuid", Entity.FindByGuid(guid), tagged));
        });
        FeatureCheck.Run("QueryApi.query_by_tag", () =>
        {
            Span<Entity> found = stackalloc Entity[FindCapacity];
            int byFinder = Entity.FindByTag(PickupTag, found);
            int byQuery = CountTagged(StringId.Of(PickupTag));
            return FeatureCheck.Equal("entities tagged " + PickupTag + " in the tag column", byQuery, byFinder);
        });
        FeatureCheck.Run("QueryApi.set_tag", () =>
        {
            string before = self.Tag;
            try
            {
                self.Tag = ProbeTag;
                string read = self.Tag;
                Span<Entity> found = stackalloc Entity[FindCapacity];
                int count = Entity.FindByTag(ProbeTag, found);
                return FeatureCheck.All(
                    FeatureCheck.Equal("tag read back", read, ProbeTag),
                    FeatureCheck.Equal("found under the new tag", Contains(found, count, self), true));
            }
            finally
            {
                self.Tag = before;
            }
        });
        FeatureCheck.Run("QueryApi.set_layer", () =>
        {
            int before = self.Layer;
            int gameplay = Physics.LayerIndex(GameplayLayer);
            try
            {
                self.Layer = gameplay;
                int read = self.Layer;
                Span<Entity> found = stackalloc Entity[FindCapacity];
                int count = Entity.FindByLayer(gameplay, found);
                return FeatureCheck.All(
                    FeatureCheck.Equal("layer read back", read, gameplay),
                    FeatureCheck.Equal("found on the new layer", Contains(found, count, self), true));
            }
            finally
            {
                self.Layer = before;
            }
        });
        FeatureCheck.Run("QueryApi.rename", () =>
        {
            string before = self.Name;
            try
            {
                self.Name = ProbeName;
                return FeatureCheck.All(
                    FeatureCheck.Equal("name read back", self.Name, ProbeName),
                    FeatureCheck.Equal("Find by the new name", Entity.Find(ProbeName), self));
            }
            finally
            {
                self.Name = before;
            }
        });
    }

    private static bool Contains(Span<Entity> found, int count, Entity wanted)
    {
        int visible = Math.Min(count, found.Length);
        for (int index = 0; index < visible; ++index)
        {
            if (found[index] == wanted)
            {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The number of live entities whose tag column holds 'tag', counted through a ComponentQuery (query_begin,
    /// query_end).
    /// </summary>
    private static int CountTagged(StringId tag)
    {
        int count = 0;
        using ComponentQuery query = ComponentQuery.Begin<Tag>();
        while (query.NextChunk(out ChunkView chunk))
        {
            ReadOnlySpan<Tag> tags = chunk.GetReadOnly<Tag>(0);
            for (int index = 0; index < chunk.Count; ++index)
            {
                if (tags[index].Value == tag)
                {
                    ++count;
                }
            }
        }
        return count;
    }
}
