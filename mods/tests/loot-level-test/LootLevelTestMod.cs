// SPDX-License-Identifier: MIT
// kiln#244 lab test: what a creature's death container fills with. A lab bot types
//   loot244 <mode> <enemy template> <node hex> <level>
// and the mod spawns the enemy 3 m in front of the bot, kills it (the bot is the killer, and near, so the game runs the
// death sequence and spawns the loot), waits for its container, opens it as the bot (Gameplay.Inject.Interact) and logs
// what it filled with: "loot244: PASS|FAIL|INFO ..." lines, then "loot244: DONE <mode> pass N fail M".
// Modes:
//   plain   no override: the game's own level and node (the control)
//   layer   CreatureRef.Loot.Level / .Node set before the kill (Kiln puts them on the container)
//   event   the mod's own EntityDropsEvent handler sets LootLevel / LootNode
//   death   CreatureRef.Loot set from an EntityDeathEvent handler, with no EntityDropsEvent handler before the death
//           (kiln.combat watches the corpse from the step the handler turns drops on)
//   tier    CreatureRef.Loot.Level and .Tier = 99 (the drop table's highest tier: Kiln picks the node)
//   race    as layer, but the bot opens the container the step it appears, before kiln.combat's scan reports it: the
//           report comes at the open (DropsOpenGuard), before the game fills it
using System.Buffers.Binary;
using Kiln;

namespace LootLevelTest;

public sealed class LootLevelTestMod : Mod
{
    private int _pass, _fail;
    private readonly List<EntityDropsEvent> _drops = [];
    private readonly List<(ulong Step, EntityId Host, bool Accepted)> _results = [];
    private ulong _step;
    private readonly List<EntityId> _cleanup = [];
    private bool _busy;

    public override void OnLoad()
    {
        Commands.Register("loot244", ctx =>
        {
            if (_busy) { ctx.Reply("busy"); return; }
            if (ctx.Count < 4 || !ctx.Source.IsPlayer) { ctx.Reply("loot244 <plain|layer|event|death|tier|race> <template> <node hex> <level>"); return; }
            var mode = ctx.Args[0];
            var template = ctx.Args[1];
            var node = Convert.ToUInt32(ctx.Args[2], 16);
            var level = int.Parse(ctx.Args[3]);
            _busy = true;
            _ = Guarded(ctx.Source.Player, mode, template, node, level);
            ctx.Reply($"loot244 {mode} started");
        });
    }

    private void Say(string s) => Log.Info($"loot244: {s}");

    private void Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Say($"{(ok ? "PASS" : "FAIL")} {what}");
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task Guarded(EntityId bot, string mode, string template, uint node, int level)
    {
        _pass = _fail = 0;
        try { await Run(bot, mode, template, node, level); }
        catch (Exception e) { Check(false, $"exception {e}"); }
        finally
        {
            Say($"DONE {mode} pass {_pass} fail {_fail}");
            _busy = false;
        }
    }

    private static string Who(EntityId e)
    {
        string serial;
        try { serial = EntityRef.Of(e).Serial.ToString(); } catch (Exception x) { serial = x.GetType().Name; }
        var i = Spawn.Inspect(e);
        return $"serial {serial}, template {i?.TemplateName}, spawn time {i?.SpawnTime}, tracked {i?.IsTracked}";
    }

    private static string Hex(byte[]? b) => b is null ? "none" : Convert.ToHexString(b);

    private void Describe(string when, EntityId c)
    {
        Say($"INFO {when} container {c}: template {Spawn.Inspect(c)?.TemplateName}, Level {Hex(World.ReadBytes(c, "Level"))}, " +
            $"DefaultInventory {Hex(World.ReadBytes(c, "DefaultInventory"))}, RandomLootContainer {Hex(World.ReadBytes(c, "RandomLootContainer"))}, " +
            $"SceneLootNodeId {Hex(World.ReadBytes(c, "SceneLootNodeId"))}, RandomLoot {Hex(World.ReadBytes(c, "RandomLoot"))}");
    }

    private async Task Run(EntityId bot, string mode, string template, uint node, int level)
    {
        _drops.Clear();
        _results.Clear();
        var subs = new List<EventSubscription>
        {
            Events.On<InteractionResultEvent>(e => _results.Add((_step, e.Host, e.Accepted))),
        };
        TickHandler tick = (in TickInfo t) => _step = t.Step;
        Context.Tick.Pre += tick;
        EventSubscription? dropsSub = null, deathSubOuter = null;
        void WatchDrops() => dropsSub ??= Events.On<EntityDropsEvent>(e =>
        {
            _drops.Add(e);
            Say($"INFO EntityDropsEvent at step {_step}: victim {e.Victim} container {e.Container} level {e.LootLevel} node {e.LootNode:x8} " +
                $"tier {e.LootTier} of {e.LootTiers} filled {e.Filled}");
            if (mode == "event")
            {
                var before = Hex(World.ReadBytes(e.Container, "RandomLootContainer"));
                e.LootLevel = level;
                e.LootNode = node;
                var raw = World.WriteRaw(e.Container, "RandomLootContainer", 4, node);
                Say($"INFO event: RandomLootContainer {before} -> {Hex(World.ReadBytes(e.Container, "RandomLootContainer"))} (raw store {raw}), LootNode {e.LootNode:x8}");
            }
        });
        try
        {
            if (mode != "death") WatchDrops();
            if (!World.TryGetPosition(bot, out var at)) { Check(false, "the bot has a position"); return; }
            var spot = new WorldPosition(at.X + 3, at.Y + 0.5, at.Z);
            foreach (var old in _cleanup) try { Spawn.Destroy(old); } catch { }
            _cleanup.Clear();
            var enemy = await Spawn.Entity(template, spot);
            _cleanup.Add(enemy);
            Check(!enemy.IsNone, $"spawned {template} at {spot}: {enemy}");
            await Steps(30);
            var c = Creatures.Of(enemy);
            if (mode != "plain")
            {
                c.Level = level;
                Say($"INFO creature level {c.Level}");
            }
            if (mode is "layer" or "race")
            {
                c.Loot.Level = level;
                c.Loot.Node = node;
                Check(c.Loot.Level == level && c.Loot.Node == node, $"CreatureRef.Loot.Level {c.Loot.Level}, Node {c.Loot.Node:x8} ({Who(enemy)})");
            }
            if (mode == "tier")
            {
                c.Loot.Level = level;
                c.Loot.Tier = 99;
                Check(c.Loot.Level == level && c.Loot.Tier == 99, $"CreatureRef.Loot.Level {c.Loot.Level}, Tier {c.Loot.Tier}");
            }
            if (mode == "death")
                deathSubOuter = Events.On<EntityDeathEvent>(e =>
                {
                    if (e.Victim != enemy) return;
                    var d = Creatures.Of(enemy);
                    d.Loot.Level = level;
                    d.Loot.Node = node;
                    WatchDrops();
                    Say($"INFO set Loot.Level/Node in EntityDeathEvent at step {_step}");
                });
            var killStep = _step;
            var already = new HashSet<EntityId>(World.Find("DestroyOnLoot"));
            var hit = await Combat.Kill(enemy, bot);
            Say($"INFO kill: {hit}");

            EntityId container = EntityId.None;
            if (mode == "race")
            {
                // the step the container appears (or the corpse becomes the loot), before any report: open it at once
                for (var i = 0; i < 1500 && container.IsNone; i++)
                {
                    await Steps(1);
                    if (!World.TryGetPosition(enemy, out var corpse)) corpse = spot;
                    foreach (var e in World.Find("DestroyOnLoot"))
                            if (!already.Contains(e) && World.TryGetPosition(e, out var p) && Dist2(p, corpse) <= 16 &&
                                Spawn.Inspect(e)?.TemplateName?.StartsWith("LootContainer", StringComparison.Ordinal) == true)
                            {
                                container = e;
                                break;
                            }
                }
                Check(!container.IsNone, $"the container appeared {_step - killStep} steps after the kill: {container}");
                if (container.IsNone) return;
                // a player can open it once its loot offer is up (InteractionOfferRuntime: offer +0x28, active +0x2d)
                var appeared = _step;
                for (var i = 0; i < 200 && World.ReadBytes(container, "InteractionOfferRuntime") is { Length: >= 0x2E } rt0 &&
                                (BinaryPrimitives.ReadUInt32LittleEndian(rt0.AsSpan(0x28)) == 0 || rt0[0x2D] == 0); i++)
                    await Steps(1);
                Say($"INFO its offer is up {_step - appeared} steps after it appeared; reports so far {_drops.Count}");
                Check(_drops.Count == 0, $"no report yet when the offer is up ({_drops.Count})");
                Describe("as it appeared", container);
                await Open(bot, container);
                Check(_drops.Any(d => d.Container == container), "EntityDropsEvent came at the open (claimed before the scan)");
            }
            else
            {
                for (var i = 0; i < 1500 && !_drops.Any(d => d.Victim == enemy); i++) await Steps(1);
                var ev = _drops.FirstOrDefault(d => d.Victim == enemy);
                Check(ev is not null, $"EntityDropsEvent for {enemy} ({_step - killStep} steps after the kill)");
                if (ev is null) return;
                container = ev.Container;
                Describe("reported", container);
                Say($"INFO the victim ({Who(enemy)})'s layers at the report: Loot.Level {Creatures.Of(enemy).Loot.Level}, Node {Creatures.Of(enemy).Loot.Node:x8}, Tier {Creatures.Of(enemy).Loot.Tier}");
                if (mode != "plain")
                {
                    var fill = ev.Filled;
                    Check(!fill, "not filled yet at the report");
                    Check(ev.LootLevel == level || fill, $"LootLevel {ev.LootLevel} (wanted {level})");
                    if (mode == "tier")
                        Check(ev.LootTiers > 0 && ev.LootTier == ev.LootTiers, $"LootTier {ev.LootTier} of {ev.LootTiers}, node {ev.LootNode:x8}");
                    else
                        Check(ev.LootNode == node || fill, $"LootNode {ev.LootNode:x8} (wanted {node:x8})");
                }
                var before = Items.Read(container);
                Say($"INFO before the open: {before?.UsedSlots} used slot(s)");
                await Open(bot, container);
            }

            var bag = Items.Read(container);
            if (bag is null) { Check(false, "the container has an inventory after the open"); return; }
            if (mode == "plain") Say($"INFO the open filled it: {bag.UsedSlots} item(s)");
            else Check(bag.UsedSlots > 0, $"the open filled it: {bag.UsedSlots} item(s)");
            foreach (var s in bag.Slots.Where(s => !s.IsEmpty))
            {
                var info = Items.Get(s.Item);
                Say($"INFO item {info?.Name ?? s.Item.ToString()} x{s.Count} level {s.Level} gear {s.IsGear} rarity {s.Rarity} range {info?.LevelMin}..{info?.LevelMax}");
            }
            Describe("after the open", container);
            _cleanup.Add(container);
            if (mode != "plain")
            {
                var gear = bag.Slots.Where(s => !s.IsEmpty && s.IsGear).ToList();
                foreach (var s in gear)
                {
                    var info = Items.Get(s.Item);
                    var want = info is null ? level : Math.Clamp(level, info.LevelMin, Math.Max(info.LevelMin, info.LevelMax));
                    Check(s.Level == want, $"{info?.Name} level {s.Level} (wanted {want})");
                }
            }
        }
        finally
        {
            deathSubOuter?.Dispose();
            dropsSub?.Dispose();
            foreach (var s in subs) s.Dispose();
            Context.Tick.Pre -= tick;
        }
    }

    private static double Dist2(WorldPosition a, WorldPosition b) =>
        (a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y) + (a.Z - b.Z) * (a.Z - b.Z);

    private async Task Open(EntityId bot, EntityId container)
    {
        var rt = World.ReadBytes(container, "InteractionOfferRuntime");
        var offer = rt is { Length: >= 0x2C } ? BinaryPrimitives.ReadUInt32LittleEndian(rt.AsSpan(0x28)) : 1u;
        Say($"INFO open: InteractionOfferRuntime {Hex(rt)}, offer {offer}, at step {_step}");
        _results.Clear();
        Gameplay.Inject.Interact(bot, container, offer);
        for (var i = 0; i < 40 && !_results.Any(r => r.Host == container); i++) await Steps(1);
        var r = _results.FirstOrDefault(r => r.Host == container);
        Check(r.Host == container && r.Accepted, $"the game accepted the open (step {r.Step})");
        await Steps(10);
    }
}
