// SPDX-License-Identifier: MIT
// Effect parts of 0.2.0-dev.32.37 (More Spells K3, K4, K10, K17): a place at the caster's aim (kiln.AimPoint), a teleport, a leech
// of the triggering hit, a dig. Each is a generic building block, not a spell:
//  - At = Aim: the program asks kiln.AimPoint (Kiln.Abilities/AimNative.cs) for the caster's aim point and puts the effect's place there.
//  - Leech: compiled as the game's own Perk_Leech_OnDamage_Dealt_Percentage_* program does it: the hit event's healthChange times a share,
//    subtracted from the caster's attribute (healthChange of a damaging hit is below 0). Only where a hit event is read (a wielder's OnHit/OnKill).
//  - Teleport, Dig: the program says kiln.Signal(where or who, tag), and the server does it in the next Pre with Teleport.To and Terrain
//    damage (Explosions.Damage), which a program cannot call. Their tags are 0xB111xxxx.
using System.Buffers.Binary;

namespace Kiln;

/// <summary>Where an effect's place, a zone or a summon is (<see cref="EffectBlock.At"/>, <see cref="ZoneBlock.At"/>,
/// <see cref="SummonBlock.At"/>). Since 0.2.0-dev.32.37.</summary>
public enum PlaceAt
{
    /// <summary>Where it happens: an effect's own place or target, a zone or a summon in front of the caster.</summary>
    Here = 0,
    /// <summary>The point the caster aims at: the camera's view ray to the first surface within the range, else the ground
    /// below the ray's end (<c>Players.AimPoint</c>). Where the caster is no player or has no aim on the ground within reach,
    /// <see cref="Here"/>.</summary>
    Aim = 1,
}

/// <summary>Where a <see cref="TeleportBlock"/> moves its target to. Since 0.2.0-dev.32.37.</summary>
public enum TeleportTo
{
    /// <summary>The point the caster aims at (<see cref="EffectBlock.AimRange"/>): a blink.</summary>
    Aim = 0,
    /// <summary>The effect's place: where a projectile landed, the centre of the area, or with <see cref="EffectBlock.At"/>
    /// = aim, the aim. With a target and no place of its own, the target's position (with <see cref="EffectBlock.On"/> =
    /// caster: the caster goes to what was hit).</summary>
    Place = 1,
    /// <summary>Where the target respawns, when it is a player (<c>Players.RespawnPointOf</c>: its Flame Altar or save point,
    /// else the start location), landing on the spawn point's pads as a respawn does: a recall. Since 0.2.0-dev.32.37.</summary>
    Respawn = 2,
}

/// <summary>Items an effect gives (<see cref="EffectBlock.Gives"/>): to the target, or with <see cref="EffectBlock.On"/> =
/// caster to the caster. What does not fit a full inventory drops at their feet as the game's own loose pickup
/// (<c>Items.GiveOrDrop</c>). It runs on the server a step after the effect. Since 0.2.0-dev.32.37.</summary>
public sealed record GiveBlock
{
    /// <summary>The item: an item block of this mod by name, <c>"other-mod:name"</c>, or one of the game's items by its name
    /// (<c>GameItems</c>) or id. Required.</summary>
    public required string Item { get; init; }
    /// <summary>How many, 1 to 65535.</summary>
    public int Count { get; init; } = 1;
}

/// <summary>A teleport (<see cref="EffectBlock.Teleport"/>): the effect's target, or with <see cref="EffectBlock.On"/> =
/// caster the caster, is moved by the game's own teleport (as fast travel moves a player) with its ground search, the
/// nearest walkable spot within about 10 m. The move lands two or three server steps after the effect. Players, NPCs,
/// animals and creatures move; props do not. Since 0.2.0-dev.32.37.</summary>
public sealed record TeleportBlock
{
    /// <summary>Where to: the caster's aim (the default) or the effect's place.</summary>
    public TeleportTo To { get; init; } = TeleportTo.Aim;

    /// <summary>True (the default): the way there has to be open. A voxel line of sight (<c>Queries.VoxelLineOfSightBetween</c>)
    /// from the target's chest to the destination;
    /// when a wall or the ground is in the way, the move stops 0.6 m short of it, as a blink stops at a wall. False: it goes
    /// straight there, through what is between.</summary>
    public bool Sight { get; init; } = true;
}

/// <summary>Shares of the damage a hit actually dealt (what the target lost, after armour) that the caster gets back
/// (<see cref="EffectBlock.Leech"/>): 0.25 is a quarter. The game's own leech perks, copied: the hit that triggered the
/// effect, in a weapon's, armour's, perk's or talent's <c>OnHit</c> or <c>OnKill</c>. A target without the attribute (mana
/// on most creatures) gets nothing more than its maximum allows. Since 0.2.0-dev.32.37.</summary>
public sealed record LeechBlock
{
    /// <summary>Share given back as health.</summary>
    public float Health { get; init; }
    /// <summary>Share given back as mana.</summary>
    public float Mana { get; init; }
    /// <summary>Share given back as stamina.</summary>
    public float Stamina { get; init; }
}

/// <summary>How hard a <see cref="DigBlock"/> digs: the game's own blasts (<c>TerrainStrength</c>'s presets).</summary>
public enum DigStrength
{
    /// <summary>A meteor's (3000, 2500, 2000, 1500, 100): earth and stone, and very hard material a little.</summary>
    Meteor = 0,
    /// <summary>Soft ground only (200, 100, 0, 0, 0): dirt, sand, snow.</summary>
    Soft,
    /// <summary>A first-tier bomb (3000, 2500, 2000, 1500, 25).</summary>
    Tnt,
    /// <summary>A third-tier bomb (very hard 50).</summary>
    TntT3,
    /// <summary>A fourth-tier bomb (very hard 75).</summary>
    TntT4,
    /// <summary>A scavenger mine (4000, 3500, 3000, 2500, 100).</summary>
    Mine,
    /// <summary>An explosive barrel (6000, 5500, 5000, 4500, 100).</summary>
    Barrel,
}

/// <summary>A dig (<see cref="EffectBlock.Dig"/>): the ground at the effect's place is blasted out once, the way a bomb's
/// crater is, by the game's own terraforming (its hardness rules, drops and replication). The caster owns it: Kiln's
/// protection zones are asked first, and when the caster is a player the game checks that player's right to terraform
/// and to build in a base the blast touches. It can't raise ground. It runs on the server a step after the effect.
/// Since 0.2.0-dev.32.37.</summary>
public sealed record DigBlock
{
    /// <summary>Metres, 0.25 to 8.</summary>
    public float Radius { get; init; } = 2.5f;
    /// <summary>How hard it digs.</summary>
    public DigStrength Strength { get; init; } = DigStrength.Meteor;
    /// <summary>True: along the line from the caster's chest to the place, a blast every <see cref="Radius"/> metres (at most
    /// 16), a tunnel. False (the default): one blast at the place.</summary>
    public bool Along { get; init; }
    /// <summary>True (the default): the crater stays after a restart outside a base, as a player's digging does.</summary>
    public bool Keep { get; init; } = true;
}

/// <summary>What the server does when an effect's program signals a teleport or a dig.</summary>
internal static class EffectActions
{
    internal const uint TagBit = SignalTags.EffectAction;
    internal enum Kind : byte { DigBy, TeleportPlace, TeleportWho, Dig, TeleportRespawn, Give }
    internal sealed record Spec(string Mod, Kind Kind, float AimRange, TeleportBlock? Teleport, DigBlock? Dig, string? Item = null, int Count = 0);

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, Spec> Specs = new();
    private static readonly Dictionary<uint, (ulong Step, WorldPosition At)> Places = new();  // by impact id: a TeleportPlace's place
    private static readonly Dictionary<uint, (ulong Step, EntityId Who)> Diggers = new();      // by impact id: a DigBy's caster
    private static IDisposable? _signals;
    private static readonly HashSet<string> Warned = new();

    /// <summary>The tag a program signals for <paramref name="spec"/>.</summary>
    internal static uint Tag(Spec spec)
    {
        var key = $"{spec.Mod}|{spec.Kind}|{spec.AimRange}|{spec.Teleport}|{spec.Dig}|{spec.Item}|{spec.Count}";
        var low = BlockIds.Fnv(key) & 0xFFFF;
        lock (Gate)
            for (;; low = (low + 1) & 0xFFFF)
            {
                var tag = TagBit | low;
                if (Specs.TryGetValue(tag, out var have) && have != spec) continue;
                Specs[tag] = spec;
                return tag;
            }
    }

    internal static Spec? SpecOf(uint tag)
    {
        lock (Gate) return Specs.GetValueOrDefault(tag);
    }

    /// <summary>From Kiln.Blocks' service tick: the subscription is the service's, not a mod's.</summary>
    internal static void Subscribe()
    {
        lock (Gate)
            if (Specs.Count > 0) _signals ??= Events.On<ImpactSignalEvent>(OnSignal);
    }

    /// <summary>The value of a WorldTransform signal: its position (32.32 fixed point metres).</summary>
    internal static WorldPosition? PositionOf(byte[] value)
    {
        if (value.Length < 24) return null;
        const double Fixed = 4294967296.0;
        return new WorldPosition(BinaryPrimitives.ReadInt64LittleEndian(value) / Fixed, BinaryPrimitives.ReadInt64LittleEndian(value.AsSpan(8)) / Fixed,
            BinaryPrimitives.ReadInt64LittleEndian(value.AsSpan(16)) / Fixed);
    }

    internal static void OnSignal(ImpactSignalEvent e)  // internal: tests send signals
    {
        if ((e.Tag & 0xFFFF0000) != TagBit || SpecOf(e.Tag) is not { } spec) return;
        try
        {
            switch (spec.Kind)
            {
                case Kind.DigBy:  // who digs: the caster, before the dig's place (a signal carries no root)
                    lock (Gate) Diggers[e.Impact.ImpactId] = (e.Step, e.AsEntity);
                    return;
                case Kind.TeleportPlace:
                    if (PositionOf(e.Value) is { } at)
                        lock (Gate) Places[e.Impact.ImpactId] = (e.Step, at);
                    return;
                case Kind.TeleportWho:
                {
                    (ulong Step, WorldPosition At) place;
                    lock (Gate)
                        if (!Places.Remove(e.Impact.ImpactId, out place) || place.Step != e.Step) return;
                    if (e.AsEntity is { IsNone: false } who) Move(spec, who, place.At);
                    return;
                }
                case Kind.Dig:
                {
                    // the caster's signal comes first in the same step; without it (a signal the core dropped: its queue was
                    // full) the dig does not run, rather than run with no owner and so without the player's build rights
                    (ulong Step, EntityId Who) by;
                    bool known;
                    lock (Gate) known = Diggers.Remove(e.Impact.ImpactId, out by) && by.Step == e.Step;
                    if (!known)
                    {
                        Note(spec, "dig: its caster's signal did not arrive in its step (the signal queue was full?): not dug");
                        return;
                    }
                    if (PositionOf(e.Value) is { } where) Dig(spec, by.Who, where);
                    return;
                }
                case Kind.TeleportRespawn:
                {
                    var who = e.AsEntity;
                    if (who.IsNone || !Players.IsPlayer(who)) return;
                    if (Players.RespawnPointOf(who) is not { } home)
                    {
                        Note(spec, $"teleport: the respawn point of {who} is not known now");
                        return;
                    }
                    _ = Kiln.Teleport.ToSpawnPoint(who, home.SpawnPoint);
                    return;
                }
                case Kind.Give:
                {
                    var who = e.AsEntity;
                    if (who.IsNone || spec.Item is null) return;
                    if (Items.Lookup(spec.Item) is not { } item)
                    {
                        Note(spec, $"gives: no item {spec.Item} in the game's items");
                        return;
                    }
                    _ = Items.GiveOrDrop(who, item.Id, spec.Count);
                    return;
                }
            }
        }
        catch (Exception ex) when (ex is InvalidOperationException or ArgumentException or KilnUnavailableException or NotSupportedException)
        {
            Note(spec, $"{spec.Kind} did not go through: {ex.Message}");
        }
        finally
        {
            lock (Gate)
            {
                if (Places.Count > 64)
                    foreach (var k in Places.Where(kv => kv.Value.Step + 4 < e.Step).Select(kv => kv.Key).ToList()) Places.Remove(k);
                if (Diggers.Count > 64)
                    foreach (var k in Diggers.Where(kv => kv.Value.Step + 4 < e.Step).Select(kv => kv.Key).ToList()) Diggers.Remove(k);
            }
        }
    }

    private static void Move(Spec spec, EntityId who, WorldPosition to)
    {
        if (spec.Teleport?.Sight != false && World.Position(who) is { } start)
            to = Stop(start with { Y = start.Y + 1.5 }, to with { Y = to.Y + 1 }, r => Queries.VoxelLineOfSightBetween(r.From, r.To)) is { } stop
                ? stop with { Y = stop.Y - 1 } : to;
        _ = Kiln.Teleport.To(who, to, new TeleportOptions { FindGround = true });
    }

    /// <summary>Where a move from <paramref name="from"/> to <paramref name="to"/> stops: 0.6 m short of the first voxel on the way,
    /// or null when the way is clear (or not known). Pure but for <paramref name="ray"/>.</summary>
    internal static WorldPosition? Stop(WorldPosition from, WorldPosition to, Func<(WorldPosition From, WorldPosition To), VoxelSightResult> sight)
    {
        double dx = to.X - from.X, dy = to.Y - from.Y, dz = to.Z - from.Z;
        var length = Math.Sqrt(dx * dx + dy * dy + dz * dz);
        if (length < 0.05 || length > Queries.MaxRayLength) return null;
        var r = sight((from, to));
        if (!r.Ok || r.Obstruction is not { } hit) return null;
        var back = Math.Max(0, hit.Distance - 0.6) / length;
        return new WorldPosition(from.X + dx * back, from.Y + dy * back, from.Z + dz * back);
    }

    internal static TerrainStrength StrengthOf(DigStrength s) => s switch
    {
        DigStrength.Soft => TerrainStrength.SoftOnly,
        DigStrength.Tnt => TerrainStrength.Tnt,
        DigStrength.TntT3 => TerrainStrength.TntT3,
        DigStrength.TntT4 => TerrainStrength.TntT4,
        DigStrength.Mine => TerrainStrength.Mine,
        DigStrength.Barrel => TerrainStrength.Barrel,
        _ => TerrainStrength.Meteor,
    };

    /// <summary>The centres of a dig: the place, or with <see cref="DigBlock.Along"/> a blast every radius metres from the
    /// caster's chest to the place (the first one radius out, at most 16, the place last). Pure.</summary>
    internal static List<WorldPosition> Centres(DigBlock d, WorldPosition? chest, WorldPosition place)
    {
        if (!d.Along || chest is not { } start) return [place];
        double dx = place.X - start.X, dy = place.Y - start.Y, dz = place.Z - start.Z;
        var length = Math.Sqrt(dx * dx + dy * dy + dz * dz);
        var n = (int)Math.Clamp(Math.Ceiling(length / Math.Max(0.25, d.Radius)), 1, 16);
        var list = new List<WorldPosition>(n);
        for (var i = 1; i <= n; i++)
        {
            var t = (double)i / n;
            list.Add(new WorldPosition(start.X + dx * t, start.Y + dy * t, start.Z + dz * t));
        }
        return list;
    }

    private static void Dig(Spec spec, EntityId caster, WorldPosition place)
    {
        var d = spec.Dig!;
        var mod = Kiln.Mods.Get(spec.Mod)?.Info is { } info ? ModContext.FindLive(info) : null;
        if (mod is null)
        {
            Note(spec, "dig: the mod is not loaded now");
            return;
        }
        WorldPosition? chest = null;  // the tunnel's start (Along only)
        if (d.Along && !caster.IsNone && World.Position(caster) is { } stands) chest = stands with { Y = stands.Y + 1.5 };
        var options = new TerrainDamageOptions { Owner = caster, Keep = d.Keep };
        var strength = StrengthOf(d.Strength);
        // as the block's mod (its budget of blasts) and on its scheduler: the blast's awaits come back to the tick thread
        ModInvoke.Run(mod, () =>
        {
            foreach (var at in Centres(d, chest, place)) _ = Report(spec, at, Explosions.Damage(at, d.Radius, strength, options));
        }, $"blocks dig of {spec.Mod}");
    }

    // A dig that did not run says why once per mod and reason (kiln.log), as a mod's own Terrain.Damage result would.
    private static async Task Report(Spec spec, WorldPosition at, Task<TerrainDamageResult> blast)
    {
        try
        {
            var r = await blast;
            if (!r.Ran) Note(spec, $"dig at {at}: {r.Refusal} {r.Reason}");
        }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or KilnUnavailableException)
        {
            Note(spec, $"dig at {at}: {e.Message}");
        }
    }

    /// <summary>Tests: whether a note for <paramref name="mod"/> starting with <paramref name="start"/> was logged.</summary>
    internal static bool Noted(string mod, string start)
    {
        lock (Gate) return Warned.Any(w => w.StartsWith($"{mod}|{start}", StringComparison.Ordinal));
    }

    private static void Note(Spec spec, string text)
    {
        lock (Gate)
            if (!Warned.Add($"{spec.Mod}|{text}")) return;
        BlocksBridge.Log(LogLevel.Info, $"blocks: {spec.Mod}: {text}");
    }
}

internal sealed partial class EffectEmitter
{
    /// <summary>In a wielder's OnHit or OnKill: the hit event's healthChange (sint32), which <see cref="EffectBlock.Leech"/> reads.</summary>
    private int? _hitHealth;

    /// <summary>kiln.AimPoint's hash (FNV-1a-32 of the name).</summary>
    internal static readonly uint AimPointNative = RunNatives.Fnv("kiln.AimPoint");

    /// <summary>The caster's aim point, written into a place made of what is here first: a transform and its position. The native writes
    /// nothing when there is no aim (not a player, nothing on the ground within reach), so the place stays where it happens.</summary>
    private (int Transform, int Position) AimPlace(EffectBlock e, int? target, int? origin, int id, string path)
    {
        if (!(e.AimReach > 0 && e.AimReach <= Players.MaxAimRange))
            throw new BlockError(_ctx.Block, $"{path}.aimRange", $"{e.AimReach} must be more than 0 and at most {Players.MaxAimRange}");
        AimCache.Want(e.AimReach);
        var t = _b.V($"aimAt{id}", ImpactType.Transform);
        var p = _b.V($"aimPos{id}", ImpactType.Float3);
        // what is here: the target, else the program's own entity (a place program's origin is where it stands)
        var here = target ?? Self();
        _b.Call("getTransform", null, t, p, here);
        _b.Pop();
        AimCall(_b, Caster, _b.VFloat($"aimRange{id}", e.AimReach), t, p, $"aim{id}");
        _b.Pop();
        return (t, p);
    }

    /// <summary>ECALL kiln.AimPoint(entity, range, out transform, out position).</summary>
    internal static void AimCall(ProgramBuilder b, int entity, int range, int transform, int? position, string site) =>
        b.CallNative("kiln.AimPoint", AimPointNative, site, [entity, range, transform, position]);

    private void Teleport(EffectBlock e, TeleportBlock tp, int? target, int place, int id, string path)
    {
        if (target is not { } who)
            throw new BlockError(_ctx.Block, $"{path}.teleport", "a teleport moves a target: this place has none; say On = EffectOn.Caster, or use it on a target");
        if (tp.To == TeleportTo.Aim)
        {
            if (!(e.AimReach > 0 && e.AimReach <= Players.MaxAimRange))
                throw new BlockError(_ctx.Block, $"{path}.aimRange", $"{e.AimReach} must be more than 0 and at most {Players.MaxAimRange}");
            // the caster's aim, in the program (kiln.AimPoint): no aim on the ground, no move
            AimCache.Want(e.AimReach);
            var aimed = _b.V($"teleportAim{id}", ImpactType.Transform);
            var none = _b.NewLabel();
            AimCall(_b, Caster, _b.VFloat($"teleportRange{id}", e.AimReach), aimed, null, $"teleportAim{id}");
            _b.IfFalse(none);
            Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.TeleportPlace, e.AimReach, tp, null)), aimed, $"teleportTo{id}");
            Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.TeleportWho, e.AimReach, tp, null)), who, $"teleportWho{id}");
            _b.Mark(none);
            return;
        }
        if (tp.To == TeleportTo.Respawn)
        {
            Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.TeleportRespawn, e.AimReach, tp, null)), who, $"teleportHome{id}");
            return;
        }
        Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.TeleportPlace, e.AimReach, tp, null)), place, $"teleportTo{id}");
        Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.TeleportWho, e.AimReach, tp, null)), who, $"teleportWho{id}");
    }

    private void Give(GiveBlock g, int? target, int id, string path)
    {
        if (target is not { } who)
            throw new BlockError(_ctx.Block, $"{path}.gives", "gives needs someone to give to: this place has none; say On = EffectOn.Caster, or use it on a target");
        if (string.IsNullOrWhiteSpace(g.Item)) throw new BlockError(_ctx.Block, $"{path}.gives.item", "gives needs an item: an item block's name or a game item's");
        if (g.Count is < 1 or > 65535) throw new BlockError(_ctx.Block, $"{path}.gives.count", $"{g.Count} must be 1 to 65535");
        // an item block of a mod by its game name; anything else is the game's item, looked up when it is given
        var item = _ctx.Find(g.Item, $"{path}.gives.item") is { } handle ? handle.GameName : g.Item;
        Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.Give, 0, null, null, item, g.Count)), who, $"gives{id}");
    }

    private void Dig(EffectBlock e, DigBlock d, int place, int id, string path)
    {
        if (!(d.Radius >= 0.25f && d.Radius <= 8f)) throw new BlockError(_ctx.Block, $"{path}.dig.radius", $"{d.Radius} must be 0.25 to 8 metres");
        if (!Enum.IsDefined(d.Strength)) throw new BlockError(_ctx.Block, $"{path}.dig.strength", $"{(int)d.Strength} is not a strength");
        Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.DigBy, 0, null, null)), Caster, $"digBy{id}");
        Signal(EffectActions.Tag(new EffectActions.Spec(_ctx.Mod.Id, EffectActions.Kind.Dig, e.AimReach, null, d)), place, $"dig{id}");
    }

    private void Leech(LeechBlock l, int id, string path)
    {
        if (_hitHealth is not { } health)
            throw new BlockError(_ctx.Block, $"{path}.leech", "leech gives back a share of the hit that triggered the effect: use it in a weapon's, armour's, " +
                "perk's or talent's onHit or onKill (kiln lint KL341); for a spell's own hits, give the caster a perk with the leech (a perk's leech runs on " +
                "every hit of a spell's delivery since 0.2.0-dev.32.37), or use the C# recipe " +
                "(EntityDamagedEvent, Abilities.CauseOf, Combat.Heal: docs/kiln/modding/blocks.md, \"Leech from code\")");
        if (l.Health == 0 && l.Mana == 0 && l.Stamina == 0) throw new BlockError(_ctx.Block, $"{path}.leech", "every share is 0: it gives nothing back");
        foreach (var (name, attr, share) in new[] { ("Health", Health, l.Health), ("Mana", Mana, l.Mana), ("Stamina", Stamina, l.Stamina) })
        {
            if (share == 0) continue;
            if (!float.IsFinite(share) || share < 0) throw new BlockError(_ctx.Block, $"{path}.leech.{name.ToLowerInvariant()}", $"{share} must be a share of 0 or more");
            // as Perk_Leech_OnDamage_Dealt_Percentage_*: ChangeAttribute(attr, sub, healthChange x share); a damaging hit's healthChange is below 0
            var amount = _b.V($"leech{name}{id}", ImpactType.Float);
            _b.Call("mul", null, amount, _b.VByte("opMul", ImpactType.MathOp, OpMul), health, _b.VFloat($"leechShare{name}{id}", share));
            _b.Pop();
            _b.Call("changeAttributeValue", null, _b.VGuid($"attr{name}", ImpactType.Attribute, attr), _b.VByte("opSub", ImpactType.MathOp, OpSub),
                _b.V($"leechScratch{name}{id}", ImpactType.Float), Caster, null, amount);
            _b.Pop();
        }
    }
}
