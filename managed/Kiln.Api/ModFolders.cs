// SPDX-License-Identifier: MIT
using System.Runtime.CompilerServices;

namespace Kiln;

/// <summary>
/// What the services ask about a loaded mod's folder again and again (does it have <c>blocks/</c>, <c>quests/</c>,
/// <c>mod-values/</c>?), asked of the disk once per load of the mod. Tick thread or any thread.
/// </summary>
/// <remarks>
/// 0.2.0-dev.32 (HTR, 2026-12-10, client 27234833: "kiln blocks data took 366 ms in Pre"): passes in the server's Pre
/// asked <c>Directory.Exists</c> for every loaded mod every few steps, and a mod without the folder was asked forever.
/// On a disk that answers slowly that held the hosted world. A load of a mod is its <see cref="ModInfo"/>: Kiln.Host
/// makes a new one for each load (a reload, an unload and a load), and every snapshot of a loaded mod carries it, so the
/// answers go with the load and a reload asks again. A folder added to a mod while it stays loaded counts from the
/// mod's next load (<c>kiln reload &lt;mod&gt;</c>), as its other files do.
/// </remarks>
internal static class ModFolders
{
    private sealed class Load
    {
        public readonly long Number = Interlocked.Increment(ref _loads);
        public readonly Dictionary<string, bool> Folders = new(StringComparer.Ordinal);
    }

    private static long _loads;
    private static readonly ConditionalWeakTable<ModInfo, Load> Loads = new();

    /// <summary>Tests: how a folder is asked about (the real one asks the disk).</summary>
    internal static Func<string, bool> DirectoryExists = Directory.Exists;

    /// <summary>Whether the loaded mod <paramref name="m"/> has the folder <paramref name="folder"/> in its content (asked
    /// once per load). A mod that is not loaded, or has no folder, is asked of the disk each time (nothing to key it to).</summary>
    public static bool Has(ModEntry m, string folder)
    {
        if (m.Directory.Length == 0) return false;
        if (!m.IsLoaded || m.Info is not { } info) return Ask(m.Directory, folder);
        var load = Loads.GetValue(info, static _ => new Load());
        lock (load.Folders)
        {
            if (load.Folders.TryGetValue(folder, out var has)) return has;
        }
        var asked = Ask(m.Directory, folder);  // outside the lock: another thread asking about another folder never waits for this
        lock (load.Folders) load.Folders[folder] = asked;
        return asked;
    }

    /// <summary>A number for the loaded mod's current load: another load (a reload) gives another number; 0 when it is not
    /// loaded. What a signature over the mod list can follow instead of a file's stamp.</summary>
    public static long LoadNumber(ModEntry m) =>
        m.IsLoaded && m.Info is { } info ? Loads.GetValue(info, static _ => new Load()).Number : 0;

    private static bool Ask(string directory, string folder)
    {
        try
        {
            return DirectoryExists(Path.Combine(ModFiles.ContentDirectory(directory), folder));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            return false;
        }
    }
}
