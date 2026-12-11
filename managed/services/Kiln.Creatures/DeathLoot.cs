// SPDX-License-Identifier: MIT
// CreatureRef.Loot.Level, .Node and .Tier (kiln#244, since 0.2.0-dev.32.37): what a creature's death loot fills with. The game
// gives a death container the creature's level and the area's loot node (its tier); a layer here is put on each container the
// creature drops when kiln.combat reports it (EntityDropsEvent, before a player opens it: docs/re/content.md 8.4c).
// Layers are per mod: the newest set value of a field wins; Reset and unloading drop a mod's.
namespace Kiln;

internal static class DeathLoot
{
    private sealed class Layer
    {
        public int? Level;
        public long LevelSeq;
        public uint? Node;
        public long NodeSeq;
        public int? Tier;
        public long TierSeq;
        public bool IsEmpty => Level is null && Node is null && Tier is null;
    }

    // The layers of one creature, and which entity they were set on: an id the game gives a new entity after the creature
    // went (it despawned, or its corpse did) is not the creature's.
    private sealed class Entry(Ident id)
    {
        public Ident Id = id;  // serial 0: not known when the layer was set (taken from the first check that knows it)
        public readonly Dictionary<ulong, Layer> Layers = new();

        public long GoneSince;  // when nothing had the id any more (its corpse went), 0 while it is there

        /// <summary>The id is still this creature's (adopting the serial when it was not known yet). An id nothing has is
        /// still the creature's: its corpse may go before its loot is reported (lab, kiln#244).</summary>
        public bool Is(Ident? now)
        {
            if (now is not { } n) return true;
            if (Id.Serial == 0 || n.Serial == 0)
            {
                if (Id.Serial == 0) Id = n;
                return true;
            }
            return n == Id;
        }
    }

    /// <summary>Who an entity id is now: its spawn serial (<see cref="EntityRef"/>); null when nothing has the id.</summary>
    internal readonly record struct Ident(ulong Serial);

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, Entry> ByEntity = new();
    private static long _seq;
    private static EventSubscription? _drops;

    /// <summary>Who has the id now (tests replace it; the entity's spawn serial otherwise, or 0 where no service gives
    /// serials: then only that the id exists).</summary>
    internal static Func<EntityId, Ident?> Identity { get; set; } = static e =>
    {
        try { return EntityRef.Of(e) is { IsNone: false } r ? new Ident(r.Serial) : null; }
        catch (KilnUnavailableException) { return World.Exists(e) ? new Ident(0) : null; }
    };

    /// <summary>The creature's entry while the id is still the creature's (under Gate).</summary>
    private static Entry? Live(EntityId creature) =>
        ByEntity.TryGetValue(creature.Value, out var en) && en.Is(Identity(creature)) ? en : null;

    /// <summary>Turns the drops listener on and off with the table (tests replace it).</summary>
    internal static Action<bool> Listen { get; set; } = ListenToDrops;

    /// <summary>The level the creature's death loot fills at (the newest layer's), or null.</summary>
    internal static int? Level(EntityId creature)
    {
        lock (Gate) return Newest(creature, l => (l.Level, l.LevelSeq)) is var (v, _) ? v : null;
    }

    /// <summary>The loot node the creature's death loot rolls with (the newest layer's), or null.</summary>
    internal static uint? Node(EntityId creature)
    {
        lock (Gate) return Newest(creature, l => (l.Node, l.NodeSeq)) is var (v, _) ? v : null;
    }

    /// <summary>The tier the creature's death loot drops (the newest layer's), or null.</summary>
    internal static int? Tier(EntityId creature)
    {
        lock (Gate) return Newest(creature, l => (l.Tier, l.TierSeq)) is var (v, _) ? v : null;
    }

    private static (T Value, long Seq)? Newest<T>(EntityId creature, Func<Layer, (T? Value, long Seq)> field) where T : struct
    {
        if (Live(creature) is not { } en) return null;
        (T Value, long Seq)? best = null;
        foreach (var l in en.Layers.Values)
            if (field(l) is ({ } v, var seq) && (best is null || seq > best.Value.Seq)) best = (v, seq);
        return best;
    }

    /// <summary>Sets (or with null drops) the owner's level layer. True when the owner's layer changed.</summary>
    internal static bool SetLevel(ulong owner, EntityId creature, int? level) =>
        Set(owner, creature, l =>
        {
            if (l.Level == level) return false;
            l.Level = level;
            l.LevelSeq = level is null ? 0 : Interlocked.Increment(ref _seq);
            return true;
        });

    /// <summary>Sets (or with null drops) the owner's node layer. True when the owner's layer changed.</summary>
    internal static bool SetNode(ulong owner, EntityId creature, uint? node) =>
        Set(owner, creature, l =>
        {
            if (l.Node == node) return false;
            l.Node = node;
            l.NodeSeq = node is null ? 0 : Interlocked.Increment(ref _seq);
            return true;
        });

    /// <summary>Sets (or with null drops) the owner's tier layer. True when the owner's layer changed.</summary>
    internal static bool SetTier(ulong owner, EntityId creature, int? tier) =>
        Set(owner, creature, l =>
        {
            if (l.Tier == tier) return false;
            l.Tier = tier;
            l.TierSeq = tier is null ? 0 : Interlocked.Increment(ref _seq);
            return true;
        });

    private static bool Set(ulong owner, EntityId creature, Func<Layer, bool> change)
    {
        bool changed, any;
        var id = Identity(creature);
        lock (Gate)
        {
            // layers of an entity that had the id before are not this one's
            if (!ByEntity.TryGetValue(creature.Value, out var en) || !en.Is(id))
                ByEntity[creature.Value] = en = new Entry(id ?? default);
            if (!en.Layers.TryGetValue(owner, out var l)) en.Layers[owner] = l = new Layer();
            changed = change(l);
            if (l.IsEmpty) en.Layers.Remove(owner);
            if (en.Layers.Count == 0) ByEntity.Remove(creature.Value);
            any = ByEntity.Count != 0;
        }
        Listen(any);
        return changed;
    }

    /// <summary>Drops the owner's layers on the creature (CreatureRef.Reset). Returns how many values it dropped.</summary>
    internal static int Drop(ulong owner, EntityId creature)
    {
        int n = 0;
        bool any;
        lock (Gate)
        {
            if (Live(creature) is { } en && en.Layers.Remove(owner, out var l))
            {
                n = (l.Level is null ? 0 : 1) + (l.Node is null ? 0 : 1) + (l.Tier is null ? 0 : 1);
                if (en.Layers.Count == 0) ByEntity.Remove(creature.Value);
            }
            any = ByEntity.Count != 0;
        }
        if (n != 0) Listen(any);
        return n;
    }

    /// <summary>The owner unloads: all of its layers go.</summary>
    internal static void Retire(ulong owner)
    {
        bool any, dropped = false;
        lock (Gate)
        {
            foreach (var (e, en) in ByEntity.ToList())
                if (en.Layers.Remove(owner))
                {
                    dropped = true;
                    if (en.Layers.Count == 0) ByEntity.Remove(e);
                }
            any = ByEntity.Count != 0;
        }
        if (dropped) Listen(any);
    }

    /// <summary>How many creatures have a layer (tests, the dashboard).</summary>
    internal static int Count
    {
        get { lock (Gate) return ByEntity.Count; }
    }

    /// <summary>A container the creature dropped was reported (at the latest as a player first opens it: kiln.combat's
    /// DropsOpenGuard): put the creature's layers on it. Then forget the creatures that are gone (their corpses despawned,
    /// or the id is another entity's now).</summary>
    internal static void OnDrops(EntityDropsEvent ev)
    {
        if (!ev.Canceled)
        {
            (int Value, long Seq)? level, tier;
            (uint Value, long Seq)? node;
            lock (Gate)
            {
                level = Newest(ev.Victim, l => (l.Level, l.LevelSeq));
                node = Newest(ev.Victim, l => (l.Node, l.NodeSeq));
                tier = Newest(ev.Victim, l => (l.Tier, l.TierSeq));
            }
            if (level is { } lv) ev.LootLevel = lv.Value;
            // a node and a tier both pick the container's loot node: the newer one is put
            if (node is { } n && (tier is null || n.Seq > tier.Value.Seq)) ev.LootNode = n.Value;
            else if (tier is { } t) ev.LootTier = t.Value;
        }
        Prune();
    }

    /// <summary>How long the layers of a creature that is gone are kept: kiln.combat watches a corpse for its drops 30 s.</summary>
    internal const long GoneKeepMs = 35_000;

    /// <summary>Milliseconds for <see cref="GoneKeepMs"/> (tests replace it).</summary>
    internal static Func<long> Clock { get; set; } = static () => Environment.TickCount64;

    private static void Prune()
    {
        List<uint> gone = [];
        var now = Clock();
        lock (Gate)
            foreach (var (e, en) in ByEntity)
            {
                var id = Identity(new EntityId(e));
                if (id is null)
                {
                    if (en.GoneSince == 0) en.GoneSince = now;
                    else if (now - en.GoneSince > GoneKeepMs) gone.Add(e);
                }
                else if (!en.Is(id)) gone.Add(e);  // another entity has the id now
                else en.GoneSince = 0;
            }
        if (gone.Count == 0) return;
        bool any;
        lock (Gate)
        {
            foreach (var e in gone) ByEntity.Remove(e);
            any = ByEntity.Count != 0;
        }
        // dispatch works on a snapshot (Events): dropping the handler from inside it is fine
        if (!any) Listen(false);
    }

    // kiln.combat watches corpses (and scans loot containers) only while EntityDropsEvent has a handler: this one is on
    // only while a creature has a layer. One global handler (no mod context: it lives as long as Kiln.Creatures), at
    // Highest so a mod's own EntityDropsEvent handler (at High or later) sees, and may change, the creature's values.
    private static void ListenToDrops(bool on)
    {
        lock (Gate)
        {
            if (on == _drops is not null) return;
            if (!on)
            {
                _drops!.Dispose();
                _drops = null;
                return;
            }
            var outer = ModContext.CurrentMod;
            ModContext.CurrentMod = null;
            try { _drops = Events.On<EntityDropsEvent>(OnDrops, EventPriority.Highest); }
            finally { ModContext.CurrentMod = outer; }
        }
    }

    /// <summary>Forgets every layer (tests).</summary>
    internal static void Clear()
    {
        lock (Gate) ByEntity.Clear();
    }
}
