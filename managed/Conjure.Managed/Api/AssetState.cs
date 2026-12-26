namespace Conjure;

// Mirrors assets::asset_state, which asset_ref_get reports in conjure_asset_info.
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
