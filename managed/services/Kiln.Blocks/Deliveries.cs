// SPDX-License-Identifier: MIT
// How something gets there: a delivery block -> the templates and programs it needs. A spell's item and a wand's attack both place
// what this returns (equipment.placedEntity, or a SpawnEntityEvent's templateReference, with the speed as the local spawn velocity).
using System.Text.Json.Nodes;

namespace Kiln;

/// <summary>What a delivery became: the template to place, how fast it leaves, what to put on the item for it, and the emitter its
/// effects went through (the main damage, the first radius and the first status's seconds are the tooltip's numbers).</summary>
internal sealed record DeliveryLowered(Guid PlacedEntity, float Speed, EffectEmitter Emitter, string HandItem);

/// <summary>What every hit of a delivery deals beyond its numbers: a share of them (a wand's multishot splits its damage between its projectiles), and
/// the used item's overcharge, a random 0..overcharge more per hit as the game's wand projectiles roll it (config 0xbc34a504). With
/// <paramref name="SparesMain"/> the share leaves the main hit bound to the used item's power alone (an eternal twin's damage factor: its item's
/// power is already the spell's times the factor).</summary>
internal readonly record struct HitScale(float Share, bool Overcharge, bool SparesMain = false)
{
    public static readonly HitScale None = new(1f, false);
    public bool Any => Share != 1f || Overcharge;
}

internal static partial class Compiler
{
    /// <param name="ctx">The block being compiled.</param>
    /// <param name="low">What the block lowers into.</param>
    /// <param name="key">The block's oldest name (<c>Was ?? name</c>): ids come from it.</param>
    /// <param name="name">The block's name: the game's debug names come from it.</param>
    /// <param name="d">The delivery.</param>
    /// <param name="path">Where the delivery is in the block, for errors ("delivery").</param>
    /// <param name="onCast">What happens to the caster the moment it leaves, if anything.</param>
    /// <param name="onCastPath">Where <paramref name="onCast"/> is in the block, for errors.</param>
    /// <param name="primary">Its first damage is what the item's power stands for: bound to the Damage config a real cast overwrites with the used
    /// item's power. An item has one power, so only one attack of it can be bound; with false, the delivery deals exactly the numbers written.</param>
    /// <param name="hits">What every hit of it deals beyond its numbers (a wand attack's multishot share and overcharge). Null: its numbers.</param>
    /// <param name="channel">The cast is held (<see cref="CastBlock.Channel"/>): the delivery is the game's channel beam, which lasts while it is held.</param>
    /// <param name="volley">Where the game fires the shot (a spell's item, a wand attack's sequence, an arrow): a projectile's <see cref="ProjectileBlock.Count"/>
    /// is the shot's. Null: Kiln spawns the delivery itself, and a count other than 1 is an error.</param>
    /// <param name="mainAt">The path of the effect whose damage is the main hit (<paramref name="primary"/>), when another delivery said it already
    /// (<see cref="EffectEmitter.PrimaryPath"/>: an eternal twin's own delivery keeps its spell's main hit, whatever its extra effects add before it).
    /// Null: the first damage.</param>
    /// <param name="ownHits">The delivery is a spell's or an item's own (since 0.2.0-dev.32.37): its hits are the caster's, not marked
    /// <c>AttackCategories.Other</c>, so a perk's or a weapon's OnHit and Leech run on them. False (an ability's, a creature's): marked, as before.</param>
    internal static DeliveryLowered LowerDelivery(BlockContext ctx, Lowered low, string key, string name, IDeliveryBlock d, string path, IReadOnlyList<EffectRef>? onCast = null, string onCastPath = "onCast", bool primary = true,
        HitScale? hits = null, bool channel = false, (Guid? Item, Guid? Sequence)? volley = null, string? mainAt = null, bool ownHits = false)
    {
        using var scale = EffectEmitter.Hits(hits ?? HitScale.None);
        using var main = EffectEmitter.MainAt(mainAt);
        using var own = EffectEmitter.OwnHits(ownHits);
        if (d is GameDelivery) throw new BlockError(ctx.Block, path, "the game's own delivery is a spell's that is like a game spell (SpellBlock.Like): here, give a delivery of Kiln's");
        if (channel)
            return d is BeamBlock beam ? LowerChannelBeam(ctx, low, key, name, beam, path, onCast, onCastPath, primary)
                : throw new BlockError(ctx.Block, path, $"a held cast (cast.channel) delivers a beam: {d.GetType().Name} can't be held yet");
        if (d is ProjectileBlock { Count: not 1 } or ProjectileBlock { Spread: not 5 }) Volley(ctx, low, (ProjectileBlock)d, path, volley);
        if (d is PlacedDelivery placed) return LowerPlaced(ctx, low, key, name, placed, path, onCast, onCastPath, primary);
        if (d is not ProjectileBlock p) throw new BlockError(ctx.Block, path, $"{d.GetType().Name} is not a delivery Kiln can compile yet");
        if (p.Speed <= 0) throw new BlockError(ctx.Block, $"{path}.speed", $"{p.Speed} must be more than 0");
        if (p.Range <= 0) throw new BlockError(ctx.Block, $"{path}.range", $"{p.Range} must be more than 0");
        if (p.OnImpact is not { Count: > 0 } && p.OnHit is not { Count: > 0 })
            throw new BlockError(ctx.Block, path, "a projectile that does nothing: give it onImpact or onHit");
        var mod = ctx.Mod.Id;

        // the place it stops: the look's impact, running the effects
        var (program, blob, em, listing) = EffectEmitter.PointProgram(ctx, $"{key}.impact", p.OnImpact ?? [], $"{path}.onImpact", primary);
        low.Program(program, $"{key}.impact", blob, listing);
        var impactGuid = BlockIds.Derive(mod, "template", $"{key}.impact");
        var impact = new JsonObject { ["Impact.program"] = program.ToString() };
        // An effect with a VFX says what shows where it lands, in place of the look's burst.
        if (OnImpactHasVfx(ctx, p, path)) impact["VfxComponentResource.vfx"] = "none";
        low.Clone("templates", impactGuid, $"{mod}.{name}.impact", p.Look.Impact, impact);

        // the flight: the look's projectile. The game's own program spawns the impact when it hits something; a program of ours does that
        // too, and also what the block says happens on the way
        var flight = new JsonObject
        {
            ["StaticGravityModifier.modifier"] = p.Gravity,
            ["LifeTime.lifeTime"] = p.Range / p.Speed,
        };
        CheckHoming(ctx, p, path);
        if (p.Pierce is < 0 or > MaxPierce) throw new BlockError(ctx.Block, $"{path}.pierce", $"{p.Pierce} is outside 0..{MaxPierce}");
        if (p.Pierce > 0 && p.OnHit is not { Count: > 0 }) throw new BlockError(ctx.Block, $"{path}.pierce", "it would fly through them doing nothing: give it onHit, which runs on each");
        // a projectile that strikes a creature and does not home flies as the game's direct hits do (DirectHitFlags)
        var directHit = p.OnHit is { Count: > 0 } && p.Homing == null;
        if (p.OnHit is { Count: > 0 } || onCast is { Count: > 0 } || p.Homing != null)
        {
            var (fp, fblob, fem, flisting) = EffectEmitter.ProjectileProgram(ctx, $"{key}.projectile", onCast, onCastPath, p.OnHit, $"{path}.onHit", primary: primary && em.PrimaryDamage == null, p.Pierce,
                creaturesFirst: directHit);
            low.Program(fp, $"{key}.projectile", fblob, flisting);
            flight["Impact.program"] = fp.ToString();
            em.Adopt(fem);
        }
        var projectileGuid = BlockIds.Derive(mod, "template", $"{key}.projectile");
        var flightBase = p.Homing != null ? HomingStarter : p.Look.Projectile;
        if (directHit) DirectHit(flight);
        // its own collider (direct-hit flags, or a tweaked shape) needs a Jolt hash of its own
        if (directHit || ColliderTweaked(p.Tweak))
            flight[$"{FlightCollider}.joltObjects[0].hash"] = ColliderHash(mod, $"{key}.projectile", $"{(directHit ? "direct-hit" : "flight")}:{flightBase}", p.Tweak);
        // a VFX with parameters gives the flight the game's parameter components (since 0.2.0-dev.32.37)
        var addFlight = new List<string>();
        if (p.Vfx is { } vfx) Merge(flight, VfxData.Component(ctx, VfxData.Lower(ctx, vfx, $"{path}.vfx"), $"{mod}.{name}.projectile", addFlight));
        if (p.Homing is { } homing) HomingFields(ctx, low, flight, p, homing, $"{path}.homing", $"{mod}.{name}.projectile");
        low.Clone("templates", projectileGuid, $"{mod}.{name}.projectile", flightBase, flight,
            addComponents: addFlight.Count > 0 ? addFlight : null);

        // a clone can name another clone once both are registered: a rule, not a field
        low.TemplateRules($"{mod}.{name}.projectile", new JsonObject { ["ImpactConfiguration.configValues.0xf6a785cd"] = impactGuid.ToString() });
        if (p.Tweak.Count > 0) low.Tweak($"{ctx.Block}, {path}", "templates", $"{mod}.{name}.projectile", p.Tweak);
        return new DeliveryLowered(projectileGuid, p.Speed, em, p.Look.HandItem);
    }

    /// <summary>The most creatures a projectile flies through: each is an entity it remembers.</summary>
    internal const int MaxPierce = 8;

    /// <summary>What a projectile that strikes a creature (<see cref="ProjectileBlock.OnHit"/>, no homing) collides with: the game's own direct-hit set,
    /// which its wand bolts, arrows, homing bolts and Ice Bolt's NoExplosion twin have. The looks' staff bolts (Ice Bolt, Fireball) also collide with
    /// Solid and BlockCamera, a creature's outer body shape, which is wider than the Combat shape it is hit on (a Scavenger guard's 0.7 m against
    /// 0.6 m, a ranger's 0.6 m against 0.4 m): their own program bursts there and its explosion does the damage, but a direct hit stopped there,
    /// struck nothing and dealt no damage. Like the game's direct hits it flies through what is Solid and not Combat (a market table, loot
    /// pickups, climbing walls, a player's logic doors, the flame altar); walls, the ground, and props and furniture that are Combat stop it.
    /// Since 0.2.0-dev.32.37.</summary>
    internal static readonly string[] DirectHitFlags = ["World", "Fluid", "Combat"];

    internal const string FlightCollider = "ColliderResourceComponent.colliders[0]";

    /// <summary>The flight's collider checks <see cref="DirectHitFlags"/>: in its shape, in the collider's combined flags and in its Jolt object, as the
    /// game's templates carry them.</summary>
    private static void DirectHit(JsonObject flight)
    {
        foreach (var at in new[] { "dataArray[0].flags", "combinedFlags", "joltObjects[0].flags" })
            flight[$"{FlightCollider}.{at}.checkAgainst"] = new JsonArray(DirectHitFlags.Select(f => (JsonNode?)f).ToArray());
    }

    /// <summary>The tweak sets a field of the template's collider (<c>Colliders[0].DataArray[0].Below&lt;float&gt;("shape.radius")</c>).</summary>
    internal static bool ColliderTweaked(FieldValues tweak) => tweak.Keys.Any(k => k.StartsWith("ColliderResourceComponent.", StringComparison.Ordinal));

    /// <summary>A Jolt object hash of Kiln's own, for a clone whose collider is not its base template's (other flags, another radius, a tweaked
    /// field). The game's templates with the same collider share a hash (Ice Bolt and Fireball; Bone_Channel_Homing and IceBolt_1_NoExplosion),
    /// and physics keeps a shape by it, as Kiln's props have it: a clone that kept its base's hash could fly with the base's collider, or give its
    /// own to the base. It follows only from the mod, the clone, <paramref name="collider"/> (what makes it: flags, base, radius) and the
    /// tweak's collider fields, so the server and every client derive the same one, and a change to the collider changes it.</summary>
    internal static double ColliderHash(string mod, string clone, string collider, FieldValues tweak)
    {
        var tweaked = tweak.Json.Where(t => t.Key.StartsWith("ColliderResourceComponent.", StringComparison.Ordinal))
            .OrderBy(t => t.Key, StringComparer.Ordinal).Select(t => $"{t.Key}={t.Value.ToJsonString()}");
        return BlockIds.Fnv(BlockIds.Derive(mod, "collider", string.Join(";", tweaked.Prepend($"{clone}:{collider}"))));
    }

    private static bool OnImpactHasVfx(BlockContext ctx, ProjectileBlock p, string path)
    {
        var effects = p.OnImpact ?? [];
        for (var i = 0; i < effects.Count; i++)
            if (ctx.Effect(effects[i], $"{path}.onImpact[{i}]") is var e && (e.Vfx != null || e.Area?.Vfx != null)) return true;
        return false;
    }

    /// <summary>A shot's count: checked here, given to <see cref="Volleys"/> when the block is committed.</summary>
    private static void Volley(BlockContext ctx, Lowered low, ProjectileBlock p, string path, (Guid? Item, Guid? Sequence)? volley)
    {
        if (p.Count is < 1 or > Volleys.MaxCount) throw new BlockError(ctx.Block, $"{path}.count", $"{p.Count} is outside 1..{Volleys.MaxCount}");
        if (!float.IsFinite(p.Spread)) throw new BlockError(ctx.Block, $"{path}.spread", $"{p.Spread} is not a number of degrees");
        // one is the game's own shot: a spread has no extra ones to turn
        if (p.Count == 1) return;
        if (volley is not { } v)
            throw new BlockError(ctx.Block, $"{path}.count", "only a shot the game fires takes a count: a staff spell's, a wand attack's or an arrow's. Here Kiln spawns the delivery itself");
        var item = v.Item is { } i ? BlockIds.Fnv(i) : 0u;
        var sequence = v.Sequence is { } q ? BlockIds.Fnv(q) : 0u;
        low.Json["volley"] = new JsonObject { ["item"] = $"0x{item:x8}", ["sequence"] = $"0x{sequence:x8}", ["count"] = p.Count, ["spread"] = p.Spread };
        var mod = ctx.Mod.Id;
        low.AfterCommit(() => Volleys.Set(mod, item, sequence, p.Count, p.Spread));
    }
}
