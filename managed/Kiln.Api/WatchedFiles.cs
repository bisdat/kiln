// SPDX-License-Identifier: MIT
using System.Collections.Concurrent;

namespace Kiln;

/// <summary>
/// Small settings files Kiln's services read while the world runs and follow when they are edited (chat.json,
/// network.json, replication.json, pet clearance files...): read off the tick thread when first asked for (or earlier,
/// <see cref="Watch"/>), then looked at off the tick about once a second and read again there when they change. The
/// tick thread never waits for the disk, not even for a file's first read. Any thread.
/// </summary>
/// <remarks>0.2.0-dev.32 (HTR, 2026-12-10): services stat'ed such files on the server tick (some at every use), and a disk
/// that answers in seconds held the hosted world. A user keeps the <see cref="Text"/> it parsed last and parses again when
/// <see cref="Get"/> returns another one (compare by reference). With <see cref="OffTickPoller.InlineForTests"/> every
/// <see cref="Get"/> looks at the file itself, as the services did before, so a test sees an edit at once.
/// 0.2.0-dev.32.36.1 (HTR, 2026-12-10, "awful"): the first ask for a file still read it on the asking thread, and the
/// first asks came on the server tick at a player's join (replication.json, network.json): on a disk that answers in
/// seconds one such read held the hosted world. The tick now gets <see cref="Text.Pending"/> (no file yet: its user keeps
/// its defaults) and the read runs on the pool at once; the services <see cref="Watch"/> their files when they start, so
/// the read is long done when a player joins.</remarks>
internal static class WatchedFiles
{
    /// <summary>What a file held at the last look: <see cref="Content"/> null when there was no file, or it could not be read
    /// (<see cref="Error"/>; read again at the next look).</summary>
    internal sealed record Text(string Path, (long Ticks, long Length) Stamp, string? Content, string? Error)
    {
        public bool Exists => Stamp.Length >= 0;

        /// <summary>Not looked at yet (asked first on the tick thread, or <see cref="Watch"/>ed): no file as far as its user
        /// knows, so it keeps its defaults or what it had; the off-tick read publishes the real <see cref="Text"/> soon.</summary>
        public bool Pending => Stamp == PendingStamp;
    }

    private static readonly (long, long) PendingStamp = (0, -3);

    private const int LookEveryMs = 1000;
    private static readonly ConcurrentDictionary<string, Text> Files = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<string, bool> StampsOnly = new(StringComparer.Ordinal);
    private static readonly Lazy<OffTickPoller> Poller = new(() => new OffTickPoller("kiln watched files", LookEveryMs, LookAll));

    /// <summary>Tests: how a file is read (the real one reads it).</summary>
    internal static Func<string, string> ReadText = File.ReadAllText;

    /// <summary>Tests: how a file is stat'ed (the real one asks the disk).</summary>
    internal static Func<string, (long, long)> StampOf = ConfigFile.DiskStamp;

    /// <summary>The file at <paramref name="path"/> as the last look found it. The first call for a path reads it on the
    /// caller's thread, once, unless that is the tick thread: the tick gets <see cref="Text.Pending"/> and the pool reads
    /// the file (<see cref="Watch"/>). Later calls return what the off-tick look keeps current. <paramref name="read"/> false (as the
    /// first call for the path says): only its stamp is kept, the caller reads a changed file itself (a large file).</summary>
    public static Text Get(string path, bool read = true)
    {
        if (!read) StampsOnly.TryAdd(path, true);
        if (OffTickPoller.InlineForTests) return Look(path);
        if (Files.TryGetValue(path, out var known)) return known;
        if (OnTickThread()) return Watch(path, read);  // never the disk on the tick: the pool reads it now
        _ = Poller.Value;  // the looks start with the first watched file
        return Look(path);
    }

    /// <summary>Starts following <paramref name="path"/> without waiting for the disk: its first read runs on the pool at
    /// once (a service calls this when it starts, so the file is read before the tick first asks). Returns what is known
    /// now, <see cref="Text.Pending"/> until that read is done. Any thread.</summary>
    public static Text Watch(string path, bool read = true)
    {
        if (!read) StampsOnly.TryAdd(path, true);
        if (Files.TryGetValue(path, out var known)) return known;
        var pending = Files.GetOrAdd(path, static p => new Text(p, PendingStamp, null, null));
        if (!pending.Pending) return pending;  // another thread's read got there first
        if (OffTickPoller.InlineForTests) return pending;  // tests: the next Get looks itself
        _ = Poller.Value;
        ThreadPool.UnsafeQueueUserWorkItem(static p => ReadPending(p), path, preferLocal: false);
        return pending;
    }

    // The pool: the first read of a watched file (the periodic look would get there within a second too).
    private static void ReadPending(string path)
    {
        try
        {
            if (Files.TryGetValue(path, out var t) && t.Pending) Look(path);
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            // the periodic look reads it again
        }
    }

    /// <summary>Whether the caller is the tick thread (tests replace it).</summary>
    internal static Func<bool> OnTickThread = IsTickThread;

    private static bool IsTickThread()
    {
        try
        {
            return Backend.Current.IsTickThread;
        }
        catch
        {
            return false;
        }
    }

    /// <summary>Tests: forgets every file (the next <see cref="Get"/> reads it again).</summary>
    internal static void ResetForTests()
    {
        Files.Clear();
        StampsOnly.Clear();
        ReadText = File.ReadAllText;
        StampOf = ConfigFile.DiskStamp;
        OnTickThread = IsTickThread;
    }

    private static void LookAll()
    {
        foreach (var path in Files.Keys) Look(path);
    }

    // Stats the file; reads it when its stamp changed (or the last read failed). Publishes a new Text only on a change.
    private static Text Look(string path)
    {
        var stamp = StampOf(path);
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
