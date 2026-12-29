using System;

namespace Conjure;

/// <summary>
/// Serialises a private field of a ScriptBehaviour (public fields are serialised by default).
/// </summary>
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class SerializeFieldAttribute : Attribute
{
}

/// <summary>
/// Limits Inspector edits to an int, long, float or double, including each entry in a list.
/// Use two finite bounds with the smaller first. Script assignments and Reset can go outside them.
/// </summary>
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class RangeAttribute : Attribute
{
    public RangeAttribute(double min, double max)
    {
        Min = min;
        Max = max;
    }

    public double Min { get; }

    public double Max { get; }
}

/// <summary>
/// Shows this text when you point at the field's label in the Inspector.
/// </summary>
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class TooltipAttribute : Attribute
{
    public TooltipAttribute(string text)
    {
        Text = text;
    }

    public string Text { get; }
}

/// <summary>
/// Groups consecutive script fields under a folding heading in the Inspector.
/// Put <c>[Category("Movement")]</c> on each field in the group. The fields stay in the order
/// you wrote them. If one changes during Play, its dot appears on the closed heading.
/// </summary>
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class CategoryAttribute : Attribute
{
    /// <summary>Use the same name on each field in the group. An empty name leaves the field ungrouped.</summary>
    public CategoryAttribute(string name)
    {
        Name = name;
    }

    /// <summary>The heading above the fields. A blank name leaves the field outside any group.</summary>
    public string Name { get; }
}

/// <summary>
/// Hides a field from the Inspector. The field is still saved with the scene.
/// </summary>
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class HideInInspectorAttribute : Attribute
{
}

// The native side of the layout hash is type_info::layout_hash().
/// <summary>
/// Marks a blittable struct as the C# form of an engine component, named by its registered name (for example
/// "conjure.scene.local_transform"). The struct's layout hash must match the engine component's.
/// </summary>
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false)]
public sealed class NativeComponentAttribute : Attribute
{
    public NativeComponentAttribute(string registeredName)
    {
        RegisteredName = registeredName;
    }

    public string RegisteredName { get; }
}

// The native side of the layout hash is type_info::layout_hash().
/// <summary>
/// Marks a blittable struct as the C# form of an engine struct nested inside a component, named by its registered name
/// (for example "conjure.renderer.camera_data"). Like a [NativeComponent] struct, its Pad&lt;digits&gt; fields are
/// padding and its layout hash (LayoutHash.ComputeFor) must equal the registered struct's layout hash. The runtime does
/// not check it: a component lookup hashes only the component's top-level fields, so a same-size reorder inside a
/// nested struct is caught by the [dotnet] hash test of the shipped mirrors, not at run time.
/// </summary>
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false)]
public sealed class NativeStructAttribute : Attribute
{
    public NativeStructAttribute(string registeredName)
    {
        RegisteredName = registeredName;
    }

    public string RegisteredName { get; }
}

/// <summary>
/// Marks an unmanaged struct as a user-defined ECS component registered at assembly load.
/// </summary>
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false)]
public sealed class EcsComponentAttribute : Attribute
{
}
