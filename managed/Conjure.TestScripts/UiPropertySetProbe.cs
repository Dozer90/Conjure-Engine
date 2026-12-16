using System.Runtime.CompilerServices;
using Conjure;
using Conjure.Interop;

namespace Conjure.TestScripts;

/// <summary>
/// The UI property write workload of docs/design/19_ui_system.md 22.1 (scripting.ui_property_set_100k): 100,000
/// UiInstance.SetInt32 calls per update on the Health member of the instance registered as "Hud", each one native
/// call that checks the contract hash and stages the value. The benchmark sets ContractHash to the document's.
/// </summary>
public sealed unsafe class UiPropertySetProbe : ScriptBehaviour
{
    public const int CallsPerUpdate = 100_000;

    // The HUD fixture's Health member: properties in id order.
    private const int HealthMember = 0;

    /// <summary>
    /// The contract hash of the registered instance, as the bits of a long (script fields hold no ulong).
    /// </summary>
    public long ContractHash;

    public int Updates;

    private UiInstance _hud;

    protected override void OnStart()
    {
        ulong handle;
        fixed (byte* name = "Hud"u8)
        {
            handle = NativeBridge.Api->UiFindRegistered(name, 3);
        }
        // Conjure.TestScripts sees no internal constructor: the packed handle is reinterpreted as the one-field
        // struct.
        _hud = Unsafe.As<ulong, UiInstance>(ref handle);
    }

    protected override void OnUpdate(float deltaTime)
    {
        ulong contractHash = unchecked((ulong)ContractHash);
        int value = Updates;
        for (int index = 0; index < CallsPerUpdate; ++index)
        {
            _hud.SetInt32(contractHash, HealthMember, value + index);
        }
        ++Updates;
    }
}
