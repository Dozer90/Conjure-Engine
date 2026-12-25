using System;
using System.Collections.Generic;
using Conjure;

namespace Game;

/// <summary>
/// Records the order of its lifecycle callbacks. The instance on the scene's LifecycleProbe entity is the observer: it
/// checks its own order on frame 3, and drives a second instance on an entity it makes, LifecycleSubject, through its
/// whole life (entity_create_many, script_add, script_get_slots, entity_set_enabled, entity_destroy): made on frame 2,
/// checked created and disabled on frame 4, checked silent while disabled and enabled on frame 7, checked active again
/// and destroyed on frame 9, checked destroyed on frame 10. The subject only records. The callbacks, the subject and
/// the update count are serialised, so a hot reload keeps them; the subject's script is found again after one.
/// </summary>
public sealed class LifecycleProbe : FeatureScript
{
    private const string SubjectName = "LifecycleSubject";

    [SerializeField]
    [HideInInspector]
    private List<string> _events = new List<string>();

    [SerializeField]
    [HideInInspector]
    private Entity _subject;

    [SerializeField]
    [HideInInspector]
    private int _updatesWhenDisabled;

    private LifecycleProbe? _subjectScript;

    /// <summary>
    /// The callbacks this instance received, in order.
    /// </summary>
    public IReadOnlyList<string> Events => _events;

    protected override void OnCreate()
    {
        _events.Add("Create");
    }

    protected override void OnEnable()
    {
        _events.Add("Enable");
    }

    protected override void OnStart()
    {
        _events.Add("Start");
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        _events.Add("FixedUpdate");
    }

    protected override void OnLateUpdate(float deltaTime)
    {
        _events.Add("LateUpdate");
    }

    protected override void OnDisable()
    {
        _events.Add("Disable");
    }

    protected override void OnDestroy()
    {
        _events.Add("Destroy");
    }

    protected override void Tick(int frame, float deltaTime)
    {
        _events.Add("Update");
        if (Entity.Name == SubjectName)
        {
            return;
        }
        switch (frame)
        {
            case 2:
                Span<Entity> made = stackalloc Entity[1];
                Entity.CreateMany(1, made);
                _subject = made[0];
                _subject.Name = SubjectName;
                _subject.AddScript<LifecycleProbe>();
                break;
            case 3:
                List<string> own = new List<string>(_events);
                FeatureCheck.Run("LifecycleProbe.own_order", () => CheckBirth(own));
                break;
            case 4:
                _subjectScript = _subject.GetScript<LifecycleProbe>();
                List<string> born = Snapshot();
                FeatureCheck.Run("LifecycleProbe.subject_created", () => _subjectScript == null
                    ? "no LifecycleProbe on LifecycleSubject"
                    : CheckBirth(born));
                if (_subject.IsAlive)
                {
                    _subject.Enabled = false;
                }
                break;
            case 5:
                _updatesWhenDisabled = Count(Snapshot(), "Update");
                break;
            case 7:
                List<string> silent = Snapshot();
                int updatesBefore = _updatesWhenDisabled;
                FeatureCheck.Run("LifecycleProbe.disable_stops_updates", () => FeatureCheck.All(
                    FeatureCheck.Equal("last callback", Last(silent), "Disable"),
                    FeatureCheck.Equal("updates while disabled", Count(silent, "Update") - updatesBefore, 0)));
                if (_subject.IsAlive)
                {
                    _subject.Enabled = true;
                }
                break;
            case 9:
                List<string> again = Snapshot();
                FeatureCheck.Run("LifecycleProbe.reenabled", () =>
                {
                    int disabledAt = again.LastIndexOf("Disable");
                    int enabledAt = again.LastIndexOf("Enable");
                    return FeatureCheck.All(
                        FeatureCheck.That(disabledAt >= 0 && enabledAt > disabledAt, "no Enable after the Disable"),
                        FeatureCheck.That(again.LastIndexOf("Update") > enabledAt, "no Update after the Enable"),
                        FeatureCheck.Equal("Start calls", Count(again, "Start"), 1));
                });
                _subject.Destroy();
                break;
            case 10:
                List<string> ended = Snapshot();
                Entity subject = _subject;
                LifecycleProbe? script = SubjectScript();
                FeatureCheck.Run("LifecycleProbe.destroy_order", () => FeatureCheck.All(
                    FeatureCheck.That(ended.Count >= 2, "the subject recorded " + ended.Count + " callbacks"),
                    FeatureCheck.Equal("second last callback", ended.Count >= 2 ? ended[^2] : "none", "Disable"),
                    FeatureCheck.Equal("last callback", Last(ended), "Destroy"),
                    FeatureCheck.Equal("subject alive", subject.IsAlive, false),
                    FeatureCheck.Equal("subject script active", script != null && script.IsActive, false)));
                break;
        }
    }

    /// <summary>
    /// Null when 'events' starts Create, Enable, Start, has a FixedUpdate, and its first Update comes before its first
    /// LateUpdate.
    /// </summary>
    private static string? CheckBirth(List<string> events)
    {
        string start = string.Join(",", events.GetRange(0, Math.Min(3, events.Count)));
        int update = events.IndexOf("Update");
        int late = events.IndexOf("LateUpdate");
        return FeatureCheck.All(
            FeatureCheck.Equal("first callbacks", start, "Create,Enable,Start"),
            FeatureCheck.That(events.Contains("FixedUpdate"), "no FixedUpdate in " + string.Join(",", events)),
            FeatureCheck.That(update > 2, "no Update after Start in " + string.Join(",", events)),
            FeatureCheck.That(late > update, "no LateUpdate after the first Update in " + string.Join(",", events)));
    }

    /// <summary>
    /// The subject's script: the one frame 4 found, or after a hot reload dropped that reference, the one the living
    /// subject holds now (null once the subject is gone).
    /// </summary>
    private LifecycleProbe? SubjectScript()
    {
        if (_subjectScript == null && _subject.IsAlive)
        {
            _subjectScript = _subject.GetScript<LifecycleProbe>();
        }
        return _subjectScript;
    }

    /// <summary>
    /// A copy of the subject's callbacks so far (empty without a subject script).
    /// </summary>
    private List<string> Snapshot()
    {
        LifecycleProbe? script = SubjectScript();
        return script == null ? new List<string>() : new List<string>(script.Events);
    }

    private static int Count(List<string> events, string name)
    {
        int count = 0;
        foreach (string recorded in events)
        {
            if (recorded == name)
            {
                ++count;
            }
        }
        return count;
    }

    private static string Last(List<string> events)
    {
        return events.Count == 0 ? "" : events[events.Count - 1];
    }
}
