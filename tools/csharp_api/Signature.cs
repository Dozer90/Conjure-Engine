using System.Collections.Generic;

namespace Conjure.ApiModel;

/// <summary>
/// One piece of a declaration: literal C# text, or the name of a type with the documentation id of that type
/// ("T:Conjure.Entity"), which the reference turns into a link.
/// </summary>
internal readonly record struct SignaturePart(string Text, string? Reference);

/// <summary>
/// A C# declaration as the reference shows it, built left to right. Adjacent text is merged, so a declaration is
/// text and type references in turn.
/// </summary>
internal sealed class Signature
{
    private readonly List<SignaturePart> _parts = new List<SignaturePart>();

    public IReadOnlyList<SignaturePart> Parts => _parts;

    public Signature Text(string text)
    {
        if (text.Length == 0)
        {
            return this;
        }
        if (_parts.Count > 0 && _parts[^1].Reference == null)
        {
            _parts[^1] = new SignaturePart(_parts[^1].Text + text, null);
            return this;
        }
        _parts.Add(new SignaturePart(text, null));
        return this;
    }

    public Signature Reference(string id, string text)
    {
        _parts.Add(new SignaturePart(text, id));
        return this;
    }

    public Signature Append(Signature other)
    {
        foreach (SignaturePart part in other._parts)
        {
            if (part.Reference == null)
            {
                Text(part.Text);
            }
            else
            {
                Reference(part.Reference, part.Text);
            }
        }
        return this;
    }

    public override string ToString()
    {
        return string.Concat(_parts.ConvertAll(part => part.Text));
    }
}
