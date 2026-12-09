// SPDX-License-Identifier: MIT
// The /creature commands (admins). Kiln registers /creature automatically from the first service tick (owner "kiln",
// permission node kiln.command.creature, Admin) so solo hosts, co-op players, and dedicated servers have it out of the
// box. A mod that also calls CreatureAdminCommands.Register() shares Kiln's registration, and disposing or unloading
// that mod never removes /creature. What the commands change on creatures is a layer of the command's own owner, not
// of a mod: /creature reset drops it on one creature.
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text;

namespace Kiln;

/// <summary>The <c>/creature</c> command tree (admins only; permission node <c>kiln.command.creature</c>).</summary>
public static class CreatureAdminCommands
{
    private static readonly string[] Fields =
        ["level", "faction", "scale", "xp", "speed", "damage", "home", "loot-labels", "loot-slots", "loot-off", "feature-on",
         "feature-off", "arsenal"];

    /// <summary>Who owns the layers, AI overrides, attack overrides and guard orders the commands make.</summary>
    internal static readonly Creatures.OwnerKey Owner = Creatures.OwnerKey.Named("kiln.creatures:command");

    /// <summary>Asks for <c>/creature</c> on behalf of the calling mod. Kiln holds a built-in registration from the first
    /// service tick, so mod calls share the same command and their dispose or unload leaves <c>/creature</c> active.</summary>
    public static CommandRegistration Register() =>
        Commands.RegisterShared("creature", Tree, CommandPermission.Admin, "Kiln creatures (kiln.creatures)", Released);

    internal static void Start()
    {
        try
        {
            BuiltInHolder.Ensure();
        }
        catch (Exception e) when (e is FileNotFoundException or FileLoadException or TypeLoadException or InvalidOperationException)
        {
            Backend.Current.Log(0, LogLevel.Warn, $"kiln.creatures: /creature is not available: {e.Message}");
        }
    }

    private static class BuiltInHolder
    {
        internal static CommandRegistration? Registration { get; private set; }

        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Ensure()
        {
            if (Registration is not null) return;
            var outer = ModContext.CurrentMod;
            ModContext.CurrentMod = null;
            try
            {
                Registration = Register();
                Chat.EnsureSubscribedFor("creature");
            }
            finally { ModContext.CurrentMod = outer; }
        }
    }

    // The last mod that asked let go: the command's changes and guard orders end with it.
    private static unsafe void Released()
    {
        Guarding.Retire(Owner);
        Creatures.ForgetHolds(Owner.Native);
        var t = CreaturesNative.T;
        if (t != null) t->ReleaseOwner(Owner.Native);
    }

    private static CreatureRef Of(EntityId e) => new(e, Owner);

    private static LiteralNode Tree()
    {
        var root = Commands.Literal("creature").Describe("creatures: inspect, change, variants, AI, commands")
            .Executes(StatusCmd)
            .Then(Commands.Literal("status").Describe("what kiln.creatures can do here").Executes(StatusCmd))
            .Then(Commands.Literal("near").Describe("creatures near you (or x y z), radius in metres")
                .Executes(Near)
                .Then(Commands.Argument("radius", Arg.Double(1, 2000)).Executes(Near)
                    .Then(Commands.Argument("at", Arg.Position()).Executes(Near))))
            .Then(Commands.Literal("inspect").Describe("everything about one creature")
                .Then(Commands.Argument("entity", Arg.Entity()).Executes(Inspect)))
            .Then(Commands.Literal("set").Describe("changes a value: " + string.Join(", ", Fields) + ", resist:<kind>")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("field", Arg.Word())
                        .Then(Commands.Argument("value", Arg.Greedy()).Executes(Set)))))
            .Then(Commands.Literal("ai").Describe("reads or sets a private AI setting (path, e.g. aggroSetup.viewRange)")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("path", Arg.Word()).Executes(AiGet)
                        .Then(Commands.Argument("value", Arg.Greedy()).Executes(AiSet)))))
            .Then(Commands.Literal("reset").Describe("drops what /creature changed on a creature")
                .Then(Commands.Argument("entity", Arg.Entity()).Executes(Reset)))
            .Then(Commands.Literal("spawn").Describe("spawns a variant or template at you, a player, or x y z")
                .Then(Commands.Argument("template", Arg.Suggest(SuggestTemplates)).Describe("variant id, template name, display name, or GUID").Executes(SpawnCmd)
                    .Then(Commands.Argument("count", Arg.Int()).Describe("how many to spawn (at least 1)").Executes(SpawnCmd)
                        .Then(Commands.Argument("player", Arg.Suggest(SuggestPlayers)).Describe("online player name, SteamID64, #entityId, or @s").Executes(SpawnCmd))
                        .Then(Commands.Argument("at", Arg.Position()).Describe("world position x y z").Executes(SpawnCmd)))
                    .Then(Commands.Argument("player", Arg.Suggest(SuggestPlayers)).Describe("online player name, SteamID64, #entityId, or @s").Executes(SpawnCmd))
                    .Then(Commands.Argument("at", Arg.Position()).Describe("world position x y z").Executes(SpawnCmd))))
            .Then(Commands.Literal("variants").Describe("registered variants and spawn rules").Executes(Variants))
            .Then(Commands.Literal("catalog").Describe("creature templates matching a filter")
                .Then(Commands.Argument("filter", Arg.Word()).Executes(Catalog)))
            .Then(Commands.Literal("cmd").Describe("attack <target> | guard [target] [eventonly|nocatchup|nodefend] | stopguard <target> | stay | heal | moveto x y z")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("action", Arg.Choice("attack", "guard", "stopguard", "stay", "heal", "moveto"))
                        .Executes(Cmd)
                        .Then(Commands.Argument("rest", Arg.Greedy()).Executes(Cmd)))))
            .Then(Commands.Literal("watch").Describe("logs a creature's AI state, path walker and guard order every 0.4 s (seconds, 0 = stop)")
                .Then(Commands.Argument("entity", Arg.Entity()).Executes(WatchCmd)
                    .Then(Commands.Argument("seconds", Arg.Double(0, 3600)).Executes(WatchCmd))))
            .Then(Commands.Literal("ready").Describe("lab only: holds a creature ready for gameplay (on/off)")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("on", Arg.Bool()).Executes(Ready))))
            .Then(Commands.Literal("rules").Describe("rules and arsenals: what resolved, what ran; with an entity, its arsenal")
                .Executes(RulesCmd)
                .Then(Commands.Argument("entity", Arg.Entity()).Executes(RulesCmd)))
            .Then(Commands.Literal("attack").Describe("overrides a creature's attack: force <index> | allow <i,j,...> | natural | clear")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("how", Arg.Choice("force", "allow", "natural", "clear")).Executes(AttackCmd)
                        .Then(Commands.Argument("which", Arg.Word()).Executes(AttackCmd)))))
            .Then(Commands.Literal("aiswitch").Describe("turns a creature's AI off or on: the body keeps running, decisions stop")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("on", Arg.Bool()).Executes(AiSwitchCmd))))
            .Then(Commands.Literal("target").Describe("makes another entity the creature's combat target")
                .Then(Commands.Argument("entity", Arg.Entity())
                    .Then(Commands.Argument("target", Arg.Entity()).Executes(TargetCmd))));
        return root;
    }

    private static void Require()
    {
        if (!Creatures.Available) throw new CommandException("kiln.creatures is not available on this server");
    }

    private static WorldPosition Here(CommandContext c)
    {
        if (c.TryGet<WorldPosition>("at", out var at)) return at;
        if (!c.Source.Player.IsNone && TryGetPlayerLocation(c.Source.Player, null, out var p, out _)) return p;
        throw new CommandException("give a position (x y z): the console has none");
    }

    private static void StatusCmd(CommandContext c)
    {
        var s = Creatures.Status ?? throw new CommandException("kiln.creatures is not available on this server");
        c.Reply($"kiln.creatures: slots {On(s.Slots)}, AI hooks {On(s.AiHooks)}, reflection {On(s.Reflection)}, commands {On(s.Commands)}, " +
                $"marks {On(s.Marks)}, arsenals {s.ArsenalCount}; catalog {s.Catalog} ({s.CatalogLoaded} loaded); " +
                $"{s.Entities} creatures changed ({s.Layers} layers, {s.PrivateCopies} private copies); " +
                $"{CreatureVariants.All.Count} variants, {CreatureVariants.SpawnRules.Count} spawn rules");
        static string On(bool b) => b ? "on" : "off";
    }

    private static void RulesCmd(CommandContext c)
    {
        Require();
        var s = Arsenals.RulesState ?? throw new CommandException("kiln.creatures is not available on this server");
        if (c.Has("entity"))
        {
            var cr = Of(c.Get<EntityId>("entity"));
            var a = Arsenals.Info(cr.Arsenal) ?? throw new CommandException($"{cr.Entity}: its arsenal {cr.Arsenal} is not in the registry");
            var text = new StringBuilder($"{cr.Entity}: arsenal {a.Id} ({(a.IsKiln ? "Kiln's" : "the game's")}), AI {(cr.AiEnabled ? "on" : "off")}, phase {cr.Phase:x8}");
            foreach (var x in a.Attacks) text.Append($"\n  attack {x.Index}: sequence {x.Sequence} ({RuleIds.Fnv(x.Sequence):x8}), style 0x{x.Style:x}");
            foreach (var r in a.Rules) text.Append($"\n  rule {r.Index}: mode {(RuleMode)r.Mode}, {r.When} condition(s), {r.Actions} action(s)");
            foreach (var p in a.Problems) text.Append($"\n  problem: {p}");
            c.Reply(text.ToString());
            return;
        }
        c.Reply($"rules: writer {On(s.Writer)}, dispatcher {On(s.Dispatcher)} (hooks {On(s.RuleHooks)}), attack overrides {On(s.Attacks)} (hooks {On(s.AttackHooks)}), AI switch {On(s.AiSwitch)}; " +
                $"{s.Arsenals} Kiln arsenals, map {s.MapCount}/{s.MapCapacity}; table {s.Tracked} creatures, {s.Overrides} overrides, {s.AiOff} AI off\n" +
                $"  constraints {s.Constraints} ({s.ConstraintsTrue} true), actions {s.Actions} ({s.ActionsDropped} dropped); selects {s.Selects} (forced {s.SelectsForced}, refused {s.SelectsFiltered}, waited {s.PicksWaiting}); " +
                $"starts {s.Starts} (against an override {s.StartsOffOverride}), follow-ups refused {s.FollowupsRefused}, sequences refused {s.SequencesRefused}");
        static string On(bool b) => b ? "on" : "off";
    }

    private static void AttackCmd(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var how = c.Get<string>("how");
        var which = c.GetOrDefault("which", "");
        var a = Of(e).Attacks;
        try
        {
            switch (how)
            {
                case "force":
                    if (!int.TryParse(which, CultureInfo.InvariantCulture, out var i) || i < 0)
                        throw new CommandException("force <attack index>; /creature rules <entity> lists them");
                    a.Force(i);
                    break;
                case "allow":
                    try { a.Allow(which.Split(',', StringSplitOptions.RemoveEmptyEntries).Select(x => int.Parse(x, CultureInfo.InvariantCulture)).ToArray()); }
                    catch (FormatException) { throw new CommandException("allow <i,j,...>"); }
                    break;
                case "natural":
                    a.Natural();
                    break;
                default:
                    a.Clear();
                    break;
            }
        }
        catch (ArgumentOutOfRangeException ex) when (how == "force")
        {
            throw new CommandException($"{e}: its arsenal has no attack {ex.ActualValue}; /creature rules {e} lists them");
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or KeyNotFoundException)
        {
            throw new CommandException(ex.Message);
        }
        c.Reply($"{e}: attack override {how} {which}");
    }

    private static void AiSwitchCmd(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var cr = Of(e);
        cr.AiEnabled = c.Get<bool>("on");
        c.Reply($"{e}: AI {(cr.AiEnabled ? "on" : "off")}, state {cr.State}");
    }

    private static void TargetCmd(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var t = c.Get<EntityId>("target");
        Of(e).PreferTarget(t, 10);
        c.Reply($"{e}: holds {t} as its target for 10 s");
    }

    private static void Near(CommandContext c)
    {
        Require();
        var at = Here(c);
        var r = c.GetOrDefault("radius", 40.0);
        var list = Creatures.Near(at, r);
        if (list.Count == 0)
        {
            c.Reply($"no creatures within {r:0} m of {at}");
            return;
        }
        var sb = new StringBuilder($"{list.Count} creature(s) within {r:0} m of {at}:");
        foreach (var e in list.Take(12))
        {
            var i = Of(e).Inspect();
            if (i is null) continue;
            var d = World.TryGetPosition(e, out var p) ? p.DistanceTo(at) : 0;
            sb.Append($"\n  {e} {i.TemplateName} lvl {i.Level} {i.Faction} {(i.HasAi ? i.State.ToString() : "")} {d:0} m");
        }
        c.Reply(sb.ToString());
    }

    private static void Inspect(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var i = Of(e).Inspect() ?? throw new CommandException($"no entity {e}");
        var v = CreatureVariants.Of(e);
        c.Reply($"{e} {i.TemplateName} ({i.Kind}){(v is null ? "" : $" variant {v.Id}")}: level {i.Level}/{i.LevelMax}, " +
                $"health {i.Health}/{i.HealthMax}, faction {i.Faction}, scale {i.Scale:0.##}, xp x{i.XpFactor:0.##}, " +
                $"speed x{i.SpeedFactor:0.##}, damage x{i.DamageMultiplier:0.##}" +
                (i.HasAi ? $"\n  AI {i.State}, awareness {i.AwarenessState} {i.Awareness:0.##}, target {i.Target}, guard {i.Guard}, " +
                           $"home {i.Home}, features +{i.EnabledFeatures} -{i.DisabledFeatures}" : "") +
                $"\n  loot {i.LootLabels} slots {i.LootSlotsMin}-{i.LootSlotsMax}{(i.LootDisabled ? " (off)" : "")}; " +
                $"{i.Layers} layer(s), {i.PrivateCopies} private copy(ies){(i.Dead ? ", dead" : "")}{(i.Ready ? ", ready" : "")}" +
                $"{(i.ForcedReady ? " (forced)" : "")}");
    }

    private static void Set(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var field = c.Get<string>("field").ToLowerInvariant();
        var value = c.Get<string>("value").Trim();
        var cr = Of(e);
        try
        {
            switch (field)
            {
                case "level": cr.Level = int.Parse(value, CultureInfo.InvariantCulture); break;
                case "faction":
                    cr.Faction = Enum.TryParse<Faction>(value, true, out var f) ? f : throw new CommandException($"unknown faction '{value}'");
                    break;
                case "scale": cr.Scale = F(value); break;
                case "xp": cr.XpFactor = F(value); break;
                case "speed": cr.SpeedFactor = F(value); break;
                case "damage": cr.DamageFactor = F(value); break;
                case "home": cr.Home = Pos(value); break;
                case "loot-labels": cr.Loot.Labels = Guid.Parse(value); break;
                case "loot-slots":
                {
                    var p = value.Split(' ', ',', '-');
                    cr.Loot.Slots = (int.Parse(p[0], CultureInfo.InvariantCulture), int.Parse(p[^1], CultureInfo.InvariantCulture));
                    break;
                }
                case "loot-off": cr.Loot.Disabled = value is "1" or "true" or "on" or "yes"; break;
                case "feature-on": cr.Features.Enable(Features(value)); break;
                case "feature-off": cr.Features.Disable(Features(value)); break;
                case "arsenal": cr.Arsenal = Guid.Parse(value); break;
                default:
                    if (field.StartsWith("resist:") && Enum.TryParse<DamageKind>(field[7..], true, out var k))
                    {
                        cr.Resistance[k] = F(value);
                        break;
                    }
                    throw new CommandException($"unknown field '{field}' ({string.Join(", ", Fields)}, resist:<kind>)");
            }
        }
        catch (Exception ex) when (ex is ArgumentException or FormatException or NotSupportedException or KeyNotFoundException)
        {
            throw new CommandException(ex.Message);
        }
        c.Reply($"{e}: {field} = {value}");
    }

    private static float F(string s) => float.Parse(s, CultureInfo.InvariantCulture);

    private static WorldPosition Pos(string s)
    {
        var p = s.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        if (p.Length != 3) throw new CommandException("give x y z");
        return new WorldPosition(double.Parse(p[0], CultureInfo.InvariantCulture), double.Parse(p[1], CultureInfo.InvariantCulture),
            double.Parse(p[2], CultureInfo.InvariantCulture));
    }

    private static EnemyFeatures Features(string s)
    {
        EnemyFeatures r = 0;
        foreach (var n in s.Split([' ', ',', '|'], StringSplitOptions.RemoveEmptyEntries))
            r |= Enum.TryParse<EnemyFeatures>(n, true, out var f) && f != 0 ? f : throw new CommandException($"unknown feature '{n}'");
        return r;
    }

    private static void AiGet(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var path = c.Get<string>("path");
        try
        {
            var v = Of(e).Ai.Get(path, out var priv);
            c.Reply($"{e} {path} = {v}{(priv ? " (private copy)" : " (template)")}");
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or KeyNotFoundException)
        {
            throw new CommandException(ex.Message);
        }
    }

    private static void AiSet(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var path = c.Get<string>("path");
        var value = c.Get<string>("value").Trim();
        try
        {
            var ai = Of(e).Ai;
            ai.Set(path, value);
            c.Reply($"{e} {path} = {ai.Get(path)} (private copy)");
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or KeyNotFoundException)
        {
            throw new CommandException(ex.Message);
        }
    }

    private static void Reset(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        c.Reply($"{e}: {Of(e).Reset()} change(s) dropped");
    }

    private static void SpawnCmd(CommandContext c)
    {
        var what = c.Get<string>("template");
        var count = c.TryGet<int>("count", out var n) ? n : 1;
        if (count < 1) throw new CommandException($"count must be at least 1 (got {count})");
        if (!Spawn.Available)
            throw new CommandException(!Creatures.Available
                ? "kiln.creatures and kiln.spawn are not available on this server"
                : "kiln.spawn is not available on this server");

        var resolved = ResolveSpawnWhat(what);
        if (resolved.NeedsCreatures && !Creatures.Available)
            throw new CommandException("kiln.creatures is not available on this server (cannot apply creature variant)");

        WorldPosition anchor;
        float? anchorYaw = null;
        bool nearPlayer;
        string targetDesc;

        if (c.TryGet<WorldPosition>("at", out var at))
        {
            anchor = at;
            nearPlayer = false;
            targetDesc = at.ToString();
        }
        else if (c.TryGet<string>("player", out var playerSpec))
        {
            var target = ResolvePlayer(c, playerSpec);
            if (!TryGetPlayerLocation(target.Entity, target, out anchor, out anchorYaw))
                throw new CommandException($"position of player '{target.Name}' is currently unknown (give x y z)");
            nearPlayer = true;
            targetDesc = $"{target.Name} ({anchor})";
        }
        else if (!c.Source.Player.IsNone)
        {
            Player? self = null;
            if (Players.Available)
                try { self = Players.Find(c.Source.Player); }
                catch (KilnUnavailableException) { }
            if (!TryGetPlayerLocation(c.Source.Player, self, out anchor, out anchorYaw))
                throw new CommandException($"position of '{c.Source.Name}' is currently unknown (give [player] or x y z)");
            nearPlayer = true;
            targetDesc = $"{self?.Name ?? c.Source.Name} ({anchor})";
        }
        else
        {
            throw new CommandException("give [player] or <x y z>: the console has no position");
        }

        var spawned = new List<EntityId>(Math.Min(count, 16));
        var opts = new CreatureSpawnOptions { Tag = "admin", DespawnOnUnload = false };
        for (var i = 0; i < count; i++)
        {
            var (pos, yaw) = ComputeSpawnSlot(anchor, anchorYaw, i, count, nearPlayer);
            var t = Creatures.Spawn(resolved.Target, pos, yaw, opts);
            if (t.IsFaulted)
                throw new CommandException(t.Exception!.InnerException?.Message ?? "spawn failed");
            if (!t.IsCompleted)
                throw new CommandException("spawn did not complete on this tick");
            spawned.Add(t.Result);
        }

        if (count == 1)
        {
            c.Reply(nearPlayer
                ? $"spawned {resolved.Label} as {spawned[0]} near {targetDesc}"
                : $"spawned {resolved.Label} as {spawned[0]} at {targetDesc}");
            return;
        }

        var listed = spawned.Count <= 10
            ? string.Join(", ", spawned)
            : string.Join(", ", spawned.Take(10)) + $", ... ({spawned.Count} total)";
        c.Reply($"spawned {count} x {resolved.Label} as {listed} {(nearPlayer ? "near" : "at")} {targetDesc}");
    }

    private static IEnumerable<string> SuggestTemplates(string prefix, CommandSource _)
    {
        var names = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        foreach (var v in CreatureVariants.All)
            if (seen.Add(v.Id))
                names.Add(v.Id);

        if (Creatures.Available)
        {
            foreach (var t in Creatures.Templates)
                if (seen.Add(t.Name))
                    names.Add(t.Name);
        }

        if (Spawn.Available)
        {
            var all = Spawn.Templates;
            var anyCreatures = all.Any(t => t.Kind == TemplateKind.Creature);
            foreach (var t in all)
                if ((!anyCreatures || t.Kind == TemplateKind.Creature) && seen.Add(t.Name))
                    names.Add(t.Name);
        }

        names.Sort(StringComparer.OrdinalIgnoreCase);
        if (string.IsNullOrEmpty(prefix)) return names;

        var starts = names.Where(n => n.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)).ToList();
        if (starts.Count > 0) return starts;
        return names.Where(n => n.Contains(prefix, StringComparison.OrdinalIgnoreCase));
    }

    private static IEnumerable<string> SuggestPlayers(string prefix, CommandSource _)
    {
        if (!Players.Available) return [];
        var names = Players.All
            .Select(p => p.Name)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .OrderBy(n => n, StringComparer.OrdinalIgnoreCase)
            .ToList();
        if (string.IsNullOrEmpty(prefix)) return names;

        var starts = names.Where(n => n.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)).ToList();
        if (starts.Count > 0) return starts;
        return names.Where(n => n.Contains(prefix, StringComparison.OrdinalIgnoreCase));
    }

    private readonly record struct ResolvedWhat(string Target, string Label, bool NeedsCreatures);

    private static ResolvedWhat ResolveSpawnWhat(string what)
    {
        if (CreatureVariants.EntryOf(what) is { } variant)
            return new(variant.Variant.Id, variant.Variant.Id, VariantHasOverrides(variant.Variant));

        if (Spawn.Available && Spawn.Lookup(what) is { } tpl)
        {
            var name = tpl.Name.Length > 0 ? tpl.Name : what;
            return new(name, name, false);
        }

        if (Creatures.Available)
        {
            Guid.TryParse(what, out var parsedGuid);
            foreach (var ct in Creatures.Templates)
            {
                if (string.Equals(ct.Name, what, StringComparison.OrdinalIgnoreCase) ||
                    (ct.DisplayName.Length > 0 && string.Equals(ct.DisplayName, what, StringComparison.OrdinalIgnoreCase)) ||
                    (parsedGuid != Guid.Empty && ct.Id == parsedGuid))
                {
                    return new(ct.Name, ct.Name, false);
                }
            }
        }

        var suggestions = CloseTemplateMatches(what);
        var hint = suggestions.Count > 0 ? $" (did you mean: {string.Join(", ", suggestions)}?)" : "";
        throw new CommandException($"unknown creature template or variant '{what}'{hint}");
    }

    private static bool VariantHasOverrides(CreatureVariant v) =>
        v.Level is not null || v.Faction is not null || v.Scale is not null || v.XpFactor is not null ||
        v.SpeedFactor is not null || v.DamageFactor is not null || v.Resistances.Count > 0 ||
        v.LootLabels is not null || v.LootSlots is not null || v.LootDisabled is not null ||
        v.EnableFeatures != 0 || v.DisableFeatures != 0 || v.Ai.Count > 0 || v.Persist;

    private static List<string> CloseTemplateMatches(string query)
    {
        var pool = new List<(string Name, string Display)>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        foreach (var v in CreatureVariants.All)
            if (seen.Add(v.Id))
                pool.Add((v.Id, v.Name));

        if (Spawn.Available)
        {
            var all = Spawn.Templates;
            var anyCreatures = all.Any(t => t.Kind == TemplateKind.Creature);
            foreach (var t in all)
                if ((!anyCreatures || t.Kind == TemplateKind.Creature) && seen.Add(t.Name))
                    pool.Add((t.Name, t.DisplayName));
        }

        if (Creatures.Available)
            foreach (var t in Creatures.Templates)
                if (seen.Add(t.Name))
                    pool.Add((t.Name, t.DisplayName));

        var maxDist = Math.Max(3, query.Length / 3);
        var scored = new List<(int Bucket, int Dist, string Name)>();
        foreach (var (name, display) in pool)
        {
            if (name.Contains(query, StringComparison.OrdinalIgnoreCase) ||
                (display.Length > 0 && display.Contains(query, StringComparison.OrdinalIgnoreCase)))
            {
                var d = EditDistance(query, name);
                scored.Add((0, d, name));
                continue;
            }

            var dist = EditDistance(query, name);
            if (display.Length > 0) dist = Math.Min(dist, EditDistance(query, display));
            if (dist <= maxDist) scored.Add((1, dist, name));
        }

        return scored
            .OrderBy(x => x.Bucket)
            .ThenBy(x => x.Dist)
            .ThenBy(x => x.Name.Length)
            .ThenBy(x => x.Name, StringComparer.OrdinalIgnoreCase)
            .Take(5)
            .Select(x => x.Name)
            .ToList();
    }

    private static int EditDistance(string a, string b)
    {
        if (a.Length == 0) return b.Length;
        if (b.Length == 0) return a.Length;
        if (Math.Abs(a.Length - b.Length) > 24 && Math.Min(a.Length, b.Length) > 0)
            return Math.Abs(a.Length - b.Length) + 10;

        var prev = new int[b.Length + 1];
        var curr = new int[b.Length + 1];
        for (var j = 0; j <= b.Length; j++) prev[j] = j;

        for (var i = 1; i <= a.Length; i++)
        {
            curr[0] = i;
            var ca = char.ToLowerInvariant(a[i - 1]);
            for (var j = 1; j <= b.Length; j++)
            {
                var cb = char.ToLowerInvariant(b[j - 1]);
                var cost = ca == cb ? 0 : 1;
                curr[j] = Math.Min(Math.Min(curr[j - 1] + 1, prev[j] + 1), prev[j - 1] + cost);
            }
            (prev, curr) = (curr, prev);
        }
        return prev[b.Length];
    }

    private static Player ResolvePlayer(CommandContext c, string spec)
    {
        if (!Players.Available)
            throw new CommandException("kiln.players is not available on this server");

        var online = Players.All;
        if (string.Equals(spec, "@s", StringComparison.OrdinalIgnoreCase))
        {
            if (c.Source.Player.IsNone) throw new CommandException("console has no @s player");
            return online.FirstOrDefault(p => p.Entity == c.Source.Player)
                   ?? throw new CommandException("calling player is no longer in game");
        }

        if (spec.StartsWith('#'))
        {
            if (!uint.TryParse(spec.AsSpan(1), NumberStyles.None, CultureInfo.InvariantCulture, out var eid) || eid == 0)
                throw new CommandException($"invalid entity id '{spec}'");
            return online.FirstOrDefault(p => p.Entity.Value == eid)
                   ?? throw new CommandException($"no online player with entity #{eid}");
        }

        var exact = online.Where(p => string.Equals(p.Name, spec, StringComparison.Ordinal)).ToList();
        if (exact.Count == 0)
            exact = online.Where(p => string.Equals(p.Name, spec, StringComparison.OrdinalIgnoreCase)).ToList();
        if (exact.Count == 1) return exact[0];
        if (exact.Count > 1)
            throw new CommandException($"player '{spec}' is ambiguous ({exact.Count} online: {string.Join(", ", exact.Select(p => $"{p.Name} (#{p.Entity.Value})"))})");

        if (ulong.TryParse(spec, NumberStyles.None, CultureInfo.InvariantCulture, out var num) && num != 0)
        {
            var bySteam = online.Where(p => p.SteamId == num).ToList();
            if (bySteam.Count == 1) return bySteam[0];
            var byEntity = online.Where(p => p.Entity.Value == num).ToList();
            if (byEntity.Count == 1) return byEntity[0];
        }

        var prefix = online.Where(p => p.Name.StartsWith(spec, StringComparison.OrdinalIgnoreCase)).ToList();
        if (prefix.Count == 1) return prefix[0];
        if (prefix.Count > 1)
            throw new CommandException($"'{spec}' matches {prefix.Count} players: {string.Join(", ", prefix.Select(p => p.Name))}");

        throw new CommandException($"no player '{spec}' is online");
    }

    private static bool TryGetPlayerLocation(EntityId entity, Player? player, out WorldPosition pos, out float? yawDegrees)
    {
        yawDegrees = null;
        if (World.Available)
        {
            if (World.Transform(entity) is { } tr)
            {
                pos = tr.Position;
                yawDegrees = (float)tr.YawDegrees;
                return true;
            }
            if (World.TryGetPosition(entity, out pos)) return true;
        }
        if (Players.Available)
        {
            try
            {
                if (Players.PositionOf(entity) is { } pp)
                {
                    pos = pp;
                    return true;
                }
            }
            catch (KilnUnavailableException) { }
        }
        if (player?.Position is { } sp)
        {
            pos = sp;
            return true;
        }
        pos = default;
        return false;
    }

    private static (WorldPosition Position, float Yaw) ComputeSpawnSlot(WorldPosition anchor, float? anchorYaw, int index, int count, bool nearPlayer)
    {
        if (count <= 1)
        {
            if (!nearPlayer) return (anchor, 0f);
            if (anchorYaw is { } y)
            {
                var rad = y * (Math.PI / 180.0);
                var pos = new WorldPosition(anchor.X + Math.Sin(rad) * 3.0, anchor.Y, anchor.Z + Math.Cos(rad) * 3.0);
                var face = (float)((y + 180.0) % 360.0);
                if (face < 0f) face += 360f;
                return (pos, face);
            }
            return (new WorldPosition(anchor.X, anchor.Y, anchor.Z + 3.0), 180f);
        }

        const int PerRing = 16;
        var ring = index / PerRing;
        var inRing = index % PerRing;
        var ringCount = Math.Min(PerRing, count - ring * PerRing);
        var radius = (nearPlayer ? 2.5 : 2.0) + ring * 2.5;
        var baseAngle = anchorYaw is { } ay ? ay * (Math.PI / 180.0) : 0.0;

        var center = anchor;
        if (nearPlayer && anchorYaw is { } py)
        {
            var maxRingRadius = 2.5 + ((count - 1) / PerRing) * 2.5;
            var fwdRad = py * (Math.PI / 180.0);
            var dist = maxRingRadius + 2.5;
            center = new WorldPosition(anchor.X + Math.Sin(fwdRad) * dist, anchor.Y, anchor.Z + Math.Cos(fwdRad) * dist);
        }

        var angle = baseAngle + (2.0 * Math.PI * inRing / ringCount);
        var dx = Math.Cos(angle) * radius;
        var dz = Math.Sin(angle) * radius;
        var spawnPos = new WorldPosition(center.X + dx, center.Y, center.Z + dz);
        var lookRad = Math.Atan2(-dx, -dz);
        var yawDeg = (float)(lookRad * (180.0 / Math.PI));
        if (yawDeg < 0f) yawDeg += 360f;
        return (spawnPos, yawDeg);
    }

    private static void Variants(CommandContext c)
    {
        var sb = new StringBuilder($"{CreatureVariants.All.Count} variant(s):");
        foreach (var v in CreatureVariants.All) sb.Append($"\n  {v.Id} = {v.Base}{(v.Level is { } l ? $" lvl {l}" : "")}{(v.Scale is { } s ? $" x{s}" : "")}{(v.Ai.Count > 0 ? $" ai {v.Ai.Count}" : "")}");
        foreach (var r in CreatureVariants.SpawnRules) sb.Append($"\n  rule {r.Template} -> {r.Variant} ({r.Chance:P0}{(r.NightOnly ? ", night" : r.DayOnly ? ", day" : "")})");
        c.Reply(sb.ToString());
    }

    private static void Catalog(CommandContext c)
    {
        var f = c.Get<string>("filter");
        var hits = Creatures.Templates.Where(t => t.Name.Contains(f, StringComparison.OrdinalIgnoreCase) ||
                                                  t.DisplayName.Contains(f, StringComparison.OrdinalIgnoreCase)).ToList();
        var sb = new StringBuilder($"{hits.Count} template(s):");
        foreach (var t in hits.Take(15)) sb.Append($"\n  {t} {t.Kind} {t.Faction} lvl {t.Level}{(t.IsBoss ? " boss" : "")}");
        c.Reply(sb.ToString());
    }

    private static void Cmd(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var action = c.Get<string>("action");
        var rest = c.GetOrDefault("rest", "").Trim();
        var cmd = Of(e).Command;
        EntityId Target()
        {
            if (rest.Length == 0) return c.Source.IsPlayer ? c.Source.Player : throw new CommandException("give a target entity");
            return uint.TryParse(rest, out var id) ? new EntityId(id) : throw new CommandException($"bad target '{rest}'");
        }
        try
        {
            switch (action)
            {
                case "attack": cmd.Attack(Target()); break;
                case "guard":
                {
                    // guard [target] [eventonly] [nocatchup] [nodefend]
                    var words = rest.Split(' ', StringSplitOptions.RemoveEmptyEntries).ToList();
                    var o = GuardOptions.Default;
                    if (words.Remove("eventonly")) o = GuardOptions.EventOnly;
                    if (words.Remove("nocatchup")) o = o with { CatchUpDistance = 0, StuckSeconds = 0 };
                    if (words.Remove("nodefend")) o = o with { Defend = false, Assist = false };
                    rest = string.Join(' ', words);
                    cmd.Guard(Target(), o);
                    break;
                }
                case "stopguard": cmd.StopGuarding(Target()); break;
                case "stay": cmd.Stay(); break;
                case "heal": cmd.Heal(); break;
                case "moveto": cmd.MoveTo(rest.Length > 0 ? Pos(rest) : Here(c)); break;
            }
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or KeyNotFoundException)
        {
            throw new CommandException(ex.Message);
        }
        c.Reply($"{e}: {action} sent");
    }

    private static void WatchCmd(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        var secs = c.GetOrDefault("seconds", 60.0);
        Guarding.Watch(e, secs);
        c.Reply(secs > 0 ? $"{e}: watched for {secs:0} s (kiln.log: Kiln.Creatures: watch ...)" : $"{e}: watch stopped");
    }

    private static void Ready(CommandContext c)
    {
        Require();
        var e = c.Get<EntityId>("entity");
        try
        {
#pragma warning disable KILNX001 // the lab-only "ready" command
            Of(e).ForceReady(c.Get<bool>("on"));
#pragma warning restore KILNX001
        }
        catch (NotSupportedException)
        {
            throw new CommandException("the readiness switch is lab-only (kiln/data/kiln.creatures/force-ready)");
        }
        c.Reply($"{e}: readiness {(c.Get<bool>("on") ? "forced" : "back to the game")}");
    }
}
