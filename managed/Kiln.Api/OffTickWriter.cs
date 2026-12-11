// SPDX-License-Identifier: MIT
using System.Text;

namespace Kiln;

/// <summary>
/// Writes small files Kiln makes during play (result files of the control and console folders, reports, exports) off the
/// tick thread: one pool worker at a time, each file through a <c>.tmp</c> and a rename, the newest text per path wins
/// (a text still waiting is replaced, not written twice). Any thread.
/// </summary>
/// <remarks>0.2.0-dev.32 (HTR, 2026-12-10): a write on the tick waits for the disk, and a disk that answers in seconds
/// (real-time scanning, renames taking 5.8 s for 2 KB on that machine) held the hosted world. With
/// <see cref="OffTickPoller.InlineForTests"/> the write runs at once on the caller's thread, so a test reads the file
/// right after the call.</remarks>
internal static class OffTickWriter
{
    private sealed record Item(string? Text, Action<Exception>? Failed, Action? Work = null);

    private static readonly object Lock = new();
    private static readonly Dictionary<string, Item> Waiting = new(StringComparer.Ordinal);
    private static readonly Queue<string> Order = new();
    private static bool _working;
    private static int _busy;

    /// <summary>Writes <paramref name="text"/> (UTF-8, no BOM) to <paramref name="path"/>, creating its folder, through
    /// <c>path.tmp</c>. <paramref name="failed"/> (any thread) hears an I/O failure; without it the failure is logged.</summary>
    public static void Write(string path, string text, Action<Exception>? failed = null)
    {
        if (OffTickPoller.InlineForTests)
        {
            WriteNow(path, new Item(text, failed));
            return;
        }
        lock (Lock)
        {
            if (!Waiting.ContainsKey(path)) Order.Enqueue(path);
            Waiting[path] = new Item(text, failed);
            if (_working) return;
            _working = true;
        }
        ThreadPool.UnsafeQueueUserWorkItem(static _ => Drain(), null);
    }

    /// <summary>Runs <paramref name="work"/> (file work that needs more than one write: a compare, a delete) on the same
    /// worker, after what waits before it; a work still waiting under the same <paramref name="key"/> is replaced. An
    /// exception it throws is logged.</summary>
    public static void Do(string key, Action work)
    {
        if (OffTickPoller.InlineForTests)
        {
            Run(key, new Item(null, null, work));
            return;
        }
        lock (Lock)
        {
            if (!Waiting.ContainsKey(key)) Order.Enqueue(key);
            Waiting[key] = new Item(null, null, work);
            if (_working) return;
            _working = true;
        }
        ThreadPool.UnsafeQueueUserWorkItem(static _ => Drain(), null);
    }

    /// <summary>Whether nothing waits or is being written (tests, a clean stop).</summary>
    public static bool Idle
    {
        get
        {
            lock (Lock) return !_working && Waiting.Count == 0 && Volatile.Read(ref _busy) == 0;
        }
    }

    /// <summary>Waits up to <paramref name="timeout"/> until every waiting file is written (tests; a stop that wants its files).</summary>
    public static bool WaitIdle(TimeSpan timeout)
    {
        var until = Environment.TickCount64 + (long)timeout.TotalMilliseconds;
        while (!Idle)
        {
            if (Environment.TickCount64 >= until) return false;
            Thread.Sleep(2);
        }
        return true;
    }

    private static void Drain()
    {
        while (true)
        {
            string path;
            Item item;
            lock (Lock)
            {
                if (Order.Count == 0)
                {
                    _working = false;
                    return;
                }
                path = Order.Dequeue();
                if (!Waiting.Remove(path, out item!)) continue;
                Interlocked.Increment(ref _busy);
            }
            try
            {
                Run(path, item);
            }
            finally
            {
                Interlocked.Decrement(ref _busy);
            }
        }
    }

    private static void Run(string key, Item item)
    {
        if (item.Work is null)
        {
            WriteNow(key, item);
            return;
        }
        try
        {
            item.Work();
        }
        catch (Exception e)
        {
            try { Backend.Current.Log(0, LogLevel.Warn, $"kiln: file work {key} failed: {e.Message}"); }
            catch { /* a log that throws never stops the writer */ }
        }
    }

    private static void WriteNow(string path, Item item)
    {
        var tmp = path + ".tmp";
        try
        {
            if (Path.GetDirectoryName(path) is { Length: > 0 } dir) Directory.CreateDirectory(dir);
            File.WriteAllText(tmp, item.Text!, new UTF8Encoding(false));
            File.Move(tmp, path, overwrite: true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            try { File.Delete(tmp); }
            catch (Exception x) when (x is IOException or UnauthorizedAccessException) { }
            try
            {
                if (item.Failed is { } failed) failed(e);
                else Backend.Current.Log(0, LogLevel.Warn, $"kiln: cannot write {path}: {e.Message}");
            }
            catch
            {
                // a listener or a log that throws never stops the writer
            }
        }
    }
}
