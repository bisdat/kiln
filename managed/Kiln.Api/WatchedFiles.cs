// SPDX-License-Identifier: MIT
using System.Collections.Concurrent;

namespace Kiln;

/// <summary>
/// Small settings files Kiln's services read while the world runs and follow when they are edited (chat.json,
/// network.json, replication.json, pet clearance files...): read once when first asked for, then looked at off the
/// tick thread about once a second and read again there when they change. Asking for one never waits for the disk
/// after its first read. Any thread.
/// </summary>
/// <remarks>0.2.0-dev.32 (HTR, 2026-12-10): services stat'ed such files on the server tick (some at every use), and a disk
/// that answers in seconds held the hosted world. A user keeps the <see cref="Text"/> it parsed last and parses again when
/// <see cref="Get"/> returns another one (compare by reference). With <see cref="OffTickPoller.InlineForTests"/> every
/// <see cref="Get"/> looks at the file itself, as the services did before, so a test sees an edit at once.</remarks>
internal static class WatchedFiles
{
    /// <summary>What a file held at the last look: <see cref="Content"/> null when there was no file, or it could not be read
    /// (<see cref="Error"/>; read again at the next look).</summary>
    internal sealed record Text(string Path, (long Ticks, long Length) Stamp, string? Content, string? Error)
    {
        public bool Exists => Stamp.Length >= 0;
    }

    private const int LookEveryMs = 1000;
    private static readonly ConcurrentDictionary<string, Text> Files = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<string, bool> StampsOnly = new(StringComparer.Ordinal);
    private static readonly Lazy<OffTickPoller> Poller = new(() => new OffTickPoller("kiln watched files", LookEveryMs, LookAll));

    /// <summary>Tests: how a file is read (the real one reads it).</summary>
    internal static Func<string, string> ReadText = File.ReadAllText;

    /// <summary>The file at <paramref name="path"/> as the last look found it. The first call for a path reads it on the
    /// caller's thread, once; later calls return what the off-tick look keeps current. <paramref name="read"/> false (as the
    /// first call for the path says): only its stamp is kept, the caller reads a changed file itself (a large file).</summary>
    public static Text Get(string path, bool read = true)
    {
        if (!read) StampsOnly.TryAdd(path, true);
        if (OffTickPoller.InlineForTests) return Look(path);
        if (Files.TryGetValue(path, out var known)) return known;
        _ = Poller.Value;  // the looks start with the first watched file
        return Look(path);
    }

    /// <summary>Tests: forgets every file (the next <see cref="Get"/> reads it again).</summary>
    internal static void ResetForTests()
    {
        Files.Clear();
        StampsOnly.Clear();
        ReadText = File.ReadAllText;
    }

    private static void LookAll()
    {
        foreach (var path in Files.Keys) Look(path);
    }

    // Stats the file; reads it when its stamp changed (or the last read failed). Publishes a new Text only on a change.
    private static Text Look(string path)
    {
        var stamp = ConfigFile.DiskStamp(path);
        if (Files.TryGetValue(path, out var known) && known.Stamp == stamp && known.Error is null) return known;
        Text next;
        if (stamp.Item2 < 0 || StampsOnly.ContainsKey(path)) next = new Text(path, stamp, null, null);
        else
        {
            try
            {
                next = new Text(path, stamp, ReadText(path), null);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                next = new Text(path, stamp, null, e.Message);
            }
        }
        // an error that repeats is the same Text (no new parse, no new warning at every look)
        if (known is not null && next.Error is not null && known.Error == next.Error && known.Stamp == next.Stamp) return known;
        Files[path] = next;
        return next;
    }
}
