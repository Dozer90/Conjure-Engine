using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Runtime.InteropServices;
using Conjure.Interop;

namespace Conjure.Runtime;

// Compile direct field reads once per class. The delegates belong to its collectible catalog, never to
// a process-wide type cache. A live instance with no asset fields needs neither a snapshot nor a poll.
internal sealed class ScriptAssetSnapshot
{
    internal delegate void ReadFields(ScriptBehaviour instance, Values values);

    internal sealed class Values
    {
        internal readonly List<ulong> Keys = new();
        internal readonly List<UuidData> Ids = new();

        internal void Add<T>(ulong key, AssetRef<T> value)
        {
            if (!value.Id.IsNull)
            {
                Keys.Add(key);
                Ids.Add(value.Id);
            }
        }

        internal void AddList<T>(ulong key, IReadOnlyList<AssetRef<T>>? items)
        {
            if (items != null)
            {
                for (int index = 0; index < items.Count; ++index)
                {
                    Add(key, items[index]);
                }
            }
        }
    }

    private readonly ScriptBehaviour _instance;
    private readonly ReadFields _read;
    private Values _current = new();
    private Values _published = new();
    private bool _sent;

    internal ScriptAssetSnapshot(ScriptBehaviour instance, ReadFields read)
    {
        _instance = instance;
        _read = read;
    }

    internal static ReadFields? MakeReader(FieldAccessor[] fields)
    {
        ParameterExpression instance = Expression.Parameter(typeof(ScriptBehaviour));
        ParameterExpression values = Expression.Parameter(typeof(Values));
        List<Expression> calls = new();
        foreach (FieldAccessor field in fields)
        {
            bool list = field.Kind == ScriptFieldKind.List;
            if ((list ? field.ElementKind : field.Kind) != ScriptFieldKind.Asset)
            {
                continue;
            }
            Type itemType = list ? field.ElementType : field.Field.FieldType;
            Expression owner = Expression.Convert(instance, field.Field.DeclaringType!);
            calls.Add(Expression.Call(values, list ? nameof(Values.AddList) : nameof(Values.Add),
                itemType.GetGenericArguments(), Expression.Constant(field.Hash), Expression.Field(owner, field.Field)));
        }
        return calls.Count == 0 ? null
            : Expression.Lambda<ReadFields>(Expression.Block(calls), instance, values).Compile();
    }

    internal unsafe void Publish()
    {
        NativeApi* api = NativeBridge.Api;
        if (api == null || api->AssetUpdateScriptRefs == null)
        {
            return;
        }
        _current.Keys.Clear();
        _current.Ids.Clear();
        _read(_instance, _current);
        Span<ulong> keys = CollectionsMarshal.AsSpan(_current.Keys);
        Span<UuidData> ids = CollectionsMarshal.AsSpan(_current.Ids);
        if (_sent && keys.SequenceEqual(CollectionsMarshal.AsSpan(_published.Keys)) &&
            ids.SequenceEqual(CollectionsMarshal.AsSpan(_published.Ids)))
        {
            return;
        }
        fixed (ulong* hashes = keys)
        fixed (UuidData* assets = ids)
        {
            if (api->AssetUpdateScriptRefs(_instance.Slot, hashes, assets, ids.Length) == 0)
            {
                (_published, _current) = (_current, _published);
                _sent = true;
            }
        }
    }
}
