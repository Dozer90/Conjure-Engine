using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Reflection;

namespace Conjure.ApiModel;

/// <summary>One member of a documented type, as the reference lists it.</summary>
internal sealed class MemberModel
{
    public required string Id { get; init; }
    public required string Kind { get; init; }
    public required string Name { get; init; }
    public required string Access { get; init; }
    public bool IsStatic { get; init; }
    public required Signature Declaration { get; init; }
    public string? Value { get; init; }
    public string? Overrides { get; init; }
    public IReadOnlyList<string> Implements { get; init; } = Array.Empty<string>();
    public string? Obsolete { get; init; }
    public DocComment? Doc { get; init; }
}

/// <summary>One documented type: its declaration, its comment and its members.</summary>
internal sealed class TypeModel
{
    public required string Id { get; init; }
    public required string Namespace { get; init; }
    public required string Name { get; init; }
    public required string Kind { get; init; }
    public required string Assembly { get; init; }
    public string? DeclaringType { get; init; }
    public required Signature Declaration { get; init; }
    public string? BaseType { get; init; }
    public IReadOnlyList<string> Interfaces { get; init; } = Array.Empty<string>();
    public IReadOnlyList<string> NestedTypes { get; init; } = Array.Empty<string>();
    public string? Obsolete { get; init; }
    public DocComment? Doc { get; init; }
    public required IReadOnlyList<MemberModel> Members { get; init; }
}

/// <summary>
/// Chooses the documented types and reads each one: every public type of the given namespaces, the named extra
/// types, and every public type of the read assemblies that their declarations use (so a signature never names a
/// type the reference leaves out). Members are the public, protected and protected internal ones a type declares;
/// accessors, compiler-generated members and static constructors are not listed, and a delegate's members are its
/// declaration.
/// </summary>
internal sealed class ApiModelBuilder
{
    private const BindingFlags Declared = BindingFlags.DeclaredOnly | BindingFlags.Public | BindingFlags.NonPublic
        | BindingFlags.Instance | BindingFlags.Static;

    private readonly IReadOnlyList<Assembly> _assemblies;
    private readonly XmlDocumentation _documentation;
    private readonly SignatureWriter _writer = new SignatureWriter();
    private readonly Dictionary<string, Type> _exported;

    public ApiModelBuilder(IReadOnlyList<Assembly> assemblies, XmlDocumentation documentation)
    {
        _assemblies = assemblies;
        _documentation = documentation;
        _exported = assemblies.SelectMany(assembly => assembly.GetExportedTypes())
            .ToDictionary(type => DocumentationIds.Of(type), StringComparer.Ordinal);
    }

    public List<TypeModel> Build(IReadOnlyCollection<string> namespaces, IReadOnlyCollection<string> extraTypes)
    {
        var pending = new Queue<Type>();
        var chosen = new Dictionary<string, TypeModel>(StringComparer.Ordinal);
        IEnumerable<Type> roots = _exported.Values.Where(type => type.Namespace != null
                                                                && namespaces.Contains(type.Namespace));
        foreach (Type type in roots)
        {
            pending.Enqueue(type);
        }
        foreach (string name in extraTypes)
        {
            Type type = _assemblies.Select(assembly => assembly.GetType(name, false))
                .FirstOrDefault(found => found != null)
                ?? throw new ArgumentException("No read assembly has the type " + name);
            if (!_exported.ContainsKey(DocumentationIds.Of(type)))
            {
                throw new ArgumentException("Not a public type: " + name);
            }
            pending.Enqueue(type);
        }
        while (pending.Count > 0)
        {
            Type type = pending.Dequeue();
            string id = DocumentationIds.Of(type);
            if (chosen.ContainsKey(id))
            {
                continue;
            }
            TypeModel model = Read(type);
            chosen.Add(id, model);
            foreach (string reference in References(model))
            {
                if (!chosen.ContainsKey(reference) && _exported.TryGetValue(reference, out Type? used))
                {
                    pending.Enqueue(used);
                }
            }
        }
        return chosen.Values.OrderBy(model => model.Id, StringComparer.Ordinal).ToList();
    }

    private static IEnumerable<string> References(TypeModel model)
    {
        IEnumerable<Signature> declarations = model.Members.Select(member => member.Declaration)
            .Append(model.Declaration);
        IEnumerable<string> fromDeclarations = declarations.SelectMany(signature => signature.Parts)
            .Where(part => part.Reference != null).Select(part => part.Reference!);
        return fromDeclarations.Concat(model.NestedTypes);
    }

    private TypeModel Read(Type type)
    {
        string id = DocumentationIds.Of(type);
        bool isDelegate = typeof(Delegate).IsAssignableFrom(type);
        string kind = type.IsEnum ? "enum"
            : isDelegate ? "delegate"
            : type.IsInterface ? "interface"
            : type.IsValueType ? "struct"
            : "class";
        var members = new List<MemberModel>();
        if (!isDelegate)
        {
            foreach (MemberInfo member in type.GetMembers(Declared).OrderBy(member => member.MetadataToken))
            {
                MemberModel? model = ReadMember(type, member);
                if (model != null)
                {
                    members.Add(model);
                }
            }
        }
        Type? baseType = type.BaseType;
        bool showsBase = baseType != null && baseType != typeof(object) && baseType != typeof(ValueType)
            && baseType != typeof(Enum) && baseType != typeof(MulticastDelegate);
        return new TypeModel
        {
            Id = id,
            Namespace = type.Namespace ?? string.Empty,
            Name = DisplayName(type),
            Kind = kind,
            Assembly = type.Assembly.GetName().Name ?? string.Empty,
            DeclaringType = type.IsNested ? DocumentationIds.Of(type.DeclaringType!) : null,
            Declaration = _writer.TypeDeclaration(type),
            BaseType = showsBase ? DocumentationIds.Of(Definition(baseType!)) : null,
            Interfaces = type.IsEnum || isDelegate ? Array.Empty<string>()
                : type.GetInterfaces().Select(face => DocumentationIds.Of(Definition(face))).Distinct()
                    .OrderBy(face => face, StringComparer.Ordinal).ToList(),
            NestedTypes = type.GetNestedTypes(BindingFlags.Public).Select(nested => DocumentationIds.Of(nested))
                .OrderBy(nested => nested, StringComparer.Ordinal).ToList(),
            Obsolete = ObsoleteMessage(type),
            Doc = _documentation.Find(id),
            Members = members,
        };
    }

    private MemberModel? ReadMember(Type type, MemberInfo member)
    {
        if (SignatureWriter.HasAttribute(member, "System.Runtime.CompilerServices.CompilerGeneratedAttribute"))
        {
            return null;
        }
        switch (member)
        {
            case ConstructorInfo constructor:
            {
                string? access = SignatureWriter.Access(constructor);
                if (constructor.IsStatic || access == null)
                {
                    return null;
                }
                return Member(constructor, "constructor", SignatureWriter.SimpleName(type), access, false,
                              _writer.Constructor(constructor));
            }
            case MethodInfo method:
            {
                string? access = SignatureWriter.Access(method);
                string? operatorName = SignatureWriter.OperatorName(method);
                if (access == null || (method.IsSpecialName && operatorName == null))
                {
                    return null;
                }
                return Member(method, operatorName == null ? "method" : "operator", operatorName ?? method.Name,
                              access, method.IsStatic, _writer.Method(method), overrides: Overridden(method),
                              implements: Implemented(type, method));
            }
            case PropertyInfo property:
            {
                string? access = SignatureWriter.Access(new[] { property.GetMethod, property.SetMethod });
                if (access == null)
                {
                    return null;
                }
                MethodInfo shape = property.GetMethod ?? property.SetMethod!;
                bool indexer = property.GetIndexParameters().Length > 0;
                return Member(property, indexer ? "indexer" : "property", indexer ? "this[]" : property.Name,
                              access, shape.IsStatic, _writer.Property(property), overrides: Overridden(shape),
                              implements: Implemented(type, shape));
            }
            case FieldInfo field:
            {
                string? access = SignatureWriter.Access(field);
                if (access == null || field.IsSpecialName)
                {
                    return null;
                }
                if (type.IsEnum)
                {
                    string value = Convert.ToString(field.GetRawConstantValue(), CultureInfo.InvariantCulture)
                        ?? throw new NotSupportedException("An enumeration member without a value: " + field);
                    return Member(field, "enum_member", field.Name, access, false,
                                  new Signature().Text(field.Name + " = " + value), value);
                }
                string? constant = field.IsLiteral
                    ? SignatureWriter.Literal(field.GetRawConstantValue(), field.FieldType) : null;
                return Member(field, field.IsLiteral ? "constant" : "field", field.Name, access, field.IsStatic,
                              _writer.Field(field), constant);
            }
            case EventInfo @event:
            {
                string? access = SignatureWriter.Access(new[] { @event.AddMethod, @event.RemoveMethod });
                if (access == null)
                {
                    return null;
                }
                return Member(@event, "event", @event.Name, access, @event.AddMethod?.IsStatic == true,
                              _writer.Event(@event));
            }
            case Type:
                // Nested types are documented on pages of their own (TypeModel.NestedTypes).
                return null;
            default:
                throw new NotSupportedException("A member kind the reference does not list: " + member.MemberType);
        }
    }

    private MemberModel Member(MemberInfo member, string kind, string name, string access, bool isStatic,
                               Signature declaration, string? value = null, string? overrides = null,
                               IReadOnlyList<string>? implements = null)
    {
        string id = DocumentationIds.Of(member);
        return new MemberModel
        {
            Id = id,
            Kind = kind,
            Name = name,
            Access = access,
            IsStatic = isStatic,
            Declaration = declaration,
            Value = value,
            Overrides = overrides,
            Implements = implements ?? Array.Empty<string>(),
            Obsolete = ObsoleteMessage(member),
            Doc = _documentation.Find(id),
        };
    }

    /// <summary>The documentation id of the member an override replaces, or null when it overrides nothing.</summary>
    private static string? Overridden(MethodInfo method)
    {
        if (!method.IsVirtual)
        {
            return null;
        }
        MethodInfo baseDefinition = method.GetBaseDefinition();
        if (baseDefinition.DeclaringType == method.DeclaringType)
        {
            return null;
        }
        return DocumentationIds.Of(DefinitionMember(baseDefinition));
    }

    /// <summary>The documentation ids of the interface members a method implements, in their generic form.</summary>
    private static List<string> Implemented(Type type, MethodInfo method)
    {
        var result = new List<string>();
        if (type.IsInterface || method.IsStatic)
        {
            return result;
        }
        foreach (Type face in type.GetInterfaces())
        {
            InterfaceMapping map = type.GetInterfaceMap(face);
            for (int index = 0; index < map.TargetMethods.Length; ++index)
            {
                if (map.TargetMethods[index].MetadataToken == method.MetadataToken
                    && map.TargetMethods[index].Module == method.Module)
                {
                    result.Add(DocumentationIds.Of(InterfaceMember(map.InterfaceMethods[index])));
                }
            }
        }
        result.Sort(StringComparer.Ordinal);
        return result;
    }

    /// <summary>
    /// The member an interface method or property accessor stands for, on the interface's generic definition, so
    /// its id reads "M:System.IEquatable`1.Equals(`0)".
    /// </summary>
    private static MemberInfo InterfaceMember(MethodInfo method)
    {
        MethodInfo definition = (MethodInfo)DefinitionMember(method);
        if (!definition.IsSpecialName)
        {
            return definition;
        }
        PropertyInfo? property = definition.DeclaringType!.GetProperties(Declared)
            .FirstOrDefault(candidate => candidate.GetMethod == definition || candidate.SetMethod == definition);
        return property ?? (MemberInfo)definition;
    }

    private static MemberInfo DefinitionMember(MethodInfo method)
    {
        Type declaring = method.DeclaringType!;
        if (!declaring.IsConstructedGenericType)
        {
            return method;
        }
        Type definition = declaring.GetGenericTypeDefinition();
        return definition.GetMethods(Declared).First(candidate => candidate.MetadataToken == method.MetadataToken);
    }

    private static Type Definition(Type type)
    {
        return type.IsConstructedGenericType ? type.GetGenericTypeDefinition() : type;
    }

    /// <summary>
    /// A type's name as the reference titles it: enclosing types joined with '.', type parameters in angle brackets
    /// ("Modules.Registry", "ComponentType&lt;T&gt;").
    /// </summary>
    private static string DisplayName(Type type)
    {
        string name = SignatureWriter.QualifiedSimpleName(type);
        Type[] parameters = SignatureWriter.OwnGenericParameters(type);
        return parameters.Length == 0 ? name : name + "<" + string.Join(", ", parameters.Select(p => p.Name)) + ">";
    }

    private static string? ObsoleteMessage(MemberInfo member)
    {
        CustomAttributeData? attribute = member.CustomAttributes
            .FirstOrDefault(candidate => candidate.AttributeType.FullName == "System.ObsoleteAttribute"
                                         && !SignatureWriter.IsCompilerObsolete(member, candidate));
        if (attribute == null)
        {
            return null;
        }
        return attribute.ConstructorArguments.Count > 0
            ? attribute.ConstructorArguments[0].Value as string ?? string.Empty
            : string.Empty;
    }
}
