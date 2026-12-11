// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37, lab-answers lane): the More Spells author's four behaviour questions, measured on a lab server.
// The mod joins its own lab bot and prints "lab-answers: PASS|FAIL|INFO ..." and "lab-answers: done":
//  1. refresh: a status applied again while it runs (Refreshes true, and false): how often its OnApply ran (each run deals a
//     fire hit of 5 to the holder, a Vukah, from the bot), whether its OnExpire ran in between, and its time left;
//  2. zone power: a zone spell's eternal twin (an item instance of its own) cast by the bot at a Vukah, with Items.SetPower
//     1 and then 3 on that instance (what a stronger staff adds: the used items' power, docs/re/abilities.md): each tick's
//     ice main hit and fire second hit; the same with a flat main hit;
//  3. resistances: fire resist 0.9 and 0.5 from two statuses (and 1.0 alone) on a Vukah and on the bot, then the game's own
//     fire blast: the damage, the healing flag and the health before and after;
//  4. full bag: the bot's backpack filled with staffs, then Items.Give and Items.GiveOrDrop of logs: status, done, dropped,
//     and the logs really in the bag.
// The mod states clients "kiln": kiln.net would refuse the bot (it sends no Kiln frame), so a live bot's machine is let in.
using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using Kiln;

namespace LabAnswersTest;

public sealed class LabAnswersTestMod : Mod
{
    private const string Staff = "Weapon_T1_2H_Staff_01";
    private const string Vukah = "Enemy_Vukah_Melee";
    private int _pass, _fail;
    private readonly List<EntityDamagedEvent> _hits = [];
    private readonly List<EntityId> _spawned = [];
    private readonly List<(EntityId Target, float Ice, float Fire, float AttackMod)> _applied = [];
    private readonly List<string> _templates = [];
    private BlockHandle<StatusBlock>? _pulse, _pulseReplace, _resA, _resB, _resFull;

    public override void OnLoad()
    {
        _pulse = Blocks.Define("pulse", Pulse("Pulse", refreshes: true));
        _pulseReplace = Blocks.Define("pulse-replace", Pulse("Pulse Replace", refreshes: false));
        _resA = Blocks.Define("resist-a", Resist("Resist A", 0.9));
        _resB = Blocks.Define("resist-b", Resist("Resist B", 0.5));
        _resFull = Blocks.Define("resist-full", Resist("Resist Full", 1.0));
        Events.On<EntityDamagedEvent>(e => { lock (_hits) _hits.Add(e); }, EventPriority.Monitor);
        Events.On<ImpactStartedEvent>(e => { lock (_templates) _templates.Add(e.TemplateName ?? "?"); });
        Events.On<ImpactNativeEvent>(e =>
        {
            if (e is ImpactDamageEvent h) lock (_applied) _applied.Add((h.Target, h.Damage.Ice, h.Damage.Fire, h.AttackMod));
        });
        Events.On<NetVanillaClientEvent>(LetBotsIn);
        _ = Run();
    }

    // OnApply: a fire hit of 5 on the holder; OnExpire: an ice hit of 5 (so a refresh that ends the old one shows)
    private static StatusBlock Pulse(string name, bool refreshes) => new()
    {
        Name = name, Kind = StatusKind.Debuff, Seconds = 30, Refreshes = refreshes,
        OnApply = [new EffectBlock { Damage = Damage.Fire(5), Flinch = Flinch.None }],
        OnExpire = [new EffectBlock { Damage = Damage.Ice(5), Flinch = Flinch.None }],
    };

    private static StatusBlock Resist(string name, double share) => new()
    {
        Name = name, Kind = StatusKind.Buff, Seconds = 300,
        Modifies = new Dictionary<Stat, double> { [Stat.ResistFire] = share },
    };

    private void LetBotsIn(NetVanillaClientEvent e)
    {
        if (!e.Kick) return;
        IReadOnlyList<LabBotInfo> bots;
        try { bots = LabBots.All(); }
        catch (KilnUnavailableException) { return; }
        if (!bots.Any(b => !b.Ended && b.Machine == e.Peer.Id)) return;
        e.Kick = false;
    }

    private void Info(string s) => Log.Info("lab-answers: INFO " + s);
    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"lab-answers: {(ok ? "PASS" : "FAIL")} {what}");
        return ok;
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task Seconds(double s)
    {
        var sw = Stopwatch.StartNew();
        while (sw.Elapsed.TotalSeconds < s) await Steps(1);
    }

    private int Mark() { lock (_hits) return _hits.Count; }
    private List<EntityDamagedEvent> Since(int mark, Func<EntityDamagedEvent, bool> which)
    {
        lock (_hits) return _hits.Skip(mark).Where(which).ToList();
    }

    private static string Show(EntityDamagedEvent e) =>
        $"{e.Amount} (fire {e.DamageByType[DamageType.Fire]}, ice {e.DamageByType[DamageType.Ice]}, flags {e.Flags}, health {e.HealthBefore}->{e.HealthAfter}/{e.HealthMax})";

    private async Task<EntityId> Enemy(WorldPosition at)
    {
        var e = await Spawn.Entity(Vukah, at, 180, new SpawnOptions { Tag = "lab-answers", Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        return e;
    }

    private static void Gone(EntityId e)
    {
        try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
    }

    private static void TopUp(EntityId e)
    {
        if (Combat.GetHealth(e) is { } h && h.Max > 0) Combat.SetHealth(e, h.Max);
    }

    private async Task Run()
    {
        var id = 0;
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            // a bot that joins while the world still settles can fail its loading
            await Steps(25 * 60);
            LabBotInfo? info = null;
            for (var attempt = 0; attempt < 3 && info is not { InGame: true }; attempt++)
            {
                if (id != 0) try { LabBots.Leave(id, drop: true); } catch (ArgumentException) { }
                id = LabBots.Join("Answer Bot " + attempt);
                var start = sw.Elapsed.TotalSeconds;
                while (sw.Elapsed.TotalSeconds - start < 120 && (info = LabBots.Info(id)) is not ({ InGame: true } or { Ended: true })) await Steps(10);
                Info($"bot join {attempt}: {info}");
            }
            if (!Check(info is { InGame: true }, $"the lab bot is in game: {info}")) return;
            LabBots.SetReady(id);
            var bot = info!.Entity;
            await Seconds(25);  // the first-time spawn intro (17.7 s)
            WorldPosition? at = null;
            while (sw.Elapsed.TotalSeconds < 600 && (at = World.Position(bot)) == null) await Steps(10);
            if (!Check(at != null, $"the bot has a place: {at}")) return;
            Info($"bot {bot} at {at}, health {Combat.GetHealth(bot)}");
            var only = Environment.GetEnvironmentVariable("LAB_ANSWERS_ONLY");
            if (only is null) await Q1Refresh(bot, at!.Value);
            if (only is null) await Q3Resist(bot, at!.Value);
            await Q2Zone(id, bot, at!.Value);
            if (only is null) await Q4FullBag(bot);
            await Q5Creatures(bot);
        }
        catch (Exception e)
        {
            Check(false, "threw: " + e);
        }
        finally
        {
            foreach (var e in _spawned) Gone(e);
            if (id != 0) try { LabBots.Leave(id); } catch { }
            Log.Info($"lab-answers: done pass={_pass} fail={_fail}");
        }
    }

    // ---- 1. a refreshed status's OnApply ---------------------------------------------------------------------------------

    private async Task Q1Refresh(EntityId bot, WorldPosition at)
    {
        foreach (var (handle, label) in new[] { (_pulse!, "Refreshes=true"), (_pulseReplace!, "Refreshes=false") })
        {
            var holder = await Enemy(new WorldPosition(at.X + 12, at.Y + 0.5, at.Z));
            await Seconds(2);
            var buff = BuffId.Of(handle.Guid);
            bool OnHolder(EntityDamagedEvent e) => e.Target == holder && e.Amount > 0;
            int Applies(int m) => Since(m, e => OnHolder(e) && e.DamageByType[DamageType.Fire] > 0 && e.DamageByType[DamageType.Ice] == 0).Count;
            int Expires(int m) => Since(m, e => OnHolder(e) && e.DamageByType[DamageType.Ice] > 0 && e.DamageByType[DamageType.Fire] == 0).Count;
            TimeSpan? Left() => Abilities.BuffsOf(holder).FirstOrDefault(b => b.Id == buff.Value)?.Remaining;
            var m0 = Mark();
            await Abilities.ApplyBuff(holder, handle.Guid, source: bot);
            await Seconds(6);
            var left1 = Left();
            var a1 = Applies(m0);
            var e1 = Expires(m0);
            var m1 = Mark();
            await Abilities.ApplyBuff(holder, handle.Guid, source: bot);
            await Seconds(3);
            var left2 = Left();
            var a2 = Applies(m1);
            var e2 = Expires(m1);
            var m2 = Mark();
            await Abilities.ApplyBuff(holder, handle.Guid, source: bot);
            await Seconds(3);
            var a3 = Applies(m2);
            var e3 = Expires(m2);
            var m3 = Mark();
            await Abilities.RemoveBuff(holder, buff);
            await Seconds(3);
            var e4 = Expires(m3);
            Info($"refresh {label}: first apply: onApply x{a1}, onExpire x{e1}, left {left1}; second apply 6 s later: onApply x{a2}, onExpire x{e2}, left {left2}; " +
                 $"third: onApply x{a3}, onExpire x{e3}; removed: onExpire x{e4}; hits {string.Join(" | ", Since(m0, OnHolder).Select(Show))}");
            Check(a1 == 1, $"{label}: the first apply ran onApply once ({a1})");
            Info($"ANSWER1 {label}: a re-apply while it runs ran onApply {a2} + {a3} times for 2 re-applies, onExpire {e2} + {e3} times, time left after the re-apply {left2} (was {left1})");
            Gone(holder);
            TopUp(bot);
        }
    }

    // ---- 3. resistances past 100% ----------------------------------------------------------------------------------------

    private async Task Q3Resist(EntityId bot, WorldPosition at)
    {
        // a Vukah target (the bot's blast) and the bot (a far Vukah's blast)
        var target = await Enemy(new WorldPosition(at.X + 15, at.Y + 0.5, at.Z));
        await Seconds(2);
        await Resists("vukah", target, bot);
        Gone(target);
        var owner = await Enemy(new WorldPosition(at.X + 40, at.Y + 0.5, at.Z + 40));
        await Seconds(2);
        await Resists("bot", bot, owner);
        Gone(owner);
        TopUp(bot);
    }

    private async Task Resists(string who, EntityId target, EntityId owner)
    {
        var cases = new (string Name, BlockHandle<StatusBlock>[] With)[]
        {
            ("none", []), ("0.5", [_resB!]), ("0.9", [_resA!]), ("1.0", [_resFull!]), ("0.9+0.5", [_resA!, _resB!]),
        };
        foreach (var (name, with) in cases)
        {
            foreach (var s in with) await Abilities.ApplyBuff(target, s.Guid, source: target);
            await Seconds(1);
            var max = Combat.GetHealth(target)?.Max ?? 0;
            Combat.SetHealth(target, max / 2);
            await Steps(3);
            var before = Combat.GetHealth(target)?.Current;
            var m = Mark();
            var pos = World.Position(target);
            ExplosionResult? r = null;
            if (pos is { } p)
                r = await Explosions.Explode(new WorldPosition(p.X, p.Y + 0.5, p.Z),
                    new ExplosionSpec { Radius = 2.5f, Damage = new DamageSetup { Fire = 30 }, Look = ExplosionLook.Fireball, Owner = owner, Terrain = null });
            await Seconds(2);
            var after = Combat.GetHealth(target)?.Current;
            var hits = Since(m, e => e.Target == target);
            Info($"ANSWER3 {who} resist {name}: health {before} -> {after} (max {max}); hits {string.Join(" | ", hits.Select(Show))}; blast {r?.Path}; buffs {string.Join(", ", Abilities.BuffsOf(target).Select(b => b.DisplayName))}");
            if (name == "0.9+0.5") Check(after == before, $"{who}: resist 0.9 + 0.5 takes all of it and heals nothing ({before} -> {after})");
            foreach (var s in with) await Abilities.RemoveBuff(target, BuffId.Of(s.Guid));
            await Seconds(1);
            TopUp(target);
        }
    }

    // ---- 2. a zone's ticks and the cast item's power ---------------------------------------------------------------------

    private async Task Q2Zone(int botId, EntityId bot, WorldPosition at)
    {
        if (Items.Lookup(Staff) is { } staffItem) Info($"staff: {(await Items.GiveEquip(bot, staffItem.Id, 1, EquipmentSlot.RangedWeapon)).Status}");
        // the cast's place comes from the bot's camera (a bot sends none of its own): looking along +X, level
        if (World.Position(bot) is { } eye)
            LabBots.SetCamera(botId, new WorldPosition(eye.X, eye.Y + 1.7, eye.Z), Quaternion.CreateFromYawPitchRoll(MathF.PI / 2, 0, 0));
        await Steps(10);
        Info($"impacts so far are the bot's {World.Position(bot)}");
        Info($"Items.PowerAvailable {Items.PowerAvailable}");
        foreach (var name in new[] { "pool", "bolt", "pool-flat" })
        {
            var spell = (SpellHandle)Blocks.Find(name)!;
            var twin = new ItemId(spell.Eternal!.Id);
            string? V(uint id, string path) => Content.ItemData.Get(id)?.GetJson(path)?["value"]?.ToJsonString();
            Info($"{name}: placedEntity spell {V(spell.Id, "equipment.placedEntity")}, twin {V(twin.Value, "equipment.placedEntity")}; sequence spell {V(spell.Id, "sequences[0].sequence")}, twin {V(twin.Value, "sequences[0].sequence")}");
            await Items.Give(bot, new ItemId(spell.Id), 3);
            await ZoneCast(botId, bot, at, name + " (plain spell)", new ItemId(spell.Id));
            var give = await Items.Give(bot, twin, 1);
            var instance = give.Changes.FirstOrDefault(c => !c.Ref.IsNone).Ref;
            Info($"{name}: twin {twin} given {give}; instance {instance}");
            foreach (var power in new[] { 1.0, 3.0 })
            {
                if (!instance.IsNone && Items.PowerAvailable) Info($"{name}: SetPower {power}: {Items.SetPower(instance, power)}");
                // an invulnerable player character beside the bot: the zone reaches friends, and the hits it is given are read as
                // the impact applies them (what the game's damage writer put in: the used item's power on the main hit)
                var here = World.Position(bot) ?? at;
                var target = await Spawn.Entity("1_Player", new WorldPosition(here.X + 1.5, here.Y, here.Z), 0, new SpawnOptions { Tag = "lab-answers", Flags = SpawnFlags.Transient });
                _spawned.Add(target);
                await Steps(5);
                Combat.SetInvulnerable(target, true);
                Combat.SetInvulnerable(bot, true);
                // a Vukah ahead (+X, where the bot looks): what a projectile spell hits
                var ahead = name == "bolt" ? await Enemy(new WorldPosition(here.X + 6, here.Y + 0.5, here.Z)) : EntityId.None;
                await Steps(20);
                lock (_applied) _applied.Clear();
                lock (_templates) _templates.Clear();
                var how = await Cast(botId, bot, twin);
                await Seconds(5);
                List<(EntityId Target, float Ice, float Fire, float AttackMod)> got;
                lock (_applied) got = _applied.Where(a => a.Target == target || (!ahead.IsNone && a.Target == ahead)).ToList();
                var ice = got.Where(a => a.Ice > 0).Select(a => $"{a.Ice:0.##}x{a.AttackMod:0.##}").ToList();
                var fire = got.Where(a => a.Fire > 0 && a.Ice == 0).Select(a => $"{a.Fire:0.##}x{a.AttackMod:0.##}").ToList();
                List<string> started;
                lock (_templates) started = [.. _templates.Distinct()];
                Info($"ANSWER2 {name} power x{power}: {how}; impacts [{string.Join(", ", started)}]; ice (main) per tick [{string.Join(", ", ice)}], fire (second) per tick [{string.Join(", ", fire)}]");
                Check(ice.Count >= (name == "bolt" ? 1 : 2), $"{name} x{power}: it hit ({ice.Count} main hits)");
                Gone(target);
                Gone(ahead);
                Combat.SetInvulnerable(bot, false);
                await Seconds(2);
            }
            if (!instance.IsNone && Items.PowerAvailable) Items.SetPower(instance, 1);
        }
    }

    private async Task ZoneCast(int botId, EntityId bot, WorldPosition at, string label, ItemId item)
    {
        var here = World.Position(bot) ?? at;
        var target = await Spawn.Entity("1_Player", new WorldPosition(here.X + 1.5, here.Y, here.Z), 0, new SpawnOptions { Tag = "lab-answers", Flags = SpawnFlags.Transient });
        _spawned.Add(target);
        await Steps(5);
        Combat.SetInvulnerable(target, true);
        Combat.SetInvulnerable(bot, true);
        await Steps(20);
        lock (_applied) _applied.Clear();
        lock (_templates) _templates.Clear();
        var how = await Cast(botId, bot, item);
        await Seconds(5);
        List<(EntityId Target, float Ice, float Fire, float AttackMod)> got;
        lock (_applied) got = [.. _applied];
        List<string> started;
        lock (_templates) started = [.. _templates.Distinct()];
        Info($"ANSWER2 {label}: {how}; impacts [{string.Join(", ", started)}]; applied {string.Join(" | ", got.Select(a => $"{(a.Target == target ? "target" : a.Target == bot ? "bot" : a.Target.ToString())} ice {a.Ice:0.##} fire {a.Fire:0.##} x{a.AttackMod:0.##}"))}");
        Gone(target);
        Combat.SetInvulnerable(bot, false);
        await Seconds(2);
    }

    /// <summary>The spell's cast sequence through the native item use with the spell as the used and cost item (Kiln.Abilities'
    /// internal UseResolved, by reflection: lab only), as spells-test does: a bot has no held input to charge a staff.</summary>
    private async Task<string> Cast(int botId, EntityId player, ItemId item)
    {
        await Steps(5);
        var slot = Items.Read(player)?.Slots.FirstOrDefault(s => s.Item == item);
        if (slot == null) return "no slot holds it";
        var data = Content.ItemData.Get(item.Value);
        var seqText = data?.GetJson("sequences[0].sequence")?["value"]?.ToJsonString();
        if (seqText == null || !Guid.TryParse(seqText.Trim('"'), out var seq)) return $"no sequence ({seqText})";
        var use = typeof(Abilities).GetMethod("UseResolved", BindingFlags.NonPublic | BindingFlags.Static)!;
        var table = typeof(Abilities).GetMethod("ItemUseTable", BindingFlags.NonPublic | BindingFlags.Static)!.Invoke(null, ["lab-answers"]);
        var result = ItemUseResult.NotReady;
        var tries = Stopwatch.StartNew();
        do
        {
            result = (ItemUseResult)use.Invoke(null, [table, player, slot.Slot, item, seq, true, true])!;
            if (result is not (ItemUseResult.NotReady or ItemUseResult.Busy)) break;
            await Steps(10);
        } while (tries.Elapsed.TotalSeconds < 40);
        return $"cast {result}";
    }

    // ---- 5. /creature set ... health, max-health, min-health, invulnerable, level; /creature dummy ---------------------------

    private string Run(string line)
    {
        var r = Commands.Execute(CommandSource.Console, line);
        var said = string.Join(" / ", r.Output) + (r.Error is null ? "" : $" ERROR {r.Error}");
        Info($"/{line} -> {said}");
        return said;
    }

    private async Task<List<EntityDamagedEvent>> Blasts(EntityId bot, EntityId target, int n, float fire)
    {
        var m = Mark();
        for (var i = 0; i < n; i++)
        {
            if (World.Position(target) is not { } p) break;
            await Explosions.Explode(new WorldPosition(p.X, p.Y + 0.5, p.Z),
                new ExplosionSpec { Radius = 2.5f, Damage = new DamageSetup { Fire = fire }, Look = ExplosionLook.Fireball, Owner = bot, Terrain = null });
            await Seconds(1.2);
        }
        return Since(m, e => e.Target == target);
    }

    private async Task Q5Creatures(EntityId bot)
    {
        var here = World.Position(bot) ?? default;
        var c = await Enemy(new WorldPosition(here.X + 20, here.Y + 0.5, here.Z));
        await Seconds(2);
        var h0 = Combat.GetHealth(c);
        Run($"creature set {c.Value} level 50");
        await Seconds(8);
        Info($"ANSWER5 level 50: health {h0} -> {Combat.GetHealth(c)} (enemy_scaling)");
        Run($"creature set {c.Value} max-health x10");
        await Seconds(1);
        var h1 = Combat.GetHealth(c);
        Check(h1 is { } x && x.Max >= (h0?.Max ?? 0) * 5, $"max-health x10: {h0} -> {h1}");
        Run($"creature set {c.Value} health 30");
        await Seconds(1);
        Check(Combat.GetHealth(c)?.Current == 30, $"health 30: {Combat.GetHealth(c)}");
        Run($"creature set {c.Value} min-health 25");
        var hits = await Blasts(bot, c, 3, 40);
        var hc = Combat.GetHealth(c);
        Info($"min-health 25 hits: {string.Join(" | ", hits.Select(Show))}");
        Check(hc is { Dead: false, Current: 25 } && hits.Any(h => h.Amount > 0), $"min-health 25: hit at 30, it stays at 25 ({hc})");
        Run($"creature set {c.Value} min-health off");
        Run($"creature set {c.Value} invulnerable on");
        Combat.SetHealth(c, 10);
        hits = await Blasts(bot, c, 2, 40);
        Check(Combat.GetHealth(c) is { Dead: false, Current: 25 } && hits.Count == 0, $"invulnerable on: no hit lands and health stays (SetHealth 10 too: god mode keeps it) {Combat.GetHealth(c)}, hits {hits.Count}");
        Run($"creature reset {c.Value}");
        Gone(c);

        var p = World.Position(bot) ?? here;
        var said = Run(FormattableString.Invariant($"creature dummy {Vukah} 1 {p.X + 6:0.0} {p.Y + 0.5:0.0} {p.Z:0.0}"));
        var idText = System.Text.RegularExpressions.Regex.Match(said, @":\s*(\d+)\s").Groups[1].Value;
        if (!Check(uint.TryParse(idText, out var raw), $"a dummy spawned: {said}")) return;
        var d = new EntityId(raw);
        _spawned.Add(d);
        await Seconds(3);
        var startAt = World.Position(d);
        var botHealth = Combat.GetHealth(bot);
        hits = await Blasts(bot, d, 12, 60);
        var dh = Combat.GetHealth(d);
        var endAt = World.Position(d);
        Info($"dummy hits: {string.Join(" | ", hits.Select(Show))}; health {dh}; at {startAt} -> {endAt}; bot health {botHealth} -> {Combat.GetHealth(bot)}");
        Check(hits.Count >= 10 && hits.All(h => h.Amount > 0) && dh is { Dead: false } && Spawn.Exists(d),
            $"the dummy took {hits.Count} hits, each with a number ({string.Join(",", hits.Select(h => h.Amount))}), and lives ({dh})");

        // /creature despawn: a corpse (a Vukah killed), then what mods and commands spawned (the dummy and two Vukahs)
        var q = World.Position(bot) ?? here;
        string At(double dx) => FormattableString.Invariant($"{q.X + dx:0.0} {q.Y:0.0} {q.Z:0.0}");
        var corpse = await Enemy(new WorldPosition(q.X + 10, q.Y + 0.5, q.Z));
        await Seconds(2);
        Combat.SetHealth(corpse, 0);
        await Seconds(3);
        Info($"corpse {corpse}: exists {Spawn.Exists(corpse)}, health {Combat.GetHealth(corpse)}, with Health {World.Find("Health").Contains(corpse)}, with Faction {World.Find("Faction").Contains(corpse)}, position {World.Position(corpse)}");
        var deadSaid = Run($"creature despawn dead 30 {At(0)}");
        await Steps(5);
        Check(!Spawn.Exists(corpse), $"despawn dead removed the corpse ({deadSaid}); it exists {Spawn.Exists(corpse)}");
        var a = await Enemy(new WorldPosition(q.X + 8, q.Y + 0.5, q.Z + 3));
        var b = await Enemy(new WorldPosition(q.X + 8, q.Y + 0.5, q.Z - 3));
        await Seconds(2);
        var spawnedSaid = Run($"creature despawn spawned 30 {At(0)}");
        await Steps(5);
        Check(!Spawn.Exists(a) && !Spawn.Exists(b) && !Spawn.Exists(d) && World.Exists(bot),
            $"despawn spawned removed the two Vukahs and the dummy, and not the bot ({spawnedSaid})");
        Check(Run($"creature despawn {bot.Value}").Contains("never removes players") && World.Exists(bot), "despawn of a player is refused");
    }

    // ---- 4. Items.Give on a full bag -------------------------------------------------------------------------------------

    private async Task Q4FullBag(EntityId bot)
    {
        var logs = Items.Lookup("Wood Logs") ?? Items.Lookup("Resource_Wood_Log");
        var staff = Items.Lookup(Staff);
        if (!Check(logs != null && staff != null, $"items found: logs {logs?.Id}, staff {staff?.Id}")) return;
        int Count(ItemId i) => Items.Read(bot)?.Count(i) ?? -1;
        int Free() => Items.Read(bot)?.Slots.Count(s => s.IsEmpty && s.Category == InventoryCategory.Generic) ?? -1;
        Info($"bag before: {Items.Read(bot)?.Slots.Count} slots, {Free()} free generic; logs {Count(logs!.Id)}");
        var fill = await Items.Give(bot, staff!.Id, 400);
        await Steps(3);
        Info($"fill with staffs: {fill}; free generic now {Free()}");
        var before = Count(logs.Id);
        var g = await Items.Give(bot, logs.Id, 20);
        await Steps(3);
        var after = Count(logs.Id);
        Info($"ANSWER4 Give 20 logs on a full bag: {g.Status} done {g.Done}/{g.Requested} Ok {g.Ok} Reason '{g.Reason}'; logs in bag {before} -> {after}");
        Check(after - before == g.Done, $"Give on a full bag: what it says it gave is what arrived ({g.Done} said, {after - before} arrived)");
        Check(g.Status == ItemsStatus.NoRoom && !g.Ok, $"Give on a full bag reports NoRoom and not Ok ({g.Status})");

        // one slot free: a give bigger than a stack
        var one = Items.Read(bot)?.Slots.FirstOrDefault(s => s.Item == staff.Id && s.Category == InventoryCategory.Generic);
        if (one != null) Info($"one staff taken: {await Items.TakeSlot(bot, one)}");
        await Steps(3);
        before = Count(logs.Id);
        var p = await Items.Give(bot, logs.Id, 5000);
        await Steps(3);
        after = Count(logs.Id);
        Info($"ANSWER4 Give 5000 logs with one free slot: {p.Status} done {p.Done}/{p.Requested} Ok {p.Ok} Succeeded {p.Succeeded}; logs in bag {before} -> {after}; left over {p.Requested - p.Done}");
        Check(after - before == p.Done && p.Status == ItemsStatus.Partial, $"a partial Give: {p.Status}, {p.Done} said, {after - before} arrived, {p.Requested - p.Done} left over in the result");

        before = Count(logs.Id);
        var d = await Items.GiveOrDrop(bot, logs.Id, 20);
        await Steps(5);
        after = Count(logs.Id);
        var dropExists = !d.Drop.IsNone && World.Exists(d.Drop);
        Info($"ANSWER4 GiveOrDrop 20 logs on a full bag: given {d.Given.Status} {d.Given.Done}, dropped {d.Dropped}, drop {d.Drop} exists {dropExists}, Ok {d.Ok}, Reason '{d.Reason}'; logs in bag {before} -> {after}");
        Check(d.Ok && d.Dropped + d.Given.Done == 20 && dropExists, $"GiveOrDrop on a full bag: {d.Given.Done} given + {d.Dropped} dropped = 20, a pickup on the ground");
    }
}
