using System.Runtime.InteropServices;
using Conjure;

namespace Game;

/// <summary>
/// Mirror of integration.plugin_counter, the component sample_plugin registers ({u32 count}, which its system
/// increments every update). It resolves only while sample_plugin is loaded; PluginProbe touches it only then.
/// </summary>
[NativeComponent("integration.plugin_counter")]
[StructLayout(LayoutKind.Sequential)]
public struct PluginCounter
{
    public uint Count;
}
