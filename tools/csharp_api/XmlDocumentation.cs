using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Xml.Linq;

namespace Conjure.ApiModel;

/// <summary>
/// A named piece of a comment: a &lt;param&gt; or &lt;typeparam&gt; by name, an &lt;exception&gt; by cref.
/// </summary>
internal sealed record DocItem(string Key, string Text);

/// <summary>
/// The parts of one member's comment, each kept as the XML the compiler wrote (tags such as &lt;see cref&gt; and
/// &lt;c&gt; stay for the renderer), with the comment's own indentation removed.
/// </summary>
internal sealed class DocComment
{
    public string? Summary { get; init; }
    public string? Remarks { get; init; }
    public string? Returns { get; init; }
    public string? Value { get; init; }
    public string? Example { get; init; }
    public IReadOnlyList<DocItem> Parameters { get; init; } = Array.Empty<DocItem>();
    public IReadOnlyList<DocItem> TypeParameters { get; init; } = Array.Empty<DocItem>();
    public IReadOnlyList<DocItem> Exceptions { get; init; } = Array.Empty<DocItem>();
    public IReadOnlyList<string> SeeAlso { get; init; } = Array.Empty<string>();
    public bool InheritDoc { get; init; }
}

/// <summary>The compiler's copy of every /// comment of the read assemblies' .xml files, by documentation id.</summary>
internal sealed class XmlDocumentation
{
    private readonly Dictionary<string, XElement> _members;

    private XmlDocumentation(Dictionary<string, XElement> members)
    {
        _members = members;
    }

    public static XmlDocumentation Load(IEnumerable<string> paths)
    {
        var members = new Dictionary<string, XElement>(StringComparer.Ordinal);
        foreach (string path in paths)
        {
            XDocument document = XDocument.Load(path, LoadOptions.PreserveWhitespace);
            XElement? list = document.Root?.Element("members");
            if (list == null)
            {
                throw new InvalidDataException(path + " has no <members> element");
            }
            foreach (XElement member in list.Elements("member"))
            {
                string? name = member.Attribute("name")?.Value;
                if (name != null)
                {
                    members[name] = member;
                }
            }
        }
        return new XmlDocumentation(members);
    }

    public DocComment? Find(string id)
    {
        if (!_members.TryGetValue(id, out XElement? member))
        {
            return null;
        }
        return new DocComment
        {
            Summary = Fragment(member.Element("summary")),
            Remarks = Fragment(member.Element("remarks")),
            Returns = Fragment(member.Element("returns")),
            Value = Fragment(member.Element("value")),
            Example = Fragment(member.Element("example")),
            Parameters = Items(member, "param", "name"),
            TypeParameters = Items(member, "typeparam", "name"),
            Exceptions = Items(member, "exception", "cref"),
            SeeAlso = member.Elements("seealso").Select(element => element.Attribute("cref")?.Value)
                .Where(cref => cref != null).Select(cref => cref!).ToList(),
            InheritDoc = member.Element("inheritdoc") != null,
        };
    }

    private static List<DocItem> Items(XElement member, string tag, string attribute)
    {
        var items = new List<DocItem>();
        foreach (XElement element in member.Elements(tag))
        {
            string? key = element.Attribute(attribute)?.Value;
            if (key != null)
            {
                items.Add(new DocItem(key, Fragment(element) ?? string.Empty));
            }
        }
        return items;
    }

    /// <summary>
    /// The inner XML of an element, its lines without the indentation they share and without blank lines at either
    /// end, so blank lines between paragraphs and the indentation inside &lt;code&gt; survive. Null when empty.
    /// </summary>
    private static string? Fragment(XElement? element)
    {
        if (element == null)
        {
            return null;
        }
        string inner = string.Concat(element.Nodes().Select(node => node.ToString(SaveOptions.DisableFormatting)));
        string[] lines = inner.Replace("\r\n", "\n", StringComparison.Ordinal).Split('\n');
        int first = Array.FindIndex(lines, line => line.Trim().Length > 0);
        if (first < 0)
        {
            return null;
        }
        int last = Array.FindLastIndex(lines, line => line.Trim().Length > 0);
        string[] kept = lines[first..(last + 1)];
        int indent = kept.Where(line => line.Trim().Length > 0)
            .Min(line => line.Length - line.TrimStart(' ').Length);
        return string.Join("\n",
                           kept.Select(line => line.Trim().Length == 0 ? string.Empty : line[indent..].TrimEnd()));
    }
}
