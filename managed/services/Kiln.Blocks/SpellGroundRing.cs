// SPDX-License-Identifier: MIT
// A spell's ground ring (cast.aim ground, since 0.2.0-dev.32.37, ground-reticle): the game draws the ring of its ground spells
// (Pillar of Flames, Shroud Meteor) from the spell item's own data, not from the cast: its crosshair kind (Staff_Area), its
// cursor VFX (the ring), its reach (equipment.maxDistance) and the ring's size (its float config 0x5258131e, the one terraform
// brushes call BrushRadius). The point is the player's cursor, sent with their input every step and judged by the server; Kiln's
// aim follows it for these spells (GroundCursor in Kiln.Players, the aim cache in Kiln.Abilities). Evidence:
// dev32/out/ground-reticle/NOTES.md, docs/kiln/modding/spells.md "Aiming at the ground".
using System.Text.Json.Nodes;

namespace Kiln;

internal static partial class Compiler
{
    /// <summary>The game spell whose ring a ground-aimed spell shows: its item's <c>equipment.cursorVfx</c> is taken by reference.</summary>
    internal const string RingStarter = "Ammo_T2_Spell_Fire_Pillar_lvl12";
    /// <summary>The item config the game sizes the ring from (FloatImpactConfig; Pillar 1.5, Meteor 5, Root 2): the item rule
    /// <c>impactValues.0x5258131e</c>.</summary>
    internal const uint RingRadiusConfig = 0x5258131e;
    /// <summary>The largest ring radius a block takes, in metres.</summary>
    internal const float MaxRingRadius = 50;

    /// <summary>What a ground-aimed spell's item shows: how far its ring reaches (null: the starter's) and how big it is (null: the ring VFX's own size).</summary>
    internal sealed record GroundRing(float? Range, float? Radius);

    /// <summary>The ring of a spell with <see cref="CastBlock.Aim"/> = ground, or null (aimed along the view). Its reach and size are the cast's, else those of
    /// what <paramref name="delivery"/> and <paramref name="onCast"/> put at the aim: the longest <c>aimRange</c>, and the first zone's, area's or dig's radius.
    /// <paramref name="like"/>: the spell is like a game spell, whose reach stays when nothing says one.</summary>
    internal static GroundRing? RingOf(BlockContext ctx, CastBlock cast, IDeliveryBlock? delivery, IReadOnlyList<EffectRef>? onCast, bool like)
    {
        if (cast.Aim is null or CastAim.View)
        {
            if (cast.AimRadius != null) throw new BlockError(ctx.Block, "cast.aimRadius", "the ring's radius is for a spell aimed at the ground: say cast.aim ground, or leave it out");
            if (cast.AimRange != null) throw new BlockError(ctx.Block, "cast.aimRange", "the ring's reach is for a spell aimed at the ground: say cast.aim ground, or leave it out (a place at the aim has its own aimRange)");
            return null;
        }
        if (cast.Aim != CastAim.Ground) throw new BlockError(ctx.Block, "cast.aim", $"{(int)cast.Aim} is not an aim (view, ground)");
        if (cast.Channel != null)
            throw new BlockError(ctx.Block, "cast.aim", "a held cast's beam goes along the view while it is held: the ground ring is for a spell that lands at a point; leave cast.aim out, or drop cast.channel");
        if (cast.AimRadius is { } r && !(r > 0 && r <= MaxRingRadius))
            throw new BlockError(ctx.Block, "cast.aimRadius", $"{r} must be more than 0 and at most {MaxRingRadius} metres");
        if (cast.AimRange is { } g && !(g > 0 && g <= Players.MaxAimRange))
            throw new BlockError(ctx.Block, "cast.aimRange", $"{g} must be more than 0 and at most {Players.MaxAimRange} metres");
        float? range = null, radius = null;
        void Effects(IReadOnlyList<EffectRef>? list, string path)
        {
            if (list == null) return;
            for (var i = 0; i < list.Count; i++)
            {
                var e = ctx.Effect(list[i], $"{path}[{i}]");
                var placed = e.At == PlaceAt.Aim;
                if (placed || e.Teleport?.To == TeleportTo.Aim) range = Math.Max(range ?? 0, e.AimReach);
                if (placed) radius ??= e.Area?.Radius ?? e.Dig?.Radius;
            }
        }
        switch (delivery)
        {
            case ZoneBlock z:
                if (z.At == PlaceAt.Aim)
                {
                    range = Math.Max(range ?? 0, z.AimRange);
                    if (z.Shape != AreaShape.Line && z.Radius > 0) radius ??= z.Radius;
                }
                Effects(z.OnStart, "delivery.onStart");
                Effects(z.Effects, "delivery.effects");
                break;
            case SummonBlock m:
                if (m.At == PlaceAt.Aim) range = Math.Max(range ?? 0, m.AimRange);
                break;
            case ProjectileBlock p:
                Effects(p.OnImpact, "delivery.onImpact");
                Effects(p.OnHit, "delivery.onHit");
                break;
            case SelfBlock x: Effects(x.Effects, "delivery.effects"); break;
            case AroundBlock x: Effects(x.Effects, "delivery.effects"); break;
            case ConeBlock x: Effects(x.Effects, "delivery.effects"); break;
            case BeamBlock x: Effects(x.Effects, "delivery.effects"); break;
            case ChainBlock x: Effects(x.Effects, "delivery.effects"); break;
        }
        Effects(onCast, "onCast");
        return new GroundRing(cast.AimRange ?? range ?? (like ? null : (float)Players.DefaultAimRange), cast.AimRadius ?? radius);
    }

    /// <summary>The ring on the item a spell (or its eternal twin) makes: the crosshair of the game's ground spells, their ring by reference, its reach, the
    /// ring lying flat; and its size as an item rule.</summary>
    internal static void RingItem(GroundRing ring, Dictionary<string, object> fields, Dictionary<string, string> refs)
    {
        fields["equipment.crosshairType"] = "Staff_Area";
        fields["equipment.restrictDistance"] = true;
        fields["equipment.cursorConfig.attachAngleConfig.forceUprightNormal"] = true;
        if (ring.Range is { } range) fields["equipment.maxDistance"] = (double)range;
        refs["equipment.cursorVfx"] = "item:" + RingStarter;
    }

    /// <summary>The ring's size, as the item rule the game reads it from.</summary>
    internal static void RingRules(GroundRing ring, JsonObject rules)
    {
        if (ring.Radius is { } radius) rules[$"impactValues.0x{RingRadiusConfig:x8}"] = (double)radius;
    }
}
