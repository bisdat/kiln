// SPDX-License-Identifier: MIT
// kiln#166: the spell preview's numbers past the hit's damage config: the hit on the neutral target by the game's formula,
// the critical hit, the hits per cast, the charge and fire times and the effects the hit puts on. Pure: everything it reads
// comes in SpellPreviewInput (the game data, the caster), so the unit tests drive it with data made by hand. A number Kiln
// cannot work out exactly is a gap whose reason names what stops it (a perk, a gem, a talent, a rule not decoded).
// Evidence: out/spell-preview-166/RE.md, docs/re/combat.md "Damage computation".
using System.Buffers.Binary;

namespace Kiln;

/// <summary>The numbers <see cref="SpellPreviewNumbers.Compute"/> found.</summary>
internal sealed record SpellNumbers(PreviewValue Hit, PreviewValue HitMax, PreviewValue CritProbability, PreviewValue CritFactor,
    PreviewValue CritDamage, PreviewValue CritDamageMax, PreviewValue Expected, PreviewValue HitsPerCast, PreviewValue ChargeTime,
    PreviewValue FireTime, PreviewValue CastInterval, PreviewValue DamagePerSecond, IReadOnlyList<SpellAppliedEffect> Applied);

internal static class SpellPreviewNumbers
{
    internal const string Probability = "probability (0-1)", Factor = "factor", PerCast = "damage points per cast", Hits = "hits per cast",
        PerSecond = "damage points per s";

    internal const string IntervalWhy = "non-channelled spells skip FireEaseOut and re-enter AimAndCharge once Fire ends (ranged_weapon::StateMachine::update), "
        + "so ChargeTime + FireTime is the lower bound; each phase ends at a simulation step (a varying number of 1/60 s clock ticks), "
        + "so the exact interval depends on step length and input timing";

    private enum Mode { On, Off, Running, SpellPerk, Standing }

    /// <summary>Every number a gap for one reason (no game data).</summary>
    internal static SpellNumbers Gaps(string why)
    {
        PreviewValue G(string unit) => PreviewValue.NotMapped(unit, why);
        return new SpellNumbers(G(CombatPreview.HitUnit), G(CombatPreview.HitUnit), G(Probability), G(Factor), G(CombatPreview.HitUnit),
            G(CombatPreview.HitUnit), G(PerCast), G(Hits), G("s"), G("s"),
            PreviewValue.NotMapped("s", $"{why}; exact cast interval depends on simulation step length and input timing"), G(PerSecond), []);
    }

    /// <summary>The numbers of <paramref name="x"/> whose hit damage config is <paramref name="raw"/> (the game's 13 kinds);
    /// the inputs it takes into account or names as left out go to <paramref name="effects"/>.</summary>
    internal static SpellNumbers Compute(SpellPreviewInput x, float[] raw, List<PreviewEffect> effects)
    {
        if (x.Data is not { } d)
        {
            NoData(x, effects, x.DataWhy);
            return Gaps(x.DataWhy);
        }
        var staff = d.Item(x.Staff.Item.Value);
        var spell = d.Item(x.Spell.Value);
        if (staff is null || spell is null)
        {
            var why = $"the {(staff is null ? "staff's" : "spell's")} item data (ItemInfo) is not readable";
            NoData(x, effects, why);
            return Gaps(why);
        }
        var shape = SpellAnalysis.Shape(d, staff, spell);

        // ---- the hit's inputs at its damage site (applyDamage's arguments; RE.md sections 1 and 6) ----
        var site = shape.Site;
        var siteWhy = shape.SiteWhy;
        uint? stat = null, categoryMod = null;
        (float Min, float Max, bool Random)? attack = null;
        var category = 0x10u;  // unconnected: Other
        var canCrit = true;     // unconnected: the roll is on
        if (site is not null)
        {
            var p = site.Program;
            var a = site.Call.Args;
            var cfg = site.Configs;
            if (a[11] >= 0)
            {
                if (p.Start(a[11], cfg) is { Length: 16 } g && new Guid(g) != Guid.Empty) stat = SpellAnalysis.IdOf(g);
                else siteWhy ??= $"{site.Entity}: the attribute its hit scales with is computed or names none";
            }
            if (a[16] >= 0)
            {
                if (p.Start(a[16], cfg) is not { Length: 16 } g) siteWhy ??= $"{site.Entity}: its weapon category is computed";
                else if (new Guid(g) is var wc && wc != Guid.Empty)
                {
                    if (d.CategoryMod(wc) is { } m) categoryMod = m;
                    else siteWhy ??= $"{site.Entity}: its weapon category {wc} is not one of the game's weapon categories";
                }
            }
            if (a[6] >= 0)
            {
                if (p.FloatRange(a[6], cfg) is { } r) attack = r;
                else siteWhy ??= $"{site.Entity}: its attack modifier is computed in a way Kiln does not evaluate";
            }
            if (a[15] >= 0)
            {
                if (p.Start(a[15], cfg) is { Length: >= 1 and <= 4 } c)
                {
                    category = 0;
                    for (var i = c.Length - 1; i >= 0; i--) category = category << 8 | c[i];
                }
                else siteWhy ??= $"{site.Entity}: its attack category is computed";
            }
            if (a[20] >= 0)
            {
                if (p.Start(a[20], cfg) is { Length: >= 1 } c) canCrit = c[0] != 0;
                else siteWhy ??= $"{site.Entity}: whether its hit can be critical is computed";
            }
            // a visceral attack type (applyDamage's visceralAttackType, 1 or 2) adds a step after the crit with the attacker's or
            // the target's attribute (out/damage-api/decomp/applydamage-new.c), which the spell preview does not evaluate
            if (a[22] >= 0 && (p.Start(a[22], cfg) is not { Length: >= 1 } vt || vt.Any(b => b != 0)))
                siteWhy ??= $"{site.Entity}: its hit is a visceral attack (or computes whether it is one), whose step the spell preview does not evaluate";
            // the hit formula's category steps: melee (bit 0), ranged (1), tool (3) and skill shot (6) are not a spell's
            if ((category & 0x4bu) != 0)
                siteWhy ??= $"{site.Entity}: its attack category 0x{category:x2} has melee, ranged, tool or skill-shot steps, which the spell preview does not evaluate";
        }
        var magic = (category & 4u) != 0;

        // ---- the attributes the numbers read, and what the swap and the caster's effects do to them ----
        var reads = new List<uint> { SpellAnalysis.DamageMod, SpellAnalysis.CritChance, SpellAnalysis.CritDamageMod, SpellAnalysis.SpellChargeMod, SpellAnalysis.SpellFireMod };
        if (magic)
        {
            reads.Add(SpellAnalysis.CritAdderMagic);
            reads.Add(SpellAnalysis.MagicDamageMod);
            reads.AddRange(SpellAnalysis.MagicPerType);
        }
        if (stat is { } st) reads.Add(st);
        if (categoryMod is { } cm) reads.Add(cm);
        var readSet = PreviewAttrs.Slots(d.Groups, reads);

        var caster = x.Caster;
        var heldChanges = caster?.HeldChanges ?? true;
        var spellEquipped = caster?.SpellEquipped ?? false;
        var ops = new List<PreviewAttrOp>();
        var blocked = new Dictionary<uint, string>();
        string? allWhy = null, procWhy = null;
        var swapped = 0;

        void Row(PreviewEffectData e, bool included, string detail) => effects.Add(new PreviewEffect(e.Id, e.Name, e.Source, e.Kind, included, detail));
        void Use(PreviewEffectData e, IReadOnlyList<byte[]>? live, Mode mode)
        {
            if (e.Program == Guid.Empty)
            {
                if (mode is Mode.On or Mode.Running or Mode.SpellPerk) Row(e, true, "it has no program: nothing that changes these numbers");
                return;
            }
            if (d.Program(e.Program) is not { } p)
            {
                if (mode == Mode.Standing) return;  // already in the caster's attributes, and it stays
                allWhy ??= $"{e.Name}: its program is not readable";
                Row(e, false, "its program is not readable: the numbers that read the caster's attributes are gaps");
                return;
            }
            var c = SpellAnalysis.Classify(e, p, live, readSet.Contains);
            switch (mode, c.Role)
            {
                case (Mode.Standing, PreviewEffectRole.Proc):
                    procWhy ??= $"{e.Name}: {c.Why}";
                    Row(e, false, $"{c.Why}: the expected damage per cast is a gap");
                    break;
                case (Mode.Standing or Mode.Running, not PreviewEffectRole.Proc) when c.Held && heldChanges:
                    // what it does now may change with the held weapon, whatever else it does
                    allWhy ??= $"{e.Name}: it checks the held weapon, and the held weapon changes";
                    Row(e, false, "it checks the held weapon, and the preview changes the held weapon: the numbers that read the caster's attributes are gaps");
                    break;
                case (Mode.Standing, _):
                    break;  // in the caster's attributes as they are now, and it stays
                case (Mode.Off, PreviewEffectRole.None or PreviewEffectRole.Attributes or PreviewEffectRole.Proc or PreviewEffectRole.ReadsHeld):
                    ops.AddRange(c.Ops);
                    swapped++;
                    break;
                case (Mode.Running, PreviewEffectRole.Proc):
                    procWhy ??= $"{e.Name}: {c.Why}";
                    Row(e, false, $"{c.Why}: the expected damage per cast is a gap");
                    break;
                case (Mode.Running, _):
                    Row(e, true, "running now: in the caster's attributes as they are");
                    break;
                case (Mode.SpellPerk, PreviewEffectRole.None):
                    Row(e, true, c.Why);
                    break;
                case (Mode.SpellPerk, PreviewEffectRole.Attributes):
                {
                    var whySpell = x.SpellUnlockedWhy ?? "which perks of a spell that is not equipped are unlocked is not known";
                    foreach (var o in c.Ops)
                        blocked.TryAdd(o.Attribute, $"{e.Name} (a perk of the spell) changes it, and {whySpell}");
                    Row(e, false, $"it changes {c.Why}, and {whySpell}: the numbers that read them are gaps");
                    break;
                }
                case (Mode.On or Mode.SpellPerk, PreviewEffectRole.Proc):
                    ops.AddRange(c.Ops);
                    procWhy ??= $"{e.Name}: {c.Why}";
                    Row(e, false, $"{c.Why}: the expected damage per cast is a gap");
                    break;
                case (Mode.On, PreviewEffectRole.None):
                    Row(e, true, c.Why);
                    break;
                case (Mode.On, PreviewEffectRole.Attributes):
                    ops.AddRange(c.Ops);
                    Row(e, true, $"put on by the game's arithmetic: it changes {c.Why}");
                    break;
                default:
                    allWhy ??= $"{e.Name}: {c.Why}";
                    Row(e, false, $"{c.Why}: the numbers that read the caster's attributes are gaps");
                    break;
            }
        }

        if (caster is not null)
            foreach (var r in caster.Off) Use(r.Effect, r.Vars, Mode.Off);
        var staffMode = heldChanges ? Mode.On : Mode.Running;
        if (staff.Program != Guid.Empty)
            Use(new PreviewEffectData(x.StaffKilnId ?? x.Staff.Item.ToString(), x.StaffDisplayName, x.StaffDisplayNameSource, PreviewEffectKind.Staff,
                staff.Program, staff.Configs), null, staffMode);
        // the staff's unlocked perks (the first StaffUnlocked places of its perk list); a simple damage perk without a program
        // is already in the hit's damage
        var damagePerks = new HashSet<int>();
        for (var i = 0; i < x.StaffPerks.Count; i++)
            if (x.StaffPerks[i].DamageModifier) damagePerks.Add(x.StaffPerks[i].Slot >= 0 ? x.StaffPerks[i].Slot : i);
        for (var s = 0; s < staff.Perks.Count && s < x.StaffUnlocked; s++)
        {
            if (staff.Perks[s] == Guid.Empty) continue;
            if (d.Perk(staff.Perks[s]) is not { } perk)
            {
                allWhy ??= $"the staff's perk {staff.Perks[s]} is not readable";
                continue;
            }
            if (perk.Program != Guid.Empty || !damagePerks.Contains(s)) Use(perk, null, staffMode);
        }
        if (x.Gem is { } gem)
        {
            if (gem.Program == Guid.Empty) Row(gem, true, "its item names no program: it runs nothing");
            else Use(gem, null, staffMode);
        }
        else if (!x.StaffGem.IsNone)
        {
            var gw = x.GemWhy ?? "the gem's item data is not readable";
            allWhy ??= $"the staff's gem: {gw}";
            var (gn, gs) = DisplayNames.Item(x.StaffGem.Value, null);
            effects.Add(new PreviewEffect(x.GemKilnId ?? x.StaffGem.ToString(), gn, gs, PreviewEffectKind.Gem, false, $"not evaluated: {gw}"));
        }
        var spellMode = spellEquipped ? Mode.Running : Mode.On;
        if (spell.Program != Guid.Empty)
            Use(new PreviewEffectData(x.SpellKilnId ?? x.Spell.ToString(), x.SpellDisplayName, x.SpellDisplayNameSource, PreviewEffectKind.Spell,
                spell.Program, spell.Configs), null, spellMode);
        for (var s = 0; s < spell.Perks.Count; s++)
        {
            if (spell.Perks[s] == Guid.Empty) continue;
            if (d.Perk(spell.Perks[s]) is { } perk)
            {
                if (spellEquipped)
                {
                    if (x.SpellUnlocked is { } su && s >= su) Row(perk, false, "locked");
                    else Use(perk, null, Mode.Running);
                }
                else if (x.SpellUnlocked is { } su)
                {
                    if (s < su) Use(perk, null, Mode.On);
                    else Row(perk, false, "locked");
                }
                else if (caster is not null)
                {
                    // only emit unequipped-spell perk gaps when caster itself was readable (never mask CasterWhy)
                    Use(perk, null, Mode.SpellPerk);
                }
            }
            else if (!spellEquipped && (x.SpellUnlocked is not { } su || s < su))
                allWhy ??= $"the spell's perk {spell.Perks[s]} is not readable";
        }
        if (caster is not null)
        {
            foreach (var e in caster.Standing) Use(e, null, Mode.Standing);
            foreach (var r in caster.Worn) Use(r.Effect, r.Vars, Mode.Standing);
        }

        var attrWhy = caster is null ? x.CasterWhy : allWhy;
        var attrs = caster is null ? null : new PreviewAttrs(d.Groups, caster.Read, ops, blocked);
        (int? Bits, string? Why) Attr(uint id, bool integer)
        {
            if (attrWhy is not null || attrs is null) return (null, attrWhy ?? x.CasterWhy);
            if (attrs.GroupOf(id) is not { } g) return (null, $"the attribute 0x{id:x8} is not in the game's attribute table");
            if (g.Type != (integer ? SpellAnalysis.IntAttr : SpellAnalysis.FloatAttr))
                return (null, $"the attribute 0x{id:x8} of {g.Root} is not a {(integer ? "whole-number" : "float")} attribute as the game's hit formula reads it");
            return attrs.Bits(id);
        }
        float? Float(uint id, ref string? why)
        {
            var (b, w) = Attr(id, false);
            if (b is { } bits) return BitConverter.Int32BitsToSingle(bits);
            why ??= w;
            return null;
        }

        // ---- the hit and the critical hit ----
        // a damage config with healing is a healing hit: applyDamage drops every kind of damage for it (applydamage-new.c,
        // the healing test before the sum); terrain mining damage (wood, stone, metal) has 0 susceptibility on creatures and
        // explosion enters Sum unscaled (DamageWriter 0x1956dd + 0x9478d0 + Susceptibility 0x183710)
        string? configWhy = raw[7] != 0 ? "the hit's damage config has healing, which makes the game's hit a healing one without its damage" : null;
        var hitWhy = x.HitCodeWhy ?? configWhy ?? siteWhy;
        var critWhy = hitWhy;
        float? statScale = null, weaponScale = null;
        float damageMod = 1f, magicMod = 1f, critChance = 0f, critAdder = 0f, critFactor = 1f;
        var perType = new float[7];
        Array.Fill(perType, 1f);
        if (hitWhy is null)
        {
            if (stat is { } sa)
            {
                var (b, w) = Attr(sa, true);
                if (d.PerPoint is not { } per) hitWhy ??= "the game's damage scale per attribute point (BalancingTable) is not readable";
                else if (b is { } bits) statScale = PreviewMath.StatScale((uint)bits, per);
                else hitWhy ??= w;
            }
            if (categoryMod is { } cmod) weaponScale = Float(cmod, ref hitWhy);
            damageMod = Float(SpellAnalysis.DamageMod, ref hitWhy) ?? 1f;
            if (magic)
            {
                magicMod = Float(SpellAnalysis.MagicDamageMod, ref hitWhy) ?? 1f;
                for (var k = 0; k < 7; k++) perType[k] = Float(SpellAnalysis.MagicPerType[k], ref hitWhy) ?? 1f;
            }
        }
        if (critWhy is null && canCrit)
        {
            critChance = Float(SpellAnalysis.CritChance, ref critWhy) ?? 0f;
            if (magic) critAdder = Float(SpellAnalysis.CritAdderMagic, ref critWhy) ?? 0f;
            critFactor = Float(SpellAnalysis.CritDamageMod, ref critWhy) ?? 1f;
        }
        PreviewValue hit, hitMax, critDamage, critDamageMax, critP, critF;
        double? expectedHit = null, expectedHitMin = null, expectedHitMax = null;
        string? expectedWhy = null;
        var noCrit = PreviewValue.NotApplicable(CombatPreview.HitUnit, "the hit cannot be critical");
        if (hitWhy is null)
        {
            var lo = PreviewMath.Hit(raw, statScale, weaponScale, attack?.Min, damageMod, magic, magicMod, perType, critFactor);
            // a random factor whose two ends are the same value is that value for every random number (the expression is monotone in
            // it), as a bolt whose spread is configured as 0 (random x 0 + 1)
            var spread = attack is { Random: true } sp && sp.Min != sp.Max ? attack : null;
            var hi = spread is { } sr ? PreviewMath.Hit(raw, statScale, weaponScale, sr.Max, damageMod, magic, magicMod, perType, critFactor) : lo;
            var (hitLo, hitHi) = (Math.Min(lo.Hit, hi.Hit), Math.Max(lo.Hit, hi.Hit));
            var (critLo, critHi) = (Math.Min(lo.Crit, hi.Crit), Math.Max(lo.Crit, hi.Crit));
            hit = PreviewValue.Of(hitLo, CombatPreview.HitUnit);
            hitMax = PreviewValue.Of(hitHi, CombatPreview.HitUnit);
            if (!canCrit) (critDamage, critDamageMax) = (noCrit, noCrit);
            else if (critWhy is null) (critDamage, critDamageMax) = (PreviewValue.Of(critLo, CombatPreview.HitUnit), PreviewValue.Of(critHi, CombatPreview.HitUnit));
            else (critDamage, critDamageMax) = (PreviewValue.NotMapped(CombatPreview.HitUnit, critWhy), PreviewValue.NotMapped(CombatPreview.HitUnit, critWhy));
            if (!canCrit)
            {
                expectedHitMin = hitLo;
                expectedHitMax = hitHi;
            }
            else if (critWhy is null)
            {
                var p = Math.Clamp((double)new CritStats(critChance, 0, 0, critAdder, 0, critFactor, 0).ChanceFor(false, false, magic, false), 0, 1);
                var e1 = (1 - p) * lo.Hit + p * lo.Crit;
                var e2 = (1 - p) * hi.Hit + p * hi.Crit;
                expectedHitMin = Math.Min(e1, e2);
                expectedHitMax = Math.Max(e1, e2);
            }
            if (spread is { } sw)
                expectedWhy = $"the hit has a random factor ({sw.Min:0.###} to {sw.Max:0.###}); its average over the game's random values is not proven, so Hit and HitMax give the range";
            else if (expectedHitMin is { } eh) expectedHit = eh;
            else expectedWhy = critWhy;
        }
        else
        {
            hit = hitMax = critDamage = critDamageMax = PreviewValue.NotMapped(CombatPreview.HitUnit, hitWhy);
            expectedWhy = hitWhy;
        }
        if (!canCrit && critWhy is null)
        {
            critP = PreviewValue.Of(0, Probability);
            critF = PreviewValue.NotApplicable(Factor, "the hit cannot be critical");
        }
        else if (critWhy is null)
        {
            var chance = new CritStats(critChance, 0, 0, critAdder, 0, critFactor, 0).ChanceFor(false, false, magic, false);
            critP = PreviewValue.Of(Math.Clamp((double)chance, 0, 1), Probability);
            critF = PreviewValue.Of(critFactor, Factor);
        }
        else
        {
            critP = PreviewValue.NotMapped(Probability, critWhy);
            critF = PreviewValue.NotMapped(Factor, critWhy);
        }
        var hits = shape.Hits is { } h ? PreviewValue.Of(h, Hits)
            : PreviewValue.NotMapped(Hits, shape.HitsWhy ?? shape.SiteWhy ?? "not decoded", shape.HitsMin, shape.HitsMax);
        PreviewValue expected;
        if (expectedHit is { } ehExact && shape.Hits is { } n && procWhy is null) expected = PreviewValue.Of(n * ehExact, PerCast);
        else
        {
            double? expMin = null, expMax = null;
            if (procWhy is null && expectedHitMin is { } ehLo && expectedHitMax is { } ehHi && double.IsFinite(ehLo) && double.IsFinite(ehHi))
            {
                double? hLo = shape.Hits ?? shape.HitsMin;
                double? hHi = shape.Hits ?? shape.HitsMax;
                if (hLo is { } loN && hHi is { } hiN)
                {
                    var p1 = loN * ehLo;
                    var p2 = loN * ehHi;
                    var p3 = hiN * ehLo;
                    var p4 = hiN * ehHi;
                    expMin = Math.Min(Math.Min(p1, p2), Math.Min(p3, p4));
                    expMax = Math.Max(Math.Max(p1, p2), Math.Max(p3, p4));
                }
                else if (hLo is { } onlyLo && ehLo >= 0) expMin = onlyLo * ehLo;
                else if (hHi is { } onlyHi && ehLo >= 0) expMax = onlyHi * ehHi;
            }
            expected = PreviewValue.NotMapped(PerCast, expectedWhy ?? (shape.Hits is null ? hits.Why! : $"{procWhy} (its damage would add to the cast's)"), expMin, expMax);
        }

        // ---- the charge and fire times (the cast builder, RE.md sections 2 and 6) ----
        var castWhy = x.CastCodeWhy;
        if (staff.Configs.ContainsKey(SpellAnalysis.WandConfig) || spell.Configs.ContainsKey(SpellAnalysis.WandConfig))
            castWhy ??= "the staff or the spell carries the wand config (0x1e8302eb), whose branch of the cast builder Kiln has not identified";
        if (spell.AmmoType != 2) castWhy ??= $"the spell item's ammunition type is {spell.AmmoType}, not Spell: the cast builder's other branch";
        static long? Ns(PreviewItemData it, uint config)
        {
            if (!it.Configs.TryGetValue(config, out var b)) return 0;
            if (b is not { Length: 4 }) return null;
            var f = BinaryPrimitives.ReadSingleLittleEndian(b);
            return float.IsFinite(f) && f >= 0f && (double)f * 1e9 < long.MaxValue ? (long)((double)f * 1e9) : null;
        }
        static bool? BoolCfg(IReadOnlyDictionary<uint, byte[]?> cfg, uint id) =>
            !cfg.TryGetValue(id, out var b) ? false : b is { Length: >= 1 } ? b[0] != 0 : null;
        PreviewValue Time(uint config, uint mod)
        {
            var why = castWhy;
            long? w = Ns(staff, config), a = Ns(spell, config);
            if (w is null || a is null) why ??= "an item's cast time is not a fixed non-negative float";
            var m = why is null ? Float(mod, ref why) : null;
            if (why is null && (!float.IsFinite(m!.Value) || m.Value < 0f))
                why = "the caster's cast duration modifier is negative or not finite";
            if (why is not null) return PreviewValue.NotMapped("s", why);
            var ns = PreviewMath.CastTime(w!.Value, a!.Value, m!.Value);
            return ns >= 0 ? PreviewValue.Of(ns / 1e9, "s") : PreviewValue.NotMapped("s", "the cast time overflowed");
        }
        var charge = Time(SpellAnalysis.ChargeTimeConfig, SpellAnalysis.SpellChargeMod);
        var fire = Time(SpellAnalysis.FireTimeConfig, SpellAnalysis.SpellFireMod);
        var channelSeq = spell.PlacedEntity == Guid.Empty && spell.ImpactEvents > 0;
        var chStaff = BoolCfg(staff.Configs, SpellAnalysis.IsChannelingConfig);
        var chSpell = BoolCfg(spell.Configs, SpellAnalysis.IsChannelingConfig);
        PreviewValue castInterval, dps;
        if (channelSeq || chStaff == true || chSpell == true)
        {
            var chWhy = channelSeq && shape.SiteWhy is { } ch ? ch
                : "a channelled spell holds its fire phase while cast input is held and enters FireEaseOut on release, whose length is not fixed";
            castInterval = PreviewValue.NotMapped("s", chWhy);
            dps = PreviewValue.NotMapped(PerSecond, chWhy);
        }
        else if (chStaff is null || chSpell is null)
        {
            const string unkCh = "whether the staff or the spell is channelled (config 0xd2a76272) is not a fixed bool";
            castInterval = PreviewValue.NotMapped("s", unkCh);
            dps = PreviewValue.NotMapped(PerSecond, "it is the expected damage per cast over the cast interval, and " + unkCh);
        }
        else
        {
            double? intervalMin = castWhy is null && charge.Value is { } ct && fire.Value is { } ft && double.IsFinite(ct + ft) && ct + ft > 0 ? ct + ft : null;
            var iWhy = intervalMin is { } im
                ? $"non-channelled spells skip FireEaseOut and re-enter AimAndCharge once Fire ends (at least ChargeTime + FireTime, {im:0.###} s), but each phase ends at a simulation step (a varying number of 1/60 s clock ticks), so the exact interval depends on step length and input timing"
                : $"{castWhy ?? (!charge.Known ? charge.Why! : !fire.Known ? fire.Why! : "ChargeTime + FireTime is not positive")}, and exact cast interval depends on simulation step length and input timing";
            castInterval = PreviewValue.NotMapped("s", iWhy, intervalMin, null);
            double? dpsMax = intervalMin is > 0 && procWhy is null && (expected.Value ?? expected.Max) is { } eMax
                && double.IsFinite(eMax) && eMax / intervalMin.Value is var dVal && double.IsFinite(dVal) ? dVal : null;
            dps = PreviewValue.NotMapped(PerSecond, "it is the expected damage per cast over the cast interval, and " + iWhy, null, dpsMax);
        }

        // ---- the effects the hit puts on ----
        var applied = new List<SpellAppliedEffect>();
        foreach (var a in shape.Applied)
        {
            var b = d.Buff(a.Buff);
            var duration = a.DurationNs is not { } ns ? PreviewValue.NotMapped("s", "its duration is computed by the program")
                : ns > 0 ? PreviewValue.Of(ns / 1e9, "s")
                : PreviewValue.NotMapped("s", $"the hit passes a duration of {ns / 1e9:0.###} s; what the game makes of it is not decoded");
            var periodic = a.Kind == PreviewAppliedKind.Periodic;
            const string ticks = "the effect's own program deals its ticks; their timing and damage are not decoded on this build";
            applied.Add(new SpellAppliedEffect($"game:buff_{a.Buff:x8}", b?.Name ?? $"Buff {a.Buff:x8}", b?.Source ?? DisplayNameSource.Derived,
                (SpellAppliedEffectKind)(int)a.Kind, duration,
                periodic ? PreviewValue.NotMapped("s", a.IntervalWhy ?? ticks) : PreviewValue.NotApplicable("s", a.NotPeriodicWhy ?? "not periodic damage"),
                periodic ? PreviewValue.NotMapped(CombatPreview.HitUnit, a.DamageWhy ?? ticks) : PreviewValue.NotApplicable(CombatPreview.HitUnit, a.NotPeriodicWhy ?? "not periodic damage")));
        }

        // ---- the caster rows ----
        effects.Add(new PreviewEffect("caster.attributes", "Caster attributes", DisplayNameSource.Derived, PreviewEffectKind.CasterAttributes, attrWhy is null,
            attrWhy is null
                ? "the caster's attributes as they are now (gear, talents, effects)" + (swapped > 0 ? $", with {swapped} running effect(s) of the held weapon and the equipped spell taken off by the amounts they added" : "")
                : $"not evaluated: {attrWhy}"));
        effects.Add(new PreviewEffect("caster.talents", "Talents", DisplayNameSource.Derived, PreviewEffectKind.Talent, caster is not null,
            caster is not null ? $"{x.Talents} unlocked talent(s): in the caster's attributes as they are now (one that reacts to hits or checks the held weapon is named apart)" : $"not evaluated: {x.CasterWhy}"));
        effects.Add(new PreviewEffect("caster.effects", "Effects", DisplayNameSource.Derived, PreviewEffectKind.Buff, caster is not null,
            caster is not null ? $"{x.Effects} effect(s) on the caster: in the caster's attributes as they are now (one that reacts to hits or checks the held weapon is named apart)" : $"not evaluated: {x.CasterWhy}"));
        return new SpellNumbers(hit, hitMax, critP, critF, critDamage, critDamageMax, expected, hits, charge, fire, castInterval, dps, applied);
    }

    // no game data: the staff's perks and gem named as not evaluated, and the caster rows
    private static void NoData(SpellPreviewInput x, List<PreviewEffect> effects, string why)
    {
        for (var i = 0; i < x.StaffPerks.Count; i++)
        {
            var perk = x.StaffPerks[i];
            if (perk.DamageModifier || (perk.Slot >= 0 ? perk.Slot : i) >= x.StaffUnlocked) continue;
            effects.Add(new PreviewEffect(perk.KilnId, perk.DisplayName, perk.DisplayNameSource, PreviewEffectKind.Perk, false, $"not evaluated: {why}"));
        }
        if (!x.StaffGem.IsNone)
        {
            var (gem, gemSource) = DisplayNames.Item(x.StaffGem.Value, null);
            effects.Add(new PreviewEffect(x.GemKilnId ?? x.StaffGem.ToString(), gem, gemSource, PreviewEffectKind.Gem, false, $"not evaluated: {why}"));
        }
        foreach (var (id, name, kind) in new[] { ("caster.attributes", "Caster attributes", PreviewEffectKind.CasterAttributes), ("caster.talents", "Talents", PreviewEffectKind.Talent),
                     ("caster.effects", "Effects", PreviewEffectKind.Buff) })
            effects.Add(new PreviewEffect(id, name, DisplayNameSource.Derived, kind, false, $"not evaluated: {why}"));
    }
}
