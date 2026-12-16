using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.Loader;
using Conjure;
using Conjure.Interop;

namespace Conjure.TestScripts;

// Probes of Conjure.Ui's identity and status mapping (19_ui_system.md 9.6, 8.7), driven by
// tests/scripting/test_dotnet_script_host.cpp.

/// <summary>
/// Where Conjure.Ui comes from as a game assembly sees it, and what a game assembly built before the split binds to:
/// its references to Color, BindingStatus and ConjureNativeException name Conjure.Managed, which forwards them.
/// MutableStatics lists the static fields of Conjure.Ui that can hold state: neither readonly nor constant, or readonly
/// of a reference type other than string (an array or a list can still be changed). Game code and UI code share the
/// one loaded assembly, so the native table pointer is the only state it may keep.
/// </summary>
public sealed class UiAssemblyProbe : ScriptBehaviour
{
    public int UiCopies = -1;
    public bool InDefaultContext;
    public bool BesideManaged;
    public string Forwarded = "";
    public bool ColorThroughManaged;
    public bool StatusThroughManaged;
    public bool ExceptionThroughManaged;
    public string MutableStatics = "";

    protected override void OnCreate()
    {
        Assembly ui = typeof(Color).Assembly;
        Assembly managed = typeof(ScriptBehaviour).Assembly;
        int copies = 0;
        foreach (AssemblyLoadContext context in AssemblyLoadContext.All)
        {
            foreach (Assembly assembly in context.Assemblies)
            {
                if (assembly.GetName().Name == "Conjure.Ui")
                {
                    ++copies;
                }
            }
        }
        UiCopies = copies;
        InDefaultContext = AssemblyLoadContext.GetLoadContext(ui) == AssemblyLoadContext.Default;
        BesideManaged = Path.GetDirectoryName(ui.Location) == Path.GetDirectoryName(managed.Location);
        string[] names = Array.ConvertAll(managed.GetForwardedTypes(), type => type.FullName ?? "");
        Array.Sort(names, StringComparer.Ordinal);
        Forwarded = string.Join(",", names);
        ColorThroughManaged = Type.GetType("Conjure.Color, Conjure.Managed") == typeof(Color);
        StatusThroughManaged = Type.GetType("Conjure.Interop.BindingStatus, Conjure.Managed") == typeof(BindingStatus);
        ExceptionThroughManaged = Type.GetType("Conjure.Interop.ConjureNativeException, Conjure.Managed")
            == typeof(ConjureNativeException);
        MutableStatics = string.Join(",", MutableStaticFields(ui));
    }

    private static List<string> MutableStaticFields(Assembly assembly)
    {
        const BindingFlags Statics = BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic
            | BindingFlags.DeclaredOnly;
        var names = new List<string>();
        foreach (Type type in assembly.GetTypes())
        {
            // The compiler's own types (<PrivateImplementationDetails> holds array initialiser data) are not code.
            if (type.FullName == null || type.FullName.Contains('<'))
            {
                continue;
            }
            foreach (FieldInfo field in type.GetFields(Statics))
            {
                if (CanHoldState(field))
                {
                    names.Add(type.FullName + "." + field.Name);
                }
            }
        }
        names.Sort(StringComparer.Ordinal);
        return names;
    }

    private static bool CanHoldState(FieldInfo field)
    {
        if (field.IsLiteral)
        {
            return false;
        }
        if (!field.IsInitOnly)
        {
            return true;
        }
        return !field.FieldType.IsValueType && field.FieldType != typeof(string);
    }
}

/// <summary>
/// The exception each UI status maps to, as "type|assembly|status matches|message": with the message native gives
/// and with none, where the status name stands in.
/// </summary>
public sealed class UiStatusProbe : ScriptBehaviour
{
    public string ReadOnly = "";
    public string InstanceNotAlive = "";
    public string ContractMismatch = "";
    public string ReadOnlyUnnamed = "";
    public string InstanceNotAliveUnnamed = "";
    public string ContractMismatchUnnamed = "";

    protected override void OnCreate()
    {
        ReadOnly = Describe(BindingStatus.ReadOnly, "ui_set_i32: Health");
        InstanceNotAlive = Describe(BindingStatus.InstanceNotAlive, "ui_get_i32: gone");
        ContractMismatch = Describe(BindingStatus.ContractMismatch, "ui_matches: Hud");
        ReadOnlyUnnamed = Describe(BindingStatus.ReadOnly, "");
        InstanceNotAliveUnnamed = Describe(BindingStatus.InstanceNotAlive, "");
        ContractMismatchUnnamed = Describe(BindingStatus.ContractMismatch, "");
    }

    private static string Describe(BindingStatus status, string message)
    {
        Exception exception = BindingStatusMap.Create(status, message);
        bool matches = exception is ConjureNativeException native && native.Status == status;
        return exception.GetType().FullName + "|" + exception.GetType().Assembly.GetName().Name + "|" + matches + "|"
            + exception.Message;
    }
}
