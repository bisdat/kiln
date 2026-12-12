// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37, More Spells K3, K4, K10, K17 and the two additions). Once a lab bot is in the world
// (mods/tests/aim-effects-test/run.sh sends one), this mod points the bot's camera at the ground near it and prints
// "aim-effects-test: PASS|FAIL|INFO ..." and "aim-effects-test: done":
//  - Players.AimPoint matches the bot's camera ray (an independent voxel ray from the camera);
//  - kiln.AimPoint in a program: a zone at the aim is placed there, and a teleport to the place of an effect at the aim
//    moves the bot there;
//  - a teleport to the aim (the server path) moves the bot there;
//  - a dig at the aim takes the ground's matter away there;
//  - a leech perk run on the bot gives back shares of a real hit's damage (health and mana);
//  - an effect that gives items fills the inventory, and Items.GiveOrDrop drops what does not fit;
//  - Players.RespawnPointOf names the bot's respawn point, and a teleport to it moves the bot there.
// The teleport-blink lane (32.37, More Spells' Blink) adds:
//  - a blink at a closed door: voxels go through it, doors stops short of it, doors without stopping short is refused and onFail runs;
//  - a blink whose view meets no surface (over the edge, at the sky): refused with maxGroundOffset 1, and by default when the view ends
//    high in the air; Blink.Check of a point in the air; EffectFailedEvent for each refusal;
//  - two checks for the More Spells author: a negative resist-* in a status's modifies on an NPC raises the damage it takes, and a kill
//    by a zone's tick fires a perk's onKill for the zone's caster.
// The explosion-fresh lane (32.37) adds: Kiln's exact blast and the game's own TNT explosion hit a fresh Kiln-spawned Vukah (fire 20:
// 119 -> 99), owned or not, and with a status on it that does not touch fire.
using System.Diagnostics;
using System.Numerics;
using System.Text.Json.Nodes;
using Kiln;

namespace AimEffectsTest;

public sealed class AimEffectsTestMod : Mod
{
    private const string Me = "aim-effects-test";
    private const string Logs = "Material_T1_Wood_Logs", Twigs = "Material_T1_Twigs", Scraps = "Material_T1_Metal_Scraps";
    private const string DoorTemplate = "Prop_Door_Small_Wood_Crafted";
    private readonly List<EffectFailedEvent> _failed = [];
    private readonly List<EntityId> _placed = [];
    private int _pass, _fail;
    private readonly List<EntityId> _spawned = [];
    private readonly List<(ulong Step, ImpactRef Impact)> _started = [];
    private readonly List<(EntityId Target, EntityId Attacker, int Amount)> _damaged = [];

    public override void OnLoad()
    {
        Blocks.Define("blink", new AbilityBlock
        {
            Name = "Blink", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock(), AimRange = 40 }] },
        });
        Blocks.Define("blink-place", new AbilityBlock
        {
            Name = "Blink to the aim's place",
            Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, AimRange = 40, Teleport = new TeleportBlock { To = TeleportTo.Place } }] },
        });
        Blocks.Define("aim-zone", new AbilityBlock
        {
            Name = "Zone at the aim",
            Delivery = new ZoneBlock { Radius = 2, Seconds = 3, At = PlaceAt.Aim, AimRange = 40, Affects = AreaAffects.Friends, Effects = [new EffectBlock { Heal = 1 }] },
        });
        Blocks.Define("aim-dig", new AbilityBlock
        {
            Name = "Dig at the aim",
            Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, AimRange = 40, Dig = new DigBlock { Radius = 2.5f, Strength = DigStrength.Tnt } }] },
        });
        Blocks.Define("recall", new AbilityBlock
        {
            Name = "Recall", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, Teleport = new TeleportBlock { To = TeleportTo.Respawn } }] },
        });
        Blocks.Define("gift", new AbilityBlock
        {
            Name = "Gift", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, Gives = new GiveBlock { Item = Logs, Count = 3 } }] },
        });
        // teleport-blink: onFail gives a twig, so a refusal is seen in the bag as well as in EffectFailedEvent
        EffectRef[] failMark = [new EffectBlock { On = EffectOn.Caster, Gives = new GiveBlock { Item = Twigs, Count = 1 } }];
        Blocks.Define("blink-solid", new AbilityBlock
        {
            Name = "Blink, doors", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, AimRange = 40, OnFail = failMark,
                Teleport = new TeleportBlock { Sight = LineOfSight.Doors } }] },
        });
        Blocks.Define("blink-strict", new AbilityBlock
        {
            Name = "Blink, doors, refused", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, AimRange = 40, OnFail = failMark,
                Teleport = new TeleportBlock { Sight = LineOfSight.Doors, StopShort = false } }] },
        });
        Blocks.Define("blink-cliff", new AbilityBlock
        {
            Name = "Blink, 1 m footing", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, AimRange = 20, OnFail = failMark,
                Teleport = new TeleportBlock { MaxGroundOffset = 1 } }] },
        });
        Blocks.Define("blink-far", new AbilityBlock
        {
            Name = "Blink, 20 m", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, AimRange = 20, OnFail = failMark, Teleport = new TeleportBlock() }] },
        });
        Blocks.Define("dig-bore", new AbilityBlock
        {
            Name = "Bore at the aim", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, AimRange = 40,
                Dig = new DigBlock { Radius = 1.5f, Strength = DigStrength.Tnt, Along = true, Depth = 4 } }] },
        });
        Blocks.Define("dig-natural", new AbilityBlock
        {
            Name = "Natural dig at the aim", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, AimRange = 40, OnFail = failMark,
                Dig = new DigBlock { Radius = 1.5f, Strength = DigStrength.Tnt, Natural = true } }] },
        });
        Blocks.Define("dig-any", new AbilityBlock
        {
            Name = "Any dig at the aim", Delivery = new SelfBlock { Effects = [new EffectBlock { On = EffectOn.Caster, At = PlaceAt.Aim, AimRange = 40,
                Dig = new DigBlock { Radius = 1.5f, Strength = DigStrength.Tnt } }] },
        });
        Blocks.Define("fire-weakness", new StatusBlock { Name = "Fire Weakness", Seconds = 120, Modifies = { [Stat.ResistFire] = -0.5 } });
        Blocks.Define("ice-ward", new StatusBlock { Name = "Ice Ward", Seconds = 120, Modifies = { [Stat.ResistIce] = 0.25 } });
        Blocks.Define("kill-gift", new PerkBlock
        {
            Name = "Kill Gift", OnKill = new HitsRef { new EffectBlock { On = EffectOn.Caster, Gives = new GiveBlock { Item = Scraps, Count = 1 } } },
        });
        Blocks.Define("kill-zone", new AbilityBlock
        {
            Name = "Kill Zone",
            Delivery = new ZoneBlock { Radius = 3, Seconds = 3, TickEvery = 0.5, At = PlaceAt.Aim, AimRange = 40, Effects = [new EffectBlock { Damage = Damage.Fire(60) with { Flat = true } }] },
        });
        // a staff spell's zone: its first damage is the spell's main hit (attack category AoE), which a perk counts; an ability's effect hits
        // are Kiln's own (category Other), which perks skip so an effect cannot trigger itself
        Blocks.Define("kill-spell", new SpellBlock
        {
            Name = "Kill Spell", Cast = new CastBlock { ManaCost = 5 },
            Delivery = new ZoneBlock { Radius = 3, Seconds = 3, TickEvery = 0.5, At = PlaceAt.Aim, AimRange = 40, Effects = [new EffectBlock { Damage = Damage.Fire(60) with { Flat = true } }] },
        });
        Events.On<EffectFailedEvent>(e =>
        {
            lock (_failed) _failed.Add(e);
        });
        Blocks.Define("leech-perk", new PerkBlock
        {
            Name = "Leech", OnHit = new HitsRef { new EffectBlock { Leech = new LeechBlock { Health = 0.5f, Mana = 0.5f } } },
        });
        Events.On<ImpactStartedEvent>(e =>
        {
            lock (_started) _started.Add((e.Step, e.Impact));
        });
        Events.On<EntityDamagedEvent>(e =>
        {
            lock (_damaged) _damaged.Add((e.Target, e.Attacker, e.Amount));
        }, EventPriority.Monitor);
        _ = Run();
    }

    private void Info(string s) => Log.Info($"{Me}: INFO " + s);

    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"{Me}: {(ok ? "PASS" : "FAIL")} {what}");
        return ok;
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private static double Flat(WorldPosition a, WorldPosition b) => Math.Sqrt((a.X - b.X) * (a.X - b.X) + (a.Z - b.Z) * (a.Z - b.Z));

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            while ((Abilities.Status?.ProgramsTotal ?? 0) < 500 && sw.Elapsed.TotalSeconds < 360) await Steps(10);
            Info($"world running after {sw.Elapsed.TotalSeconds:F0} s; abilities.natives.sync {Row("abilities.natives.sync")}, players.aim {Row("players.aim")}");
            LabBotInfo? bot = null;
            while (sw.Elapsed.TotalSeconds < 900 && bot is null)
            {
                bot = LabBots.All().FirstOrDefault(b => b.InGame && World.Position(b.Entity) is not null);
                if (bot is null) await Steps(15);
            }
            if (bot is null) { Check(false, "a lab bot joined (none within 15 minutes)"); return; }
            await Steps(90);
            Info($"bot {bot.Id} entity {bot.Entity} at {World.Position(bot.Entity)}; kiln.AimPoint {Abilities.Natives.StateOf(0x2c49225a)}; " +
                 $"character {Players.Find(bot.Entity)?.CharacterId}, characters {PlayerCharacters.Status}");
            // the start location is the Cinder Vault, apart from the overworld's voxels (rays answer NotLoaded there): out to open ground
            // first, by a save point 400 m away or more
            var start = World.Position(bot.Entity)!.Value;
            await RespawnCheck(bot);
            var save = World.Find("PlayerSpawnPoint").Where(e => World.TryRead<byte>(e, "PlayerSpawnPoint", out var k) && k == 1)
                .Select(e => World.Position(e)).Where(p => p is not null).Select(p => p!.Value).Where(p => Flat(p, start) > 400).OrderBy(p => Flat(p, start)).FirstOrDefault();
            var moved = await Kiln.Teleport.To(bot.Entity, save with { X = save.X + 12 }, new TeleportOptions { FindGround = true });
            Info($"out to open ground by the save point at {save}: {moved}");
            await Steps(240);
            Info($"the bot stands at {World.Position(bot.Entity)}");
            // the game activates a save point a player comes near (its PlayerSpawnInfoChangeEvent): the record's respawn point follows
            var home = Players.RespawnPointOf(bot.Entity);
            Check(home is { Kind: RespawnKind.SavePoint, IsDefault: false } h && Flat(h.Position, save) < 1,
                $"the record's respawn point is the save point the bot came to: {home} ({home?.DisplayName})");
            await TestAimPoint(bot);
            await TestZone(bot);
            await TestBlink(bot, "blink-place", 0.7);
            await TestBlink(bot, "blink", 2.2);
            await TestDig(bot);
            await TestLeech(bot);
            await TestGives(bot);
            await TestRecall(bot);
            await Kiln.Teleport.To(bot.Entity, save with { X = save.X + 12 }, new TeleportOptions { FindGround = true });
            await Steps(120);
            // room in the bag for onFail's twig (TestGives filled it with logs)
            var held = Count(bot, Logs);
            if (Items.Lookup(Logs) is { } logItem && held > 0)
                Info($"logs taken out of the bag: {await Items.Take(bot.Entity, logItem.Id, held)}");
            await TestDoorBlink(bot);
            await TestNoFooting(bot);
            await TestBore(bot);
            await TestNaturalDig(bot);
            await TestResist(bot);
            await TestZoneKill(bot);
        }
        catch (Exception e)
        {
            Check(false, $"threw: {e}");
        }
        finally
        {
            foreach (var e in _spawned) try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
            foreach (var e in _placed) try { if (World.Exists(e)) Build.RemoveProp(e, new BuildOptions { Flags = BuildFlags.InBases }); } catch { }
            Info($"summary: {_pass} PASS, {_fail} FAIL");
            Log.Info($"{Me}: done");
        }
    }

    private static string Row(string name) => Capabilities.Is(name) ? "on" : $"off ({Capabilities.Why(name)})";

    // ---------------------------------------------------------------------------------------------- aiming ------------

    // The ground at (x, z): the column loaded first, then a voxel ray down from above it.
    private async Task<WorldPosition?> Surface(double x, double z, double nearY)
    {
        var box = Build.BoxAround(new WorldPosition(x, nearY, z), 1, 40, 1);
        var loaded = await Build.Load(box, TimeSpan.FromSeconds(20));
        await Steps(3);
        var g = Queries.GroundBelow(new WorldPosition(x, nearY + 4, z), 20);
        if (!g.Ok || g.Hit is null) Info($"ground at ({x:F1}, {z:F1}): loaded {loaded}, {g.Reason ?? "clear"}");
        return g.Ok ? g.Hit?.Position : null;
    }

    // The bot's camera 3 m behind and 1 m above its chest, looking at `target`; the camera Kiln writes into its input every step.
    private async Task<(WorldPosition Camera, Vector3 Direction)> Look(LabBotInfo bot, WorldPosition target)
    {
        var at = World.Position(bot.Entity)!.Value;
        var flat = new Vector2((float)(target.X - at.X), (float)(target.Z - at.Z));
        var back = flat.LengthSquared() > 1e-4f ? Vector2.Normalize(flat) : new Vector2(0, 1);
        var camera = new WorldPosition(at.X - back.X * 3, at.Y + 2.5, at.Z - back.Y * 3);
        var d = Vector3.Normalize(new Vector3((float)(target.X - camera.X), (float)(target.Y - camera.Y), (float)(target.Z - camera.Z)));
        var q = Quaternion.CreateFromYawPitchRoll(MathF.Atan2(d.X, d.Z), MathF.Asin(-d.Y), 0);
        LabBots.SetCamera(bot.Id, camera, q, 3);
        await Steps(8);
        return (camera, d);
    }

    private async Task<WorldPosition?> Site(LabBotInfo bot, double heading, double metres)
    {
        var at = World.Position(bot.Entity)!.Value;
        for (var i = 0; i < 8; i++)
        {
            var h = heading + i * Math.PI / 4;
            if (await Surface(at.X + Math.Sin(h) * metres, at.Z + Math.Cos(h) * metres, at.Y) is { } g && Math.Abs(g.Y - at.Y) < 10) return g;
        }
        Info($"no open ground {metres} m around {at}");
        return null;
    }

    private async Task TestAimPoint(LabBotInfo bot)
    {
        if (await Site(bot, 0, 12) is not { } target) { Check(false, "open ground 12 m from the bot to aim at"); return; }
        var (camera, d) = await Look(bot, target);
        var aim = PlayerStates.AimOf(bot.Entity);
        Check(aim is not null && Vector3.Dot(aim.Direction, d) > 0.999f, $"the bot's camera is what Kiln wrote: {aim?.Direction} (wrote {d})");
        var expected = Queries.RaycastVoxels(camera, new WorldPosition(camera.X + d.X * 80, camera.Y + d.Y * 80, camera.Z + d.Z * 80));
        var got = Players.AimPoint(bot.Entity, 60);
        Info($"aim at {target}: AimPoint {got}; the camera's own ray {expected.Hit?.Position} ({expected.Reason})");
        Check(got is { Kind: AimTargetKind.Surface } && expected.Hit is { } h && got.Position.DistanceTo(h.Position) < 0.3,
            $"Players.AimPoint is the first surface on the bot's camera ray: {got?.Position} vs {expected.Hit?.Position}, {got?.Distance:F2} m from the chest");
        Check(got is { } g2 && g2.Position.DistanceTo(target) < 2.5, $"... and that is the ground the camera looks at: {got?.Position} vs {target}");
        var near = Players.AimPoint(bot.Entity, 5);
        Check(near is { Kind: AimTargetKind.Ground } n && Flat(n.Position, World.Position(bot.Entity)!.Value) < 8,
            $"a 5 m reach that the ray does not reach a surface within is the ground below its end: {near}");
    }

    private async Task<AimTarget?> AimOf(LabBotInfo bot)
    {
        for (var i = 0; i < 10; i++)
        {
            if (Players.AimPoint(bot.Entity, 40) is { } a) return a;
            await Steps(3);
        }
        return null;
    }

    private async Task<bool> Cast(LabBotInfo bot, string block, int steps)
    {
        var id = Blocks.Find(block, Me)!.GameName;
        var r = Abilities.Cast(bot.Entity, id);
        if (!r.Ok) Info($"cast {id}: {r.Reason}");
        await Steps(steps);
        return r.Ok;
    }

    private async Task TestZone(LabBotInfo bot)
    {
        if (await Site(bot, Math.PI / 2, 14) is not { } target) { Check(false, "open ground for the zone"); return; }
        await Look(bot, target);
        var want = await AimOf(bot);
        ulong from;
        lock (_started) { _started.Clear(); from = 0; }
        if (!Check(await Cast(bot, "aim-zone", 12), "the zone at the aim is cast")) return;
        List<ImpactRef> mine;
        lock (_started) mine = _started.Where(s => s.Step >= from && s.Impact.Root == bot.Entity).Select(s => s.Impact).ToList();
        var places = mine.Select(i => (i, At: World.Position(i.Self))).Where(x => x.At is not null).ToList();
        Info($"impacts of the bot after the cast: {string.Join("; ", places.Select(p => $"{p.i} at {p.At}"))}; want {want?.Position}");
        Check(want is { } w && places.Any(p => Flat(p.At!.Value, w.Position) < 1.5),
            $"kiln.AimPoint in a zone's program: the zone stands at the bot's aim ({want?.Position})");
    }

    private async Task TestBlink(LabBotInfo bot, string block, double heading)
    {
        if (await Site(bot, heading, 15) is not { } target) { Check(false, $"open ground for {block}"); return; }
        await Look(bot, target);
        var want = await AimOf(bot);
        var before = World.Position(bot.Entity)!.Value;
        if (!Check(await Cast(bot, block, 45), $"{block} is cast")) return;
        var after = World.Position(bot.Entity)!.Value;
        Info($"{block}: {before} -> {after}, aim {want?.Position}");
        Check(want is { } w && Flat(after, w.Position) < 3 && Flat(after, before) > 8,
            $"{block}: the bot moved to its aim ({Flat(after, before):F1} m; {(want is { } w2 ? Flat(after, w2.Position) : -1):F2} m from the aim)");
    }

    // The matter (sum of fill) of the cells whose centres lie within r of c.
    private static long Matter(WorldPosition c, double r)
    {
        var box = Build.BoxAround(c, r, r, r);
        if (!Build.TryRead(box, out var cells)) return -1;
        long sum = 0;
        var i = 0;
        for (var z = 0; z < box.SizeZ; z++)
        for (var y = 0; y < box.SizeY; y++)
        for (var x = 0; x < box.SizeX; x++, i++)
            if (Build.CenterOf(new CellPos(box.X + x, box.Y + y, box.Z + z)).DistanceTo(c) <= r) sum += cells[i].Fill;
        return sum;
    }

    private async Task TestDig(LabBotInfo bot)
    {
        if (await Site(bot, 2.8, 14) is not { } target) { Check(false, "open ground for the dig"); return; }
        await Look(bot, target);
        if (await AimOf(bot) is not { OnGround: true } want) { Check(false, "an aim for the dig"); return; }
        await Build.Load(Build.BoxAround(want.Position, 4, 4, 4), TimeSpan.FromSeconds(10));
        var before = Matter(want.Position, 2);
        if (!Check(await Cast(bot, "aim-dig", 40), "the dig at the aim is cast")) return;
        var after = Matter(want.Position, 2);
        Check(before > 0 && after >= 0 && before - after > 255 * 5, $"a dig at the aim took the ground there away: matter {before} -> {after} at {want.Position}");
    }

    private async Task TestLeech(LabBotInfo bot)
    {
        var low = JsonNode.Parse(Blocks.Lowered("leech-perk", Me) ?? "{}");
        var guid = (low?["programs"] as JsonArray)?.FirstOrDefault()?["guid"] is { } g ? Guid.Parse((string)g!) : Guid.Empty;
        if (!Check(guid != Guid.Empty, $"the leech perk's program: {guid}")) return;
        var at = World.Position(bot.Entity)!.Value;
        var perk = await Abilities.RunProgram(guid, at, new ImpactOptions { Root = bot.Entity });
        _spawned.Add(perk);
        if (await Site(bot, 4.0, 7) is not { } spot) { Check(false, "ground for the Vukah"); return; }
        var vukah = await Spawn.Entity("Enemy_Vukah_Melee", spot, 0, new SpawnOptions { Tag = Me, Flags = SpawnFlags.Transient });
        _spawned.Add(vukah);
        await Steps(20);
        await Combat.Damage(bot.Entity, 40);
        Abilities.Attributes.Add(bot.Entity, AbilityResource.Mana, -60);
        await Steps(4);
        var h0 = Abilities.Attributes.Get(bot.Entity, AbilityResource.Health) ?? -1;
        var m0 = Abilities.Attributes.Get(bot.Entity, AbilityResource.Mana) ?? -1;
        lock (_damaged) _damaged.Clear();
        var boom = await Abilities.RunImpact("Explosion_Player_Spell_Fireball_1", World.Position(vukah)!.Value with { Y = World.Position(vukah)!.Value.Y + 1 }, new ImpactOptions { Root = bot.Entity });
        _spawned.Add(boom);
        await Steps(10);
        var kilnHit = await Combat.Damage(vukah, 30, bot.Entity);   // a Kiln hit of the bot's as well
        Info($"the perk's instance {perk} is there: {World.Exists(perk)}; the Kiln hit: {kilnHit}");
        await Steps(10);
        var h1 = Abilities.Attributes.Get(bot.Entity, AbilityResource.Health) ?? -1;
        var m1 = Abilities.Attributes.Get(bot.Entity, AbilityResource.Mana) ?? -1;
        int dealt;
        lock (_damaged) dealt = _damaged.Where(d => d.Target == vukah && d.Attacker == bot.Entity).Sum(d => d.Amount);
        string seen;
        lock (_damaged) seen = string.Join("; ", _damaged.Select(d => $"{d.Target} by {d.Attacker}: {d.Amount}"));
        Info($"leech: the bot's hit dealt {dealt}; health {h0} -> {h1}, mana {m0} -> {m1}; vukah {vukah} at {World.Position(vukah)}, damage seen: {seen}");
        Check(dealt > 0 && h1 - h0 >= (int)(dealt * 0.5) - 1, $"a leech perk gives back half of what the bot's hit dealt as health: +{h1 - h0} for {dealt}");
        Check(dealt > 0 && m1 - m0 >= (int)(dealt * 0.5) - 1, $"... and as mana: +{m1 - m0} for {dealt}");
        Spawn.Destroy(perk);
    }

    private async Task TestGives(LabBotInfo bot)
    {
        if (Items.Lookup(Logs) is not { } logs) { Check(false, $"the game has {Logs}"); return; }
        var before = Items.Read(bot.Entity)?.Count(logs.Id) ?? -1;
        if (!Check(await Cast(bot, "gift", 20), "the gift is cast")) return;
        var after = Items.Read(bot.Entity)?.Count(logs.Id) ?? -1;
        Check(after - before == 3, $"an effect gives items: logs {before} -> {after}");
        var full = await Items.GiveOrDrop(bot.Entity, logs.Id, 60000);
        await Steps(4);
        Info($"GiveOrDrop 60000 logs: given {full.Given.Status} {full.Given.Done}, dropped {full.Dropped} as {full.Drop}, {full.Reason}");
        Check(full.Ok && full.Dropped > 0 && full.Given.Done + full.Dropped == 60000 && Spawn.Exists(full.Drop) && World.Position(full.Drop) is { } d &&
              Flat(d, World.Position(bot.Entity)!.Value) < 3, "Items.GiveOrDrop fills the inventory and drops the rest at the bot's feet");
        if (!full.Drop.IsNone) Spawn.Destroy(full.Drop);
    }

    private Task RespawnCheck(LabBotInfo bot)
    {
        var home = Players.RespawnPointOf(bot.Entity);
        Check(home is { IsDefault: true, Kind: RespawnKind.StartLocation }, $"a new character's respawn point is the start location: {home} ({home?.DisplayName})");
        return Task.CompletedTask;
    }

    private async Task TestRecall(LabBotInfo bot)
    {
        var points = World.Find("PlayerSpawnPoint");
        var known = points.Select(e => (e, Scene: World.TryRead<uint>(e, "StoredSceneId", out var s) ? s : 0u,
            Kind: World.TryRead<byte>(e, "PlayerSpawnPoint", out var k) ? k : (byte)255, At: World.Position(e))).ToList();
        Info($"spawn points in the world: {known.Count}: {string.Join("; ", known.Take(16).Select(x => $"{x.e} scene 0x{x.Scene:x8} kind {x.Kind} at {x.At}"))}");
        var home = Players.RespawnPointOf(bot.Entity);
        Info($"spawn point kinds: {string.Join(", ", known.GroupBy(x => x.Kind).Select(g => $"{g.Key}: {g.Count()}"))}; " +
             $"nearest start location {known.Where(x => x.Kind == 0 && x.At is not null).OrderBy(x => Flat(x.At!.Value, World.Position(bot.Entity)!.Value)).Select(x => $"{x.e} at {x.At}").FirstOrDefault()}");
        if (home is null) return;
        // move away first, so the recall is a move
        await Kiln.Teleport.To(bot.Entity, home.Position with { X = home.Position.X + 40 }, new TeleportOptions { FindGround = true });
        await Steps(20);
        var before = World.Position(bot.Entity)!.Value;
        if (!Check(await Cast(bot, "recall", 60), "the recall is cast")) return;
        var after = World.Position(bot.Entity)!.Value;
        Check(Flat(after, home.Position) < 25 && Flat(before, home.Position) > 30,
            $"a teleport to the respawn point lands there: {before} -> {after}, the point at {home.Position} ({home.DisplayName})");
    }

    // ---------------------------------------------------------------------------------------------- teleport-blink ----

    private int Count(LabBotInfo bot, string item) => Items.Lookup(item) is { } it ? Items.Read(bot.Entity)?.Count(it.Id) ?? -1 : -1;

    private List<EffectFailedEvent> FailedSince(int from)
    {
        lock (_failed) return _failed.Skip(from).ToList();
    }

    private int FailedCount()
    {
        lock (_failed) return _failed.Count;
    }

    private async Task<(WorldPosition Before, WorldPosition After, int Twigs, List<EffectFailedEvent> Failed)> CastBlink(LabBotInfo bot, string block, WorldPosition from)
    {
        await Kiln.Teleport.To(bot.Entity, from, new TeleportOptions { FindGround = true });
        await Steps(30);
        var twigs = Count(bot, Twigs);
        var failed = FailedCount();
        var before = World.Position(bot.Entity)!.Value;
        await Cast(bot, block, 45);
        var after = World.Position(bot.Entity)!.Value;
        return (before, after, Count(bot, Twigs) - twigs, FailedSince(failed));
    }

    private async Task TestDoorBlink(LabBotInfo bot)
    {
        var home = World.Position(bot.Entity)!.Value;
        if (await Site(bot, 1.2, 12) is not { } target) { Check(false, "open ground 12 m out for the door blink"); return; }
        var heading = Math.Atan2(target.X - home.X, target.Z - home.Z);
        var midX = home.X + (target.X - home.X) * 0.45;
        var midZ = home.Z + (target.Z - home.Z) * 0.45;
        if (await Surface(midX, midZ, home.Y) is not { } mid) { Check(false, "ground for the door"); return; }
        var door = Build.PlaceProp(DoorTemplate, mid, Quaternion.CreateFromAxisAngle(Vector3.UnitY, (float)heading), 0, new BuildOptions { Flags = BuildFlags.InBases });
        _placed.Add(door);
        await Steps(40);
        var state = Doors.State(door);
        var chest = home with { Y = home.Y + 1.5 };
        var line = Queries.LineOfSightBetween(chest, target with { Y = target.Y + 1 }, LineOfSight.Doors);
        var voxels = Queries.LineOfSightBetween(chest, target with { Y = target.Y + 1 }, LineOfSight.Voxels);
        Info($"door {door} ({state.DisplayName}) at {World.Position(door)}: {state.State} {state.Reason}; doors line: ok {line.Ok} visible {line.Visible} " +
             $"blocked at {line.BlockedAt:F2} by {line.Door?.DisplayName ?? line.Obstruction?.ToString() ?? "-"} ({line.Reason}); voxels: visible {voxels.Visible} ({voxels.Reason})");
        Check(state.State == DoorOpenState.Closed && line.Ok && !line.Visible && line.Door is not null && voxels.Ok && voxels.Visible,
            $"LineOfSightBetween: a closed door between the bot and its aim blocks Doors ({line.BlockedAt:F2} m), not Voxels");
        await Look(bot, target);
        var want = await AimOf(bot);
        Info($"aim through the door: {want}");
        // voxels (the default sight): through the door, as before
        var (b0, a0, _, _) = await CastBlink(bot, "blink", home);
        await Look(bot, target);
        Info($"blink (voxels) through the door: {b0} -> {a0}");
        Check(Flat(a0, b0) > 8, $"a voxels blink goes through the closed door: {Flat(a0, b0):F1} m");
        // doors, stopping short: before the door
        await Kiln.Teleport.To(bot.Entity, home, new TeleportOptions { FindGround = true });
        await Steps(20);
        await Look(bot, target);
        var (b1, a1, t1, f1) = await CastBlink(bot, "blink-solid", home);
        var doorAt = World.Position(door)!.Value;
        Info($"blink-solid: {b1} -> {a1}; door at {doorAt}; failures {string.Join("; ", f1)}");
        Check(Flat(a1, b1) > 1 && Flat(a1, b1) < Flat(doorAt, b1) && t1 == 0,
            $"a doors blink stops short of the closed door: moved {Flat(a1, b1):F2} m, the door {Flat(doorAt, b1):F2} m out");
        // doors, refusing: not moved, onFail ran, the event says Blocked
        await Look(bot, target);
        var (b2, a2, t2, f2) = await CastBlink(bot, "blink-strict", home);
        Info($"blink-strict: {b2} -> {a2}; twigs +{t2}; failures {string.Join("; ", f2)}");
        Check(Flat(a2, b2) < 0.5 && t2 == 1 && f2.Any(f => f.Failure == EffectFailure.Blocked && f.Target == bot.Entity && f.Caster == bot.Entity && f.Blink?.Refusal == BlinkRefusal.Blocked),
            $"a doors blink at a closed door with stopShort off is refused and onFail runs: moved {Flat(a2, b2):F2} m, twigs +{t2}, {f2.FirstOrDefault()}");
        Build.RemoveProp(door, new BuildOptions { Flags = BuildFlags.InBases });
        await Steps(10);
    }

    // The bot's camera at its chest height looking along `heading`, pitched up by `pitch` radians.
    private async Task LookAlong(LabBotInfo bot, double heading, double pitch)
    {
        var at = World.Position(bot.Entity)!.Value;
        var far = new WorldPosition(at.X + Math.Sin(heading) * 60, at.Y + 2.5 + Math.Tan(pitch) * 63, at.Z + Math.Cos(heading) * 60);
        await Look(bot, far);
    }

    private async Task TestNoFooting(LabBotInfo bot)
    {
        var home = World.Position(bot.Entity)!.Value;
        // Blink.Check of a point 6 m up in the air: no footing within 1 m, footing within the default 10 m
        var air = home with { X = home.X + 3, Y = home.Y + 6 };
        var strict = Blink.Check(bot.Entity, air, new BlinkOptions { MaxGroundOffset = 1 });
        var plain = Blink.Check(bot.Entity, air);
        Info($"Blink.Check 6 m up: {strict}; default: {plain}");
        Check(strict.Refusal == BlinkRefusal.NoGround && plain.Ok && plain.Landing is { } l && Math.Abs(l.Y - home.Y) < 3,
            $"Blink.Check: no footing within 1 m of a point in the air is NoGround, the default 10 m lands on the ground ({plain.Landing})");
        for (var i = 0; i < 8; i++)
        {
            var heading = 0.3 + i * Math.PI / 4;
            await LookAlong(bot, heading, 0.02);
            var aim = Players.AimPoint(bot.Entity, 20);
            if (aim is not { Kind: AimTargetKind.Ground }) { Info($"heading {heading:F2}: the view meets {aim?.Kind}, not open air"); continue; }
            Info($"heading {heading:F2}: a level view ends in the air over {aim.Position}");
            var (b1, a1, t1, f1) = await CastBlink(bot, "blink-cliff", home);
            Check(Flat(a1, b1) < 0.5 && t1 == 1 && f1.Any(f => f.Failure == EffectFailure.NoGround),
                $"a blink whose view ends in the air with maxGroundOffset 1 (over the edge) is refused and onFail runs: moved {Flat(a1, b1):F2} m, twigs +{t1}, {f1.FirstOrDefault()}");
            await LookAlong(bot, heading, 0.02);
            var (b2, a2, t2, f2) = await CastBlink(bot, "blink-far", home);
            Check(Flat(a2, b2) > 10 && t2 == 0 && f2.Count == 0,
                $"the same view with the default footing (10 m) blinks to the ground below the view's end: {Flat(a2, b2):F1} m");
            await Kiln.Teleport.To(bot.Entity, home, new TeleportOptions { FindGround = true });
            await Steps(30);
            await LookAlong(bot, heading, 0.75);
            var sky = Players.AimPoint(bot.Entity, 20);
            var (b3, a3, t3, f3) = await CastBlink(bot, "blink-far", home);
            Info($"at the sky: aim {sky}; {b3} -> {a3}; {string.Join("; ", f3)}");
            Check(Flat(a3, b3) < 0.5 && t3 == 1 && f3.Any(f => f.Failure is EffectFailure.NoGround or EffectFailure.NoAim),
                $"a blink at the sky (the view ends 13 m up) is refused by default and onFail runs: moved {Flat(a3, b3):F2} m, {f3.FirstOrDefault()}");
            return;
        }
        Check(false, "a level view that meets no surface within 20 m (all eight headings met something)");
    }

    private async Task TestResist(LabBotInfo bot)
    {
        // explosion-fresh (12-11): a fresh Vukah took 0 from Kiln's exact blast until a status raised its fire damage (runs 3-7, rel3237).
        // The cause: the blast's range query also finds the Vukah's parts (head weak spot, VFX link, hookshot anchor; child entities), the
        // game keeps one hit per root target and impact (the first at a tie), and a part's hit, first in the query, won and was lost. The
        // blast now skips parts without health of their own. What the game's damage code made of each hit (Combat.OnDamageCalculated)
        // says whether it landed and on what; health and stamina say what it cost. Each case gets its own fresh Vukah, so none dies mid-way.
        // per landed hit: its target, its line, and the target's fire multiplier (susceptible / pre-target: a crit is pre-target, so it cancels)
        var calc = new List<(EntityId Target, string Line, float FireMult)>();
        IDisposable? watch = null;
        try
        {
            watch = Combat.OnDamageCalculated((ref DamageCalculation h) =>
            {
                var line = $"by {h.Attacker} cat 0x{h.AttackCategoryMask:x} raw {h.RawAmount} pre {h.PreTarget.Fire:F1}f/{h.PreTarget.Blunt:F1}b " +
                           $"susceptible {h.Susceptible.Fire:F1}f/{h.Susceptible.Blunt:F1}b game {h.GameAmount} blocked {h.IsBlocked} immune {h.TargetImmune}";
                var mult = h.PreTarget.Fire > 0 ? h.Susceptible.Fire / h.PreTarget.Fire : 0f;
                lock (calc) calc.Add((h.Target, line, mult));
            });
        }
        catch (KilnUnavailableException e) { Info($"resist: no damage calculation watch here: {e.Message}"); }
        int Health(EntityId e) => (int)(Abilities.Attributes.Get(e, AbilityResource.Health) ?? 0);
        async Task<EntityId?> Fresh(string what)
        {
            if (await Site(bot, 5.2, 6) is not { } spot) { Check(false, $"ground for the {what} Vukah"); return null; }
            var v = await Spawn.Entity("Enemy_Vukah_Melee", spot, 0, new SpawnOptions { Tag = Me, Flags = SpawnFlags.Transient });
            _spawned.Add(v);
            await Steps(60);
            return v;
        }
        var mults = new Dictionary<string, float>();
        async Task<int> Blast(EntityId vukah, string what, ExplosionSpec spec)
        {
            lock (calc) calc.Clear();
            var at = World.Position(vukah)!.Value;
            var (h0, s0) = (Health(vukah), Abilities.Attributes.Get(vukah, AbilityResource.Stamina) ?? 0);
            var r = await Explosions.Explode(at with { Y = at.Y + 1 }, spec);
            await Steps(20);
            var (h1, s1) = (Health(vukah), Abilities.Attributes.Get(vukah, AbilityResource.Stamina) ?? 0);
            (EntityId Target, string Line, float FireMult)[] seen;
            lock (calc) seen = calc.ToArray();
            var mine = seen.Where(c => c.Target == vukah).Select(c => c.Line).ToArray();
            mults[what] = seen.Where(c => c.Target == vukah).Select(c => c.FireMult).DefaultIfEmpty(0f).First();
            // a hit that landed on one of the Vukah's parts instead (what the bug looked like)
            var parts = seen.Where(c => c.Target != vukah && Spawn.Inspect(c.Target) is { } i && i.Parent == vukah)
                .Select(c => $"{Spawn.Inspect(c.Target)?.TemplateName} {c.Target}: {c.Line}").ToArray();
            var how = r.Exploded ? $"exploded ({r.Path}{(r.Carrier.Length > 0 ? " " + r.Carrier : "")}, {r.HitRadius} m)" : r.Reason;
            Info($"resist blast, {what}: {how}; health {h0} -> {h1}, stamina {s0} -> {s1}; " +
                 $"{(mine.Length == 0 ? "no hit reached the game's damage code" : string.Join(" | ", mine))}" +
                 $"{(parts.Length > 0 ? "; on its parts: " + string.Join(" | ", parts) : "")}");
            return h0 - h1;
        }
        ExplosionSpec Exact(DamageSetup damage, EntityId owner) => new()
        {
            Radius = 1.5f, ExactRadius = true, Owner = owner, Targets = ExplosionTargets.Everyone, Damage = damage, Look = ExplosionLook.None,
        };
        var fire = new DamageSetup { Fire = 20 };

        // Kiln's exact blast on a fresh Kiln-spawned Vukah: owned by the bot (fire, blunt), unowned, and after a direct hit
        if (await Fresh("exact blast") is not { } a) return;
        var fresh = Health(a);
        var plain = await Blast(a, "fire 20 by the bot on a fresh Vukah", Exact(fire, bot.Entity));
        // 20, or 30 on a crit of the bot's (the 12-11 lab saw one): one landed hit on the Vukah either way
        Check(plain is 20 or 30, $"Kiln's exact blast hits a fresh Kiln-spawned Vukah: fire 20 by the bot, health {fresh} -> {fresh - plain}");
        var blunt = await Blast(a, "blunt 20 by the bot", Exact(new DamageSetup { Blunt = 20 }, bot.Entity));
        var unowned = await Blast(a, "fire 20, no owner", Exact(fire, EntityId.None));
        Info($"resist: a direct Kiln hit (Combat.Damage 5 by the bot): {await Combat.Damage(a, 5, bot.Entity)}");
        await Steps(10);
        var afterHit = await Blast(a, "fire 20 by the bot after a direct hit", Exact(fire, bot.Entity));
        Check(blunt > 0 && unowned > 0 && afterHit > 0,
            $"... and again: blunt 20 by the bot took {blunt}, fire 20 with no owner {unowned}, fire 20 after a direct hit {afterHit}");
        if (Spawn.Exists(a)) Spawn.Destroy(a);

        // the game's own explosion (the TNT carrier: the game's program 80a2448f, its collision stream) on a fresh Kiln-spawned Vukah
        if (await Fresh("TNT") is not { } b) return;
        var tnt = await Blast(b, "the game's TNT T1 with fire 20, by the bot", new ExplosionSpec { Radius = 2.5f, Owner = bot.Entity, Damage = fire, Look = ExplosionLook.Tnt });
        Check(tnt > 0, $"the game's own explosion (TNT T1) hits a fresh Kiln-spawned Vukah: fire 20 took {tnt}");
        if (Spawn.Exists(b)) Spawn.Destroy(b);

        // resist: a status of the bot's that does not touch fire, then a fire weakness, on a fresh Vukah
        if (await Fresh("resist") is not { } c) return;
        await Abilities.ApplyBuff(c, Blocks.Find("ice-ward", Me)!.Guid, TimeSpan.FromSeconds(60), bot.Entity);
        await Steps(10);
        var afterOther = await Blast(c, "fire 20 by the bot with an ice-resist status on it", Exact(fire, bot.Entity));
        var status = Blocks.Find("fire-weakness", Me)!;
        await Abilities.ApplyBuff(c, status.Guid, TimeSpan.FromSeconds(60), bot.Entity);
        await Steps(10);
        var has = Abilities.BuffsOf(c).Any(x => x.Id == BuffId.Of(status.Guid).Value);
        var weak = await Blast(c, "fire 20 by the bot with resist-fire -0.5 on it", Exact(fire, bot.Entity));
        var weak2 = await Blast(c, "again", Exact(fire, bot.Entity));
        watch?.Dispose();
        Info($"resist: 20 fire took {plain} fresh, {afterOther} with another status on; with resist-fire -0.5 ({(has ? "on" : "not on")} it): {weak}, {weak2}");
        Check(afterOther > 0, $"a fire blast lands on a fresh Vukah with a status on it that does not touch fire: {plain} -> {afterOther}");
        // the Vukah's own fire multiplier, as the game's damage code applied it (a crit of the bot's is before it, so it does not count)
        var (m0, m1, m2) = (mults.GetValueOrDefault("fire 20 by the bot on a fresh Vukah"), mults.GetValueOrDefault("fire 20 by the bot with an ice-resist status on it"),
            mults.GetValueOrDefault("fire 20 by the bot with resist-fire -0.5 on it"));
        Check(Math.Abs(m1 - m0) < 0.01 && m0 > 0, $"a status that does not touch fire leaves the Vukah's fire multiplier as it was: {m0:F2} -> {m1:F2}");
        // the multiplier, not the health: by then the Vukah is fighting the bot and may block the blast (12-11 run2: blocked, stamina paid)
        Check(has && m0 > 0 && m2 > m0, $"a negative resist-fire in a status's modifies raises the fire damage an NPC takes: x{m0:F2} -> x{m2:F2} ({plain} -> {weak})");
        if (Spawn.Exists(c)) Spawn.Destroy(c);
    }

    private async Task TestZoneKill(LabBotInfo bot)
    {
        var low = JsonNode.Parse(Blocks.Lowered("kill-gift", Me) ?? "{}");
        var guid = (low?["programs"] as JsonArray)?.FirstOrDefault()?["guid"] is { } g ? Guid.Parse((string)g!) : Guid.Empty;
        if (!Check(guid != Guid.Empty, $"the kill-gift perk's program: {guid}")) return;
        var perk = await Abilities.RunProgram(guid, World.Position(bot.Entity)!.Value, new ImpactOptions { Root = bot.Entity });
        _spawned.Add(perk);
        // control: a hit of the bot's own that kills (a Kiln hit, Combat.Damage) fires onKill
        var control = await KillOne(bot, null);
        Check(control.Dead && control.Gained == 1, $"control: a kill by the bot's own hit fires the perk's onKill: dead {control.Dead}, scraps +{control.Gained}");
        // an ability's zone: its hits are Kiln effect hits (category Other), which perks skip by default so an effect cannot trigger
        // itself (lane debuff-perkhits adds an opt-in for perks to count Kiln-delivered hits)
        var ability = await KillOne(bot, "ability");
        Info($"an ability's zone kill: dead {ability.Dead}, scraps +{ability.Gained} (a perk skips effect hits by default)");
        // a staff spell's zone (its delivery run as the bot's): the main hit, AoE, counts
        var spell = await KillOne(bot, "spell");
        Check(spell.Dead && spell.Gained == 1, $"a kill by a staff spell's zone tick fires a perk's onKill for the zone's caster: dead {spell.Dead}, scraps +{spell.Gained}");
        Spawn.Destroy(perk);
    }

    private async Task<(bool Dead, int Gained)> KillOne(LabBotInfo bot, string? how)
    {
        if (await Site(bot, how == "spell" ? 2.6 : how == "ability" ? 2.0 : 1.4, 5) is not { } spot) { Info("no ground for a Vukah"); return (false, 0); }
        var vukah = await Spawn.Entity("Enemy_Vukah_Melee", spot, 0, new SpawnOptions { Tag = Me, Flags = SpawnFlags.Transient });
        _spawned.Add(vukah);
        await Steps(60);
        var hp = Abilities.Attributes.Get(vukah, AbilityResource.Health) ?? 0;
        if (hp > 30) Info($"the Vukah brought low: {await Combat.Damage(vukah, (int)hp - 20, default, new DamageOptions { NoCredit = true })}");
        await Steps(6);
        var aimAt = World.Position(vukah)!.Value;
        await Look(bot, aimAt);
        var scraps = Count(bot, Scraps);
        lock (_damaged) _damaged.Clear();
        if (how is null) Info($"the bot hits: {await Combat.Damage(vukah, 200, bot.Entity)}");
        else if (how == "ability") Info($"kill-zone cast {await Cast(bot, "kill-zone", 1)}");
        else
        {
            var template = $"{Me}.kill-spell.delivery";
            try { Info($"the spell's delivery {template} run as the bot's: {await Abilities.RunImpact(template, World.Position(bot.Entity)!.Value, new ImpactOptions { Root = bot.Entity })}"); }
            catch (Exception e) { Info($"the spell's delivery {template}: {e.Message}"); }
        }
        await Steps(200);
        var dead = !World.Exists(vukah) || (Abilities.Attributes.Get(vukah, AbilityResource.Health) ?? 0) <= 0;
        string seen;
        lock (_damaged) seen = string.Join("; ", _damaged.Where(d => d.Target == vukah).Select(d => $"{d.Amount} by {d.Attacker}"));
        var gained = Count(bot, Scraps) - scraps;
        Info($"kill ({how ?? "own hit"}): the Vukah had {hp}; dead {dead}; hits {seen}; scraps +{gained}");
        if (Spawn.Exists(vukah)) Spawn.Destroy(vukah);
        return (dead, gained);
    }

    private async Task TestBore(LabBotInfo bot)
    {
        var home = World.Position(bot.Entity)!.Value;
        if (await Site(bot, 3.6, 12) is not { } target) { Check(false, "open ground for the bore"); return; }
        await Look(bot, target);
        if (await AimOf(bot) is not { Kind: AimTargetKind.Surface } want) { Check(false, "a surface aim for the bore"); return; }
        var chest = home with { Y = home.Y + 1.5 };
        var len = want.Position.DistanceTo(chest);
        var deep = new WorldPosition(want.Position.X + (want.Position.X - chest.X) / len * 3.5, want.Position.Y + (want.Position.Y - chest.Y) / len * 3.5,
            want.Position.Z + (want.Position.Z - chest.Z) / len * 3.5);
        var mid = new WorldPosition((chest.X + want.Position.X) / 2, (chest.Y + want.Position.Y) / 2, (chest.Z + want.Position.Z) / 2);
        await Build.Load(Build.BoxAround(deep, 3, 3, 3), TimeSpan.FromSeconds(10));
        var (deep0, mid0) = (Matter(deep, 1), Matter(mid, 1));
        if (!Check(await Cast(bot, "dig-bore", 60), "the bore is cast")) return;
        var (deep1, mid1) = (Matter(deep, 1), Matter(mid, 1));
        Info($"bore at {want.Position}: 3.5 m in at {deep}: matter {deep0} -> {deep1}; the flown path's middle {mid}: {mid0} -> {mid1}");
        Check(deep0 > 0 && deep1 >= 0 && deep0 - deep1 > 255 * 3, $"dig along bores into the surface past the place: matter 3.5 m in {deep0} -> {deep1}");
    }

    private async Task TestNaturalDig(LabBotInfo bot)
    {
        var home = World.Position(bot.Entity)!.Value;
        if (await Site(bot, 5.0, 10) is not { } ground) { Check(false, "ground for the player's block"); return; }
        var under = Build.BlockAt(ground with { Y = ground.Y - 0.4 });
        var material = under.Info is { Kind: BuildBlockKind.Terrain } t ? t.Material : (byte)1;
        var lump = ground with { Y = ground.Y + 2.2 };
        await Build.Load(Build.BoxAround(lump, 4, 4, 4), TimeSpan.FromSeconds(10));
        var added = await Build.Add(BuildShape.Sphere(lump, 1.2), material);
        await Steps(10);
        var info = Build.BlockAt(lump);
        Info($"a player's lump of terrain {material} at {lump}: {added}; its centre: {info.Info?.Kind} {info.Info?.Provenance} ({info.Refusal})");
        var m0 = Matter(lump, 1);
        await Look(bot, lump);
        var aim = await AimOf(bot);
        var (b, a, twig, failed) = await CastBlinkLike(bot, "dig-natural", 50);
        var m1 = Matter(lump, 1);
        Info($"natural dig at {aim?.Position}: lump matter {m0} -> {m1}; twigs +{twig}; failures {string.Join("; ", failed)}");
        Check(info.Info?.Provenance == BlockProvenance.PlayerPlaced && m0 > 0 && m1 == m0 && twig == 1 && failed.Any(f => f.Failure == EffectFailure.Blocked),
            $"dig natural: true leaves a player's terrain alone and runs onFail: matter {m0} -> {m1}, twigs +{twig}, {failed.FirstOrDefault()}");
        await Look(bot, lump);
        await Cast(bot, "dig-any", 50);
        var m2 = Matter(lump, 1);
        Check(m1 - m2 > 255 * 3, $"the same dig without natural takes the player's terrain: matter {m1} -> {m2}");
        // natural ground: dug
        if (await Site(bot, 0.6, 11) is not { } plain) { Check(false, "natural ground for the natural dig"); return; }
        await Look(bot, plain);
        if (await AimOf(bot) is not { OnGround: true } pa) { Check(false, "an aim at natural ground"); return; }
        await Build.Load(Build.BoxAround(pa.Position, 3, 3, 3), TimeSpan.FromSeconds(10));
        var p0 = Matter(pa.Position, 1);
        var (_, _, twig2, failed2) = await CastBlinkLike(bot, "dig-natural", 50);
        var p1 = Matter(pa.Position, 1);
        Info($"natural dig at natural ground {pa.Position}: {p0} -> {p1}; twigs +{twig2}; {string.Join("; ", failed2)}");
        Check(p0 - p1 > 255 * 3 && twig2 == 0, $"dig natural: true digs natural ground: matter {p0} -> {p1}");
    }

    private async Task<(WorldPosition Before, WorldPosition After, int Twigs, List<EffectFailedEvent> Failed)> CastBlinkLike(LabBotInfo bot, string block, int steps)
    {
        var twigs = Count(bot, Twigs);
        var failed = FailedCount();
        var before = World.Position(bot.Entity)!.Value;
        await Cast(bot, block, steps);
        return (before, World.Position(bot.Entity)!.Value, Count(bot, Twigs) - twigs, FailedSince(failed));
    }
}
