// SPDX-License-Identifier: MIT
// ProjectileBlock.Count and Spread (since 0.2.0-dev.32.37): a shot the game fires (a staff spell, a wand attack, an arrow) fans out into
// several. The game rolls each spawn event's count; Kiln.Combat's OnRelease (attr-custom) lets handlers change it. Kiln.Blocks keeps one
// handler, its own (installed from its service tick, so no mod owns it), and a table of the counts blocks asked for, by the mod that asked: a
// reload or an unload forgets the mod's (ModBlocks.Reset), and its commit sets them again. The handler runs first of all OnRelease handlers
// (Priority): a block's count is the shot's base, and a mod's own handler (e.Count += 2) adds to it whenever that handler was added.
namespace Kiln;

internal static class Volleys
{
    /// <summary>The most one shot fires: the game's spawn event holds 255 (<c>ReleaseEvent.MaxCount</c>).</summary>
    internal const int MaxCount = ReleaseEvent.MaxCount;
    /// <summary>The handler's <see cref="Combat.OnRelease"/> priority: before every other handler, whatever order they were added in.</summary>
    internal const int Priority = int.MaxValue;

    private static readonly object Gate = new();
    // copy-on-write: the handler reads it on the game's sequence worker thread
    private static Dictionary<(uint Item, uint Sequence), (string Mod, int Count, float Spread)> _table = new();
    private static IDisposable? _tick, _release;
    private static bool _failed;

    /// <summary>A shot's count, by the shot's item (a spell, an arrow; sequence 0) or by its sequence (a wand attack's own; item 0), for the mod
    /// whose block it is. A count of 1 is the game's own shot: nothing to keep (a spread has no extra ones to turn).</summary>
    public static void Set(string mod, uint item, uint sequence, int count, float spread)
    {
        lock (Gate)
        {
            var next = new Dictionary<(uint, uint), (string, int, float)>(_table);
            if (count == 1) next.Remove((item, sequence));
            else next[(item, sequence)] = (mod, count, spread);
            Volatile.Write(ref _table, next);
            if (_release == null && !_failed) _tick ??= BlocksBridge.AddTick("kiln blocks volleys", _ => Install());
        }
    }

    /// <summary>What a shot of this item from this sequence fires: the item's count, else the sequence's. Null: the game's own.</summary>
    internal static (int Count, float Spread)? Find(uint item, uint sequence)
    {
        var t = Volatile.Read(ref _table);
        return t.TryGetValue((item, 0), out var v) || t.TryGetValue((0, sequence), out v) ? (v.Count, v.Spread) : null;
    }

    /// <summary>Forgets the mod's counts: it is reloading (its commit sets them again) or unloading.</summary>
    internal static void Forget(string mod)
    {
        lock (Gate)
        {
            if (!_table.Values.Any(v => v.Mod == mod)) return;
            Volatile.Write(ref _table, _table.Where(kv => kv.Value.Mod != mod).ToDictionary(kv => kv.Key, kv => kv.Value));
        }
    }

    private static void Install()
    {
        lock (Gate)
        {
            _tick?.Dispose();
            _tick = null;
            if (_release != null || _failed) return;
            try { _release = Combat.OnRelease(OnRelease, Priority); }
            catch (Exception e)
            {
                _failed = true;
                BlocksBridge.Log(LogLevel.Warn, $"blocks: a projectile's count needs Combat.OnRelease, which is off here: shots fire as the game's own ({e.Message})");
            }
        }
    }

    // the shot's own projectile only: a skill's extra event (Multi Shot) keeps the game's
    internal static void OnRelease(ref ReleaseEvent e)
    {
        if (!e.IsOwnProjectile || e.IsSkillGated) return;
        if (Find(e.ShotItem.Value, e.SequenceId) is not { } v) return;
        // Count is per projectile the game fires: a wand attack's Multishot (its spawn event's own count) times Count; 1 for every other shot
        e.Count = Math.Min(ReleaseEvent.MaxCount, e.GameCount * v.Count);
        e.Spread = v.Spread;
    }

    /// <summary>For tests: forget every count.</summary>
    internal static void Clear()
    {
        lock (Gate) Volatile.Write(ref _table, new());
    }
}
