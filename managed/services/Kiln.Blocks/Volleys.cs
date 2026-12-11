// SPDX-License-Identifier: MIT
// ProjectileBlock.Count and Spread (since 0.2.0-dev.32.37): a shot the game fires (a staff spell, a wand attack, an arrow) fans out into
// several. The game rolls each spawn event's count; Kiln.Combat's OnRelease (attr-custom) lets one handler set it. Kiln.Blocks keeps one
// handler, its own (installed from its service tick, so no mod owns it), and a table of the counts blocks asked for.
namespace Kiln;

internal static class Volleys
{
    /// <summary>The most one shot fires: the game's spawn event holds 255 (<c>ReleaseEvent.MaxCount</c>).</summary>
    internal const int MaxCount = ReleaseEvent.MaxCount;

    private static readonly object Gate = new();
    // copy-on-write: the handler reads it on the game's sequence worker thread
    private static Dictionary<(uint Item, uint Sequence), (int Count, float Spread)> _table = new();
    private static IDisposable? _tick, _release;
    private static bool _failed;

    /// <summary>A shot's count, by the shot's item (a spell, an arrow; sequence 0) or by its sequence (a wand attack's own; item 0).</summary>
    public static void Set(uint item, uint sequence, int count, float spread)
    {
        lock (Gate)
        {
            var next = new Dictionary<(uint, uint), (int, float)>(_table);
            if (count == 1 && spread == ReleaseEvent.DefaultSpread) next.Remove((item, sequence));
            else next[(item, sequence)] = (count, spread);
            Volatile.Write(ref _table, next);
            if (_release == null && !_failed) _tick ??= BlocksBridge.AddTick("kiln blocks volleys", _ => Install());
        }
    }

    /// <summary>What a shot of this item from this sequence fires: the item's count, else the sequence's. Null: the game's own.</summary>
    internal static (int Count, float Spread)? Find(uint item, uint sequence)
    {
        var t = Volatile.Read(ref _table);
        return t.TryGetValue((item, 0), out var v) || t.TryGetValue((0, sequence), out v) ? v : null;
    }

    private static void Install()
    {
        lock (Gate)
        {
            _tick?.Dispose();
            _tick = null;
            if (_release != null || _failed) return;
            try { _release = Combat.OnRelease(OnRelease); }
            catch (Exception e)
            {
                _failed = true;
                BlocksBridge.Log(LogLevel.Warn, $"blocks: a projectile's count needs Combat.OnRelease, which is off here: shots fire as the game's own ({e.Message})");
            }
        }
    }

    // the shot's own projectile only: a skill's extra event (Multi Shot) keeps the game's
    private static void OnRelease(ref ReleaseEvent e)
    {
        if (!e.IsOwnProjectile || e.IsSkillGated) return;
        if (Find(e.ShotItem.Value, e.SequenceId) is not { } v) return;
        e.Count = v.Count;
        e.Spread = v.Spread;
    }

    /// <summary>For tests: forget every count.</summary>
    internal static void Clear()
    {
        lock (Gate) Volatile.Write(ref _table, new());
    }
}
