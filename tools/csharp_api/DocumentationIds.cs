using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using System.Text;

namespace Conjure.ApiModel;

/// <summary>
/// The documentation ids the C# compiler writes into Conjure.Managed.xml ("T:Conjure.Entity",
/// "M:Conjure.Camera.ScreenPointToRay(System.Numerics.Vector2,Conjure.Ray@)"), computed from reflection so each
/// member finds its comment. The rules are those of the C# language specification's documentation comments annex:
/// nested types are joined with '.', a generic type keeps its arity ("`1") in its own id and lists its arguments in
/// braces inside a parameter, a type parameter is "`n" and a method type parameter "``n", by-reference parameters
/// end in '@', and a conversion operator names its return type after '~'.
/// </summary>
internal static class DocumentationIds
{
    public static string Of(MemberInfo member)
    {
        switch (member)
        {
            case Type type:
                return "T:" + TypeName(type);
            case ConstructorInfo constructor:
                return "M:" + TypeName(DeclaringType(constructor)) + "." + (constructor.IsStatic ? "#cctor" : "#ctor")
                    + Parameters(constructor.GetParameters());
            case MethodInfo method:
            {
                string id = "M:" + TypeName(DeclaringType(method)) + "." + Escape(method.Name);
                if (method.IsGenericMethod)
                {
                    id += "``" + method.GetGenericArguments().Length.ToString(CultureInfo.InvariantCulture);
                }
                id += Parameters(method.GetParameters());
                if (method.Name is "op_Implicit" or "op_Explicit")
                {
                    id += "~" + ParameterTypeName(method.ReturnType);
                }
                return id;
            }
            case PropertyInfo property:
                return "P:" + TypeName(DeclaringType(property)) + "." + Escape(property.Name)
                    + Parameters(property.GetIndexParameters());
            case FieldInfo field:
                return "F:" + TypeName(DeclaringType(field)) + "." + Escape(field.Name);
            case EventInfo @event:
                return "E:" + TypeName(DeclaringType(@event)) + "." + Escape(@event.Name);
            default:
                throw new NotSupportedException("No documentation id for the member kind " + member.MemberType);
        }
    }

    /// <summary>
    /// The name of a type as its own id spells it: namespace, then each enclosing type, joined with '.', every level
    /// with its own arity suffix ("Conjure.Dod.ComponentType`1").
    /// </summary>
    public static string TypeName(Type type)
    {
        if (type.IsConstructedGenericType)
        {
            type = type.GetGenericTypeDefinition();
        }
        if (type.IsNested)
        {
            return TypeName(type.DeclaringType!) + "." + type.Name;
        }
        return string.IsNullOrEmpty(type.Namespace) ? type.Name : type.Namespace + "." + type.Name;
    }

    private static Type DeclaringType(MemberInfo member)
    {
        return member.DeclaringType ?? throw new NotSupportedException("A member without a declaring type: " + member);
    }

    private static string Escape(string name)
    {
        return name.Replace('.', '#');
    }

    private static string Parameters(ParameterInfo[] parameters)
    {
        if (parameters.Length == 0)
        {
            return string.Empty;
        }
        var names = new List<string>(parameters.Length);
        foreach (ParameterInfo parameter in parameters)
        {
            names.Add(ParameterTypeName(parameter.ParameterType));
        }
        return "(" + string.Join(",", names) + ")";
    }

    /// <summary>
    /// A type as a parameter list spells it: constructed generics with their arguments in braces and no arity
    /// suffix, type parameters by position.
    /// </summary>
    private static string ParameterTypeName(Type type)
    {
        if (type.IsByRef)
        {
            return ParameterTypeName(type.GetElementType()!) + "@";
        }
        if (type.IsPointer)
        {
            return ParameterTypeName(type.GetElementType()!) + "*";
        }
        if (type.IsArray)
        {
            string element = ParameterTypeName(type.GetElementType()!);
            if (type.IsSZArray)
            {
                return element + "[]";
            }
            var dimensions = new List<string>();
            for (int index = 0; index < type.GetArrayRank(); ++index)
            {
                dimensions.Add("0:");
            }
            return element + "[" + string.Join(",", dimensions) + "]";
        }
        if (type.IsGenericParameter)
        {
            string position = type.GenericParameterPosition.ToString(CultureInfo.InvariantCulture);
            return (type.DeclaringMethod != null ? "``" : "`") + position;
        }
        if (type.IsConstructedGenericType)
        {
            return ConstructedName(type);
        }
        return TypeName(type);
    }

    /// <summary>
    /// "System.ReadOnlySpan{Conjure.Entity}": each level of the generic definition's nesting chain takes its own
    /// share of the type arguments, in order.
    /// </summary>
    private static string ConstructedName(Type type)
    {
        Type[] arguments = type.GetGenericArguments();
        var chain = new List<Type>();
        for (Type? level = type.GetGenericTypeDefinition(); level != null; level = level.DeclaringType)
        {
            chain.Insert(0, level);
        }
        var builder = new StringBuilder();
        if (!string.IsNullOrEmpty(chain[0].Namespace))
        {
            builder.Append(chain[0].Namespace).Append('.');
        }
        int used = 0;
        for (int index = 0; index < chain.Count; ++index)
        {
            if (index > 0)
            {
                builder.Append('.');
            }
            string name = chain[index].Name;
            int tick = name.IndexOf('`', StringComparison.Ordinal);
            int own = 0;
            if (tick >= 0)
            {
                own = int.Parse(name.AsSpan(tick + 1), NumberStyles.None, CultureInfo.InvariantCulture);
                name = name.Substring(0, tick);
            }
            builder.Append(name);
            if (own == 0)
            {
                continue;
            }
            builder.Append('{');
            for (int argument = 0; argument < own; ++argument)
            {
                if (argument > 0)
                {
                    builder.Append(',');
                }
                builder.Append(ParameterTypeName(arguments[used + argument]));
            }
            builder.Append('}');
            used += own;
        }
        return builder.ToString();
    }
}
