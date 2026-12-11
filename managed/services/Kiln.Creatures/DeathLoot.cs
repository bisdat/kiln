// SPDX-License-Identifier: MIT
// CreatureRef.Loot.Level and .Node (kiln#244, since 0.2.0-dev.32.37): what a creature's death loot fills with. The game
// gives a death container the area's level and loot node, not the creature's; a layer here is put on each container the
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
        public bool IsEmpty => Level is null && Node is null;
    }

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, Dictionary<ulong, Layer>> ByEntity = new();
    private static long _seq;
    private static EventSubscription? _drops;

    /// <summary>Whether a container still exists (tests replace it; the world otherwise).</summary>
    internal static Func<EntityId, bool> Exists { get; set; } = World.Exists;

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

    private static (T Value, long Seq)? Newest<T>(EntityId creature, Func<Layer, (T? Value, long Seq)> field) where T : struct
    {
        if (!ByEntity.TryGetValue(creature.Value, out var layers)) return null;
        (T Value, long Seq)? best = null;
        foreach (var l in layers.Values)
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

    private static bool Set(ulong owner, EntityId creature, Func<Layer, bool> change)
    {
        bool changed, any;
        lock (Gate)
        {
            if (!ByEntity.TryGetValue(creature.Value, out var layers)) ByEntity[creature.Value] = layers = new();
            if (!layers.TryGetValue(owner, out var l)) layers[owner] = l = new Layer();
            changed = change(l);
            if (l.IsEmpty) layers.Remove(owner);
            if (layers.Count == 0) ByEntity.Remove(creature.Value);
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
            if (ByEntity.TryGetValue(creature.Value, out var layers) && layers.Remove(owner, out var l))
            {
                n = (l.Level is null ? 0 : 1) + (l.Node is null ? 0 : 1);
                if (layers.Count == 0) ByEntity.Remove(creature.Value);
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
            foreach (var (e, layers) in ByEntity.ToList())
                if (layers.Remove(owner))
                {
                    dropped = true;
                    if (layers.Count == 0) ByEntity.Remove(e);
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

    /// <summary>A container the creature dropped was reported: put the creature's layers on it. Then forget the creatures that
    /// are gone (their corpses despawned).</summary>
    internal static void OnDrops(EntityDropsEvent ev)
    {
        if (!ev.Canceled)
        {
            var level = Level(ev.Victim);
            var node = Node(ev.Victim);
            if (level is { } lv) ev.LootLevel = lv;
            if (node is { } nd) ev.LootNode = nd;
        }
        Prune();
    }

    private static void Prune()
    {
        List<uint> gone = [];
        lock (Gate)
            foreach (var e in ByEntity.Keys)
                if (!Exists(new EntityId(e)))
                    gone.Add(e);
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
    // Highest so a mod's own EntityDropsEvent handler sees (and may change) the creature's values.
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
