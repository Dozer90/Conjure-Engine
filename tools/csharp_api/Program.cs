using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.Loader;

namespace Conjure.ApiModel;

/// <summary>
/// Conjure.ApiModel --assembly &lt;Conjure.Managed.dll&gt; [--assembly &lt;Conjure.Ui.dll&gt;...]
///     --namespace &lt;name&gt;...
///     [--type &lt;full name&gt;...] --output &lt;model.json&gt;
///
/// Writes the C# API model: the documented types of the assemblies (ApiModelBuilder) with their declarations and
/// comments, each assembly's from the .xml beside it. The model is named after the first assembly. The assemblies
/// are loaded into one collectible context of their own, which resolves a reference between them from their
/// folders, and read through reflection only, so none of their code runs. Exit code 0 on success, 1 on a failure, 2
/// on a usage error.
/// </summary>
internal static class Program
{
    public static int Main(string[] args)
    {
        var assemblyPaths = new List<string>();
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
                    assemblyPaths.Add(Path.GetFullPath(value));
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
        if (assemblyPaths.Count == 0 || outputPath == null || namespaces.Count == 0)
        {
            return Usage("--assembly, --output and at least one --namespace are required");
        }
        try
        {
            var context = new AssemblyLoadContext("Conjure.ApiModel", isCollectible: true);
            context.Resolving += (resolving, name) => FromFolders(resolving, name, assemblyPaths);
            try
            {
                var assemblies = new List<Assembly>();
                foreach (string path in assemblyPaths)
                {
                    assemblies.Add(context.LoadFromAssemblyPath(path));
                }
                XmlDocumentation documentation =
                    XmlDocumentation.Load(assemblyPaths.Select(path => Path.ChangeExtension(path, ".xml")));
                List<TypeModel> model = new ApiModelBuilder(assemblies, documentation).Build(namespaces, types);
                byte[] json = ModelWriter.Write(assemblies[0].GetName().Name ?? string.Empty, namespaces, model);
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

    /// <summary>
    /// A referenced assembly that is not one of the read ones (a dependency of the SDK), from the read ones' folders.
    /// </summary>
    private static Assembly? FromFolders(AssemblyLoadContext context, AssemblyName name, IEnumerable<string> paths)
    {
        foreach (string folder in paths.Select(path => Path.GetDirectoryName(path)!).Distinct())
        {
            string candidate = Path.Combine(folder, name.Name + ".dll");
            if (File.Exists(candidate))
            {
                return context.LoadFromAssemblyPath(candidate);
            }
        }
        return null;
    }

    private static int Usage(string message)
    {
        Console.Error.WriteLine("Conjure.ApiModel: " + message);
        Console.Error.WriteLine("usage: Conjure.ApiModel --assembly <dll>... --namespace <name>... "
                                + "[--type <full name>...] --output <json>");
        return 2;
    }
}
