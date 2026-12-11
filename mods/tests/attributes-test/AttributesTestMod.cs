// SPDX-License-Identifier: MIT
// Lab only. /at commands, typed by a lab bot (tools/labbot: bot.command("at ...")), for mods/tests/attributes-test/drive.py:
//   at check    reads the bot's attributes through Player.Attribute (kiln.attributes) and Player.Attributes (the screen)
//   at apply    puts on "attr-walk": Modifies by stand-in GUIDs (Movement_Walk, Movement_SwimRun) and real ones
//               (ManaCostMod, DamageModAgainst_Faction_Skeleton), after noting each value
//   at after    the values moved by exactly the status's amounts, and the screen's copy followed
//   at clear    takes the status off;  at cleared: the values are back
// Every check prints "attributes-test: PASS ..." or "attributes-test: FAIL ..." to kiln.log and to the reply.
using Kiln;

namespace AttributesTest;

public sealed class AttributesTestMod : Mod
{
    private IDisposable? _cmd;
    private BlockHandle<StatusBlock>? _walk;
    private readonly Dictionary<uint, double> _before = new();

    private static readonly (AttributeId Attribute, double By)[] Changes =
    [
        (GameAttributes.Movement_Walk, 0.5),        // no GUID in the game's data: Kiln's stand-in
        (GameAttributes.Movement_SwimRun, 1.0),     // no GUID either; shown on the screen (movementSwim)
        (GameAttributes.ManaCostMod, -0.2),         // the game's own GUID
        (GameAttributes.DamageModAgainst_Faction_Skeleton, 0.15),
    ];

    public override void OnLoad()
    {
        _walk = Blocks.Define("attr-walk", new StatusBlock
        {
            Name = "Attribute Lab", Seconds = 600, Kind = StatusKind.Buff,
            Modifies = Changes.ToDictionary(c => Stat.Of(c.Attribute), c => c.By),
        });
        _cmd = Commands.Register("at", Run, CommandPermission.Admin, usage: "check | apply | after | clear | cleared", description: "attributes-test (lab)");
        Log.Info($"attributes-test: INFO loaded; {GameAttributes.All.Count} attributes from {GameAttributes.GameBuild}; stand-ins "
                 + string.Join(", ", Changes.Select(c => $"{c.Attribute.Name}={c.Attribute.Guid}{(c.Attribute.Info!.GuidIsStandIn ? " (stand-in)" : "")}")));
    }

    public override void OnUnload() => _cmd?.Dispose();

    private void Check(CommandContext c, bool ok, string what)
    {
        var line = (ok ? "PASS " : "FAIL ") + what;
        Log.Info("attributes-test: " + line);
        c.Reply(line);
    }

    private void Info(CommandContext c, string what)
    {
        Log.Info("attributes-test: INFO " + what);
        c.Reply("INFO " + what);
    }

    private static bool Near(double? a, double b, double eps = 1e-4) => a is { } x && Math.Abs(x - b) <= eps;

    private void Run(CommandContext c)
    {
        var player = Players.Find(c.Source.Player);
        if (player is null)
        {
            Check(c, false, "the command's source is a player");
            return;
        }
        switch (c.Args.Count > 0 ? c.Args[0] : "")
        {
            case "check": RunCheck(c, player); break;
            case "apply": RunApply(c, player); break;
            case "after": RunAfter(c, player, applied: true); break;
            case "clear": _ = Abilities.RemoveBuff(player.Entity, _walk!.Id); Info(c, "clear sent"); break;
            case "cleared": RunAfter(c, player, applied: false); break;
            default: c.Reply("at check | apply | after | clear | cleared"); break;
        }
    }

    private void RunCheck(CommandContext c, Player p)
    {
        var st = AttributeValues.Status;
        Check(c, st.Ready && st.Attributes == GameAttributes.All.Count, $"kiln.attributes ready: {st}");
        var sprint = p.Attribute(GameAttributes.Movement_Sprint);
        Info(c, $"{sprint}; walk {p.Attribute(GameAttributes.Movement_Walk)}; level {p.Attribute(GameAttributes.Level)}");
        Check(c, Near(p.Attribute(GameAttributes.CritChance_Max)?.Value, 0.75), $"CritChance_Max is the player's 0.75: {p.Attribute(GameAttributes.CritChance_Max)?.Value}");
        Check(c, p.Attribute(GameAttributes.Level)?.Value >= 1, "Level read");
        Check(c, p.Attribute(GameAttributes.ManaRechargeMod) is null, "ManaRechargeMod is not on players (null)");
        Check(c, p.Attribute(GameAttributes.Health_Max) is { Value: > 0, Type: AttributeValueType.Int32 } hm && hm.Group == GameAttributes.Health,
            $"Health_Max read as an int of the Health group: {p.Attribute(GameAttributes.Health_Max)}");
        try
        {
            p.Attribute(new AttributeId(0x12345678));
            Check(c, false, "an unknown id throws");
        }
        catch (ArgumentException)
        {
            Check(c, true, "an unknown id throws");
        }
        var many = AttributeValues.ReadMany(p.Entity, [GameAttributes.Strength, GameAttributes.ManaRechargeMod, GameAttributes.Movement_Run]);
        Check(c, many.Length == 3 && many[0] is not null && many[1] is null && many[2] is not null, "ReadMany: one null among three");
        // every attribute at once, into a span (the native side keeps each group's component for the call), against Read
        var all = GameAttributes.All.Select(a => a.Id).ToArray();
        var into = new AttributeValue?[all.Length];
        var n = AttributeValues.ReadMany(p.Entity, all, into);
        var agree = 0;
        for (var i = 0; i < all.Length; i++)
            if (into[i] is { } v ? p.Attribute(all[i]) is { } r && r.Bits == v.Bits : p.Attribute(all[i]) is null) agree++;
        Check(c, n >= 290 && agree == all.Length, $"ReadMany into a span: {n} of {all.Length} read, {agree} agree with Read");

        var s = p.Attributes();
        Check(c, s is not null, "Player.Attributes read the screen's data");
        if (s is null) return;
        Info(c, s.ToString());
        Check(c, s.Origin == PlayerStateOrigin.Server, $"origin {s.Origin}");
        Check(c, s.FieldNames.Count() >= 118, $"{s.FieldNames.Count()} NetworkPlayerAttributes fields from the game's reflection");
        Check(c, Near(s.Health.Value, p.Attribute(GameAttributes.Health)!.Value.Value, 0.5), $"screen health {s.Health.Value} = attribute {p.Attribute(GameAttributes.Health)?.Value}");
        Check(c, Near(s.Level.Value, p.Attribute(GameAttributes.Level)!.Value.Value), $"screen level {s.Level.Value}");
        Check(c, Near(s.SprintSpeed.Value, sprint?.Value ?? -1), $"screen sprint {s.SprintSpeed.DisplayValue} = attribute");
        Check(c, Near(s.CritChance.Value, p.Attribute(GameAttributes.CritChance)?.Value ?? -1), $"screen crit {s.CritChance.DisplayValue}");
        Check(c, Near(s.MeleeDamage.Value, p.Attribute(GameAttributes.MeleeDamageMod)?.Value ?? -1, 0.006), $"screen melee {s.MeleeDamage.DisplayValue} (hundredths)");
        Check(c, s.Block.IsKnown, $"Block known on the server: {s.Block.DisplayValue}");
        // the rows the screen computes outside its data (formulas from the client's code)
        var flame = WorldProgress.FlameLevel;
        Check(c, s.PassageLevel.IsKnown && flame is { } fl && Near(s.PassageLevel.Value, fl), $"Passage Level {s.PassageLevel.DisplayValue} = the world's Flame level {flame}");
        var heat = s.BodyHeat.Value;
        var heatMax = s.BodyHeatMax.Value;
        Check(c, Near(s.FrostBuildUp.Value, heatMax > 0 ? 1 - heat / heatMax : 1), $"Frost Build-Up {s.FrostBuildUp.DisplayValue} = 1 - {heat}/{heatMax}");
        var want = Math.Truncate(((s.FrostResistance.Value + 1) * 95 - 75) * (heatMax > 0 ? heat / heatMax : 1));
        Check(c, s.FrostResistanceDuration.IsKnown, $"Frost Resistance Duration known: {s.FrostResistanceDuration.DisplayValue} (at frost resistance {s.FrostResistance.Value}; the game's table and presets give {want} s)");
        Info(c, $"Stat texts: {Stat.CritChanceMelee.DisplayChange(0.05)} {Stat.CritChanceMelee.DisplayName}; {Stat.Of(GameAttributes.Movement_SwimRun).DisplayChange(1)} {Stat.Of(GameAttributes.Movement_SwimRun).DisplayName}");
        foreach (var r in s.Rows) Log.Info($"attributes-test: ROW {r.Tab} {r.Key} = {r.Value} ({r.DisplayValue}) [{r.Label}]");
    }

    private void RunApply(CommandContext c, Player p)
    {
        _before.Clear();
        foreach (var (a, _) in Changes)
            if (p.Attribute(a) is { } v) _before[a.Value] = v.Value;
        Check(c, _before.Count == Changes.Length, $"noted {_before.Count} values: {string.Join(", ", _before.Select(kv => $"{new AttributeId(kv.Key).Name}={kv.Value}"))}");
        var grant = Abilities.GrantBuff(p.Entity, _walk!.Id, TimeSpan.FromSeconds(600));
        grant.ContinueWith(t => Log.Info($"attributes-test: INFO grant {(t.IsCompletedSuccessfully ? t.Result.ToString() : t.Exception?.GetBaseException().Message)}"));
        Info(c, $"granting {_walk} (0x{_walk.Id:x8})");
    }

    private void RunAfter(CommandContext c, Player p, bool applied)
    {
        foreach (var (a, by) in Changes)
        {
            var now = p.Attribute(a)?.Value;
            var want = _before.TryGetValue(a.Value, out var b) ? b + (applied ? by : 0) : double.NaN;
            Check(c, Near(now, want, 1e-3), $"{a.Name}{(a.Info!.GuidIsStandIn ? " (stand-in GUID)" : "")}: {now} {(applied ? "after" : "back to")} {want}");
        }
        if (p.Attributes() is { } s)
        {
            var swim = p.Attribute(GameAttributes.Movement_SwimRun)?.Value;
            Check(c, Near(s.SwimSpeed.Value, swim ?? -1), $"the screen's swim speed follows: {s.SwimSpeed.DisplayValue}");
            Check(c, Near(s.ManaCost.Value, p.Attribute(GameAttributes.ManaCostMod)?.Value ?? -1, 0.006), $"the screen's mana cost follows: {s.ManaCost.DisplayValue}");
            Check(c, Near(s.DamageVsHollow.Value, p.Attribute(GameAttributes.DamageModAgainst_Faction_Skeleton)?.Value ?? -1, 0.006), $"the screen's damage against Hollow follows: {s.DamageVsHollow.DisplayValue}");
        }
        else Check(c, false, "Player.Attributes after");
    }
}
