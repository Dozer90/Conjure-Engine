using System;
using Conjure.Components;
using Conjure.Dod;

public static class ScopedSpan
{
    // Only the explicit scoped local prevents this return. A query's Dispose cannot enforce the span's lifetime.
    public static Span<LocalTransform> Read()
    {
        using ComponentQuery query = ComponentQuery.Begin<LocalTransform>();
        if (query.NextChunk(out ChunkView chunk))
        {
            scoped Span<LocalTransform> column = chunk.Get<LocalTransform>(0);
            _ = column.Length;
#if ESCAPE
            return column;
#endif
        }
        return default;
    }
}
