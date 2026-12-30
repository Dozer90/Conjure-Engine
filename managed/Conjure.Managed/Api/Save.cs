using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text.Json;
using System.Threading;
using Conjure.Interop;
using Conjure.Runtime;

namespace Conjure;

/// <summary>
/// The game's settings and UTF-8 files. Calls from other threads return defaults or do nothing, with
/// one warning per Play. Play saves under the project, separately from the player's files.
/// Exported games with the same project name share a folder. A rename starts a new one.
/// Settings are read once and saved together. If two copies run at once, the last writer wins.
/// </summary>
public static class Save
{
    private const string Settings = "settings.json";
    private const string Damaged = "settings.damaged.json";
    private static readonly Dictionary<string, object> Values = new(StringComparer.Ordinal);
    private static readonly HashSet<string> Warnings = new(StringComparer.Ordinal);
    private static bool _loaded;
    private static bool _dirty;
    private static bool _damaged;
    private static double? _lastAttempt;
    private static int _threadWarning;

    internal static void BeginPlay()
    {
        EndPlay();
        Interlocked.Exchange(ref _threadWarning, 0);
    }

    internal static void EndPlay()
    {
        Values.Clear();
        Warnings.Clear();
        _loaded = false;
        _dirty = false;
        _damaged = false;
        _lastAttempt = null;
    }

    /// <summary>Whether a setting exists. For example, Save.Has("best").</summary>
    public static bool Has(string key) => Ready(key) && Values.ContainsKey(key);

    /// <summary>Forget a setting. Deleting an absent setting does nothing.</summary>
    public static void Delete(string key)
    {
        if (Ready(key) && Values.Remove(key))
        {
            _dirty = true;
        }
    }

    /// <summary>Read a switch, or the fallback if absent or of another type.</summary>
    public static bool GetBool(string key, bool fallback = false) => Get(key, fallback);

    /// <summary>
    /// Read an integer or a whole float in the int range. Missing keys, fractions, values outside that
    /// range, and other types return the fallback. For example, Save.GetInt("lives", 3).
    /// </summary>
    public static int GetInt(string key, int fallback = 0)
    {
        if (!Ready(key) || !Values.TryGetValue(key, out object? value))
        {
            return fallback;
        }
        // int.MaxValue rounds up to 2^31 as a float. Compare in double before the conversion.
        return value switch
        {
            int integer => integer,
            float number when number >= int.MinValue && (double)number <= int.MaxValue &&
                MathF.Truncate(number) == number => (int)number,
            _ => fallback
        };
    }

    /// <summary>
    /// Read a float or an integer converted to float. Large integers can round. Missing keys and
    /// other types return the fallback. For example, Save.GetFloat("volume", 1f).
    /// </summary>
    public static float GetFloat(string key, float fallback = 0f)
    {
        if (!Ready(key) || !Values.TryGetValue(key, out object? value))
        {
            return fallback;
        }
        return value switch
        {
            float number => number,
            int integer => integer,
            _ => fallback
        };
    }

    /// <summary>Read a string, or the fallback if absent or of another type.</summary>
    public static string GetString(string key, string fallback = "") => Get(key, fallback);

    /// <summary>Set a switch. Reads see the new value immediately. Disk writes are grouped at frame end.</summary>
    public static void Set(string key, bool value) => Put(key, value);

    /// <summary>Set a whole number. For example, Save.Set("best", score).</summary>
    public static void Set(string key, int value) => Put(key, value);

    /// <summary>Set a decimal number. NaN and infinity are ignored.</summary>
    public static void Set(string key, float value)
    {
        if (OnMainThread() && float.IsFinite(value))
        {
            Put(key, value);
        }
    }

    /// <summary>Set a string. Use Delete to remove a setting.</summary>
    public static void Set(string key, string value)
    {
        if (OnMainThread() && value != null)
        {
            Put(key, value);
        }
    }

    /// <summary>
    /// Write all pending settings now on the main thread. Returns true with an empty reason after the
    /// write succeeds or when nothing is pending. A failed initial read with no changes returns false.
    /// On failure, reason explains why. Pending changes stay in memory so you can call TryFlush again.
    /// Use this at a checkpoint, since the game waits for the write to finish.
    /// </summary>
    public static bool TryFlush(out string reason)
    {
        if (!OnMainThread())
        {
            reason = "Save settings on the main thread.";
            return false;
        }
        if (!_dirty)
        {
            reason = _damaged ? "Could not read settings.json. The file was left alone." : "";
            return !_damaged;
        }
        return WriteSettings(Time.UnscaledSeconds, out reason);
    }

    /// <summary>Read a UTF-8 file by name. For example, Save.ReadText("map.json", "{}").</summary>
    public static string ReadText(string name, string fallback = "")
    {
        if (!OnMainThread() || !SaveFiles.ValidName(name))
        {
            return fallback;
        }
        try
        {
            byte[]? data = SaveFiles.Read(SaveFiles.Location(name, text: true), SaveFiles.MaxTextBytes);
            string value = data == null ? fallback : SaveFiles.Utf8.GetString(data);
            Warnings.Remove("files/" + name);
            return value;
        }
        catch (Exception exception)
        {
            Warn("files/" + name, exception.Message);
            return fallback;
        }
    }

    /// <summary>
    /// Replace one UTF-8 file immediately, returning false on failure. Use a file name without a folder.
    /// For example, Save.WriteText("map.json", json). Files are limited to 8 MiB.
    /// </summary>
    public static bool WriteText(string name, string text)
    {
        if (!OnMainThread() || !SaveFiles.ValidName(name) || text == null)
        {
            return false;
        }
        try
        {
            if (SaveFiles.Utf8.GetByteCount(text) > SaveFiles.MaxTextBytes)
            {
                return false;
            }
            SaveFiles.Write(SaveFiles.Location(name, text: true), SaveFiles.Utf8.GetBytes(text));
            Warnings.Remove("files/" + name);
            return true;
        }
        catch (Exception exception)
        {
            Warn("files/" + name, exception.Message);
            return false;
        }
    }

    private static T Get<T>(string key, T fallback) =>
        Ready(key) && Values.TryGetValue(key, out object? value) && value is T typed ? typed : fallback;

    private static void Put<T>(string key, T value) where T : notnull
    {
        if (!Ready(key) || (Values.TryGetValue(key, out object? previous) && previous is T old &&
            EqualityComparer<T>.Default.Equals(old, value)))
        {
            return;
        }
        Values[key] = value;
        _dirty = true;
    }

    private static void Warn(string file, string message)
    {
        if (Warnings.Add(file))
        {
            NativeBridge.Log(LogLevel.Warn, $"Save: {file}: {message}");
        }
    }

    private static bool OnMainThread()
    {
        if (Environment.CurrentManagedThreadId == NativeBridge.MainThreadId)
        {
            return true;
        }
        if (Interlocked.Exchange(ref _threadWarning, 1) == 0)
        {
            NativeBridge.Log(LogLevel.Warn, "Save calls from outside the main thread are ignored.");
        }
        return false;
    }

    private static byte[]? ReadSettings()
    {
        // A short file lock at launch should not cost the player their settings.
        const int retries = 3;
        for (int attempt = 0; ; ++attempt)
        {
            try
            {
                return SaveFiles.Read(SaveFiles.Location(Settings), SaveFiles.MaxSettingsBytes);
            }
            catch (IOException) when (attempt < retries)
            {
                Thread.Sleep(3);
            }
        }
    }

    private static bool Ready(string key)
    {
        if (!OnMainThread() || string.IsNullOrEmpty(key))
        {
            return false;
        }
        if (_loaded)
        {
            return true;
        }
        _loaded = true;
        try
        {
            byte[]? data = ReadSettings();
            if (data != null)
            {
                try
                {
                    Load(data);
                }
                catch (InvalidOperationException exception)
                {
                    // System.Text.Json defers decoding string escapes until GetString or Name.
                    throw new JsonException("invalid setting", exception);
                }
            }
        }
        catch (JsonException)
        {
            Values.Clear();
            _damaged = true;
            _dirty = true;
            try
            {
                MoveDamaged();
                Warn(Damaged, "Damaged settings moved here. Using defaults.");
            }
            catch (Exception failure)
            {
                Warn(Settings, "Cannot set aside damaged settings yet. " + failure.Message);
            }
        }
        catch (Exception exception)
        {
            Values.Clear();
            // The file may be intact. Leave it alone until a real change needs saving.
            _damaged = true;
            Warn(Settings, "Could not read settings. Using defaults. " + exception.Message);
        }
        return true;
    }

    private static void Load(byte[] data)
    {
        using JsonDocument file = JsonDocument.Parse(data);
        if (file.RootElement.ValueKind != JsonValueKind.Object)
        {
            throw new JsonException();
        }
        foreach (JsonProperty member in file.RootElement.EnumerateObject())
        {
            JsonElement value = member.Value;
            object parsed = value.ValueKind switch
            {
                JsonValueKind.True or JsonValueKind.False => value.GetBoolean(),
                JsonValueKind.String => value.GetString()!,
                JsonValueKind.Number when value.TryGetInt32(out int integer) => integer,
                JsonValueKind.Number when value.TryGetSingle(out float number) && float.IsFinite(number) => number,
                _ => throw new JsonException()
            };
            if (member.Name.Length == 0 || !Values.TryAdd(member.Name, parsed))
            {
                throw new JsonException();
            }
        }
    }

    private static bool Missing(string path)
    {
        try
        {
            _ = File.GetAttributes(path);
            return false;
        }
        catch (Exception exception) when (exception is FileNotFoundException or DirectoryNotFoundException)
        {
            return true;
        }
    }

    private static void MoveDamaged()
    {
        string source = SaveFiles.Location(Settings);
        try
        {
            File.Move(source, SaveFiles.Location(Damaged), overwrite: true);
        }
        catch (IOException) when (Missing(source))
        {
            // Already moved outside the game. A missing destination alone must never authorize replacement.
        }
        _damaged = false;
    }

    internal static void Flush(bool force)
    {
        if (!_dirty)
        {
            return;
        }
        double now = Time.UnscaledSeconds;
        if (!force && _lastAttempt is double start && now >= start && now - start < 1)
        {
            return;
        }
        WriteSettings(now, out _);
    }

    private static bool WriteSettings(double now, out string reason)
    {
        _lastAttempt = now;
        try
        {
            if (_damaged)
            {
                MoveDamaged();
            }
            using MemoryStream stream = new();
            using (Utf8JsonWriter writer = new(stream))
            {
                writer.WriteStartObject();
                foreach ((string key, object value) in Values)
                {
                    writer.WritePropertyName(key);
                    switch (value)
                    {
                        case bool flag:
                            writer.WriteBooleanValue(flag);
                            break;
                        case int integer:
                            writer.WriteNumberValue(integer);
                            break;
                        case float number:
                            // Keep 1f distinct from 1 on the next load.
                            string token = number.ToString("R", CultureInfo.InvariantCulture);
                            writer.WriteRawValue(token.AsSpan().IndexOfAny('.', 'E', 'e') < 0 ? token + ".0" : token);
                            break;
                        case string text:
                            writer.WriteStringValue(text);
                            break;
                    }
                    if (writer.BytesCommitted + writer.BytesPending >= SaveFiles.MaxSettingsBytes)
                    {
                        throw new InvalidDataException("settings exceed 1 MiB");
                    }
                }
                writer.WriteEndObject();
            }
            SaveFiles.Write(SaveFiles.Location(Settings), stream.GetBuffer().AsSpan(0, (int)stream.Length));
            _dirty = false;
            Warnings.Remove(Settings);
            reason = "";
            return true;
        }
        catch (Exception exception)
        {
            Warn(Settings, exception.Message);
            reason = string.IsNullOrWhiteSpace(exception.Message)
                ? "Could not write settings.json."
                : exception.Message;
            return false;
        }
    }
}
