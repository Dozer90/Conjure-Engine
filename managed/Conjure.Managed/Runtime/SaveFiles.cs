using System;
using System.IO;
using System.Text;
using Conjure.Interop;

namespace Conjure.Runtime;

// The native side supplies the trusted project or per-user prefix and the two components below
// it. Resolve one link at a time, including links in a target's parents, and use the checked
// spelling for I/O. As with project files, this cannot lock out an external rename during I/O.
internal static class SaveFiles
{
    internal const int MaxSettingsBytes = 1024 * 1024;
    internal const int MaxTextBytes = 8 * 1024 * 1024;
    internal static readonly UTF8Encoding Utf8 = new(false, true);

    private static unsafe string DirectoryName()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SaveGetDirectory, NativeFunction.SaveGetDirectory);
        string path = Utf8Marshal.ReadNeeded(0, static (int _, byte* buffer, int capacity) =>
            NativeBridge.Api->SaveGetDirectory(buffer, capacity), out int status);
        if (status <= 0 || !Path.IsPathFullyQualified(path))
        {
            throw new IOException("the game has no save directory");
        }
        return Path.GetFullPath(path);
    }

    private static string Resolve(string path, int remaining = 32)
    {
        if (remaining == 0)
        {
            throw new IOException("too many links in the save path");
        }
        string current = Path.GetPathRoot(path) ?? throw new IOException("invalid save path");
        foreach (string part in path[current.Length..].Split(Path.DirectorySeparatorChar,
            StringSplitOptions.RemoveEmptyEntries))
        {
            string next = Path.Combine(current, part);
            FileSystemInfo entry = Directory.Exists(next) ? new DirectoryInfo(next) : new FileInfo(next);
            string? target = entry.LinkTarget;
            if (target == null)
            {
                current = next;
                continue;
            }
            current = Resolve(Path.GetFullPath(target, current), remaining - 1);
        }
        return current;
    }

    private static string Below(string parent, string name)
    {
        string path = Resolve(Path.Combine(parent, name));
        string relative = Path.GetRelativePath(parent, path);
        if (Path.IsPathRooted(relative) || relative is "." or ".." ||
            relative.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal))
        {
            throw new IOException("a link leads outside the save folder");
        }
        return path;
    }

    internal static string Location(string name, bool text = false)
    {
        string path = DirectoryName();
        string parent = Path.GetDirectoryName(path)!;
        string trusted = Resolve(Path.GetDirectoryName(parent)!);
        string games = Below(trusted, Path.GetFileName(parent));
        string root = Below(games, Path.GetFileName(path));
        return Below(text ? Below(root, "files") : root, name);
    }

    internal static bool ValidName(string name)
    {
        if (string.IsNullOrEmpty(name) || name.Length > 128 || name[^1] is '.' or ' ' ||
            name.AsSpan().IndexOfAny("/\\:*?\"<>|") >= 0)
        {
            return false;
        }
        foreach (char c in name)
        {
            if (char.IsControl(c))
            {
                return false;
            }
        }
        string stem = name.Split('.', 2)[0].TrimEnd().ToUpperInvariant();
        if (stem is "CON" or "AUX" or "NUL" or "PRN" or "CONIN$" or "CONOUT$")
        {
            return false;
        }
        return !(stem.Length == 4 && (stem[..3] is "COM" or "LPT") && "123456789¹²³".Contains(stem[3]));
    }

    internal static byte[]? Read(string path, int limit)
    {
        try
        {
            using FileStream stream = File.OpenRead(path);
            long length = stream.Length;
            if (length > limit)
            {
                throw new InvalidDataException("save file is too large");
            }
            byte[] data = new byte[(int)length];
            stream.ReadExactly(data);
            return data;
        }
        catch (FileNotFoundException)
        {
            return null;
        }
        catch (DirectoryNotFoundException)
        {
            return null;
        }
    }

    internal static void Write(string path, ReadOnlySpan<byte> bytes)
    {
        string parent = Path.GetDirectoryName(path)!;
        Directory.CreateDirectory(parent);
        string temporary = Path.Combine(parent, Path.GetRandomFileName());
        bool owned = false;
        try
        {
            using (FileStream stream = File.Open(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                owned = true;
                stream.Write(bytes);
                stream.Flush(flushToDisk: true);
            }
            File.Move(temporary, path, overwrite: true);
            owned = false;
        }
        finally
        {
            if (owned)
            {
                File.Delete(temporary);
            }
        }
    }
}
