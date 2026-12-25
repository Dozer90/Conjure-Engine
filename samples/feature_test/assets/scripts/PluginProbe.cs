using System;
using Conjure;

namespace Game;

/// <summary>
/// On PluginUser, which carries sample_plugin's integration.plugin_counter: frame 30 first asks the module registry
/// for sample_plugin (Modules.Registry.Find). A boot without the plugin (one that stages no modules/sample_plugin,
/// such as the export smoke run) records only the informational 'PluginProbe.sample_plugin_not_loaded', which touches
/// no plugin type and logs nothing. With the plugin, frame 30 checks the registry (modules_count, modules_find,
/// modules_info, modules_name) and reads the counter through the generic GetComponent, and frame 31 checks that the
/// plugin's system advanced it.
/// </summary>
public sealed class PluginProbe : FeatureScript
{
    private const string PluginName = "sample_plugin";
    private const int ReportFrame = 30;

    [SerializeField]
    [HideInInspector]
    private bool _pluginLoaded;

    [SerializeField]
    [HideInInspector]
    private long _counterAtReport = -1;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame == ReportFrame)
        {
            ModuleInfo? found = Modules.Registry.Find(PluginName);
            if (found == null)
            {
                FeatureCheck.Info("PluginProbe.sample_plugin_not_loaded", "sample_plugin not loaded");
                return;
            }
            _pluginLoaded = true;
            ReportRegistry(found.Value);
            Entity self = Entity;
            FeatureCheck.Run("PluginProbe.component", () =>
            {
                PluginCounter counter = self.GetComponent<PluginCounter>();
                _counterAtReport = counter.Count;
                return FeatureCheck.AtLeast("plugin counter", counter.Count, 1.0f);
            });
        }
        if (frame == ReportFrame + 1 && _pluginLoaded)
        {
            Entity self = Entity;
            long before = _counterAtReport;
            FeatureCheck.Run("PluginProbe.counter_advances", () =>
            {
                uint now = self.GetComponent<PluginCounter>().Count;
                return FeatureCheck.That(
                    before >= 0 && now > before,
                    "plugin counter: actual " + now + ", expected more than " + before);
            });
        }
    }

    private static void ReportRegistry(ModuleInfo info)
    {
        FeatureCheck.Run("PluginProbe.info", () => FeatureCheck.All(
            FeatureCheck.Equal("name", info.Name, PluginName),
            FeatureCheck.Equal("state", info.State, ModuleState.Loaded),
            FeatureCheck.Equal("kind", info.Kind, ModuleKind.Plugin),
            FeatureCheck.Equal("version", info.Version, new Version(1, 0, 0))));
        FeatureCheck.Run("PluginProbe.registry", () =>
        {
            int count = Modules.Registry.Count;
            int index = Modules.Registry.IndexOf(PluginName);
            if (index < 0 || index >= count)
            {
                return "index of sample_plugin: actual " + index + ", expected within 0.." + (count - 1);
            }
            return FeatureCheck.All(
                FeatureCheck.Equal("name at its index", Modules.Registry.Get(index).Name, PluginName),
                FeatureCheck.Equal("IsLoaded", Modules.Registry.IsLoaded(PluginName), true));
        });
        FeatureCheck.Run("PluginProbe.unknown_module", () => FeatureCheck.All(
            FeatureCheck.Equal("Find of an unknown module", Modules.Registry.Find("no.such.module").HasValue, false),
            FeatureCheck.Equal("IndexOf of an unknown module", Modules.Registry.IndexOf("no.such.module"), -1)));
    }
}
