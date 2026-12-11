namespace Conjure;

// Mirrors assets::asset_state, which the asset_state_of entry reports.
/// <summary>
/// Lifecycle state of an asset slot: what AssetRef&lt;T&gt;.State reports.
/// </summary>
public enum AssetState : byte
{
    Unloaded = 0,
    Queued,
    Loading,
    Finalising,
    Loaded,
    Reloading,
    Failed,
}
