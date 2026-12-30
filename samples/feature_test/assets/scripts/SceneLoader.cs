using System;
using System.Collections.Generic;
using Conjure;

namespace Game;

/// <summary>
/// On SceneLoader: the loaded set and additive loads of sub_scene (the scene_* entries). Frame 1 reads the loaded set
/// (scene_active_path, scene_loaded_count, scene_loaded_path, scene_entity_count, scene_structure_version,
/// scene_roots), marks a root to be kept and takes the mark away (scene_keep), refuses an unknown path and an index
/// past the set, and requests SubScene additively by reference (scene_request_load_asset): the request is pending
/// (scene_is_load_pending) and applies at a later frame begin, not at once. Frame 60 finds it loaded
/// (scene_is_loaded) beside the active scene and unloads it (scene_request_unload); frame 90 finds it gone and
/// requests it again by path (scene_request_load); frame 150 finds it loaded and unloads it; frame 180 finds it
/// gone. A third, tracked load checks the individual result. sub_scene must carry no script that reports checks.
/// </summary>
public sealed class SceneLoader : FeatureScript
{
    /// <summary>
    /// The path SubScene names; a cooked project without a path table answers the uuid text for it instead.
    /// </summary>
    public const string SubScenePath = "assets://scenes/sub_scene.scene.json";

    private const string MissingPath = "assets://scenes/no_such_scene.scene.json";
    private const int RequestFrame = 1;
    private const int LoadedFrame = 60;
    private const int UnloadedFrame = 90;
    private const int LoadedByPathFrame = 150;
    private const int UnloadedByPathFrame = 180;
    private const int TrackedFrame = 240;
    private const int TrackedUnloadFrame = 270;
    private const int RootCapacity = 256;
    private SceneLoad? _request;

    public AssetRef<SceneAsset> SubScene;

    [SerializeField]
    [HideInInspector]
    private int _loadedBefore;

    [SerializeField]
    [HideInInspector]
    private string _activeBefore = "";

    protected override void Tick(int frame, float deltaTime)
    {
        switch (frame)
        {
            case RequestFrame:
                ReportLoadedSet();
                RequestByReference();
                break;
            case LoadedFrame:
                ReportLoaded("SceneLoader.loaded");
                break;
            case UnloadedFrame:
                ReportUnloaded("SceneLoader.unloaded");
                FeatureCheck.Run("SceneLoader.load_by_path_requested", () =>
                {
                    Scene.Load(SubScenePath, additive: true);
                    return FeatureCheck.Equal("load pending", Scene.IsLoadPending(SubScenePath), true);
                });
                break;
            case LoadedByPathFrame:
                ReportLoaded("SceneLoader.loaded_by_path");
                break;
            case UnloadedByPathFrame:
                ReportUnloaded("SceneLoader.unloaded_by_path");
                FeatureCheck.Run("SceneLoader.tracked_request", () =>
                {
                    Scene.Load(SubScene, out _request, additive: true);
                    return FeatureCheck.Equal("answered before application", _request.IsDone, false);
                });
                break;
            case TrackedFrame:
                FeatureCheck.Run("SceneLoader.tracked_answer", () =>
                    FeatureCheck.That(_request is { IsDone: true, Error: null },
                        _request?.Error ?? "the level did not answer"));
                ReportLoaded("SceneLoader.tracked_loaded");
                break;
            case TrackedUnloadFrame:
                ReportUnloaded("SceneLoader.tracked_unloaded");
                break;
        }
    }

    private void ReportLoadedSet()
    {
        int loadedCount = 0;
        string activePath = "";
        FeatureCheck.Run("SceneLoader.loaded_set", () =>
        {
            loadedCount = Scene.LoadedCount;
            activePath = Scene.ActivePath;
            List<string> paths = new List<string>();
            for (int index = 0; index < loadedCount; ++index)
            {
                paths.Add(Scene.LoadedPath(index));
            }
            return FeatureCheck.All(
                FeatureCheck.AtLeast("loaded scenes", loadedCount, 1.0f),
                FeatureCheck.That(activePath.Length > 0, "the active path is empty"),
                FeatureCheck.Equal("first loaded path", paths.Count > 0 ? paths[0] : "none", activePath),
                FeatureCheck.Equal("sub_scene loaded before the request", paths.Contains(SubScenePath), false));
        });
        _loadedBefore = loadedCount;
        _activeBefore = activePath;
        FeatureCheck.Run("SceneLoader.world", () =>
        {
            Span<Entity> roots = stackalloc Entity[RootCapacity];
            int rootCount = Scene.GetRoots(roots);
            int entityCount = Scene.EntityCount;
            ulong version = Scene.StructureVersion;
            ulong versionAgain = Scene.StructureVersion;
            return FeatureCheck.All(
                FeatureCheck.AtLeast("roots", rootCount, 1.0f),
                FeatureCheck.Equal("first root alive", rootCount > 0 && roots[0].IsAlive, true),
                FeatureCheck.AtLeast("entities", entityCount, rootCount),
                FeatureCheck.Equal("structure version unchanged without an edit", versionAgain, version));
        });
        FeatureCheck.Run("SceneLoader.keep", () =>
        {
            Span<Entity> roots = stackalloc Entity[RootCapacity];
            if (Scene.GetRoots(roots) < 1)
            {
                return "the scene has no root";
            }
            Entity root = roots[0];
            Scene.Keep(root);
            Scene.Keep(root, false);
            return FeatureCheck.Equal("alive after both", root.IsAlive, true);
        });
        FeatureCheck.Run("SceneLoader.refusals", () => FeatureCheck.All(
            FeatureCheck.Throws<KeyNotFoundException>("Load of an unknown path", () => Scene.Load(MissingPath, true)),
            FeatureCheck.Throws<KeyNotFoundException>("Unload of an unknown path", () => Scene.Unload(MissingPath)),
            FeatureCheck.Throws<ArgumentException>("LoadedPath past the set", () => Scene.LoadedPath(loadedCount)),
            FeatureCheck.Equal("IsLoaded of an unknown path", Scene.IsLoaded(MissingPath), false)));
    }

    private void RequestByReference()
    {
        AssetRef<SceneAsset> subScene = SubScene;
        int loadedBefore = _loadedBefore;
        FeatureCheck.Run("SceneLoader.load_requested", () =>
        {
            if (!subScene.IsValid)
            {
                return "SubScene holds no scene";
            }
            Scene.Load(subScene, additive: true);
            return FeatureCheck.All(
                FeatureCheck.Equal("load pending", Scene.IsLoadPending(SubScenePath), true),
                FeatureCheck.Equal("loaded at once", Scene.IsLoaded(SubScenePath), false),
                FeatureCheck.Equal("loaded scenes at once", Scene.LoadedCount, loadedBefore));
        });
    }

    /// <summary>
    /// Reports 'name': sub_scene is loaded beside the scenes of frame 1 and the active scene is unchanged; then
    /// requests its unload.
    /// </summary>
    private void ReportLoaded(string name)
    {
        int loadedBefore = _loadedBefore;
        string activeBefore = _activeBefore;
        FeatureCheck.Run(name, () => FeatureCheck.All(
            FeatureCheck.Equal("loaded", Scene.IsLoaded(SubScenePath), true),
            FeatureCheck.Equal("load pending", Scene.IsLoadPending(SubScenePath), false),
            FeatureCheck.Equal("loaded scenes", Scene.LoadedCount, loadedBefore + 1),
            FeatureCheck.Equal("active path", Scene.ActivePath, activeBefore)));
        Unload();
    }

    /// <summary>
    /// Reports 'name': sub_scene is no longer loaded and the loaded set is the one of frame 1.
    /// </summary>
    private void ReportUnloaded(string name)
    {
        int loadedBefore = _loadedBefore;
        string activeBefore = _activeBefore;
        FeatureCheck.Run(name, () => FeatureCheck.All(
            FeatureCheck.Equal("loaded", Scene.IsLoaded(SubScenePath), false),
            FeatureCheck.Equal("loaded scenes", Scene.LoadedCount, loadedBefore),
            FeatureCheck.Equal("active path", Scene.ActivePath, activeBefore)));
    }

    /// <summary>
    /// Requests the unload of sub_scene. A failure here shows in the next unloaded check.
    /// </summary>
    private static void Unload()
    {
        try
        {
            Scene.Unload(SubScenePath);
        }
        catch (Exception exception)
        {
            Log.Warn("SceneLoader: the unload of sub_scene failed: " + exception.Message);
        }
    }
}
