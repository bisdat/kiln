// SPDX-License-Identifier: MIT
// Mod attribute bonuses on items (since 0.2.0-dev.32.37, lane modattr-equip). A mod attribute's bonus is data on the item,
// as the game's own config bonuses are: the items registry gives it to any item (the game's and mods') as the item's
// `configs` key of the attribute's id (EquipBonusRegistry: item.Bonus(EquipBonus.Of(attr), value)), a gear block as its
// Bonus (Kiln.Blocks, under its mod's owner). kiln.combat.modattr sums them per item and, every step, gives each player
// the sum of the items the game's equipment program runs for (the 11 equipment impact slots), exactly while it runs them:
// native/services/combat/modattr_equip.h, evidence /dev32/out/modattr-equip/RE.md.
// This file: the blocks' side of the table (queued from any thread, applied on the tick), the reads (Attributes.ItemBonuses,
// Attributes.BonusItems), and a joined client's copy of its server's table (ModAttributeRelay message 2), which its tooltips
// read: a joined client shows the server's bonuses, never its own registry's.
using System.Collections.Concurrent;

namespace Kiln;

/// <summary>One mod attribute bonus an item carries: the attribute (or one of its slots) and the amount added while the item
/// is active (in hand, worn, or the ammunition the weapon in hand takes). Since 0.2.0-dev.32.37.</summary>
public readonly record struct ModAttributeBonus
{
    internal ModAttributeBonus(AttributeId attribute, double value)
    {
        Attribute = attribute;
        Value = value;
    }

    /// <summary>The attribute id: a mod attribute's own id (its value: adds to the Adder) or one of its slots' (<see cref="ModAttribute.IdOf"/>).</summary>
    public AttributeId Attribute { get; }

    /// <summary>The amount, in the attribute's units (0.15 is 0.15 on the value: "15%" for a Percent attribute).</summary>
    public double Value { get; }

    /// <summary>The attribute's name as players see it ("Spell Echo", "Spell Echo (Base)" for a slot); never null (an id no
    /// loaded mod defines is named by its id).</summary>
    public string DisplayName => Attribute.DisplayName;

    /// <summary>The mod attribute, or null when no loaded mod defines this id.</summary>
    public ModAttribute? ModAttribute => Attributes.FindMod(Attribute);

    /// <summary>The slot the amount goes to: <see cref="ModAttributeSlot.Value"/> (the Adder) for the attribute's own id.</summary>
    public ModAttributeSlot Slot => ModAttributeRegistry.ById(Attribute.Value)?.Slot ?? ModAttributeSlot.Value;

    /// <summary>The bonus as an item's tooltip line says it: "+15% Spell Echo" (an attribute whose format is a share or a percent),
    /// "+3 Rage" (in its own format otherwise), "+20% Rage (base)" for the Multiplier slot, the attribute's name for its Base slot. An id
    /// no loaded mod defines shows its number and its id's name. Never null.</summary>
    public string Text
    {
        get
        {
            var inv = System.Globalization.CultureInfo.InvariantCulture;
            var a = ModAttribute;
            var name = a?.DisplayName ?? DisplayName;
            if (a is not null && Slot == ModAttributeSlot.Multiplier)
                return $"{(Value >= 0 ? "+" : "")}{Math.Round(Value * 100, 2).ToString("0.##", inv)}% {name} (base)";
            var shown = a is null ? Value.ToString("0.##", inv) : a.Format switch
            {
                AttributeFormat.Percent or AttributeFormat.Share or AttributeFormat.Multiplier => Math.Round(Value * 100, 2).ToString("0.##", inv) + "%",
                _ => a.DisplayValue(Value),
            };
            if (Value >= 0 && !shown.StartsWith('+')) shown = "+" + shown;
            return $"{shown} {name}";
        }
    }

    /// <inheritdoc/>
    public override string ToString() => Text;
}

public static partial class Attributes
{
    /// <summary>The mod attribute bonuses <paramref name="item"/> carries (the items registry's and gear blocks', summed per
    /// attribute), in attribute id order; empty when it carries none. On a dedicated server or a host: what Kiln applies. On a
    /// joined client: what its server applies (the server sends its table; the client's own registry is not used), which is
    /// what the item's tooltip shows. Any thread. Since 0.2.0-dev.32.37.</summary>
    public static IReadOnlyList<ModAttributeBonus> ItemBonuses(ItemId item) => ModAttributeItems.Of(item.Value);

    /// <summary>The items whose mod attribute bonuses count for <paramref name="entity"/> now: the game's 11 equipment impact
    /// slots in order (the item in hand, the shield, head, chest, arms, legs, feet, two rings, the arrows and the spell the
    /// weapon in hand takes), <c>default</c> for an empty one, as Kiln last applied them (once per step). The game decides
    /// what is there: a broken item, one a two-handed weapon disables (the shield), ammunition without its weapon in hand,
    /// a backpack, a glider or a cosmetic slot are not. Empty on a joined client and for an entity Kiln has not looked at.
    /// Any thread. Since 0.2.0-dev.32.37.</summary>
    public static IReadOnlyList<ItemId> BonusItems(EntityId entity) => ModAttributeItems.Active(entity);
}

/// <summary>The item bonus table's managed side (see the file header).</summary>
internal static unsafe class ModAttributeItems
{
    private static readonly object Lock = new();
    private static readonly List<(ulong Owner, uint Item, uint Attribute, double Value, bool Clear)> Queued = new();  // Lock
    private static IDisposable? _tick;
    private static int _refusals;

    /// <summary>The kiln.combat.modattr table with its item bonus functions, or null. Tests replace it.</summary>
    internal static Func<nint> Table = static () => (nint)ModAttributeNative.Items;

    /// <summary>True on a joined client (tests replace it).</summary>
    internal static Func<bool> IsJoinedClient = static () => ModAttributeRegistry.IsJoinedClient();

    // ---- a mod's bonuses (Kiln.Blocks: a gear block's Bonus with EquipBonus.Of) ----

    /// <summary>The owner's bonus of <paramref name="attribute"/> on <paramref name="item"/> becomes <paramref name="value"/> (0
    /// removes it). Any thread: applied on the next tick (kiln.combat's table is the tick's).</summary>
    internal static void Set(ulong owner, uint item, uint attribute, double value)
    {
        if (owner == 0) throw new ArgumentException("a mod's bonus has its mod's owner", nameof(owner));
        if (item == 0 || attribute == 0) throw new ArgumentException("no item or no attribute");
        if (!double.IsFinite(value)) throw new ArgumentException($"{value} is no number", nameof(value));
        Enqueue((owner, item, attribute, value, false));
    }

    /// <summary>Every bonus of the owner goes (its mod unloads or reloads its blocks). Any thread: on the next tick.</summary>
    internal static void Clear(ulong owner) => Enqueue((owner, 0, 0, 0, true));

    private static void Enqueue((ulong, uint, uint, double, bool) x)
    {
        lock (Lock)
        {
            Queued.Add(x);
            _tick ??= ServiceTick.Add("kiln mod attribute items", static (in TickInfo _) => Pump());
        }
        if (OnTickThread()) Pump();
    }

    private static bool OnTickThread()
    {
        try
        {
            return Game.IsTickThread;
        }
        catch (Exception)
        {
            return false;
        }
    }

    /// <summary>Tick: the queued bonuses to kiln.combat (kept queued while its table is not there yet).</summary>
    internal static void Pump()
    {
        var t = (ModAttributeNative.Table*)Table();
        if (t == null) return;
        (ulong Owner, uint Item, uint Attribute, double Value, bool Clear)[] todo;
        lock (Lock)
        {
            if (Queued.Count == 0) return;
            todo = Queued.ToArray();
            Queued.Clear();
        }
        for (var i = 0; i < todo.Length; i++)
        {
            var (owner, item, attribute, value, clear) = todo[i];
            var rc = clear ? t->ClearItemBonuses(owner) : t->SetItemBonus(owner, item, attribute, value);
            if (rc == ModAttributeNative.ErrWrongThread)
            {
                lock (Lock) Queued.InsertRange(0, todo[i..]);
                return;
            }
            // a mod that unloaded meanwhile (its owner revoked: kiln.combat took its bonuses back) gives no more: no warning
            if (rc != ModAttributeNative.Ok && rc != ModAttributeNative.ErrRevoked && Interlocked.Increment(ref _refusals) <= 5)
                ModAttributeLog.Warn(rc == ModAttributeNative.ErrBufferTooSmall
                    ? $"item 0x{item:x8}: kiln.combat's item bonus table is full; the bonus of 0x{attribute:x8} is not given"
                    : $"item 0x{item:x8}: kiln.combat refused the bonus of 0x{attribute:x8} ({rc})");
        }
    }

    // ---- reads (any thread) ----

    /// <summary>The bonuses of an item: the native table's (server, host) or the server's copy (joined client).</summary>
    internal static IReadOnlyList<ModAttributeBonus> Of(uint item)
    {
        if (item == 0) return [];
        if (IsJoinedClient())
            return Remote.TryGetValue(item, out var r) ? Array.ConvertAll(r, x => new ModAttributeBonus(new AttributeId(x.Attribute), x.Value)) : [];
        var t = (ModAttributeNative.Table*)Table();
        if (t == null) return [];
        const int Stack = 32;
        var buf = stackalloc ModAttributeNative.ItemBonus[Stack];
        var n = t->ItemBonuses(item, buf, Stack, null);
        if (n == 0) return [];
        if (n > Stack)
        {
            var big = new ModAttributeNative.ItemBonus[n];
            fixed (ModAttributeNative.ItemBonus* p = big) n = Math.Min(n, t->ItemBonuses(item, p, (uint)big.Length, null));
            var list = new ModAttributeBonus[Math.Min(n, (uint)big.Length)];
            for (var i = 0; i < list.Length; i++) list[i] = new ModAttributeBonus(new AttributeId(big[i].Attribute), big[i].Value);
            return list;
        }
        var res = new ModAttributeBonus[n];
        for (var i = 0; i < n; i++) res[i] = new ModAttributeBonus(new AttributeId(buf[i].Attribute), buf[i].Value);
        return res;
    }

    /// <summary>Every bonus of every item and the table's generation (server, host): what the relay sends.</summary>
    internal static ((uint Item, uint Attribute, float Value)[] Bonuses, ulong Generation) All()
    {
        var t = (ModAttributeNative.Table*)Table();
        if (t == null) return ([], 0);
        ulong gen;
        var n = t->ItemBonuses(0, null, 0, &gen);
        if (n == 0) return ([], gen);
        var buf = new ModAttributeNative.ItemBonus[Math.Min(n + 64, (uint)ModAttributeRelay.MaxItemBonuses)];
        fixed (ModAttributeNative.ItemBonus* p = buf) n = t->ItemBonuses(0, p, (uint)buf.Length, &gen);
        var res = new (uint, uint, float)[Math.Min(n, (uint)buf.Length)];
        for (var i = 0; i < res.Length; i++) res[i] = (buf[i].Item, buf[i].Attribute, (float)buf[i].Value);
        return (res, gen);
    }

    /// <summary>The table's generation (server, host; 0 without the table).</summary>
    internal static ulong Generation()
    {
        var t = (ModAttributeNative.Table*)Table();
        if (t == null) return 0;
        ulong gen;
        t->ItemBonuses(0, null, 0, &gen);
        return gen;
    }

    /// <summary>The active items of an entity as the applier last set them (server, host).</summary>
    internal static IReadOnlyList<ItemId> Active(EntityId entity)
    {
        if (IsJoinedClient()) return [];
        var t = (ModAttributeNative.Table*)Table();
        if (t == null) return [];
        var e = new ModAttributeNative.Equipped { Size = (uint)sizeof(ModAttributeNative.Equipped) };
        if (t->GetEquipped(entity.Value, &e) != ModAttributeNative.Ok) return [];
        var res = new ItemId[ModAttributeNative.Slots];
        for (var i = 0; i < res.Length; i++) res[i] = new ItemId(e.Items[i]);
        return res;
    }

    /// <summary>The applier's state (diagnostics), or null without the table.</summary>
    internal static ModAttributeNative.EquipStatus? Status()
    {
        var t = (ModAttributeNative.Table*)Table();
        if (t == null || t->GetEquipStatus == null) return null;
        var s = new ModAttributeNative.EquipStatus { Size = (uint)sizeof(ModAttributeNative.EquipStatus) };
        return t->GetEquipStatus(&s) == ModAttributeNative.Ok ? s : null;
    }

    // ---- a joined client's copy of its server's table ----

    /// <summary>item -> its bonuses, as the server sent them (joined client).</summary>
    internal static readonly ConcurrentDictionary<uint, (uint Attribute, float Value)[]> Remote = new();
    private static ulong _remoteGen, _pendingGen;
    private static (uint Item, uint Attribute, float Value)[]? _pending;
    private static int _pendingFilled;

    /// <summary>The generation of the copy (joined client; 0 before the first table).</summary>
    internal static ulong RemoteGeneration => Interlocked.Read(ref _remoteGen);

    /// <summary>Joined client (the network's thread): one part of the server's table of generation <paramref name="gen"/>
    /// (<paramref name="total"/> bonuses, this part from <paramref name="first"/>). The whole table replaces the copy once every
    /// part of one generation is there; a part of another generation starts over.</summary>
    internal static void ApplyRemote(ulong gen, uint total, uint first, ReadOnlySpan<(uint Item, uint Attribute, float Value)> part)
    {
        if (total > ModAttributeRelay.MaxItemBonuses || first > total || part.Length > total - first) return;
        Dictionary<uint, List<(uint, float)>>? done = null;
        lock (Lock)
        {
            if (_pending is null || _pendingGen != gen || _pending.Length != total)
            {
                _pending = new (uint, uint, float)[total];
                _pendingGen = gen;
                _pendingFilled = 0;
            }
            part.CopyTo(_pending.AsSpan((int)first));
            _pendingFilled += part.Length;
            if (_pendingFilled < total) return;
            done = new();
            foreach (var (item, attr, value) in _pending)
            {
                if (item == 0 || attr == 0) continue;
                if (!done.TryGetValue(item, out var l)) done[item] = l = new();
                l.Add((attr, value));
            }
            _pending = null;
        }
        Remote.Clear();
        foreach (var (item, l) in done) Remote[item] = l.ToArray();
        Interlocked.Exchange(ref _remoteGen, gen == 0 ? 1 : gen);
    }

    /// <summary>The client left its server: its table goes.</summary>
    internal static void ForgetRemote()
    {
        Remote.Clear();
        lock (Lock)
        {
            _pending = null;
            _pendingFilled = 0;
        }
        Interlocked.Exchange(ref _remoteGen, 0);
    }

    /// <summary>Tests only.</summary>
    internal static void ResetForTests()
    {
        lock (Lock)
        {
            Queued.Clear();
            _tick?.Dispose();
            _tick = null;
        }
        ForgetRemote();
        _refusals = 0;
        Table = static () => (nint)ModAttributeNative.Items;
        IsJoinedClient = static () => ModAttributeRegistry.IsJoinedClient();
    }
}
