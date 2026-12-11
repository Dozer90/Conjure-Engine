using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.Loader;

namespace Conjure.ApiModel;

/// <summary>
/// Conjure.ApiModel --assembly &lt;Conjure.Managed.dll&gt; [--xml &lt;Conjure.Managed.xml&gt;]
///     --namespace &lt;name&gt;...
///     [--type &lt;full name&gt;...] --output &lt;model.json&gt;
///
/// Writes the C# API model: the documented types of the assembly (ApiModelBuilder) with their declarations and
/// comments. The assembly is loaded into a collectible context of its own and read through reflection only, so
/// none of its code runs. Exit code 0 on success, 1 on a failure, 2 on a usage error.
/// </summary>
internal static class Program
{
    public static int Main(string[] args)
    {
        string? assemblyPath = null;
        string? xmlPath = null;
        string? outputPath = null;
        var namespaces = new List<string>();
        var types = new List<string>();
        for (int index = 0; index < args.Length; ++index)
        {
            string option = args[index];
            if (index + 1 >= args.Length)
            {
                return Usage("missing a value after " + option);
            }
            string value = args[++index];
            switch (option)
            {
                case "--assembly":
                    assemblyPath = value;
                    break;
                case "--xml":
                    xmlPath = value;
                    break;
                case "--output":
                    outputPath = value;
                    break;
                case "--namespace":
                    namespaces.Add(value);
                    break;
                case "--type":
                    types.Add(value);
                    break;
                default:
                    return Usage("unknown option " + option);
            }
        }
        if (assemblyPath == null || outputPath == null || namespaces.Count == 0)
        {
            return Usage("--assembly, --output and at least one --namespace are required");
        }
        assemblyPath = Path.GetFullPath(assemblyPath);
        xmlPath = Path.GetFullPath(xmlPath ?? Path.ChangeExtension(assemblyPath, ".xml"));
        try
        {
            var context = new AssemblyLoadContext("Conjure.ApiModel", isCollectible: true);
            try
            {
                Assembly assembly = context.LoadFromAssemblyPath(assemblyPath);
                XmlDocumentation documentation = XmlDocumentation.Load(xmlPath);
                List<TypeModel> model = new ApiModelBuilder(assembly, documentation).Build(namespaces, types);
                byte[] json = ModelWriter.Write(assembly.GetName().Name ?? string.Empty, namespaces, model);
                string? folder = Path.GetDirectoryName(Path.GetFullPath(outputPath));
                if (!string.IsNullOrEmpty(folder))
                {
                    Directory.CreateDirectory(folder);
                }
                File.WriteAllBytes(outputPath, json);
                Console.WriteLine("Conjure.ApiModel: " + model.Count + " types -> " + outputPath);
            }
            finally
            {
                context.Unload();
            }
            return 0;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or BadImageFormatException
                                          or ArgumentException or NotSupportedException or InvalidDataException
                                          or System.Xml.XmlException)
        {
            Console.Error.WriteLine("Conjure.ApiModel: " + error.Message);
            return 1;
        }
    }

    private static int Usage(string message)
    {
        Console.Error.WriteLine("Conjure.ApiModel: " + message);
        Console.Error.WriteLine("usage: Conjure.ApiModel --assembly <dll> [--xml <xml>] --namespace <name>... "
                                + "[--type <full name>...] --output <json>");
        return 2;
    }
}
