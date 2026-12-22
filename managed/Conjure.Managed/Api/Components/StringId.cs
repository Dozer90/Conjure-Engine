using System;
using System.Runtime.InteropServices;
using Conjure.Runtime;

namespace Conjure.Components;

// Mirrors core::string_id (the STRING_ID reflection kind); 8 bytes.
/// <summary>
/// A 64-bit FNV-1a hash for comparing names. The engine can show the original text only if it has already
/// stored that text. When a Name or Tag component contains an unknown nonzero id, the engine displays and
/// saves it as '#' followed by 16 hexadecimal digits. Set Entity.Name or Entity.Tag to keep the text.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct StringId : IEquatable<StringId>
{
    public static readonly StringId Null = default;

    public readonly ulong Hash;

    public StringId(ulong hash)
    {
        Hash = hash;
    }

    /// <summary>
    /// Hashes the name without registering its text with the engine. A null or empty name returns StringId.Null.
    /// For a readable name or tag, set Entity.Name or Entity.Tag instead of writing this hash to the component.
    /// </summary>
    public static StringId Of(string? name)
    {
        return string.IsNullOrEmpty(name) ? default : new StringId(NameHash.Fnv1a64(name));
    }

    public bool IsNull => Hash == 0;

    public bool Equals(StringId other) => Hash == other.Hash;

    public override bool Equals(object? obj) => obj is StringId other && Equals(other);

    public override int GetHashCode() => Hash.GetHashCode();

    public override string ToString() => "#" + Hash.ToString("x16");

    public static bool operator ==(StringId left, StringId right) => left.Hash == right.Hash;

    public static bool operator !=(StringId left, StringId right) => left.Hash != right.Hash;
}
