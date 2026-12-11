using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Reflection;
using System.Text;

namespace Conjure.ApiModel;

/// <summary>
/// Writes C# declarations from reflection: the line a reader would write for a type or a member, with every
/// named type a reference. Nullable reference annotations come from the compiler's nullability metadata.
/// A construct it does not know throws NotSupportedException, so the reference never shows a wrong signature.
/// </summary>
internal sealed class SignatureWriter
{
    private static readonly Dictionary<Type, string> Keywords = new Dictionary<Type, string>
    {
        [typeof(bool)] = "bool",
        [typeof(byte)] = "byte",
        [typeof(sbyte)] = "sbyte",
        [typeof(char)] = "char",
        [typeof(short)] = "short",
        [typeof(ushort)] = "ushort",
        [typeof(int)] = "int",
        [typeof(uint)] = "uint",
        [typeof(long)] = "long",
        [typeof(ulong)] = "ulong",
        [typeof(float)] = "float",
        [typeof(double)] = "double",
        [typeof(decimal)] = "decimal",
        [typeof(string)] = "string",
        [typeof(object)] = "object",
        [typeof(void)] = "void",
        [typeof(nint)] = "nint",
        [typeof(nuint)] = "nuint",
    };

    private static readonly Dictionary<string, string> Operators = new Dictionary<string, string>
    {
        ["op_Addition"] = "+",
        ["op_Subtraction"] = "-",
        ["op_Multiply"] = "*",
        ["op_Division"] = "/",
        ["op_Modulus"] = "%",
        ["op_UnaryNegation"] = "-",
        ["op_UnaryPlus"] = "+",
        ["op_LogicalNot"] = "!",
        ["op_OnesComplement"] = "~",
        ["op_Increment"] = "++",
        ["op_Decrement"] = "--",
        ["op_True"] = "true",
        ["op_False"] = "false",
        ["op_BitwiseAnd"] = "&",
        ["op_BitwiseOr"] = "|",
        ["op_ExclusiveOr"] = "^",
        ["op_LeftShift"] = "<<",
        ["op_RightShift"] = ">>",
        ["op_UnsignedRightShift"] = ">>>",
        ["op_Equality"] = "==",
        ["op_Inequality"] = "!=",
        ["op_LessThan"] = "<",
        ["op_GreaterThan"] = ">",
        ["op_LessThanOrEqual"] = "<=",
        ["op_GreaterThanOrEqual"] = ">=",
    };

    private const string CompilerServices = "System.Runtime.CompilerServices.";

    /// <summary>What starts each parameter and each constraint clause: a new line indented by four spaces.</summary>
    private const string ParameterIndent = "\n    ";

    private readonly NullabilityInfoContext _nullability = new NullabilityInfoContext();

    /// <summary>"operator ==", "implicit operator bool", or null for a method that is not an operator.</summary>
    public static string? OperatorName(MethodInfo method)
    {
        if (!method.IsSpecialName)
        {
            return null;
        }
        if (method.Name is "op_Implicit" or "op_Explicit")
        {
            string kind = method.Name == "op_Implicit" ? "implicit" : "explicit";
            return kind + " operator " + DisplayName(method.ReturnType);
        }
        if (Operators.TryGetValue(method.Name, out string? symbol))
        {
            return "operator " + symbol;
        }
        if (method.Name.StartsWith("op_Checked", StringComparison.Ordinal)
            && Operators.TryGetValue("op_" + method.Name["op_Checked".Length..], out string? checkedSymbol))
        {
            return "operator checked " + checkedSymbol;
        }
        return null;
    }

    /// <summary>
    /// The name a reader writes for a type, without references: "float", "Modules.Registry",
    /// "ComponentType&lt;T&gt;", "ReadOnlySpan&lt;Entity&gt;".
    /// </summary>
    public static string DisplayName(Type type)
    {
        var signature = new Signature();
        new SignatureWriter().WriteType(signature, type, null, false);
        return signature.ToString();
    }

    public static string Access(Type type)
    {
        if (type.IsPublic || type.IsNestedPublic)
        {
            return "public";
        }
        if (type.IsNestedFamORAssem)
        {
            return "protected internal";
        }
        if (type.IsNestedFamily)
        {
            return "protected";
        }
        throw new NotSupportedException("Not part of the public API: " + type);
    }

    public static string? Access(MethodBase method)
    {
        if (method.IsPublic)
        {
            return "public";
        }
        if (method.IsFamilyOrAssembly)
        {
            return "protected internal";
        }
        if (method.IsFamily)
        {
            return "protected";
        }
        return null;
    }

    public static string? Access(FieldInfo field)
    {
        if (field.IsPublic)
        {
            return "public";
        }
        if (field.IsFamilyOrAssembly)
        {
            return "protected internal";
        }
        if (field.IsFamily)
        {
            return "protected";
        }
        return null;
    }

    /// <summary>The access of a property or event: that of its most accessible accessor, or null when hidden.</summary>
    public static string? Access(IEnumerable<MethodInfo?> accessors)
    {
        string? best = null;
        foreach (MethodInfo? accessor in accessors)
        {
            string? access = accessor == null ? null : Access(accessor);
            if (Rank(access) > Rank(best))
            {
                best = access;
            }
        }
        return best;
    }

    public static bool HasAttribute(MemberInfo member, string fullName)
    {
        return member.CustomAttributes.Any(attribute => attribute.AttributeType.FullName == fullName);
    }

    public static bool HasAttribute(ParameterInfo parameter, string fullName)
    {
        return parameter.CustomAttributes.Any(attribute => attribute.AttributeType.FullName == fullName);
    }

    public Signature TypeDeclaration(Type type)
    {
        var signature = new Signature();
        WriteTypeAttributes(signature, type);
        signature.Text(Access(type) + " ");
        if (type.IsEnum)
        {
            signature.Text("enum " + type.Name);
            Type underlying = Enum.GetUnderlyingType(type);
            if (underlying != typeof(int))
            {
                signature.Text(" : ");
                WriteType(signature, underlying, null, false);
            }
            return signature;
        }
        if (typeof(Delegate).IsAssignableFrom(type) && type != typeof(Delegate) && type != typeof(MulticastDelegate))
        {
            MethodInfo invoke = type.GetMethod("Invoke")
                ?? throw new NotSupportedException("A delegate without Invoke: " + type);
            signature.Text("delegate ");
            WriteReturn(signature, invoke);
            signature.Text(" " + SimpleName(type));
            WriteGenericParameters(signature,
                                   type.GetGenericArguments().Where(argument => argument.DeclaringType == type));
            WriteParameters(signature, invoke.GetParameters(), false);
            WriteConstraints(signature, type.GetGenericArguments().Where(argument => argument.DeclaringType == type));
            return signature;
        }
        bool isRecord = type.GetMethods(BindingFlags.DeclaredOnly | BindingFlags.Instance | BindingFlags.NonPublic
                                        | BindingFlags.Public)
            .Any(method => method.Name == "PrintMembers"
                           && HasAttribute(method, CompilerServices + "CompilerGeneratedAttribute"));
        if (type.IsInterface)
        {
            signature.Text("interface ");
        }
        else if (type.IsValueType)
        {
            if (HasAttribute(type, CompilerServices + "IsReadOnlyAttribute"))
            {
                signature.Text("readonly ");
            }
            if (type.IsByRefLike)
            {
                signature.Text("ref ");
            }
            signature.Text(isRecord ? "record struct " : "struct ");
        }
        else
        {
            if (type.IsAbstract && type.IsSealed)
            {
                signature.Text("static ");
            }
            else if (type.IsAbstract)
            {
                signature.Text("abstract ");
            }
            else if (type.IsSealed)
            {
                signature.Text("sealed ");
            }
            signature.Text(isRecord ? "record " : "class ");
        }
        signature.Text(SimpleName(type));
        Type[] ownParameters = OwnGenericParameters(type);
        WriteGenericParameters(signature, ownParameters);
        var bases = new List<Type>();
        if (type.BaseType != null && type.BaseType != typeof(object) && type.BaseType != typeof(ValueType))
        {
            bases.Add(type.BaseType);
        }
        bases.AddRange(DirectInterfaces(type));
        for (int index = 0; index < bases.Count; ++index)
        {
            signature.Text(index == 0 ? " : " : ", ");
            WriteType(signature, bases[index], null, false);
        }
        WriteConstraints(signature, ownParameters);
        return signature;
    }

    /// <summary>
    /// The interfaces a type's declaration names: those it implements that neither its base type nor another of
    /// its interfaces brings, by name.
    /// </summary>
    public static List<Type> DirectInterfaces(Type type)
    {
        Type[] all = type.GetInterfaces();
        var inherited = new HashSet<Type>(type.BaseType?.GetInterfaces() ?? Array.Empty<Type>());
        foreach (Type candidate in all)
        {
            inherited.UnionWith(candidate.GetInterfaces());
        }
        return all.Where(candidate => !inherited.Contains(candidate))
            .OrderBy(candidate => DisplayName(candidate), StringComparer.Ordinal).ToList();
    }

    public Signature Constructor(ConstructorInfo constructor)
    {
        var signature = new Signature();
        signature.Text(Access(constructor) + " " + SimpleName(constructor.DeclaringType!));
        WriteParameters(signature, constructor.GetParameters(), false);
        return signature;
    }

    public Signature Field(FieldInfo field)
    {
        var signature = new Signature();
        signature.Text(Access(field) + " ");
        if (HasAttribute(field, CompilerServices + "RequiredMemberAttribute"))
        {
            signature.Text("required ");
        }
        CustomAttributeData? fixedBuffer = field.CustomAttributes
            .FirstOrDefault(attribute => attribute.AttributeType.FullName == CompilerServices + "FixedBufferAttribute");
        if (fixedBuffer != null)
        {
            signature.Text("fixed ");
            WriteType(signature, (Type)fixedBuffer.ConstructorArguments[0].Value!, null, false);
            signature.Text(" " + field.Name + "[" + Convert.ToString(fixedBuffer.ConstructorArguments[1].Value,
                                                                  CultureInfo.InvariantCulture) + "]");
            return signature;
        }
        if (field.IsLiteral)
        {
            signature.Text("const ");
        }
        else
        {
            if (field.IsStatic)
            {
                signature.Text("static ");
            }
            if (field.IsInitOnly)
            {
                signature.Text("readonly ");
            }
        }
        WriteType(signature, field.FieldType, _nullability.Create(field), false);
        signature.Text(" " + field.Name);
        if (field.IsLiteral)
        {
            signature.Text(" = " + Literal(field.GetRawConstantValue(), field.FieldType));
        }
        return signature;
    }

    public Signature Property(PropertyInfo property)
    {
        MethodInfo? getter = property.GetMethod;
        MethodInfo? setter = property.SetMethod;
        string access = Access(new[] { getter, setter })
            ?? throw new NotSupportedException("A hidden property: " + property);
        MethodInfo shape = getter ?? setter!;
        var signature = new Signature();
        signature.Text(access + " ");
        if (HasAttribute(property, CompilerServices + "RequiredMemberAttribute"))
        {
            signature.Text("required ");
        }
        WriteMethodModifiers(signature, shape);
        Type type = property.PropertyType;
        if (type.IsByRef)
        {
            bool readOnly = getter != null
                            && HasAttribute(getter.ReturnParameter, CompilerServices + "IsReadOnlyAttribute");
            signature.Text(readOnly ? "ref readonly " : "ref ");
        }
        NullabilityInfo nullability = _nullability.Create(property);
        WriteType(signature, type, nullability, getter == null);
        ParameterInfo[] indexers = property.GetIndexParameters();
        if (indexers.Length > 0)
        {
            signature.Text(" this");
            WriteParameters(signature, indexers, false, '[', ']');
        }
        else
        {
            signature.Text(" " + property.Name);
        }
        signature.Text(" {");
        bool readonlyType = HasAttribute(property.DeclaringType!, CompilerServices + "IsReadOnlyAttribute");
        foreach (MethodInfo? accessor in new[] { getter, setter })
        {
            string? accessorAccess = accessor == null ? null : Access(accessor);
            if (accessor == null || accessorAccess == null)
            {
                continue;
            }
            signature.Text(" ");
            if (accessorAccess != access)
            {
                signature.Text(accessorAccess + " ");
            }
            if (!readonlyType && property.DeclaringType!.IsValueType && !shape.IsStatic
                && HasAttribute(accessor, CompilerServices + "IsReadOnlyAttribute"))
            {
                signature.Text("readonly ");
            }
            if (accessor == getter)
            {
                signature.Text("get;");
            }
            else
            {
                bool init = accessor.ReturnParameter.GetRequiredCustomModifiers()
                    .Any(modifier => modifier.FullName == CompilerServices + "IsExternalInit");
                signature.Text(init ? "init;" : "set;");
            }
        }
        signature.Text(" }");
        return signature;
    }

    public Signature Method(MethodInfo method)
    {
        var signature = new Signature();
        signature.Text(Access(method) + " ");
        WriteMethodModifiers(signature, method);
        string? operatorName = OperatorName(method);
        if (method.Name is "op_Implicit" or "op_Explicit")
        {
            signature.Text((method.Name == "op_Implicit" ? "implicit" : "explicit") + " operator ");
            WriteReturn(signature, method);
            WriteParameters(signature, method.GetParameters(), false);
            return signature;
        }
        WriteReturn(signature, method);
        signature.Text(" " + (operatorName ?? method.Name));
        Type[] typeParameters = method.IsGenericMethod ? method.GetGenericArguments() : Array.Empty<Type>();
        WriteGenericParameters(signature, typeParameters);
        bool extension = HasAttribute(method, CompilerServices + "ExtensionAttribute");
        WriteParameters(signature, method.GetParameters(), extension);
        WriteConstraints(signature, typeParameters);
        return signature;
    }

    public Signature Event(EventInfo @event)
    {
        MethodInfo shape = @event.AddMethod ?? throw new NotSupportedException("An event without add: " + @event);
        var signature = new Signature();
        signature.Text(Access(new[] { @event.AddMethod, @event.RemoveMethod }) + " ");
        WriteMethodModifiers(signature, shape);
        signature.Text("event ");
        WriteType(signature, @event.EventHandlerType!, _nullability.Create(@event), false);
        signature.Text(" " + @event.Name);
        return signature;
    }

    /// <summary>
    /// A constant as C# writes it: "null", "default", "true", "0.5f", "\"text\"", an enumeration's member name
    /// ("LayerMask.All", "A | B"), or a cast for a value no member names.
    /// </summary>
    public static string Literal(object? value, Type type)
    {
        if (type.IsByRef)
        {
            type = type.GetElementType()!;
        }
        Type? underlyingNullable = Nullable.GetUnderlyingType(type);
        Type target = underlyingNullable ?? type;
        if (value == null)
        {
            return target.IsValueType && underlyingNullable == null ? "default" : "null";
        }
        if (target.IsEnum)
        {
            return EnumLiteral(target, value);
        }
        switch (value)
        {
            case bool boolean:
                return boolean ? "true" : "false";
            case string text:
                return Quote(text, '"');
            case char character:
                return Quote(character.ToString(), '\'');
            case float single:
                return FloatLiteral(single);
            case double number:
                return DoubleLiteral(number);
            case decimal money:
                return money.ToString(CultureInfo.InvariantCulture) + "m";
            default:
                return Convert.ToString(value, CultureInfo.InvariantCulture)
                    ?? throw new NotSupportedException("A constant without text: " + value);
        }
    }

    public void WriteType(Signature signature, Type type, NullabilityInfo? nullability, bool writeState)
    {
        if (type.IsByRef)
        {
            WriteType(signature, type.GetElementType()!, nullability, writeState);
            return;
        }
        if (type.IsPointer)
        {
            WriteType(signature, type.GetElementType()!, null, writeState);
            signature.Text("*");
            return;
        }
        if (type.IsFunctionPointer)
        {
            throw new NotSupportedException("Function pointers are not written yet: " + type);
        }
        if (type.IsArray)
        {
            WriteType(signature, type.GetElementType()!, nullability?.ElementType, writeState);
            signature.Text("[" + new string(',', type.GetArrayRank() - 1) + "]");
            WriteNullableMark(signature, type, nullability, writeState);
            return;
        }
        if (type.IsGenericParameter)
        {
            signature.Text(type.Name);
            // NullabilityInfoContext reports a use of a type parameter that may itself be null (unconstrained, or
            // "class?") as nullable whether or not the use says "T?", so only a parameter whose own constraints
            // rule null out can show the mark.
            if (!ParameterAllowsNull(type))
            {
                WriteNullableMark(signature, type, nullability, writeState);
            }
            return;
        }
        Type? nullableValue = Nullable.GetUnderlyingType(type);
        if (nullableValue != null)
        {
            WriteType(signature, nullableValue, nullability?.GenericTypeArguments.FirstOrDefault(), writeState);
            signature.Text("?");
            return;
        }
        if (Keywords.TryGetValue(type, out string? keyword))
        {
            signature.Text(keyword);
            WriteNullableMark(signature, type, nullability, writeState);
            return;
        }
        Type[] arguments = type.IsConstructedGenericType ? type.GetGenericArguments() : Array.Empty<Type>();
        if (type.IsConstructedGenericType
            && type.FullName?.StartsWith("System.ValueTuple`", StringComparison.Ordinal) == true)
        {
            signature.Text("(");
            for (int index = 0; index < arguments.Length; ++index)
            {
                signature.Text(index == 0 ? string.Empty : ", ");
                WriteType(signature, arguments[index], ArgumentNullability(nullability, index), writeState);
            }
            signature.Text(")");
            return;
        }
        Type definition = type.IsConstructedGenericType ? type.GetGenericTypeDefinition() : type;
        signature.Reference(DocumentationIds.Of(definition), QualifiedSimpleName(definition));
        // A generic definition named on its own (a type's own declaration) shows its parameters.
        Type[] shown = arguments.Length > 0 || !type.IsGenericTypeDefinition ? arguments : type.GetGenericArguments();
        if (shown.Length > 0)
        {
            signature.Text("<");
            for (int index = 0; index < shown.Length; ++index)
            {
                signature.Text(index == 0 ? string.Empty : ", ");
                WriteType(signature, shown[index], ArgumentNullability(nullability, index), writeState);
            }
            signature.Text(">");
        }
        WriteNullableMark(signature, type, nullability, writeState);
    }

    /// <summary>
    /// True when a type parameter's own declaration lets it be null: its NullableAttribute, or the nearest
    /// NullableContextAttribute of the method or types declaring it, is 2 (annotated). A value-type constraint
    /// rules null out whatever the attributes say.
    /// </summary>
    private static bool ParameterAllowsNull(Type parameter)
    {
        if ((parameter.GenericParameterAttributes & GenericParameterAttributes.NotNullableValueTypeConstraint) != 0)
        {
            return false;
        }
        byte? own = NullableFlag(parameter.CustomAttributes, CompilerServices + "NullableAttribute");
        if (own != null)
        {
            return own == 2;
        }
        MemberInfo? scope = (MemberInfo?)parameter.DeclaringMethod ?? parameter.DeclaringType;
        for (; scope != null; scope = scope.DeclaringType)
        {
            byte? context = NullableFlag(scope.CustomAttributes, CompilerServices + "NullableContextAttribute");
            if (context != null)
            {
                return context == 2;
            }
        }
        return false;
    }

    private static byte? NullableFlag(IEnumerable<CustomAttributeData> attributes, string fullName)
    {
        CustomAttributeData? attribute =
            attributes.FirstOrDefault(candidate => candidate.AttributeType.FullName == fullName);
        if (attribute == null || attribute.ConstructorArguments.Count == 0)
        {
            return null;
        }
        object? value = attribute.ConstructorArguments[0].Value;
        return value switch
        {
            byte flag => flag,
            IReadOnlyCollection<CustomAttributeTypedArgument> flags when flags.Count > 0 => (byte?)flags.First().Value,
            _ => null,
        };
    }

    private static NullabilityInfo? ArgumentNullability(NullabilityInfo? nullability, int index)
    {
        if (nullability == null || index >= nullability.GenericTypeArguments.Length)
        {
            return null;
        }
        return nullability.GenericTypeArguments[index];
    }

    private static void WriteNullableMark(Signature signature, Type type, NullabilityInfo? nullability, bool writeState)
    {
        if (type.IsValueType || nullability == null)
        {
            return;
        }
        NullabilityState state = writeState ? nullability.WriteState : nullability.ReadState;
        if (state == NullabilityState.Nullable)
        {
            signature.Text("?");
        }
    }

    private void WriteReturn(Signature signature, MethodInfo method)
    {
        Type type = method.ReturnType;
        if (type.IsByRef)
        {
            bool readOnly = HasAttribute(method.ReturnParameter, CompilerServices + "IsReadOnlyAttribute");
            signature.Text(readOnly ? "ref readonly " : "ref ");
        }
        WriteType(signature, type, type == typeof(void) ? null : _nullability.Create(method.ReturnParameter), false);
    }

    private static void WriteMethodModifiers(Signature signature, MethodInfo method)
    {
        if (method.IsStatic)
        {
            signature.Text("static ");
        }
        Type declaring = method.DeclaringType!;
        bool overrides = method.IsVirtual && method.GetBaseDefinition().DeclaringType != declaring;
        if (!declaring.IsInterface)
        {
            if (method.IsAbstract)
            {
                signature.Text("abstract ");
            }
            else if (overrides)
            {
                signature.Text(method.IsFinal ? "sealed override " : "override ");
            }
            else if (method.IsVirtual && !method.IsFinal)
            {
                signature.Text("virtual ");
            }
        }
        else if (method.IsStatic && method.IsAbstract)
        {
            signature.Text("abstract ");
        }
        if (declaring.IsValueType && !method.IsStatic && !method.IsSpecialName
            && !HasAttribute(declaring, CompilerServices + "IsReadOnlyAttribute")
            && HasAttribute(method, CompilerServices + "IsReadOnlyAttribute"))
        {
            signature.Text("readonly ");
        }
    }

    /// <summary>
    /// The parameter list, each parameter on a line of its own indented by four spaces (the layout of every
    /// declaration in the documentation); "()" when there is none.
    /// </summary>
    private void WriteParameters(Signature signature, ParameterInfo[] parameters, bool extension, char open = '(',
                                 char close = ')')
    {
        signature.Text(open.ToString());
        for (int index = 0; index < parameters.Length; ++index)
        {
            ParameterInfo parameter = parameters[index];
            signature.Text(index == 0 ? ParameterIndent : "," + ParameterIndent);
            if (index == 0 && extension)
            {
                signature.Text("this ");
            }
            if (HasAttribute(parameter, "System.ParamArrayAttribute")
                || HasAttribute(parameter, CompilerServices + "ParamCollectionAttribute"))
            {
                signature.Text("params ");
            }
            if (HasAttribute(parameter, CompilerServices + "ScopedRefAttribute"))
            {
                signature.Text("scoped ");
            }
            bool writeState = false;
            if (parameter.ParameterType.IsByRef)
            {
                if (parameter.IsOut)
                {
                    signature.Text("out ");
                    writeState = true;
                }
                else if (HasAttribute(parameter, CompilerServices + "RequiresLocationAttribute"))
                {
                    signature.Text("ref readonly ");
                }
                else if (parameter.IsIn || HasAttribute(parameter, CompilerServices + "IsReadOnlyAttribute"))
                {
                    signature.Text("in ");
                }
                else
                {
                    signature.Text("ref ");
                }
            }
            WriteType(signature, parameter.ParameterType, _nullability.Create(parameter), writeState);
            signature.Text(" " + parameter.Name);
            if (parameter.HasDefaultValue)
            {
                signature.Text(" = " + Literal(parameter.RawDefaultValue, parameter.ParameterType));
            }
        }
        signature.Text(close.ToString());
    }

    private static void WriteGenericParameters(Signature signature, IEnumerable<Type> parameters)
    {
        Type[] list = parameters.ToArray();
        if (list.Length == 0)
        {
            return;
        }
        signature.Text("<");
        for (int index = 0; index < list.Length; ++index)
        {
            GenericParameterAttributes variance = list[index].GenericParameterAttributes
                & GenericParameterAttributes.VarianceMask;
            string prefix = variance switch
            {
                GenericParameterAttributes.Covariant => "out ",
                GenericParameterAttributes.Contravariant => "in ",
                _ => string.Empty,
            };
            signature.Text((index == 0 ? string.Empty : ", ") + prefix + list[index].Name);
        }
        signature.Text(">");
    }

    private void WriteConstraints(Signature signature, IEnumerable<Type> parameters)
    {
        foreach (Type parameter in parameters)
        {
            GenericParameterAttributes attributes = parameter.GenericParameterAttributes;
            bool valueType = (attributes & GenericParameterAttributes.NotNullableValueTypeConstraint) != 0;
            bool unmanaged = HasAttribute(parameter, CompilerServices + "IsUnmanagedAttribute");
            var clauses = new List<Signature>();
            if ((attributes & GenericParameterAttributes.ReferenceTypeConstraint) != 0)
            {
                clauses.Add(new Signature().Text("class"));
            }
            if (valueType)
            {
                clauses.Add(new Signature().Text(unmanaged ? "unmanaged" : "struct"));
            }
            foreach (Type constraint in parameter.GetGenericParameterConstraints())
            {
                if (valueType && constraint == typeof(ValueType))
                {
                    continue;
                }
                var clause = new Signature();
                WriteType(clause, constraint, null, false);
                clauses.Add(clause);
            }
            if ((attributes & GenericParameterAttributes.DefaultConstructorConstraint) != 0 && !valueType)
            {
                clauses.Add(new Signature().Text("new()"));
            }
            if ((attributes & GenericParameterAttributes.AllowByRefLike) != 0)
            {
                clauses.Add(new Signature().Text("allows ref struct"));
            }
            if (clauses.Count == 0)
            {
                continue;
            }
            signature.Text(ParameterIndent + "where " + parameter.Name + " : ");
            for (int index = 0; index < clauses.Count; ++index)
            {
                signature.Text(index == 0 ? string.Empty : ", ");
                signature.Append(clauses[index]);
            }
        }
    }

    /// <summary>
    /// True for the [Obsolete] the compiler puts on every ref struct for compilers that predate ref structs (the
    /// type also carries [CompilerFeatureRequired("RefStructs")]): not part of the declaration a reader writes.
    /// </summary>
    public static bool IsCompilerObsolete(MemberInfo member, CustomAttributeData attribute)
    {
        return attribute.AttributeType.FullName == "System.ObsoleteAttribute"
            && member.CustomAttributes.Any(candidate =>
                candidate.AttributeType.FullName == CompilerServices + "CompilerFeatureRequiredAttribute"
                && candidate.ConstructorArguments.Count > 0
                && candidate.ConstructorArguments[0].Value as string == "RefStructs");
    }

    private void WriteTypeAttributes(Signature signature, Type type)
    {
        foreach (CustomAttributeData attribute in type.CustomAttributes
                     .OrderBy(attribute => attribute.AttributeType.Name, StringComparer.Ordinal))
        {
            string? name = attribute.AttributeType.FullName;
            if (name is not ("System.FlagsAttribute" or "System.ObsoleteAttribute" or "System.AttributeUsageAttribute")
                || IsCompilerObsolete(type, attribute))
            {
                continue;
            }
            signature.Text("[");
            string shortName = attribute.AttributeType.Name[..^"Attribute".Length];
            signature.Reference(DocumentationIds.Of(attribute.AttributeType), shortName);
            var arguments = new List<string>();
            foreach (CustomAttributeTypedArgument argument in attribute.ConstructorArguments)
            {
                arguments.Add(Literal(argument.Value, argument.ArgumentType));
            }
            foreach (CustomAttributeNamedArgument argument in attribute.NamedArguments)
            {
                arguments.Add(argument.MemberName + " = "
                              + Literal(argument.TypedValue.Value, argument.TypedValue.ArgumentType));
            }
            if (arguments.Count > 0)
            {
                signature.Text("(" + string.Join(", ", arguments) + ")");
            }
            signature.Text("]\n");
        }
    }

    /// <summary>A type's own name without its arity ("ComponentType"), the name its declaration uses.</summary>
    public static string SimpleName(Type type)
    {
        string name = type.Name;
        int tick = name.IndexOf('`', StringComparison.Ordinal);
        return tick < 0 ? name : name.Substring(0, tick);
    }

    /// <summary>A type's name with its enclosing types ("Modules.Registry"), as code outside them names it.</summary>
    public static string QualifiedSimpleName(Type type)
    {
        return type.IsNested && !type.IsGenericParameter
            ? QualifiedSimpleName(type.DeclaringType!) + "." + SimpleName(type)
            : SimpleName(type);
    }

    /// <summary>The type parameters a type declares itself, without those of the types enclosing it.</summary>
    public static Type[] OwnGenericParameters(Type type)
    {
        if (!type.IsGenericType)
        {
            return Array.Empty<Type>();
        }
        Type[] all = (type.IsGenericTypeDefinition ? type : type.GetGenericTypeDefinition()).GetGenericArguments();
        int inherited = type.IsNested && type.DeclaringType!.IsGenericType
            ? type.DeclaringType.GetGenericArguments().Length : 0;
        return all[inherited..];
    }

    private static int Rank(string? access)
    {
        return access switch
        {
            "public" => 3,
            "protected internal" => 2,
            "protected" => 1,
            _ => 0,
        };
    }

    private static string EnumLiteral(Type type, object value)
    {
        object member = Enum.ToObject(type, value);
        string typeName = QualifiedSimpleName(type);
        string? name = Enum.GetName(type, member);
        if (name != null)
        {
            return typeName + "." + name;
        }
        if (type.IsDefined(typeof(FlagsAttribute), false))
        {
            ulong bits = Convert.ToUInt64(value, CultureInfo.InvariantCulture);
            var names = new List<string>();
            foreach (FieldInfo field in type.GetFields(BindingFlags.Public | BindingFlags.Static))
            {
                ulong flag = Convert.ToUInt64(field.GetRawConstantValue(), CultureInfo.InvariantCulture);
                if (flag != 0 && (bits & flag) == flag)
                {
                    names.Add(typeName + "." + field.Name);
                    bits &= ~flag;
                }
            }
            if (bits == 0 && names.Count > 0)
            {
                return string.Join(" | ", names);
            }
        }
        return "(" + typeName + ")" + Convert.ToString(value, CultureInfo.InvariantCulture);
    }

    private static string FloatLiteral(float value)
    {
        if (float.IsNaN(value))
        {
            return "float.NaN";
        }
        if (float.IsPositiveInfinity(value))
        {
            return "float.PositiveInfinity";
        }
        if (float.IsNegativeInfinity(value))
        {
            return "float.NegativeInfinity";
        }
        if (value == float.MaxValue)
        {
            return "float.MaxValue";
        }
        if (value == float.MinValue)
        {
            return "float.MinValue";
        }
        return value.ToString("R", CultureInfo.InvariantCulture) + "f";
    }

    private static string DoubleLiteral(double value)
    {
        if (double.IsNaN(value))
        {
            return "double.NaN";
        }
        if (double.IsPositiveInfinity(value))
        {
            return "double.PositiveInfinity";
        }
        if (double.IsNegativeInfinity(value))
        {
            return "double.NegativeInfinity";
        }
        string text = value.ToString("R", CultureInfo.InvariantCulture);
        return text.Contains('.', StringComparison.Ordinal) || text.Contains('E', StringComparison.Ordinal)
            ? text : text + ".0";
    }

    private static string Quote(string text, char quote)
    {
        var builder = new StringBuilder();
        builder.Append(quote);
        foreach (char character in text)
        {
            switch (character)
            {
                case '\\':
                    builder.Append("\\\\");
                    break;
                case '\n':
                    builder.Append("\\n");
                    break;
                case '\r':
                    builder.Append("\\r");
                    break;
                case '\t':
                    builder.Append("\\t");
                    break;
                case '\0':
                    builder.Append("\\0");
                    break;
                default:
                    if (character == quote)
                    {
                        builder.Append('\\');
                    }
                    builder.Append(character);
                    break;
            }
        }
        builder.Append(quote);
        return builder.ToString();
    }
}
