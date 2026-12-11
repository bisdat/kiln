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
using System.Diagnostics;
using System.Numerics;
using System.Text.Json.Nodes;
using Kiln;

namespace AimEffectsTest;

public sealed class AimEffectsTestMod : Mod
{
    private const string Me = "aim-effects-test";
    private const string Logs = "Material_T1_Wood_Logs";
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
        }
        catch (Exception e)
        {
            Check(false, $"threw: {e}");
        }
        finally
        {
            foreach (var e in _spawned) try { if (Spawn.Exists(e)) Spawn.Destroy(e); } catch { }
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
}
