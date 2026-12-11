// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37). Once a lab bot is in the world (mods/tests/spells-status-test/run.sh sends one), this mod
// works next to it and prints "spells-status-test: PASS|FAIL|INFO ..." and "spells-status-test: done":
//  - K12, VFX parameters read on the server: a clone made with WithVfxParameters spawns with its block; VfxCarried.Tint
//    on the template changes what the next one spawns with; VfxCarried.SetParameter on one entity writes its own block;
//    a status whose OnApply VFX has a tint, a size and a radius spawns a carrier whose block says so. What the replication
//    registry says of the entity's parameter component is an INFO line (whether players' games get a server-side change).
//  - K5: an absorb shield on a Vukah takes hits until its pool is used up, and its OnAbsorb hits the attacker back.
//  - K6: root is Movement_Mod down by 1 (the game clamps the speed at 0); a stun holds a Vukah (its Kiln.CreatureControl
//    hold is granted) and lets it go when it ends.
using System.Diagnostics;
using Kiln;

namespace SpellsStatusTest;

public sealed class SpellsStatusTestMod : Mod
{
    private const string Me = "spells-status-test";
    // the game's Base_Orb VFX, which VFX_Dummy_Impact carries: radius (float, 0), lifetime (4), scaleMultiplier (8), color (12)
    private static readonly Guid Orb = Guid.Parse("081baeeb-9e25-4eda-82a9-57307bfda3dd");
    private static readonly Guid OrbClone = Guid.Parse("5b0c7e21-3f8d-4a6e-9c12-7d4e8f0a1b63");
    private int _pass, _fail;
    private readonly List<ImpactSpawnEvent> _spawns = [];
    private readonly List<EntityId> _spawned = [];
    private BlockHandle _ward = null!, _fireWard = null!, _snare = null!, _daze = null!, _lit = null!;

    public override void OnLoad()
    {
        _ward = Blocks.Define("ward", new StatusBlock
        {
            Name = "Ward", Kind = StatusKind.Buff, Seconds = 60, Refreshes = false,
            Absorbs = new AbsorbBlock { Amount = 40, OnAbsorb = [new EffectBlock { Damage = Damage.Fire(5), Flinch = Flinch.None }] },
        });
        _fireWard = Blocks.Define("fire-ward", new StatusBlock
        {
            Name = "Fire Ward", Kind = StatusKind.Buff, Seconds = 60, Absorbs = new AbsorbBlock { Amount = 100, Types = [DamageType.Fire] },
        });
        _snare = Blocks.Define("snare", new StatusBlock { Name = "Snare", Seconds = 30, Controls = StatusControl.Root });
        _daze = Blocks.Define("daze", new StatusBlock { Name = "Daze", Seconds = 8, Controls = StatusControl.Stun });
        _lit = Blocks.Define("lit", new StatusBlock
        {
            Name = "Lit", Seconds = 2,
            OnApply = [new EffectBlock { Vfx = VfxRef.Game("VFX_Dummy_Impact") with { Tint = "#ff0000", Size = 2, Parameters = new() { ["radius"] = 3f } } }],
        });
        Content.Templates.Define(new GameDataClone { Guid = OrbClone, Name = $"{Me}.orb", Base = "VFX_Dummy_Impact" }
            .WithVfxParameters(VfxId.Of(Orb), new VfxParams().Set("radius", 5f).Set("color", new Color(0, 255, 0))));
        Events.On<ImpactNativeEvent>(e =>
        {
            if (e is ImpactSpawnEvent s) lock (_spawns) _spawns.Add(s);
        });
        _ = Run();
    }

    private void Info(string s) => Log.Info($"{Me}: INFO " + s);
    private void Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"{Me}: {(ok ? "PASS" : "FAIL")} {what}");
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            while ((Abilities.Status?.ProgramsTotal ?? 0) < 500 && sw.Elapsed.TotalSeconds < 360) await Steps(10);
            EntityId bot = EntityId.None;
            WorldPosition anchor = default;
            while (sw.Elapsed.TotalSeconds < 900)
            {
                var p = Players.All.FirstOrDefault();
                if (p is not null && World.Position(p.Entity) is { } at)
                {
                    bot = p.Entity;
                    anchor = at;
                    break;
                }
                await Steps(15);
            }
            if (bot.IsNone) { Check(false, "a lab bot joined (no player came within 15 minutes)"); return; }
            Info($"anchor: player {bot} at {anchor}; catalog {Vfx.GameLayouts.Count} game VFX, {Vfx.GameLayoutsSource}");
            await Steps(60);
            await TestVfx(anchor, bot);
            await TestShield(anchor, bot);
            await TestControls(anchor, bot);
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

    private static WorldPosition Near(WorldPosition a, double dx, double dz) => new(a.X + dx, a.Y + 1, a.Z + dz);

    private async Task<EntityId> Make(string template, WorldPosition at)
    {
        var e = await Spawn.Entity(template, at, 0, new SpawnOptions { Tag = Me, Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        await Steps(10);
        return e;
    }

    private static uint F(float f) => BitConverter.SingleToUInt32Bits(f);
    private static string Words(uint[]? w) => w == null ? "none" : string.Join(",", w.Take(5).Select(x => x.ToString("x8")));

    // ---------------------------------------------------------------------------------------------- K12 ---------------

    private async Task TestVfx(WorldPosition anchor, EntityId bot)
    {
        var layout = Vfx.Layout(VfxId.Of(Orb));
        Check(layout?.Find("radius")?.Offset == 0 && layout.TintParameter?.Offset == 12 && layout.SizeParameter?.Name == "scaleMultiplier",
            $"the catalog lays out {Orb} on a server with no VFX: {layout?.Describe()}");
        var template = Content.Templates.Get(OrbClone);
        Check(template != null, $"the clone {Me}.orb is registered");
        if (template == null) return;

        var first = await Make($"{Me}.orb", Near(anchor, 4, 0));
        var block = VfxCarried.ParametersOf(first);
        Check(block != null && block[0] == F(5) && block[3] == 0xff00ff00u,
            $"a clone made with WithVfxParameters spawns with its block (radius 5, green): {Words(block)}");

        var changed = VfxCarried.Tint(template, new Color(0, 0, 255));
        await Steps(5);
        var second = await Make($"{Me}.orb", Near(anchor, 5, 0));
        var tinted = VfxCarried.ParametersOf(second);
        Check(changed == 1 && tinted != null && tinted[3] == 0xffff0000u, $"VfxCarried.Tint on the template: {changed} word, the next one spawns blue: {Words(tinted)}");

        var write = await VfxCarried.SetParameter(second, "radius", 7f);
        await Steps(2);
        var own = VfxCarried.ParametersOf(second);
        Check(write.Status == WorldWriteStatus.Written && own != null && own[0] == F(7) && own[3] == 0xffff0000u,
            $"VfxCarried.SetParameter on one entity writes its own block ({write.Status}): {Words(own)}; the other keeps {Words(VfxCarried.ParametersOf(first))}");
        try
        {
            var repl = Replication.Component(Vfx.EntityParametersComponent);
            Info($"replication registry: {Vfx.EntityParametersComponent} {repl?.ToString() ?? "unknown"}; {Vfx.TemplateParametersComponent} {Replication.Component(Vfx.TemplateParametersComponent)?.ToString() ?? "unknown"}");
        }
        catch (Exception e) { Info($"replication registry: {e.Message}"); }
        try
        {
            VfxCarried.SetParameter(template, "radius", new Color(255, 255, 255));
            Check(false, "a wrong type on a template is refused");
        }
        catch (ArgumentException e) { Check(e.Message.Contains("radius"), $"a wrong type on a template is refused: {e.Message}"); }

        // a status's OnApply VFX with a tint, a size and a radius: its carrier's block, read on the spawned carrier
        var target = await Make("Enemy_Vukah_Melee", Near(anchor, 6, 3));
        lock (_spawns) _spawns.Clear();
        await Abilities.ApplyBuff(target, _lit.Guid, source: bot);
        await Steps(15);
        List<ImpactSpawnEvent> seen;
        lock (_spawns) seen = _spawns.Where(s => !s.Spawned.IsNone && World.Exists(s.Spawned)).ToList();
        var carried = seen.Select(s => (s, VfxCarried.ParametersOf(s.Spawned))).FirstOrDefault(x => x.Item2 is { } w && w[3] == 0xff0000ffu);
        Check(carried.Item2 is { } c && c[0] == F(3) && c[2] == F(2),
            $"a status's VFX with tint, size and radius spawns a carrier with them (radius 3, scaleMultiplier 2, red): {Words(carried.Item2)} of {seen.Count} spawn(s)");
    }

    // ---------------------------------------------------------------------------------------------- K5 ----------------

    private static int HealthOf(EntityId e) => Combat.GetHealth(e)?.Current ?? -1;

    private async Task TestShield(WorldPosition anchor, EntityId bot)
    {
        var holder = await Make("Enemy_Vukah_Melee", Near(anchor, -5, 4));
        // the bot hits: OnAbsorb's hit back has the Vukah as its caster, and a Vukah's hit on another is filtered by faction
        var attacker = bot;
        await Abilities.ApplyBuff(holder, _ward.Guid, source: bot);
        await Steps(15);
        Check(Blocks.StatusOn(holder, _ward)?.ShieldLeft == 40, $"the shield starts full: {Blocks.StatusOn(holder, _ward)}");
        var before = HealthOf(holder);
        var attackerBefore = HealthOf(attacker);
        await Combat.Damage(holder, 25, attacker);
        await Steps(25);
        var after = HealthOf(holder);
        Check(before > 0 && after == before, $"a hit of 25 is absorbed whole: health {before} -> {after}, {Blocks.StatusOn(holder, _ward)}");
        Check(Blocks.StatusOn(holder, _ward)?.ShieldLeft == 15, $"the pool is 15: {Blocks.StatusOn(holder, _ward)}");
        Check(HealthOf(attacker) < attackerBefore, $"OnAbsorb hits the attacker back: {attackerBefore} -> {HealthOf(attacker)}");
        await Combat.Damage(holder, 25, attacker);
        await Steps(5);
        var last = HealthOf(holder);
        Check(after - last == 10, $"the next 25 takes the last 15, 10 go through: health {after} -> {last}, {Blocks.StatusOn(holder, _ward)}");

        // a fire shield takes only fire: Kiln's own damage (Combat.Damage) is of no type
        var other = await Make("Enemy_Vukah_Melee", Near(anchor, -5, 7));
        await Abilities.ApplyBuff(other, _fireWard.Guid, source: bot);
        await Steps(15);
        var o0 = HealthOf(other);
        await Combat.Damage(other, 12, attacker);
        await Steps(5);
        Check(o0 - HealthOf(other) == 12 && Blocks.StatusOn(other, _fireWard)?.ShieldLeft == 100,
            $"a fire-only shield lets untyped damage through: health {o0} -> {HealthOf(other)}, {Blocks.StatusOn(other, _fireWard)}");
    }

    // ---------------------------------------------------------------------------------------------- K6 ----------------

    private async Task TestControls(WorldPosition anchor, EntityId bot)
    {
        var rooted = await Make("Enemy_Vukah_Melee", Near(anchor, 3, -6));
        var speed0 = AttributeValues.Read(rooted, GameAttributes.Movement_Mod)?.Value;
        await Abilities.ApplyBuff(rooted, _snare.Guid, source: bot);
        await Steps(15);
        var speed1 = AttributeValues.Read(rooted, GameAttributes.Movement_Mod)?.Value;
        Info($"Movement_Mod on a Vukah: {speed0} -> {speed1} (Movement_Speed = Clamp(Movement_Mod, 0, 100))");
        Check(speed0 is { } s0 && speed1 is { } s1 && Math.Abs(s0 - s1 - 1) < 1e-3, $"root lowers a Vukah's Movement_Mod by 1: {speed0} -> {speed1}");

        var stunned = await Make("Enemy_Vukah_Melee", Near(anchor, 5, -6));
        await Abilities.ApplyBuff(stunned, _daze.Guid, source: bot);
        var held = false;
        var clock = Stopwatch.StartNew();
        while (clock.Elapsed.TotalSeconds < 7 && !held)
        {
            await Steps(5);
            held = Blocks.StatusOn(stunned, _daze)?.Held == true;
        }
        Check(held, $"a stun holds the Vukah after {clock.Elapsed.TotalSeconds:0.0} s: {Blocks.StatusOn(stunned, _daze)} (Kiln.CreatureControl: {Capabilities.Why("creature_control")})");
        var p0 = World.Position(stunned);
        await Steps(40);
        var p1 = World.Position(stunned);
        Info($"held Vukah: {p0} -> {p1}");
        clock.Restart();
        while (clock.Elapsed.TotalSeconds < 15 && Blocks.StatusOn(stunned, _daze) != null) await Steps(10);
        Check(Blocks.StatusOn(stunned, _daze) == null, $"the stun lets it go when it ends ({clock.Elapsed.TotalSeconds:0.0} s)");
    }
}
