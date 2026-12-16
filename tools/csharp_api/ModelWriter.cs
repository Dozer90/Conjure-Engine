using System.Collections.Generic;
using System.IO;
using System.Text.Encodings.Web;
using System.Text.Json;

namespace Conjure.ApiModel;

/// <summary>
/// Writes the model as JSON (schema_version 1), two-space indented with LF line ends, keys in a fixed order and
/// empty values left out, so the committed file only changes where the SDK does. A type from another assembly than
/// the model's names its own, so a page can tell a game maker which assembly to reference.
/// </summary>
internal static class ModelWriter
{
    public const int SchemaVersion = 1;

    public static byte[] Write(string assemblyName, IReadOnlyList<string> namespaces, IReadOnlyList<TypeModel> types)
    {
        var options = new JsonWriterOptions
        {
            Indented = true,
            IndentSize = 2,
            NewLine = "\n",
            // The XML of the comments stays readable: '<', '>' and '&' are not escaped.
            Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
        };
        using var stream = new MemoryStream();
        using (var writer = new Utf8JsonWriter(stream, options))
        {
            writer.WriteStartObject();
            writer.WriteNumber("schema_version", SchemaVersion);
            writer.WriteString("assembly", assemblyName);
            writer.WriteStartArray("namespaces");
            foreach (string name in namespaces)
            {
                writer.WriteStringValue(name);
            }
            writer.WriteEndArray();
            writer.WriteStartArray("types");
            foreach (TypeModel type in types)
            {
                WriteType(writer, type, assemblyName);
            }
            writer.WriteEndArray();
            writer.WriteEndObject();
        }
        stream.WriteByte((byte)'\n');
        return stream.ToArray();
    }

    private static void WriteType(Utf8JsonWriter writer, TypeModel type, string modelAssembly)
    {
        writer.WriteStartObject();
        writer.WriteString("id", type.Id);
        writer.WriteString("namespace", type.Namespace);
        writer.WriteString("name", type.Name);
        writer.WriteString("kind", type.Kind);
        WriteOptional(writer, "assembly", type.Assembly == modelAssembly ? null : type.Assembly);
        WriteOptional(writer, "declaring_type", type.DeclaringType);
        WriteSignature(writer, "declaration", type.Declaration);
        WriteOptional(writer, "base", type.BaseType);
        WriteList(writer, "interfaces", type.Interfaces);
        WriteList(writer, "nested_types", type.NestedTypes);
        WriteOptional(writer, "obsolete", type.Obsolete);
        WriteDoc(writer, type.Doc);
        writer.WriteStartArray("members");
        foreach (MemberModel member in type.Members)
        {
            WriteMember(writer, member);
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
    }

    private static void WriteMember(Utf8JsonWriter writer, MemberModel member)
    {
        writer.WriteStartObject();
        writer.WriteString("id", member.Id);
        writer.WriteString("kind", member.Kind);
        writer.WriteString("name", member.Name);
        writer.WriteString("access", member.Access);
        if (member.IsStatic)
        {
            writer.WriteBoolean("static", true);
        }
        WriteSignature(writer, "declaration", member.Declaration);
        WriteOptional(writer, "value", member.Value);
        WriteOptional(writer, "overrides", member.Overrides);
        WriteList(writer, "implements", member.Implements);
        WriteOptional(writer, "obsolete", member.Obsolete);
        WriteDoc(writer, member.Doc);
        writer.WriteEndObject();
    }

    /// <summary>A declaration as an array of literal strings and {"ref", "text"} type references.</summary>
    private static void WriteSignature(Utf8JsonWriter writer, string name, Signature signature)
    {
        writer.WriteStartArray(name);
        foreach (SignaturePart part in signature.Parts)
        {
            if (part.Reference == null)
            {
                writer.WriteStringValue(part.Text);
                continue;
            }
            writer.WriteStartObject();
            writer.WriteString("ref", part.Reference);
            writer.WriteString("text", part.Text);
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
    }

    private static void WriteDoc(Utf8JsonWriter writer, DocComment? doc)
    {
        if (doc == null)
        {
            return;
        }
        writer.WriteStartObject("doc");
        WriteOptional(writer, "summary", doc.Summary);
        WriteOptional(writer, "remarks", doc.Remarks);
        WriteOptional(writer, "returns", doc.Returns);
        WriteOptional(writer, "value", doc.Value);
        WriteOptional(writer, "example", doc.Example);
        WriteItems(writer, "params", "name", doc.Parameters);
        WriteItems(writer, "typeparams", "name", doc.TypeParameters);
        WriteItems(writer, "exceptions", "cref", doc.Exceptions);
        WriteList(writer, "seealso", doc.SeeAlso);
        if (doc.InheritDoc)
        {
            writer.WriteBoolean("inheritdoc", true);
        }
        writer.WriteEndObject();
    }

    private static void WriteItems(Utf8JsonWriter writer, string name, string key, IReadOnlyList<DocItem> items)
    {
        if (items.Count == 0)
        {
            return;
        }
        writer.WriteStartArray(name);
        foreach (DocItem item in items)
        {
            writer.WriteStartObject();
            writer.WriteString(key, item.Key);
            writer.WriteString("text", item.Text);
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
    }

    private static void WriteOptional(Utf8JsonWriter writer, string name, string? value)
    {
        if (value != null)
        {
            writer.WriteString(name, value);
        }
    }

    private static void WriteList(Utf8JsonWriter writer, string name, IReadOnlyList<string> values)
    {
        if (values.Count == 0)
        {
            return;
        }
        writer.WriteStartArray(name);
        foreach (string value in values)
        {
            writer.WriteStringValue(value);
        }
        writer.WriteEndArray();
    }
}
