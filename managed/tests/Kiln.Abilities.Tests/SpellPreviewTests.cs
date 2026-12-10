// SPDX-License-Identifier: MIT
// kiln#166 offline: the spell preview's game arithmetic (PreviewMath), the impact program reader (ImpactProgramModel, on
// program blobs built here the way tools/impact writes them), the spell's shape, the perk classifier, the attribute swap
// and the whole evaluation on game data made by hand: a Fireball-like projectile that ends in an explosion, a zone, a
// random bolt and a channel; A -> B -> A gives each staff its own numbers; a perk Kiln cannot evaluate is a gap that
// names it. Real game data: SpellPreviewHostTests (KILN_ATTR_JSON).
using System.Buffers.Binary;
using System.Runtime.CompilerServices;
using System.Text.Json;
using Kiln;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class SpellPreviewTests
{
    // ---- program blobs (docs/re/impact.md section 3: a 64-byte root, BlobArrays of {s32 offset from the field, u32 count}) ----

    private const uint IConst = 11, IConst0 = 12, Ecall = 19, Pop = 27, Rvm = 28, DSelf = 29, Halt = 30, Br = 8;

    internal sealed record V(uint Config, uint Type, int Size, byte[]? Init = null);

    private static uint[] Call(uint native, params int[] args)
    {
        var w = new List<uint>();
        for (var k = args.Length - 1; k >= 0; k--)
            if (args[k] < 0) w.Add(IConst0);
            else w.AddRange([IConst, 0xffff0000u | (uint)args[k]]);
        w.AddRange([Ecall, 0x5173u, native, Pop]);  // ECALL site, hash (docs/re/impact.md section 4)
        return [.. w];
    }

    private static int[] Args(int n, params (int Index, int Var)[] set)
    {
        var a = Enumerable.Repeat(-1, n).ToArray();
        foreach (var (i, v) in set) a[i] = v;
        return a;
    }

    internal static byte[] Blob(Guid guid, V[] vars, uint[] code, uint[]? shutdown = null)
    {
        shutdown ??= [Halt];
        var data = new List<byte>();
        var offsets = new int[vars.Length];
        for (var i = 0; i < vars.Length; i++)
        {
            while (data.Count % 16 != 0) data.Add(0);
            offsets[i] = data.Count;
            var init = vars[i].Init ?? new byte[vars[i].Size];
            data.AddRange(init.Take(vars[i].Size));
            for (var k = init.Length; k < vars[i].Size; k++) data.Add(0);
        }
        var b = new byte[64 + 4 * code.Length + 4 * shutdown.Length + 24 * vars.Length + data.Count];
        guid.ToByteArray().CopyTo(b, 4);
        var at = 64;
        void Arr(int field, int count, int size)
        {
            BinaryPrimitives.WriteInt32LittleEndian(b.AsSpan(field), at - field);
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(field + 4), (uint)count);
            at += count * size;
        }
        var codeAt = at;
        Arr(0x18, code.Length, 4);
        var shutAt = at;
        Arr(0x20, shutdown.Length, 4);
        var varAt = at;
        Arr(0x28, vars.Length, 24);
        var dataAt = at;
        Arr(0x30, data.Count, 1);
        for (var i = 0; i < code.Length; i++) BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(codeAt + 4 * i), code[i]);
        for (var i = 0; i < shutdown.Length; i++) BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(shutAt + 4 * i), shutdown[i]);
        for (var i = 0; i < vars.Length; i++)
        {
            var e = b.AsSpan(varAt + 24 * i);
            BinaryPrimitives.WriteUInt32LittleEndian(e, 0x1000u + (uint)i);
            BinaryPrimitives.WriteUInt32LittleEndian(e[4..], vars[i].Config);
            BinaryPrimitives.WriteUInt32LittleEndian(e[8..], vars[i].Type);
            BinaryPrimitives.WriteUInt16LittleEndian(e[12..], (ushort)vars[i].Size);
            BinaryPrimitives.WriteUInt16LittleEndian(e[14..], (ushort)offsets[i]);
        }
        data.ToArray().CopyTo(b, dataAt);
        return b;
    }

    private static byte[] F(float f) => BitConverter.GetBytes(f);
    private static byte[] U(uint v) => BitConverter.GetBytes(v);
    private static byte[] T(double seconds) => BitConverter.GetBytes((long)(seconds * 1e9));

    // ---- the game data ----

    private const uint FloatT = ImpactProgramModel.FloatType, GuidT = 0xa1a1a1a1, EntityT = 0xe0e0e0e0, OpT = 0x0b0b0b0b, CatT = 0xcacacaca,
        DamageT = ImpactProgramModel.DamageSetupType, TimeT = ImpactProgramModel.TimeType, BoolT = ImpactProgramModel.BoolType;
    private const uint AttackCfg = 0xa77ac000, CategoryCfg = 0x242c6bbe, ScaleAttrCfg = 0x5333fdf6, WeaponCatCfg = 0xf6b26932, AttrCfg = 0x36f0ee47,
        ValueCfg = 0x0a0c87e7;
    private const uint StaffItem = 0x11110001, FireballItem = 0x22220001, StaffCatMod = 0xf4669dfe;
    private const uint DmBase = 0xd0000001, DmMult = 0xd0000002, DmAdder = 0xd0000003, CcBase = 0xc0000001;

    private static readonly Guid IntGuid = new("11111111-0000-0000-0000-000000000001"), AdderGuid = new("11111111-0000-0000-0000-000000000002"),
        StaffCat = new("15ab545f-a83d-4a59-b3d5-a65b0fba0614"), BurnGuid = new("11111111-0000-0000-0000-000000000003"),
        Projectile = new("22222222-0000-0000-0000-000000000001"), Explosion = new("22222222-0000-0000-0000-000000000002"),
        Zone = new("22222222-0000-0000-0000-000000000003"), Bolt = new("22222222-0000-0000-0000-000000000004"),
        CritPerk = new("33333333-0000-0000-0000-000000000001"), SkillPerk = new("33333333-0000-0000-0000-000000000002"),
        MagicCritPerk = new("33333333-0000-0000-0000-000000000003");

    private static readonly uint IntAttr = SpellAnalysis.IdOf(IntGuid.ToByteArray()), CritAdder = SpellAnalysis.IdOf(AdderGuid.ToByteArray()),
        BurnId = SpellAnalysis.IdOf(BurnGuid.ToByteArray());

    private static uint W(uint op, int arg = 0) => op << 16 | (uint)arg;

    private sealed class Data : IPreviewData
    {
        public readonly Dictionary<uint, PreviewItemData> Items = new();
        public readonly Dictionary<Guid, PreviewTemplate> Templates = new();
        public readonly Dictionary<Guid, ImpactProgramModel> Programs = new();
        public readonly Dictionary<Guid, PreviewEffectData> Perks = new();
        public readonly Dictionary<uint, PreviewBuffData> Buffs = new();
        public PreviewItemData? Item(uint id) => Items.GetValueOrDefault(id);
        public PreviewTemplate? Template(Guid guid) => Templates.GetValueOrDefault(guid);
        public ImpactProgramModel? Program(Guid guid) => Programs.GetValueOrDefault(guid);
        public PreviewEffectData? Perk(Guid guid) => Perks.GetValueOrDefault(guid);
        public PreviewBuffData? Buff(uint id) => Buffs.GetValueOrDefault(id);
        public IReadOnlyList<PreviewAttrGroup> Groups { get; } =
        [
            new(SpellAnalysis.IntAttr, [IntAttr], [[]], "Intelligence"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.DamageMod, DmBase, DmMult, DmAdder], [[W(2, 1), W(2, 2), W(8), W(2, 3), W(6)], [], [], []], "DamageMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.CritChance, CcBase, CritAdder, SpellAnalysis.CritAdderMagic, SpellAnalysis.CritDamageMod],
                [[W(2, 1), W(2, 2), W(6)], [], [], [], []], "CritChance"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.MagicDamageMod, .. SpellAnalysis.MagicPerType], Enumerable.Repeat(Array.Empty<uint>(), 8).ToArray(), "MagicDamageMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.SpellChargeMod, SpellAnalysis.SpellFireMod], [[], []], "RangedCombat"),
            new(SpellAnalysis.FloatAttr, [StaffCatMod], [[]], "WeaponCategoryDamageMod_Staff"),
        ];
        public float? PerPoint => 0.05f;
        public uint? CategoryMod(Guid category) => category == StaffCat ? StaffCatMod : null;

        public void Add(Guid g, byte[] blob) => Programs[g] = ImpactProgramModel.Decode(blob);
    }

    // the generic attribute perk (8607b130 on 27094742): getParent; applyAttributeValue(attributeRef, operation, valueStorage,
    // valueStorageSign, entity, Attribute (config 0x36f0ee47), Value (config 0x0a0c87e7)); the revert in shutdown
    private static readonly Guid AttrPerkProgram = new("8607b130-e64b-49a7-99c7-91e5c126e3ab");
    private static readonly V[] AttrPerkVars =
    [
        new(AttrCfg, GuidT, 16), new(ValueCfg, FloatT, 4), new(0, EntityT, 4), new(0, BoolT, 1), new(0, FloatT, 4), new(0, OpT, 4),
        new(0, GuidT, 16, new Guid("332b1328-ff95-42ee-b84d-f2476c99e35f").ToByteArray()),
    ];
    private static readonly int[] ApplyArgs = [6, 5, 4, 3, 2, 0, 1];

    private static byte[] AttrPerkBlob() => Blob(AttrPerkProgram, AttrPerkVars,
        [.. Call(ImpactProgramModel.GetParent, 2), .. Call(ImpactProgramModel.ApplyChange, ApplyArgs), Halt],
        [.. Call(ImpactProgramModel.RevertChange, ApplyArgs), Halt]);

    private static Dictionary<uint, byte[]?> Cfg(params (uint Id, byte[]? Value)[] c) => c.ToDictionary(x => x.Id, x => x.Value);

    // the explosion's applyDamage (damage v0, attackMod v1, category v2, scale attribute v3, weapon category v4) and its burn
    private static readonly V[] HitVars =
    [
        new(0, DamageT, 52), new(AttackCfg, FloatT, 4, F(1f)), new(CategoryCfg, CatT, 4, U(0x10)), new(ScaleAttrCfg, GuidT, 16), new(WeaponCatCfg, GuidT, 16),
        new(0, GuidT, 16, BurnGuid.ToByteArray()), new(0, EntityT, 4), new(0, TimeT, 8, T(12)),
    ];
    private static uint[] HitCall(int attack = 1) => Call(ImpactProgramModel.ApplyDamage, Args(25, (6, attack), (11, 3), (14, 0), (15, 2), (16, 4)));
    private static uint[] BurnCall() => Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 6), (4, 7)));

    private static Data Game()
    {
        var d = new Data();
        // Fireball: a projectile that spawns its explosion once, then destroys itself
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Explosion.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), DSelf, Rvm]));
        d.Add(Explosion, Blob(Explosion, HitVars, [.. HitCall(), .. BurnCall(), DSelf, Rvm]));
        d.Templates[Projectile] = new PreviewTemplate(Projectile, "Fireball_Projectile", Projectile, 3_000_000_000, Cfg());
        d.Templates[Explosion] = new PreviewTemplate(Explosion, "Fireball_Explosion", Explosion, null, Cfg());
        d.Items[FireballItem] = new PreviewItemData(FireballItem, Projectile, Guid.Empty,
            Cfg((ScaleAttrCfg, IntGuid.ToByteArray()), (CategoryCfg, U(0x24)), (SpellAnalysis.ChargeTimeConfig, F(2.5f)), (SpellAnalysis.FireTimeConfig, F(1f))),
            [Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty], 1, 0) { AmmoType = 2 };
        d.Items[StaffItem] = new PreviewItemData(StaffItem, Guid.Empty, Guid.Empty,
            Cfg((WeaponCatCfg, StaffCat.ToByteArray()), (SpellAnalysis.ChargeTimeConfig, F(0f)), (SpellAnalysis.FireTimeConfig, F(0f))),
            [CritPerk, SkillPerk, Guid.Empty, Guid.Empty, Guid.Empty], 0, 0) { AmmoType = 2 };
        d.Add(AttrPerkProgram, AttrPerkBlob());
        d.Perks[CritPerk] = new PreviewEffectData("game:perk_critchance", "Critical Chance", DisplayNameSource.Catalog, PreviewEffectKind.Perk, AttrPerkProgram,
            Cfg((AttrCfg, AdderGuid.ToByteArray()), (ValueCfg, F(0.1f))));
        d.Perks[MagicCritPerk] = new PreviewEffectData("game:perk_magiccrit", "Magic Critical Chance", DisplayNameSource.Catalog, PreviewEffectKind.Perk, AttrPerkProgram,
            Cfg((AttrCfg, AdderGuid.ToByteArray()), (ValueCfg, F(0.05f))));
        var skill = new Guid("44444444-0000-0000-0000-000000000001");
        d.Add(skill, Blob(skill, [new(0xb4b12090, 0x5c5c5c5c, 4), new(0, 0x5c5c5c5c, 4)], [.. Call(ImpactProgramModel.AddSkillLevel, 0, 1), Halt]));
        d.Perks[SkillPerk] = new PreviewEffectData("game:perk_manacurrents", "Mana Currents", DisplayNameSource.Catalog, PreviewEffectKind.Perk, skill, Cfg());
        d.Buffs[BurnId] = new PreviewBuffData(BurnId, 9_000_000_000, "Burning", DisplayNameSource.Catalog);
        return d;
    }

    // the caster with staff A held (its critical perk running: it added 0.1 to CritChance_Adder) and Fireball equipped
    private static Dictionary<uint, int> Live() => new()
    {
        [IntAttr] = 20,
        [SpellAnalysis.DamageMod] = Bits(1f), [DmBase] = Bits(1f), [DmMult] = Bits(1f), [DmAdder] = Bits(0f),
        [SpellAnalysis.CritChance] = Bits(0.05f + 0.1f), [CcBase] = Bits(0.05f), [CritAdder] = Bits(0.1f), [SpellAnalysis.CritAdderMagic] = Bits(0.05f),
        [SpellAnalysis.CritDamageMod] = Bits(1.5f), [SpellAnalysis.MagicDamageMod] = Bits(1.1f),
        [SpellAnalysis.SpellChargeMod] = Bits(0.8f), [SpellAnalysis.SpellFireMod] = Bits(1f), [StaffCatMod] = Bits(1.25f),
    };

    private static int Bits(float f) => BitConverter.SingleToInt32Bits(f);

    private static PreviewCaster Caster(Dictionary<uint, int> live, bool heldChanges, bool spellEquipped = true, params PreviewRunning[] off) =>
        new((_, id) => live.TryGetValue(id, out var b) ? b : SpellAnalysis.MagicPerType.Contains(id) ? Bits(1f) : null, off, [], heldChanges, spellEquipped);

    // staff A's running critical perk: its instance's variables in program order (storage 0.1, added)
    private static PreviewRunning RunningCritPerk(Data d) => new(d.Perks[CritPerk] with { Name = "Critical Chance (held staff)" },
        [AdderGuid.ToByteArray(), F(0.1f), U(77), [1], F(0.1f), U(0), new byte[16]]);

    private static readonly ItemInstanceRef StaffA = new(new EntityRef(new EntityId(5101), IdentitySources.Stamp(EntitySourceOrder.Items, 7)), new ItemId(StaffItem)),
        StaffB = new(new EntityRef(new EntityId(5102), IdentitySources.Stamp(EntitySourceOrder.Items, 8)), new ItemId(StaffItem));

    private static SpellPreviewInput Input(Data d, ItemInstanceRef staff, int unlocked, PreviewCaster? caster) => new(
        new EntityId(1), 0xFEEDul, staff, "Apprentice Staff", DisplayNameSource.Catalog, 12, unlocked, ItemId.None,
        new PreviewItemDamage(14, new Dictionary<GearDamageKind, double>()),
        new ItemId(FireballItem), "Fireball I", DisplayNameSource.Catalog, 10, new PreviewItemDamage(94, new Dictionary<GearDamageKind, double> { [GearDamageKind.Fire] = 1 }),
        [], SpellTargetProfile.Neutral, 2, 0, 0)
    {
        Data = d, Caster = caster,
    };

    // ---- the game's arithmetic ----

    [Fact]
    public void TheHitFollowsTheGamesStepsAndRounding()
    {
        var raw = new float[PreviewMath.Kinds];
        raw[3] = 108f;
        Span<float> perType = [1f, 1f, 1f, 1f, 1f, 1f, 1f];
        // 108 x 2 (20 Intelligence at 0.05) x 1.25 (the staff category) = 270; magic 1.1: + 0.1 x 270 = 297; crit 1.5: + 0.5 x 270
        var (hit, crit) = PreviewMath.Hit(raw, PreviewMath.StatScale(20, 0.05f), 1.25f, null, 1f, true, 1.1f, perType, 1.5f);
        Assert.Equal(297, hit);
        Assert.Equal(432, crit);
        // the sum rounds half away from zero: 100.5 is 101
        raw[3] = 100.5f;
        Assert.Equal(101, PreviewMath.Hit(raw, null, null, null, 1f, false, 1f, perType, 1f).Hit);
    }

    [Fact]
    public void TheFormulaInterpreterAndTheCastTimeMatchTheGame()
    {
        // Clamp(Base x Mult + Adder, 0, Max): Load 1, Load 2, Multiply, Load 3, Add, Load0, Load 4, Clamp
        uint[] calc = [W(2, 1), W(2, 2), W(8), W(2, 3), W(6), W(1), W(2, 4), W(12)];
        Assert.Equal(0.5f, PreviewMath.Run(calc, [0f, 0.25f, 2f, 0.25f, 0.5f]));
        Assert.Equal(0.75f, PreviewMath.Run(calc, [0f, 0.25f, 2f, 0.25f, 1f]));
        Assert.Null(PreviewMath.Run([W(5, 0xffff), 0], [0f]));  // Push: not one Kiln runs
        // the larger time, through float seconds times the attribute: 2.5 s x 0.8 = 2 s
        Assert.Equal(2_000_000_000L, PreviewMath.CastTime(0, 2_500_000_000, 0.8f));
        Assert.Equal(2_500_000_000L, PreviewMath.CastTime(2_500_000_000, 1_000_000_000, 1f));
    }

    // ---- the program reader and the shape ----

    [Fact]
    public void AProgramIsReadBackWithItsCallsAndStartValues()
    {
        var p = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. HitCall(), .. BurnCall(), DSelf, Rvm]));
        var hit = Assert.Single(p.Calls, c => c.Native == ImpactProgramModel.ApplyDamage);
        Assert.Equal(25, hit.Args.Length);
        Assert.Equal(0, hit.Args[14]);
        Assert.Equal(-1, hit.Args[20]);
        Assert.Equal(0, p.FirstDamageVar);
        Assert.Equal(Rerun.None, p.Reruns(hit, Cfg()));
        // a bound config wins over the initial data
        Assert.Equal(F(1.5f), p.Start(1, Cfg((AttackCfg, F(1.5f)))));
        Assert.Equal(F(1f), p.Start(1, Cfg()));
        Assert.Equal((1f, 1f, false), p.FloatRange(1, Cfg()));
    }

    [Fact]
    public void ARandomBoltGivesTheRangeOfItsAttackModifier()
    {
        // attackMod = 1 + random x 0.2 (vars 8..12: out, op, a, b; random)
        V[] vars = [.. HitVars, new(0, FloatT, 4), new(0, OpT, 4, U(0)), new(0, FloatT, 4, F(1f)), new(0, FloatT, 4), new(0, OpT, 4, U(2)),
            new(0, FloatT, 4), new(0, FloatT, 4, F(0.2f))];
        uint[] code = [.. Call(ImpactProgramModel.RandomValue, 13), .. Call(ImpactProgramModel.MulValues, 11, 12, 13, 14),
            .. Call(ImpactProgramModel.AddValues, 8, 9, 10, 11), .. HitCall(8), DSelf, Rvm];
        var p = ImpactProgramModel.Decode(Blob(Bolt, vars, code));
        Assert.Equal((1f, 1.2f, true), p.FloatRange(8, Cfg()));

        var d = Game();
        d.Programs[Bolt] = p;
        d.Templates[Bolt] = new PreviewTemplate(Bolt, "Fire_Bolt", Bolt, null, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Bolt };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.True(r.HitMax.Value > r.Hit.Value);
        Assert.True(r.CritDamageMax.Value > r.CritDamage.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        Assert.Contains("random", r.ExpectedDamagePerCycle.Why);
    }

    [Fact]
    public void ARandomFactorWithoutSpreadIsNoRandomFactor()
    {
        // Fire Bolt's attackMod is AttackMod x (random x AttackVariation + 1) with AttackVariation 0: the same value for every
        // random number, so the hit has no range and its expected damage is a number
        V[] vars = [.. HitVars, new(0, FloatT, 4), new(0, OpT, 4, U(0)), new(0, FloatT, 4, F(1f)), new(0, FloatT, 4), new(0, OpT, 4, U(2)),
            new(0, FloatT, 4), new(0, FloatT, 4, F(0f))];
        uint[] code = [.. Call(ImpactProgramModel.RandomValue, 13), .. Call(ImpactProgramModel.MulValues, 11, 12, 13, 14),
            .. Call(ImpactProgramModel.AddValues, 8, 9, 10, 11), .. HitCall(8), DSelf, Rvm];
        var d = Game();
        d.Add(Bolt, Blob(Bolt, vars, code));
        d.Templates[Bolt] = new PreviewTemplate(Bolt, "Fire_Bolt", Bolt, null, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Bolt };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(r.Hit.Value, r.HitMax.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void AZoneThatCanHitAgainIsAGapWithItsLifetimeAndTimer()
    {
        var d = Game();
        SpellCombatPreview Zoned(byte ignore)
        {
            // vars 8: the re-hit timer (1 s), 9: ignoreConsecutiveHits
            V[] vars = [.. HitVars, new(0, TimeT, 8, T(1)), new(0, BoolT, 1, [ignore])];
            d.Add(Zone, Blob(Zone, vars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
                .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
            d.Templates[Zone] = new PreviewTemplate(Zone, "Ice_Blizzard_Zone", Zone, 12_000_000_000, Cfg());
            d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Zone };
            return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        }
        var r = Zoned(1);
        Assert.Equal(297.0, r.Hit.Value);  // one hit is known
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("zone", r.HitsPerCast.Why);
        Assert.Contains("every 1 s", r.HitsPerCast.Why);
        Assert.Contains("12 s", r.HitsPerCast.Why);
        // the zone's hit set forgets a hit once a timer old (IgnoreConsecutiveHits on), so a target takes at most lifetime / timer + 1 hits
        Assert.Contains("at most 13 hits", r.HitsPerCast.Why);
        Assert.Contains("step length", r.HitsPerCast.Why);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        // a hit that does not ignore consecutive hits can land every step: the timer bounds nothing
        var every = Zoned(0);
        Assert.DoesNotContain("at most", every.HitsPerCast.Why);
        Assert.Contains("not decoded", every.HitsPerCast.Why);
    }

    [Fact]
    public void AChannelledSpellNamesItsLoopAsTheGap()
    {
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Guid.Empty, ImpactEvents = 2 };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.Hit.Value);
        Assert.Contains("channelled", r.DamagePerSecond.Why);
        Assert.Contains("channelled", r.Hit.Why);
    }

    // ---- the whole preview ----

    [Fact]
    public void FireballOnTheHeldStaffGivesEveryNumber()
    {
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(108.0, r.BaseHitDamage.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(297.0, r.HitMax.Value);
        Assert.Equal(432.0, r.CritDamage.Value);
        Assert.Equal(1.5, r.CritFactor.Value);
        var p = (double)(0.05f + 0.1f + 0.05f);
        Assert.Equal(p, r.CritProbability.Value!.Value, 6);
        Assert.Equal(1.0, r.HitsPerCast.Value);
        Assert.Equal((1 - p) * 297 + p * 432, r.ExpectedDamagePerCycle.Value!.Value, 6);
        Assert.Equal(2.0, r.ChargeTime.Value);
        Assert.Equal(1.0, r.FireTime.Value);
        Assert.Null(r.CastInterval.Value);
        Assert.Null(r.DamagePerSecond.Value);
        var burn = Assert.Single(r.Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, burn.Kind);
        Assert.Equal($"game:buff_{BurnId:x8}", burn.Id);
        Assert.Equal("Burning", burn.DisplayName);
        Assert.Equal(12.0, burn.Duration.Value);
        Assert.Equal(PreviewGap.NotApplicable, burn.TickInterval.Gap);
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.CasterAttributes && e.Included);
    }

    [Fact]
    public void ABToAGivesEachStaffItsOwnNumbers()
    {
        var d = Game();
        var live = Live();
        // A held: its critical perk runs (CritChance 0.15); B has no perk unlocked: the swap takes A's 0.1 off
        var a = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(live, false)));
        var b = CombatPreview.Evaluate(Input(d, StaffB, 0, Caster(live, true, true, RunningCritPerk(d))));
        var again = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(live, false)));
        Assert.Equal((double)(0.05f + 0.1f + 0.05f), a.CritProbability.Value!.Value, 6);
        Assert.Equal((double)(0.05f + 0.05f), b.CritProbability.Value!.Value, 6);
        Assert.Equal(a.CritProbability, again.CritProbability);
        Assert.Equal(a.ExpectedDamagePerCycle, again.ExpectedDamagePerCycle);
        Assert.NotEqual(a.ExpectedDamagePerCycle, b.ExpectedDamagePerCycle);
        // B with the same perk unlocked: A's perk off, B's on, in either order the same bits as A
        var b1 = CombatPreview.Evaluate(Input(d, StaffB, 1, Caster(live, true, true, RunningCritPerk(d))));
        Assert.Equal(a.CritProbability, b1.CritProbability);
        Assert.Contains(b1.Effects, e => e.Id == "game:perk_critchance" && e.Included);
    }

    [Fact]
    public void APerkKilnCannotEvaluateIsAGapThatNamesIt()
    {
        var d = Game();
        // B with two perks unlocked: the second raises a skill's level
        var r = CombatPreview.Evaluate(Input(d, StaffB, 2, Caster(Live(), true, true, RunningCritPerk(d))));
        Assert.Null(r.Hit.Value);
        Assert.Equal(PreviewGap.NotMapped, r.Hit.Gap);
        Assert.Contains("Mana Currents", r.Hit.Why);
        Assert.Contains("Mana Currents", r.CritProbability.Why);
        Assert.Contains(r.Effects, e => e.Id == "game:perk_manacurrents" && !e.Included);
        Assert.Equal(108.0, r.BaseHitDamage.Value);  // the damage config does not depend on it
    }

    [Fact]
    public void AnUnequippedSpellsAttributePerkIsAGapThatNamesIt()
    {
        var d = Game();
        // a perk of the spell that changes an attribute of the critical chance's group: which perks of a spell that is not
        // equipped are unlocked is not known, so the numbers that read that group are gaps naming it
        d.Items[FireballItem] = d.Items[FireballItem] with { Perks = [MagicCritPerk, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty] };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false, spellEquipped: false)));
        Assert.Null(r.CritProbability.Value);
        Assert.Contains("Magic Critical Chance", r.CritProbability.Why);
        Assert.Contains("Magic Critical Chance", r.CritDamage.Why);
        Assert.Equal(297.0, r.Hit.Value);  // the hit does not read that group
        Assert.Contains(r.Effects, e => e.Id == "game:perk_magiccrit" && !e.Included);
        // equipped, it runs now: in the caster's attributes as they are
        var equipped = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.NotNull(equipped.CritProbability.Value);
    }

    [Fact]
    public void TheCastTimesAreGapsWhenTheBuildOrTheItemsSaySo()
    {
        var d = Game();
        d.Items[StaffItem] = d.Items[StaffItem] with { Configs = Cfg((WeaponCatCfg, StaffCat.ToByteArray()), (SpellAnalysis.WandConfig, F(1f))) };
        var wand = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Contains("wand", wand.ChargeTime.Why);
        var noCode = CombatPreview.Evaluate(Input(Game(), StaffA, 1, Caster(Live(), false)) with { CastCodeWhy = "not verified (capability combat.preview_cast)", HitCodeWhy = "not verified (capability combat.preview_hit)" });
        Assert.Contains("combat.preview_cast", noCode.ChargeTime.Why);
        Assert.Contains("combat.preview_hit", noCode.Hit.Why);
        Assert.Contains("combat.preview_hit", noCode.CritProbability.Why);
    }

    [Fact]
    public void TheAttributeSwapNeedsEveryOrderToAgree()
    {
        PreviewAttrGroup g = new(SpellAnalysis.FloatAttr, [0xa0, 0xa1], [[], []], "Test");
        Func<string, uint, int?> read = (_, id) => id == 0xa0 ? Bits(1f) : Bits(0f);
        // add 0.5 and multiply by 2: (1 + 0.5) x 2 is not 1 x 2 + 0.5
        var mixed = new PreviewAttrs([g], read, [new("Plus", 0xa0, false, 0, 0.5f, false), new("Twice", 0xa0, false, 2, 2f, false)]);
        Assert.Null(mixed.Float(0xa0).Value);
        Assert.Contains("order", mixed.Float(0xa0).Why);
        // take 0.25 off and add 0.5: any order gives 1.25
        var adds = new PreviewAttrs([g], read, [new("Off", 0xa0, true, 0, 0.25f, true), new("On", 0xa0, false, 0, 0.5f, false)]);
        Assert.Equal(1.25f, adds.Float(0xa0).Value);
        // a group a blocked attribute is in is a gap with its reason
        var blocked = new PreviewAttrs([g], read, [], new Dictionary<uint, string> { [0xa1] = "Perk X changes it" });
        Assert.Equal("Perk X changes it", blocked.Float(0xa0).Why);
    }

    [Fact]
    public void TheClassifierReadsTheGenericPerkBothWays()
    {
        var d = Game();
        var p = d.Programs[AttrPerkProgram];
        var on = SpellAnalysis.Classify(d.Perks[CritPerk], p, null, id => id == CritAdder);
        Assert.Equal(PreviewEffectRole.Attributes, on.Role);
        var op = Assert.Single(on.Ops);
        Assert.Equal((CritAdder, false, 0, 0.1f), (op.Attribute, op.Revert, op.Op, op.Value));
        var off = SpellAnalysis.Classify(d.Perks[CritPerk], p, RunningCritPerk(d).Vars, id => id == CritAdder);
        var rev = Assert.Single(off.Ops);
        Assert.Equal((CritAdder, true, 0.1f, true), (rev.Attribute, rev.Revert, rev.Value, rev.Added));
        // an attribute the preview does not read changes nothing
        Assert.Equal(PreviewEffectRole.None, SpellAnalysis.Classify(d.Perks[CritPerk], p, null, _ => false).Role);
    }

    // ---- review-166: inputs that would have shown a number the game does not compute ----

    private const uint CreateDamageSetup = 0x947a6bd5, FetchAttribute = 0xdb35d7c9, HasWeaponCategory = 0x42c15437, ForEachHitEvent = 0x9f34f4ea;

    [Fact]
    public void AHealingShareMakesTheHitAGap()
    {
        // applyDamage drops every kind of damage of a hit whose damage config has healing: a fire spell with a healing share heals
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            SpellDamage = new PreviewItemDamage(94, new Dictionary<GearDamageKind, double> { [GearDamageKind.Fire] = 1, [GearDamageKind.Healing] = 0.5 }),
        });
        Assert.Null(r.Hit.Value);
        Assert.Contains("healing", r.Hit.Why);
        Assert.Null(r.CritDamage.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void WholeNumberKindsExcludeTerrainAndKeepExplosionUnscaled()
    {
        // kiln#209: wood/stone/metal have 0 susceptibility on creatures (excluded from creature hits) while explosion
        // enters Sum unscaled (1.0 susceptibility on neutral creature); BaseHitDamage still sums only the scaled HitKinds
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            StaffDamage = new PreviewItemDamage(14, new Dictionary<GearDamageKind, double> { [GearDamageKind.Explosion] = 20 }),
        });
        Assert.Equal(108.0, r.BaseHitDamage.Value);
        Assert.Equal(317.0, r.Hit.Value);
        Assert.Equal(452.0, r.CritDamage.Value);
    }

    [Fact]
    public void AVariableTheProgramWritesIsNotAStartValue()
    {
        // createDamageSetup into the first DamageSetup variable: the hit takes the program's damage, not the items'
        var d = Game();
        d.Add(Explosion, Blob(Explosion, HitVars, [.. Call(CreateDamageSetup, Args(14, (0, 0))), .. HitCall(), .. BurnCall(), DSelf, Rvm]));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.Hit.Value);
        Assert.Contains("changes the damage", r.Hit.Why);
        // an attack modifier fetchAttribute writes
        var fetched = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. Call(FetchAttribute, 1, -1, 6), .. HitCall(), DSelf, Rvm]));
        Assert.Null(fetched.Start(1, Cfg()));
        Assert.Null(fetched.FloatRange(1, Cfg()));
        Assert.NotNull(fetched.Start(3, Cfg()));
        // a COPY's destination (found by name), and a variable a native Kiln does not know takes
        V[] vars = [.. HitVars, new(0, FloatT, 4, F(2f))];
        var copied = ImpactProgramModel.Decode(Blob(Explosion, vars, [16, 0x1008, 0x1001, .. HitCall(), DSelf, Rvm]));
        Assert.Null(copied.Start(1, Cfg()));
        var unknown = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. Call(0xdeadbeef, 4), .. HitCall(), DSelf, Rvm]));
        Assert.Null(unknown.Start(4, Cfg()));
        Assert.NotNull(unknown.Start(3, Cfg()));
        // a frame opcode (LOAD): the control flow is not followed
        var framed = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. HitCall(), DSelf, Rvm, 21, 0]));
        Assert.True(framed.HasBranches);
        Assert.Null(framed.Reruns(framed.Calls.First(c => c.Native == ImpactProgramModel.ApplyDamage), Cfg()));
    }

    [Fact]
    public void AVisceralHitIsAGap()
    {
        var d = Game();
        SpellCombatPreview With(uint type)
        {
            V[] vars = [.. HitVars, new(0, OpT, 4, U(type))];
            d.Add(Explosion, Blob(Explosion, vars, [.. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (22, 8))), DSelf, Rvm]));
            return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        }
        var visceral = With(1);
        Assert.Null(visceral.Hit.Value);
        Assert.Contains("visceral", visceral.Hit.Why);
        Assert.Equal(297.0, With(0).Hit.Value);  // None: no step
    }

    [Fact]
    public void AStayingEffectThatChecksTheHeldWeaponIsAGapWhenTheWeaponChanges()
    {
        // a talent that adds to the critical chance behind a held-weapon check: what it does with the previewed staff is not
        // known, so the numbers that read the caster's attributes are gaps naming it
        var d = Game();
        var g = new Guid("55555555-0000-0000-0000-000000000001");
        V[] vars = [.. AttrPerkVars, new(0, BoolT, 1), new(0, GuidT, 16, StaffCat.ToByteArray())];
        uint[] head = [.. Call(HasWeaponCategory, 7, 8)[..^1], 10];  // BRF over the change
        uint[] body = [.. Call(ImpactProgramModel.GetParent, 2), .. Call(ImpactProgramModel.ApplyChange, ApplyArgs)];
        d.Add(g, Blob(g, vars, [.. head, (uint)(head.Length + 1 + body.Length), .. body, Halt]));
        var talent = new PreviewEffectData("game:talent_staffcrit", "Staff Focus", DisplayNameSource.Catalog, PreviewEffectKind.Talent, g,
            Cfg((AttrCfg, AdderGuid.ToByteArray()), (ValueCfg, F(0.1f))));
        var b = CombatPreview.Evaluate(Input(d, StaffB, 1, Caster(Live(), true, true, RunningCritPerk(d)) with { Standing = [talent] }));
        Assert.Null(b.CritProbability.Value);
        Assert.Contains("Staff Focus", b.CritProbability.Why);
        Assert.Contains(b.Effects, e => e.Id == "game:talent_staffcrit" && !e.Included);
        // the held staff stays: the talent is in the caster's attributes as they are
        Assert.NotNull(CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false) with { Standing = [talent] })).CritProbability.Value);
    }

    [Fact]
    public void ARunningChangeWithoutItsStorageIsAGapNotAnError()
    {
        // applyAttributeValue with its stored amount and sign unconnected: the running instance's change cannot be read back
        var d = Game();
        var g = new Guid("55555555-0000-0000-0000-000000000003");
        d.Add(g, Blob(g, AttrPerkVars, [.. Call(ImpactProgramModel.GetParent, 2), .. Call(ImpactProgramModel.ApplyChange, 6, 5, -1, -1, 2, 0, 1), Halt]));
        var c = SpellAnalysis.Classify(d.Perks[CritPerk], d.Programs[g], RunningCritPerk(d).Vars, id => id == CritAdder);
        Assert.Equal(PreviewEffectRole.Unknown, c.Role);
    }

    [Fact]
    public void OtherEntitiesOrImpactsOfTheCastMakeTheHitsPerCastAGap()
    {
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { ImpactEvents = 1 };
        var impact = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, impact.Hit.Value);
        Assert.Null(impact.HitsPerCast.Value);
        Assert.Null(impact.ExpectedDamagePerCycle.Value);
        d.Items[FireballItem] = d.Items[FireballItem] with { ImpactEvents = 0, OtherSpawns = 2 };
        var spawns = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(spawns.HitsPerCast.Value);
        Assert.Contains("other", spawns.HitsPerCast.Why);
    }

    [Fact]
    public void SeveralSpawnsOfOneCastBoundTheHitsOnOneTarget()
    {
        // Meteor: ten explosions, each its own impact (a hit set of its own) that lands at most one hit on a target
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { SpawnEvents = 10 };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("at most 10", r.HitsPerCast.Why);
    }

    [Fact]
    public void ASpawnThatIsNotExactlyOneMakesTheHitsPerCastAGap()
    {
        // a SpawnEntityEvent of the spell's entity with a count range, a chance under 1 or a skill or tag condition: how many entities
        // one cast spawns is not one for sure (review-166-m2)
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { SpawnsVary = 1 };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("chance", r.HitsPerCast.Why);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void AProcOfTheWornGearMakesTheExpectedDamageAGap()
    {
        var d = Game();
        var g = new Guid("55555555-0000-0000-0000-000000000002");
        d.Add(g, Blob(g, [new(0, EntityT, 4)], [.. Call(ForEachHitEvent, Args(25)), .. Call(ImpactProgramModel.ApplyDamage, Args(25)), Halt]));
        var ring = new PreviewRunning(new PreviewEffectData("0x77", "Venom Ring", DisplayNameSource.Derived, PreviewEffectKind.CasterAttributes, g, Cfg()), [new byte[4]]);
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false) with { Worn = [ring] }));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        Assert.Contains("Venom Ring", r.ExpectedDamagePerCycle.Why);
    }

    // ---- M2: the control flow of the real programs (out/spell-preview-166-m2/RE.md) ----

    private const uint GLoad = 22, LTime = 25, IAdd = 1, ILeq = 7, Dup = 17, BrT = 9, BrF = 10;
    private const uint ForEachCollision = 0xd0a532b0, HasFaction = 0x695e7565;

    /// <summary>A program's code with labels (a branch's operand is the word index of its label).</summary>
    private sealed class Asm
    {
        private readonly List<uint> _w = [];
        private readonly Dictionary<string, int> _at = new();
        private readonly List<(int Slot, string Label)> _fix = [];
        public Asm Raw(params uint[] w) { _w.AddRange(w); return this; }
        public Asm Label(string l) { _at[l] = _w.Count; return this; }
        public Asm Jump(uint op, string l) { _w.Add(op); _fix.Add((_w.Count, l)); _w.Add(0); return this; }
        public Asm Call(uint native, params int[] args) => Raw(SpellPreviewTests.Call(native, args));
        /// <summary>A call whose result is branched on (the ECALL's result stays on the stack).</summary>
        public Asm CallKeep(uint native, params int[] args) => Raw(SpellPreviewTests.Call(native, args)[..^1]);
        public Asm GLoadVar(int v) => Raw(GLoad, 0xffff0000u | (uint)v);
        /// <summary>The game's wait loop (80a2448f): gload t; ltime; iadd; L: dup; ltime; ileq; brt done; rvm; br L; done: pop.</summary>
        public Asm Wait(int timeVar, string id) => GLoadVar(timeVar).Raw(LTime, IAdd).Label("w" + id).Raw(Dup, LTime, ILeq).Jump(BrT, "d" + id).Raw(Rvm)
            .Jump(Br, "w" + id).Label("d" + id).Raw(Pop);
        public uint[] Done()
        {
            foreach (var (slot, label) in _fix) _w[slot] = (uint)_at[label];
            return [.. _w];
        }
    }

    // 80a2448f's shape: a wait, then one pass over the collision stream (applyDamage per event, a buff by DebuffCanBeBlocked and
    // wasBlocked), a wait, the spawn, DSELF. vars: HitVars (0-7), wasBlocked 8, WaitTime 9, PostWaitTime 10, DebuffCanBeBlocked 11
    // (config 0x6489a096), the collision's entity 12 and root 13
    private static readonly V[] ExplosionVars =
    [
        .. HitVars, new(0, BoolT, 1), new(0, TimeT, 8, T(0)), new(0, TimeT, 8, T(0.15)), new(0x6489a096, BoolT, 1), new(0, EntityT, 4), new(0, EntityT, 4),
    ];

    private static byte[] ExplosionBlob(bool damageToBuff = true) => Blob(Explosion, ExplosionVars, new Asm()
        .Wait(9, "a")
        .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 12), (1, 13))).Jump(BrT, "body")
        .Wait(10, "b").Raw(DSelf, Halt)
        .Label("body").CallKeep(ImpactProgramModel.ApplyDamage, Args(25, (0, 8), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(BrT, "hit")
        .Label("back").Jump(Br, "loop")
        .Label("hit").GLoadVar(11).Jump(BrT, "blockable").Jump(Br, "plain")
        .Label("blockable").GLoadVar(8).Jump(BrF, "notBlocked").Jump(Br, "back")
        .Label("notBlocked").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (2, damageToBuff ? 0 : -1), (4, 7))).Jump(Br, "back")
        .Label("plain").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (4, 7))).Jump(Br, "back")
        .Done());

    private static SpellCombatPreview ExplosionPreview(Action<Data>? setup = null)
    {
        var d = Game();
        d.Add(Explosion, ExplosionBlob());
        setup?.Invoke(d);
        return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
    }

    [Fact]
    public void TheRealExplosionsCollisionLoopHitsOneTargetOnceNotAZone()
    {
        // one pass over the collisions with no RVM between a call and the loop back: every call of a step lands in one step, and the
        // game keeps one hit per target and impact in a step (HitConclusion), so a cast lands one hit; not "a zone"
        var r = ExplosionPreview();
        Assert.Equal(1.0, r.HitsPerCast.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    private static SpellCombatPreview FactionSites(int attackModOfTheSecond)
    {
        // Lightburst (d9021d36): hasFaction on the hit root picks the site; a target may or may not be in the mask, so both sites can
        // run for it, and what they hit with decides whether they are one hit
        const uint Fogger = 0xf00d;
        V[] vars = [.. HitVars, new(0, 0xfa17fa17, 4, U(Fogger)), new(0, EntityT, 4), new(0, EntityT, 4), new(AttackCfg, FloatT, 4, F(2f))];
        var code = new Asm()
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 9), (1, 10))).Jump(BrT, "body").Raw(Halt)
            .Label("body").CallKeep(0x695e7565, 8, 10, -1).Jump(BrT, "fog").Jump(Br, "plain")
            .Label("fog").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 9), (2, 9), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop")
            .Label("plain").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 9), (2, 10), (6, attackModOfTheSecond), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop")
            .Done();
        var d = Game();
        d.Add(Explosion, Blob(Explosion, vars, code));
        return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
    }

    [Fact]
    public void DamageSitesThatOnlyDifferInWhereTheyHitAreOneHit()
    {
        // the two sites name another target variable (the collider, its root) and nothing else: whichever runs, a cast lands the
        // same one hit on a target (the game keeps one hit per target and impact in a step)
        var r = FactionSites(1);
        Assert.Equal(1.0, r.HitsPerCast.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void DamageSitesThatDifferInTheirHitAreSeveral()
    {
        // the second site hits with another attack modifier (a variable of its own): which runs decides the number
        var r = FactionSites(11);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("2 damage sites", r.HitsPerCast.Why);
        Assert.Null(r.Hit.Value);
    }

    [Fact]
    public void ACallRunsAgainInTheSameStepOrALaterOne()
    {
        var cfg = Cfg();
        var hit = (ImpactProgramModel p) => p.Calls.First(c => c.Native == ImpactProgramModel.ApplyDamage);
        // a pass over the collisions, then the end (80a2448f): the loop repeats the call, but never across an RVM
        var explosion = ImpactProgramModel.Decode(ExplosionBlob());
        Assert.Equal(Rerun.SameStep, explosion.Reruns(hit(explosion), cfg));
        // a zone (62b4d50e): the same pass, then an RVM and the next step's pass
        V[] vars = [.. HitVars, new(0, EntityT, 4)];
        var zone = ImpactProgramModel.Decode(Blob(Zone, vars, new Asm()
            .Label("top").Label("loop").CallKeep(ForEachCollision, Args(11, (0, 8))).Jump(BrT, "body").Raw(Rvm).Jump(Br, "top")
            .Label("body").CallKeep(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(BrT, "hit")
            .Label("back").Jump(Br, "loop").Label("hit").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 8), (4, 7))).Jump(Br, "back").Done()));
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, zone.Reruns(hit(zone), cfg));
        // after a DSELF an RVM ends the path: a loop that destroys itself before it yields does not come back
        var dead = ImpactProgramModel.Decode(Blob(Explosion, HitVars,
            new Asm().Label("top").Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Raw(DSelf, Rvm).Jump(Br, "top").Done()));
        Assert.Equal(Rerun.None, dead.Reruns(hit(dead), cfg));
        // without the DSELF the same loop comes back a step later
        var alive = ImpactProgramModel.Decode(Blob(Explosion, HitVars,
            new Asm().Label("top").Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Raw(Rvm).Jump(Br, "top").Done()));
        Assert.Equal(Rerun.LaterStep, alive.Reruns(hit(alive), cfg));
    }

    [Fact]
    public void DamageSitesOfTwoEntitiesAreTwoHitsNotOne()
    {
        // each spawned entity is an impact of its own, and the game keeps one hit per target AND impact in a step: two explosions
        // with the same program land two hits, so their sites are not one hit (review-166-m2)
        var second = new Guid("22222222-0000-0000-0000-000000000005");
        var d = Game();
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Explosion.ToByteArray()), new(0, GuidT, 16, second.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), .. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 2))), DSelf, Rvm]));
        d.Templates[second] = new PreviewTemplate(second, "Fireball_Explosion_Echo", Explosion, null, Cfg());
        var two = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(two.HitsPerCast.Value);
        Assert.Contains("2 damage sites", two.HitsPerCast.Why);
        Assert.Null(two.ExpectedDamagePerCycle.Value);
        // the same template spawned twice: two entities as well
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Explosion.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), .. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), DSelf, Rvm]));
        var twice = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(twice.HitsPerCast.Value);
        Assert.Contains("2 damage sites", twice.HitsPerCast.Why);
    }

    [Fact]
    public void AZoneSpawnedByAnotherEntityKeepsItsOwnTimer()
    {
        // the projectile clears no hits; the zone it spawns forgets its hits every second: the zone's timer bounds the zone's hits
        var d = Game();
        V[] vars = [.. HitVars, new(0, TimeT, 8, T(1)), new(0, BoolT, 1, [1])];
        d.Add(Zone, Blob(Zone, vars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
            .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
        d.Templates[Zone] = new PreviewTemplate(Zone, "Ice_Blizzard_Zone", Zone, 12_000_000_000, Cfg());
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Zone.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), DSelf, Rvm]));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("every 1 s", r.HitsPerCast.Why);
        Assert.Contains("at most 13 hits", r.HitsPerCast.Why);
    }

    [Fact]
    public void OneHitAtTwoPlacesInTwoStepsIsNotOneHit()
    {
        // the same hit before and after an RVM: each call runs once, but the second lands in a later step, where the first
        // step's hit is no longer there to be merged with: not one hit per cast
        var d = Game();
        d.Add(Explosion, Blob(Explosion, HitVars, [.. HitCall(), Rvm, .. HitCall(), DSelf, Rvm]));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        // the same two calls in one step are one hit (the game keeps the larger)
        d.Add(Explosion, Blob(Explosion, HitVars, [.. HitCall(), .. HitCall(), DSelf, Rvm]));
        Assert.Equal(1.0, CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false))).HitsPerCast.Value);
    }

    [Fact]
    public void ANativeThatCanWaitMakesItsLoopCrossSteps()
    {
        // a suspending native (destroyEntity) or one Kiln does not know (a mod's, which may answer a step later) runs again in the next
        // step: a collision loop through one is not one step, even without an RVM
        var cfg = Cfg();
        V[] vars = [.. HitVars, new(0, EntityT, 4)];
        ImpactProgramModel Loop(uint native) => ImpactProgramModel.Decode(Blob(Explosion, vars, new Asm()
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 8))).Jump(BrT, "body").Raw(DSelf, Halt)
            .Label("body").Call(native, 8).Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop").Done()));
        var hit = (ImpactProgramModel p) => p.Calls.First(c => c.Native == ImpactProgramModel.ApplyDamage);
        var known = Loop(ImpactProgramModel.GetSelf);
        Assert.Equal(Rerun.SameStep, known.Reruns(hit(known), cfg));
        var destroys = Loop(0xc691c4da);
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, destroys.Reruns(hit(destroys), cfg));
        var unknown = Loop(0xdeadbeef);
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, unknown.Reruns(hit(unknown), cfg));
        // after a DSELF the entity ends with the step, so a wait there does not come back
        var dead = ImpactProgramModel.Decode(Blob(Explosion, vars, new Asm()
            .Label("top").Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Raw(DSelf).Call(0xdeadbeef, 8).Jump(Br, "top").Done()));
        Assert.Equal(Rerun.SameStep, dead.Reruns(hit(dead), cfg));
        // the preview: the hits per cast are a gap
        var d = Game();
        d.Programs[Explosion] = unknown;
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.HitsPerCast.Value);
    }

    [Fact]
    public void TheNeutralTargetsBranchesDecideWhichCallsCanRun()
    {
        var p = ImpactProgramModel.Decode(ExplosionBlob());
        var buffs = p.Calls.Where(c => c.Native == ImpactProgramModel.ApplyBuff).ToList();
        var withDamage = buffs.Single(c => c.Args[2] >= 0);
        var plain = buffs.Single(c => c.Args[2] < 0);
        // DebuffCanBeBlocked unbound is its start value (false): the hit puts the plain buff on; the neutral target does not block
        Assert.True(p.Reachable(plain, Cfg()));
        Assert.False(p.Reachable(withDamage, Cfg()));
        // bound true: the branch on wasBlocked is decided by the neutral target (not blocked), so the buff with damage runs
        var blockable = Cfg((0x6489a096, [1]));
        Assert.True(p.Reachable(withDamage, blockable));
        Assert.False(p.Reachable(plain, blockable));
        // a scaled (unknown) config decides nothing: both can run
        var scaled = Cfg((0x6489a096, null));
        Assert.True(p.Reachable(withDamage, scaled));
        Assert.True(p.Reachable(plain, scaled));
        // a program with frame opcodes is not followed
        var framed = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. HitCall(), DSelf, Rvm, 21, 0]));
        Assert.Null(framed.Reachable(framed.Calls.First(), Cfg()));
    }

    // ---- M2: the kind of an effect comes from its own program ----

    private static readonly Guid DotProgram = new("51a10f44-8a11-46e4-90a1-ff5abd0b8b9b"), SlowProgram = new("7273aee2-0000-0000-0000-000000000001");

    private static void WithBuffPrograms(Data d)
    {
        // Burning (51a10f44): its own entity is the attacker; a wait, then a flat hit, in a loop
        V[] dot = [new(0, DamageT, 52), new(0, EntityT, 4), new(0, TimeT, 8, T(1)), new(0, TimeT, 8)];
        d.Add(DotProgram, Blob(DotProgram, dot, new Asm().Call(ImpactProgramModel.GetSelf, 1)
            .Label("top").Wait(2, "t").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 1), (14, 0))).Jump(Br, "top").Done()));
        d.Add(SlowProgram, Blob(SlowProgram, [new(0, FloatT, 4, F(0.5f))], [.. Call(ImpactProgramModel.AddSkillLevel, 0, -1), Rvm, Br, 0]));
    }

    [Fact]
    public void AnEffectsKindAndItsTickGapsComeFromItsOwnProgram()
    {
        // Burning deals its damage itself in a wait loop: periodic, whatever the hit passes it; its ticks are gaps with the reasons
        var burning = ExplosionPreview(d =>
        {
            WithBuffPrograms(d);
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = DotProgram };
        });
        var dot = Assert.Single(burning.Applied);
        Assert.Equal(SpellAppliedEffectKind.Periodic, dot.Kind);
        Assert.Equal(PreviewGap.NotMapped, dot.TickInterval.Gap);
        Assert.Contains("simulation step", dot.TickInterval.Why);
        Assert.Contains("51a10f44", dot.TickInterval.Why);
        Assert.Equal(PreviewGap.NotMapped, dot.DamagePerTick.Gap);
        Assert.Contains("own entity", dot.DamagePerTick.Why);
        // a slow has no damage in it: a debuff, even when the hit hands it a damage
        var slowed = ExplosionPreview(d =>
        {
            WithBuffPrograms(d);
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = SlowProgram };
            d.Templates[Explosion] = d.Templates[Explosion] with { Configs = Cfg((0x6489a096, [1])) };
        });
        var slow = Assert.Single(slowed.Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, slow.Kind);
        Assert.Equal(PreviewGap.NotApplicable, slow.TickInterval.Gap);
    }

    [Fact]
    public void WithoutTheEffectsProgramTheHitsCallsDecideWhenTheyAgree()
    {
        // DebuffCanBeBlocked unbound: only the plain buff runs (no damage): a debuff
        Assert.Equal(SpellAppliedEffectKind.Debuff, Assert.Single(ExplosionPreview().Applied).Kind);
        // bound true: only the buff with the hit's damage runs: periodic, its ticks unknown as its program is not readable
        var unloaded = new Guid("51a10f44-0000-0000-0000-00000000dead");
        var blockable = ExplosionPreview(d =>
        {
            d.Templates[Explosion] = d.Templates[Explosion] with { Configs = Cfg((0x6489a096, [1])) };
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = unloaded };
        });
        var periodic = Assert.Single(blockable.Applied);
        Assert.Equal(SpellAppliedEffectKind.Periodic, periodic.Kind);
        Assert.Contains("not readable", periodic.TickInterval.Why);
        // an effect with no program of its own cannot deal damage over time, whatever the hit hands it (review-166-m2)
        var none = Assert.Single(ExplosionPreview(d => d.Templates[Explosion] = d.Templates[Explosion] with { Configs = Cfg((0x6489a096, [1])) }).Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, none.Kind);
        Assert.Contains("no program", none.TickInterval.Why);
        // a branch Kiln cannot decide leaves both calls: they disagree, so it is not called periodic, and the reason says why
        var mixed = ExplosionPreview(d =>
        {
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = unloaded };
            d.Add(Explosion, Blob(Explosion, ExplosionVars, new Asm()
                .CallKeep(ForEachCollision, Args(11, (0, 12), (1, 13))).Jump(BrT, "body").Raw(DSelf, Halt)
                .Label("body").CallKeep(ImpactProgramModel.ApplyDamage, Args(25, (0, 8), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(BrT, "hit").Raw(Halt)
                .Label("hit").CallKeep(FetchAttribute, Args(3, (0, 12))).Jump(BrT, "with")
                .Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (4, 7))).Raw(Halt)
                .Label("with").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (2, 0), (4, 7))).Raw(Halt).Done()));
        });
        var unsure = Assert.Single(mixed.Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, unsure.Kind);
        Assert.Contains("branch", unsure.TickInterval.Why);
    }

    [Fact]
    public void TheHeldAndSpellSlotsAreFoundByTheirItemEntities()
    {
        PreviewCasterReader.Slot S(uint item, uint pide) => new(new ItemId(item), pide, 0, [], [], 0);
        ItemInstanceRef R(uint item, uint pide) => new(new EntityRef(new EntityId(pide), 5), new ItemId(item));
        var none = ItemInstanceRef.None;
        IReadOnlyList<PreviewCasterReader.Slot> slots = [S(StaffItem, 5101), S(0, 0), S(0x5, 6001), S(FireballItem, 7001)];
        // the held staff is slot 0's by its entity; the equipped spell is another slot's
        Assert.Equal((0, 3, (string?)null), PreviewCasterReader.Locate(slots, R(StaffItem, 5101), R(FireballItem, 7001), false));
        // an empty hand and an empty held slot: nothing to take off
        Assert.Equal((-1, -1, (string?)null), PreviewCasterReader.Locate([S(0, 0), S(0, 0)], none, none, false));
        // the same item type with another entity is not the held item: a reason, not slot 0's effects taken off
        var other = PreviewCasterReader.Locate(slots, R(StaffItem, 5999), R(FireballItem, 7001), false);
        Assert.Equal(-1, other.Held);
        Assert.Contains("not in the equipment's held impact slot", other.Why);
        // an item in slot 0 while none is held
        Assert.Contains("while no held item is reported", PreviewCasterReader.Locate(slots, none, none, false).Why);
        // a conflicting spell instance in impact slots is refused regardless of spellEquipped (otherwise Read would double-apply perks)
        Assert.Contains("equipped spell", PreviewCasterReader.Locate(slots, R(StaffItem, 5101), R(FireballItem, 7999), false).Why);
        Assert.Contains("equipped spell", PreviewCasterReader.Locate(slots, R(StaffItem, 5101), R(FireballItem, 7999), true).Why);
        // cleanly empty slot 10 with no conflicting spell in slots allows spellAt = -1 (bow/sheathed staff)
        var bowSlots = Enumerable.Range(0, 11).Select(i => i == 0 ? S(StaffItem, 5101) : S(0, 0)).ToArray();
        Assert.Equal((0, -1, (string?)null), PreviewCasterReader.Locate(bowSlots, R(StaffItem, 5101), R(FireballItem, 7999), true));
    }

    // ---- kiln#209: terrain damage, sheathed staff, stamina-only sites, owned/mod-storage spells, cast bounds ----

    [Fact]
    public void TerrainDamageKindsDoNotBlankCreatureHits()
    {
        // Priority 1: Eternal Ball Lightning I carries wood=7, stone=7, metal=23 alongside 100% lightning.
        // All creatures have 0 susceptibility to wood/stone/metal (terrain/prop damage only), so Hit/Crit/Expected evaluate cleanly.
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            SpellDamage = new PreviewItemDamage(94, new Dictionary<GearDamageKind, double>
            {
                [GearDamageKind.Lightning] = 1,
                [GearDamageKind.Wood] = 7,
                [GearDamageKind.Stone] = 7,
                [GearDamageKind.Metal] = 23,
            }),
        });
        Assert.Equal(108.0, r.BaseHitDamage.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(297.0, r.HitMax.Value);
        Assert.Equal(432.0, r.CritDamage.Value);
        Assert.Equal(432.0, r.CritDamageMax.Value);
        Assert.NotNull(r.CritProbability.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void ExplosionDamageEntersCreatureHitsUnscaled()
    {
        // Priority 1: Explosion susceptibility is 1.0 on neutral creatures; DamageWriter copies weapon+ammo explosion int32
        // verbatim and applyDamage skips Step/Magic/Armour/CritFactor on channel 12, adding it directly in Sum.
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            StaffDamage = new PreviewItemDamage(14, new Dictionary<GearDamageKind, double> { [GearDamageKind.Explosion] = 20 }),
        });
        Assert.Equal(108.0, r.BaseHitDamage.Value);
        Assert.Equal(297.0 + 20.0, r.Hit.Value);
        Assert.Equal(432.0 + 20.0, r.CritDamage.Value);
    }

    [Fact]
    public void SheathedStaffAndBowWithEmptySpellImpactSlotAreNotRefusedByLocate()
    {
        // Priority 2: equipment_impacts clears slot 0 and slot 10 when a staff is sheathed, and leaves slot 10 empty when a bow
        // or melee weapon is held. Locate must not refuse when slot 0 (or slot 10 in the 11-slot layout) is cleanly empty.
        PreviewCasterReader.Slot S(uint item, uint pide) => new(new ItemId(item), pide, 0, [], [], 0);
        ItemInstanceRef R(uint item, uint pide) => new(new EntityRef(new EntityId(pide), 5), new ItemId(item));
        var empty11 = Enumerable.Range(0, 11).Select(_ => S(0, 0)).ToArray();
        // Sheathed staff: Items.Held still reports the selected staff, slot 0 & slot 10 are empty, spell is equipped
        var sheathed = PreviewCasterReader.Locate(empty11, R(StaffItem, 5101), R(FireballItem, 7001), true);
        Assert.Null(sheathed.Why);
        Assert.Equal(-1, sheathed.Held);
        Assert.Equal(-1, sheathed.Spell);
        // Sheathed staff while previewing a different spell (spellEquipped = false)
        var sheathedOther = PreviewCasterReader.Locate(empty11, R(StaffItem, 5101), R(FireballItem, 7001), false);
        Assert.Null(sheathedOther.Why);
        Assert.Equal(-1, sheathedOther.Held);
        Assert.Equal(-1, sheathedOther.Spell);
        // Bow drawn in slot 0, arrow in slot 9, slot 10 empty while spell is equipped
        var bow11 = empty11.ToArray();
        bow11[0] = S(0x99990001, 8001);
        bow11[9] = S(0x99990002, 8002);
        var withBow = PreviewCasterReader.Locate(bow11, R(0x99990001, 8001), R(FireballItem, 7001), false);
        Assert.Null(withBow.Why);
        Assert.Equal(0, withBow.Held);
        Assert.Equal(-1, withBow.Spell);
        // Safety: if slot 0 has a running impact entity despite Item == None, still refuse
        var stray = empty11.ToArray();
        stray[0] = new PreviewCasterReader.Slot(ItemId.None, 0, 999, [], [], 0);
        Assert.NotNull(PreviewCasterReader.Locate(stray, R(StaffItem, 5101), ItemInstanceRef.None, false).Why);
    }

    [Fact]
    public void UnreadableCasterDoesNotMaskCasterWhyWithUnequippedSpellPerkReason()
    {
        // Priority 2: when caster reading fails, never falsely blame unequipped spell perks
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { Perks = [MagicCritPerk, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty] };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, null) with { CasterWhy = "Equipment slot mismatch" });
        Assert.Equal("Equipment slot mismatch", r.CritProbability.Why);
        Assert.DoesNotContain(r.Effects, e => e.Detail.Contains("not equipped", StringComparison.Ordinal));
    }

    [Fact]
    public void ZeroDamageStaminaSiteDoesNotBlankRealDamageSiteAndFilterConsecutiveHitsBoundsZone()
    {
        // Priority 3: Lightning Ball (c27c41b9) spawns Base_Player_ApplyStaminaDamage_IntScaling (1704a6f1) in its hit loop.
        // 1704a6f1 calls createDamageSetup with 13 zeros before applyDamage (a 0-damage stamina-break stun trigger).
        // c27c41b9 filters its collision stream with filterConsecutiveHits + clearConsecutiveHits(0.5 s) over an 8 s lifetime.
        var d = Game();
        var staminaGuid = new Guid("1704a6f1-a0a9-4c84-b31c-a95365b4d742");
        var ballGuid = new Guid("c27c41b9-ceed-4612-a39a-70a4ec71dae0");
        // Stamina-break child: createDamageSetup(dmg, 0 x 13) -> applyDamage(..., dmg, ...)
        V[] stamVars = [new(0, DamageT, 52), new(0, OpT, 4, U(0))];
        d.Add(staminaGuid, Blob(staminaGuid, stamVars,
            [.. Call(CreateDamageSetup, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1),
             .. Call(ImpactProgramModel.ApplyDamage, Args(25, (14, 0))), DSelf, Halt]));
        d.Templates[staminaGuid] = new PreviewTemplate(staminaGuid, "Base_Player_ApplyStaminaDamage_IntScaling", staminaGuid, null, Cfg());

        // Lightning Ball zone: clearConsecutiveHits(0.5s) -> filterConsecutiveHits -> filterSameRoot -> forEachCollision -> applyDamage (ignore=0) -> spawnEntity(stamina) -> rvm -> br top
        const uint FilterSameRoot = 0xf52a5619;
        V[] ballVars =
        [
            .. HitVars,                                             // 0..7
            new(0, TimeT, 8, T(0.5)),                               // 8: WaitTime = 0.5s
            new(0, BoolT, 1, [0]),                                  // 9: ignoreConsecutiveHits = false
            new(0, EntityT, 4),                                     // 10: raw stream
            new(0, EntityT, 4),                                     // 11: filtered consecutive stream
            new(0, EntityT, 4),                                     // 12: filtered same-root stream
            new(0, EntityT, 4),                                     // 13: collision otherEntity
            new(0, GuidT, 16, staminaGuid.ToByteArray()),           // 14: stamina child template
        ];
        var ballCode = new Asm()
            .Label("top")
            .Call(ImpactProgramModel.ClearConsecutiveHits, 8)
            .Call(ImpactProgramModel.FilterConsecutiveHits, 11, 10, -1)
            .Call(FilterSameRoot, 12, -1, 11, -1)
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 13), (10, 12))).Jump(BrT, "body")
            .Raw(Rvm).Jump(Br, "top")
            .Label("body")
            .Call(ImpactProgramModel.ApplyDamage, Args(25, (2, 13), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9)))
            .Call(ImpactProgramModel.SpawnEntity, Args(13, (5, 14)))
            .Jump(Br, "loop")
            .Done();
        d.Add(ballGuid, Blob(ballGuid, ballVars, ballCode));
        d.Templates[ballGuid] = new PreviewTemplate(ballGuid, "Projectile_Player_Staff_LightningBall_3", ballGuid, 8_000_000_000, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = ballGuid };

        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(432.0, r.CritDamage.Value);
        Assert.NotNull(r.CritProbability.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("zone", r.HitsPerCast.Why);
        Assert.Contains("at most 17 hits", r.HitsPerCast.Why);
    }

    [Fact]
    public void SitesDifferingOnlyInNoiseRangeMergeIntoOneHit()
    {
        // Priority 3: ShockWisp (18ef0b22) has Normal/Stun/AlreadyStunned branches that differ only in hitReactionType (13) and noiseRange (8).
        V[] vars = [.. HitVars, new(0, FloatT, 4, F(15f)), new(0, EntityT, 4), new(0, EntityT, 4)];
        var code = new Asm()
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 9), (1, 10))).Jump(BrT, "body").Raw(Halt)
            .Label("body").CallKeep(HasFaction, 8, 10, -1).Jump(BrT, "stunned").Jump(Br, "normal")
            .Label("normal").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 9), (2, 9), (6, 1), (8, 8), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop")
            .Label("stunned").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 9), (2, 9), (6, 1), (8, -1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop")
            .Done();
        var d = Game();
        d.Add(Explosion, Blob(Explosion, vars, code));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(1.0, r.HitsPerCast.Value);
    }

    [Fact]
    public void OwnedUnequippedSpellWithKnownPerksUnlockedEvaluatesPerksInsteadOfBlanking()
    {
        // Priorities 4 & 5: an owned spell in backpack or mod storage (spellEquipped = false) whose PerksUnlocked is known
        // evaluates unlocked slots 0..<SpellUnlocked with Mode.On and marks slots >= SpellUnlocked as locked.
        var d = Game();
        // Spell has [MagicCrit (+5% crit), SkillPerk (would block if unlocked)]; only 1 perk unlocked
        d.Items[FireballItem] = d.Items[FireballItem] with { Perks = [MagicCritPerk, SkillPerk, Guid.Empty, Guid.Empty, Guid.Empty] };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false, spellEquipped: false)) with { SpellUnlocked = 1 });
        // Base live CritChance is 0.05 + 0.10 (staff) + 0.05 (magic adder) = 0.20; MagicCritPerk adds +0.05 -> 0.25!
        Assert.Equal((double)(0.05f + 0.1f + 0.05f + 0.05f), r.CritProbability.Value!.Value, 6);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(432.0, r.CritDamage.Value);
        Assert.Contains(r.Effects, e => e.Id == "game:perk_magiccrit" && e.Included);
        Assert.Contains(r.Effects, e => e.Id == "game:perk_manacurrents" && !e.Included && e.Detail == "locked");
        // With 0 perks unlocked, MagicCritPerk is locked and not applied (stays 0.20)
        var locked = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false, spellEquipped: false)) with { SpellUnlocked = 0 });
        Assert.Equal((double)(0.05f + 0.1f + 0.05f), locked.CritProbability.Value!.Value, 6);
        Assert.Contains(locked.Effects, e => e.Id == "game:perk_magiccrit" && !e.Included && e.Detail == "locked");
    }

    [Fact]
    public void OwnedSpellAutoLookupResolvesEquippedBagAndModStorageAndRefusesAmbiguity()
    {
        // Priorities 4 & 5: pure owned-instance resolution across equipped slot, backpack, and RegisterPlayerStorage
        var e1 = new EntityId(9001);
        var e2 = new EntityId(9002);
        // Single copy in mod storage (not equipped): resolves unambiguously to 5 perks unlocked
        Assert.Equal((5, (string?)null), PreviewCasterReader.ResolveOwnedSpellUnlocked([new(e1, 45, 5, false)], 0));
        // Same entity seen in both Equipped and Read(actor): deduplicated and resolved
        Assert.Equal((3, (string?)null), PreviewCasterReader.ResolveOwnedSpellUnlocked([new(e1, 45, 3, true), new(e1, 45, 3, false)], 0));
        // Equipped copy wins over an unequipped copy with different unlocked perks
        Assert.Equal((4, (string?)null), PreviewCasterReader.ResolveOwnedSpellUnlocked([new(e1, 45, 4, true), new(e2, 45, 1, false)], 0));
        // Two unequipped copies with the same unlocked count agree
        Assert.Equal((5, (string?)null), PreviewCasterReader.ResolveOwnedSpellUnlocked([new(e1, 45, 5, false), new(e2, 45, 5, false)], 0));
        // Two unequipped copies with different unlocked counts are ambiguous -> null + honest reason naming PreviewSpellInstance
        var ambig = PreviewCasterReader.ResolveOwnedSpellUnlocked([new(e1, 45, 2, false), new(e2, 45, 5, false)], 0);
        Assert.Null(ambig.Unlocked);
        Assert.Contains("PreviewSpellInstance", ambig.Why);
        // No owned copies -> (null, null)
        Assert.Equal(((int?)null, (string?)null), PreviewCasterReader.ResolveOwnedSpellUnlocked([], 0));
    }

    [Fact]
    public void AnUnreadableOwnedSpellIsAGapThatNamesItNotAFailure()
    {
        // kiln#253: when a place the caster's spells may lie in could not be read and no copy was found, PreviewSpell still
        // answers (Ok); the numbers the spell's perks change are gaps naming the unread place
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { Perks = [MagicCritPerk, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty] };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false, spellEquipped: false))
            with { SpellUnlocked = null, SpellUnlockedWhy = PreviewCasterReader.OwnedSpellUnreadable });
        Assert.Equal(SpellPreviewStatus.Ok, r.Status);
        Assert.Null(r.CritProbability.Value);
        Assert.Contains("could not be read", r.CritProbability.Why);
        Assert.Contains(r.Effects, e => e.Id == "game:perk_magiccrit" && !e.Included && e.Detail.Contains("could not be read"));
    }

    [Fact]
    public void StaleSpellRefusalResultHasStaleSpellStatus()
    {
        var stale = SpellCombatPreview.Refused(SpellPreviewStatus.StaleSpell, "spell gone", new EntityId(1), 0xBEEFul, StaffA, new ItemId(FireballItem));
        Assert.False(stale.Ok);
        Assert.Equal(SpellPreviewStatus.StaleSpell, stale.Status);
        Assert.StartsWith("StaleSpell:", stale.Reason);
    }

    [Fact]
    public void CastIntervalLowerBoundAndDpsUpperBoundArePopulatedForNonChannelledSpells()
    {
        // Priorities 6 & 7: non-channelled spells skip FireEaseOut and re-enter AimAndCharge after Fire,
        // so ChargeTime + FireTime is an exact proven lower bound for CastInterval, and Expected / CastInterval.Min
        // is an exact proven upper bound for DamagePerSecond.
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.CastInterval.Value);
        Assert.Equal(PreviewGap.NotMapped, r.CastInterval.Gap);
        Assert.True(r.CastInterval.HasBounds);
        Assert.Equal(3.0, r.CastInterval.Min!.Value, 6);  // ChargeTime 2.0 + FireTime 1.0
        Assert.Null(r.CastInterval.Max);
        Assert.Contains("FireEaseOut", r.CastInterval.Why);
        Assert.Null(r.DamagePerSecond.Value);
        Assert.True(r.DamagePerSecond.HasBounds);
        Assert.Null(r.DamagePerSecond.Min);
        Assert.Equal(r.ExpectedDamagePerCycle.Value!.Value / 3.0, r.DamagePerSecond.Max!.Value, 6);
    }

    [Fact]
    public void ChannelledSpellConfigKeepsCastIntervalAndDpsUnbounded()
    {
        // Priority 6: config 0xd2a76272 (isChanneling) true enters FireEaseOut and loops while held -> no interval lower bound
        var d = Game();
        var cfg = new Dictionary<uint, byte[]?>(d.Items[FireballItem].Configs) { [0xd2a76272] = [1] };
        d.Items[FireballItem] = d.Items[FireballItem] with { Configs = cfg };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.CastInterval.Value);
        Assert.False(r.CastInterval.HasBounds);
        Assert.Null(r.CastInterval.Min);
        Assert.False(r.DamagePerSecond.HasBounds);
        Assert.Null(r.DamagePerSecond.Max);
    }

    [Fact]
    public void BoundsCoverZonesMultiSpawnsAndRandomBolts()
    {
        // Priority 7: proven Min/Max bounds on HitsPerCast, ExpectedDamagePerCycle, CastInterval, and DamagePerSecond
        // 1. Bounded zone (12s / 1s -> 1..13 hits)
        var d = Game();
        V[] zoneVars = [.. HitVars, new(0, TimeT, 8, T(1)), new(0, BoolT, 1, [1])];
        d.Add(Zone, Blob(Zone, zoneVars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
            .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
        d.Templates[Zone] = new PreviewTemplate(Zone, "Ice_Blizzard_Zone", Zone, 12_000_000_000, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Zone };
        var z = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        var p = (double)(0.05f + 0.1f + 0.05f);
        var eh = (1 - p) * 297 + p * 432;
        Assert.Equal(1.0, z.HitsPerCast.Min);
        Assert.Equal(13.0, z.HitsPerCast.Max);
        Assert.True(z.HitsPerCast.HasBounds);
        Assert.Equal(eh, z.ExpectedDamagePerCycle.Min!.Value, 6);
        Assert.Equal(13 * eh, z.ExpectedDamagePerCycle.Max!.Value, 6);
        Assert.Equal((13 * eh) / 3.0, z.DamagePerSecond.Max!.Value, 6);

        // 2. Multi-spawn (Meteor: 10 spawns -> 1..10 hits)
        var dm = Game();
        dm.Items[FireballItem] = dm.Items[FireballItem] with { SpawnEvents = 10 };
        var m = CombatPreview.Evaluate(Input(dm, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(1.0, m.HitsPerCast.Min);
        Assert.Equal(10.0, m.HitsPerCast.Max);
        Assert.Equal(eh, m.ExpectedDamagePerCycle.Min!.Value, 6);
        Assert.Equal(10 * eh, m.ExpectedDamagePerCycle.Max!.Value, 6);
        Assert.Equal((10 * eh) / 3.0, m.DamagePerSecond.Max!.Value, 6);

        // 3. Random-spread bolt (1.0..1.2 -> ExpectedDamagePerCycle bounded by [ehLo, ehHi])
        var db = Game();
        V[] boltVars = [.. HitVars, new(0, FloatT, 4), new(0, OpT, 4, U(0)), new(0, FloatT, 4, F(1f)), new(0, FloatT, 4), new(0, OpT, 4, U(2)),
            new(0, FloatT, 4), new(0, FloatT, 4, F(0.2f))];
        uint[] boltCode = [.. Call(ImpactProgramModel.RandomValue, 13), .. Call(ImpactProgramModel.MulValues, 11, 12, 13, 14),
            .. Call(ImpactProgramModel.AddValues, 8, 9, 10, 11), .. HitCall(8), DSelf, Rvm];
        db.Add(Bolt, Blob(Bolt, boltVars, boltCode));
        db.Templates[Bolt] = new PreviewTemplate(Bolt, "Fire_Bolt", Bolt, null, Cfg());
        db.Items[FireballItem] = db.Items[FireballItem] with { PlacedEntity = Bolt };
        var b = CombatPreview.Evaluate(Input(db, StaffA, 1, Caster(Live(), false)));
        var ehLo = (1 - p) * b.Hit.Value!.Value + p * b.CritDamage.Value!.Value;
        var ehHi = (1 - p) * b.HitMax.Value!.Value + p * b.CritDamageMax.Value!.Value;
        Assert.True(b.ExpectedDamagePerCycle.HasBounds);
        Assert.Equal(ehLo, b.ExpectedDamagePerCycle.Min!.Value, 6);
        Assert.Equal(ehHi, b.ExpectedDamagePerCycle.Max!.Value, 6);
        Assert.Equal(ehHi / 3.0, b.DamagePerSecond.Max!.Value, 6);
    }

    [Fact]
    public void Issue209_EternalBallLightningIWithCrystalwaterStaffSheathedAndInModStorage()
    {
        // End-to-end regression for kiln#209:
        // Eternal Ball Lightning I (lvl 45, 5 perks unlocked: -5% charge, -10% mana, -5% charge, +6% magic crit, +10% lightning magic damage;
        // Lightning=1.0, Wood=7, Stone=7, Metal=23; ChargeTime=3.0s, FireTime=1.0s; c27c41b9 + 1704a6f1, LifeTime=8s, WaitTime=0.5s)
        // + Crystalwater Staff (lvl 55, power 46, unlocked +10% crit chance perk), tested BOTH:
        // (a) sheathed staff (heldChanges=true) + spell in Grimoire mod storage (spellEquipped=false, SpellUnlocked=5), and
        // (b) drawn staff (heldChanges=false) + spell equipped & running (spellEquipped=true, SpellUnlocked=5).
        var d = Game();
        var chargeAttrGuid = new Guid("66666666-0000-0000-0000-000000000001");
        var magicCritAttrGuid = new Guid("66666666-0000-0000-0000-000000000002");
        var lightningAttrGuid = new Guid("66666666-0000-0000-0000-000000000003");
        var manaCostAttrGuid = new Guid("66666666-0000-0000-0000-000000000004");
        // Use the actual attribute IDs from SpellAnalysis for charge/crit/lightning via dedicated GUIDs whose FNV matches?
        // Instead add a custom AttrGroup matching our test GUIDs? Better: add the exact perk programs writing directly to
        // SpellAnalysis.SpellChargeMod, CritAdderMagic, MagicPerType[6] by putting their real GUIDs in a test Data!
        var chargePerk = new Guid("e3b764c0-52c9-47e0-a370-5612ec75c1d5");
        var manaPerk = new Guid("1e65847e-bbf4-44ac-958c-2a68057e0702");
        var spellCritPerk = new Guid("86e0df6c-8ae4-4d14-9640-e7f2878c4bf9");
        var lightningPerk = new Guid("7517b97b-3d93-46ff-9803-353625f5efc2");
        // Find exact 16-byte GUIDs whose FNV matches SpellChargeMod, CritAdderMagic, MagicPerType[6]
        // (we use the real game declaration GUIDs or custom attribute slots in their groups)
        var chargeSlot = SpellAnalysis.IdOf(chargeAttrGuid.ToByteArray());
        var magicCritSlot = SpellAnalysis.IdOf(magicCritAttrGuid.ToByteArray());
        var lightSlot = SpellAnalysis.IdOf(lightningAttrGuid.ToByteArray());
        const uint mcBase = 0xc1000001, ltBase = 0xc1000002, chBase = 0xc1000003;
        var d2 = new Issue209Data(d, chargeSlot, magicCritSlot, lightSlot, mcBase, ltBase, chBase);
        d2.Perks[chargePerk] = new PreviewEffectData("game:perk_charge_duration_5", "Charge Duration -5%", DisplayNameSource.Catalog, PreviewEffectKind.Perk,
            AttrPerkProgram, Cfg((AttrCfg, chargeAttrGuid.ToByteArray()), (ValueCfg, F(-0.05f))));
        d2.Perks[manaPerk] = new PreviewEffectData("game:perk_mana_cost_10", "Mana Cost -10%", DisplayNameSource.Catalog, PreviewEffectKind.Perk,
            AttrPerkProgram, Cfg((AttrCfg, manaCostAttrGuid.ToByteArray()), (ValueCfg, F(-0.10f))));
        d2.Perks[spellCritPerk] = new PreviewEffectData("game:perk_crit_magic_6", "Magic Critical Chance +6%", DisplayNameSource.Catalog, PreviewEffectKind.Perk,
            AttrPerkProgram, Cfg((AttrCfg, magicCritAttrGuid.ToByteArray()), (ValueCfg, F(0.06f))));
        d2.Perks[lightningPerk] = new PreviewEffectData("game:perk_lightning_10", "Lightning Damage +10%", DisplayNameSource.Catalog, PreviewEffectKind.Perk,
            AttrPerkProgram, Cfg((AttrCfg, lightningAttrGuid.ToByteArray()), (ValueCfg, F(0.10f))));

        // Lightning Ball (c27c41b9) + StaminaDamage (1704a6f1)
        var staminaGuid = new Guid("1704a6f1-a0a9-4c84-b31c-a95365b4d742");
        var ballGuid = new Guid("c27c41b9-ceed-4612-a39a-70a4ec71dae0");
        V[] stamVars = [new(0, DamageT, 52), new(0, OpT, 4, U(0))];
        d2.Add(staminaGuid, Blob(staminaGuid, stamVars,
            [.. Call(CreateDamageSetup, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1),
             .. Call(ImpactProgramModel.ApplyDamage, Args(25, (14, 0))), DSelf, Halt]));
        d2.Templates[staminaGuid] = new PreviewTemplate(staminaGuid, "Base_Player_ApplyStaminaDamage_IntScaling", staminaGuid, null, Cfg());

        const uint FilterSameRoot = 0xf52a5619;
        V[] ballVars =
        [
            .. HitVars, new(0, TimeT, 8, T(0.5)), new(0, BoolT, 1, [0]),
            new(0, EntityT, 4), new(0, EntityT, 4), new(0, EntityT, 4), new(0, EntityT, 4),
            new(0, GuidT, 16, staminaGuid.ToByteArray()),
        ];
        d2.Add(ballGuid, Blob(ballGuid, ballVars, new Asm()
            .Label("top")
            .Call(ImpactProgramModel.ClearConsecutiveHits, 8)
            .Call(ImpactProgramModel.FilterConsecutiveHits, 11, 10, -1)
            .Call(FilterSameRoot, 12, -1, 11, -1)
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 13), (10, 12))).Jump(BrT, "body")
            .Raw(Rvm).Jump(Br, "top")
            .Label("body")
            .Call(ImpactProgramModel.ApplyDamage, Args(25, (2, 13), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9)))
            .Call(ImpactProgramModel.SpawnEntity, Args(13, (5, 14)))
            .Jump(Br, "loop").Done()));
        d2.Templates[ballGuid] = new PreviewTemplate(ballGuid, "Projectile_Player_Staff_LightningBall_3", ballGuid, 8_000_000_000, Cfg());

        const uint BallItem = 0x22220099;
        d2.Items[BallItem] = new PreviewItemData(BallItem, ballGuid, Guid.Empty,
            Cfg((ScaleAttrCfg, IntGuid.ToByteArray()), (CategoryCfg, U(0x24)), (SpellAnalysis.ChargeTimeConfig, F(3.0f)), (SpellAnalysis.FireTimeConfig, F(1.0f))),
            [chargePerk, manaPerk, chargePerk, spellCritPerk, lightningPerk], 1, 0) { AmmoType = 2 };

        // Live attributes BEFORE staff/spell perks are active (sheathed staff + spell in Grimoire storage):
        var baseLive = new Dictionary<uint, int>
        {
            [IntAttr] = 20,
            [SpellAnalysis.DamageMod] = Bits(1f), [DmBase] = Bits(1f), [DmMult] = Bits(1f), [DmAdder] = Bits(0f),
            [SpellAnalysis.CritChance] = Bits(0.05f), [CcBase] = Bits(0.05f), [CritAdder] = Bits(0f),
            [SpellAnalysis.CritAdderMagic] = Bits(0.05f), [mcBase] = Bits(0.05f), [magicCritSlot] = Bits(0f),
            [SpellAnalysis.CritDamageMod] = Bits(1.5f),
            [SpellAnalysis.MagicDamageMod] = Bits(1.0f),
            [SpellAnalysis.MagicPerType[6]] = Bits(1.0f), [ltBase] = Bits(1.0f), [lightSlot] = Bits(0f),
            [SpellAnalysis.SpellChargeMod] = Bits(1.0f), [chBase] = Bits(1.0f), [chargeSlot] = Bits(0f),
            [SpellAnalysis.SpellFireMod] = Bits(1.0f),
            [StaffCatMod] = Bits(1.0f),
        };
        // Live attributes WITH staff drawn (+0.10 crit) and spell equipped & running (-0.10 charge, +0.06 magic crit, +0.10 lightning):
        var activeLive = new Dictionary<uint, int>(baseLive)
        {
            [CritAdder] = Bits(0.10f),
            [SpellAnalysis.CritChance] = Bits(0.05f + 0.10f),
            [magicCritSlot] = Bits(0.06f),
            [SpellAnalysis.CritAdderMagic] = Bits(0.05f + 0.06f),
            [lightSlot] = Bits(0.10f),
            [SpellAnalysis.MagicPerType[6]] = Bits(1.0f + 0.10f),
            [chargeSlot] = Bits(-0.10f),
            [SpellAnalysis.SpellChargeMod] = Bits(1.0f - 0.10f),
        };

        SpellPreviewInput Make(Dictionary<uint, int> live, bool heldChanges, bool spellEquipped) => new(
            new EntityId(1), 0x209ul, StaffA, "Crystalwater Staff", DisplayNameSource.Catalog, 55, 1, ItemId.None,
            new PreviewItemDamage(46, new Dictionary<GearDamageKind, double>()),
            new ItemId(BallItem), "Eternal Ball Lightning I", DisplayNameSource.Catalog, 45,
            new PreviewItemDamage(252, new Dictionary<GearDamageKind, double>
            {
                [GearDamageKind.Lightning] = 1, [GearDamageKind.Wood] = 7, [GearDamageKind.Stone] = 7, [GearDamageKind.Metal] = 23,
            }),
            [], SpellTargetProfile.Neutral, 2, 0, 0)
        {
            Data = d2,
            Caster = Caster(live, heldChanges, spellEquipped),
            SpellUnlocked = 5,
        };

        var sheathedInGrimoire = CombatPreview.Evaluate(Make(baseLive, heldChanges: true, spellEquipped: false));
        var drawnAndEquipped = CombatPreview.Evaluate(Make(activeLive, heldChanges: false, spellEquipped: true));

        // Both states produce identical exact numbers!
        Assert.Equal(298.0, sheathedInGrimoire.BaseHitDamage.Value);  // 46 + 252
        // 298 * 2.0 (20 Int) = 596; +10% lightning magic mod -> 655.6 -> 656; crit 1.5 -> 655.6 + 298 = 953.6 -> 954
        Assert.Equal(656.0, sheathedInGrimoire.Hit.Value);
        Assert.Equal(656.0, sheathedInGrimoire.HitMax.Value);
        Assert.Equal(954.0, sheathedInGrimoire.CritDamage.Value);
        Assert.Equal(954.0, sheathedInGrimoire.CritDamageMax.Value);
        Assert.Equal((double)(0.05f + 0.10f + (0.05f + 0.06f)), sheathedInGrimoire.CritProbability.Value!.Value, 5);
        Assert.Equal(1.5, sheathedInGrimoire.CritFactor.Value);
        Assert.Equal(2.7, sheathedInGrimoire.ChargeTime.Value!.Value, 5);
        Assert.Equal(1.0, sheathedInGrimoire.FireTime.Value!.Value, 6);
        Assert.Null(sheathedInGrimoire.HitsPerCast.Value);
        Assert.Equal(1.0, sheathedInGrimoire.HitsPerCast.Min);
        Assert.Equal(17.0, sheathedInGrimoire.HitsPerCast.Max);
        var intervalMin = sheathedInGrimoire.CastInterval.Min!.Value;
        Assert.Equal(sheathedInGrimoire.ChargeTime.Value!.Value + sheathedInGrimoire.FireTime.Value!.Value, intervalMin, 9);
        Assert.Equal(3.7, intervalMin, 5);
        var pCrit = sheathedInGrimoire.CritProbability.Value!.Value;
        var eh = (1 - pCrit) * 656 + pCrit * 954;
        Assert.Equal(eh, sheathedInGrimoire.ExpectedDamagePerCycle.Min!.Value, 4);
        Assert.Equal(17 * eh, sheathedInGrimoire.ExpectedDamagePerCycle.Max!.Value, 4);
        Assert.Equal((17 * eh) / intervalMin, sheathedInGrimoire.DamagePerSecond.Max!.Value, 4);

        Assert.Equal(drawnAndEquipped.Hit, sheathedInGrimoire.Hit);
        Assert.Equal(drawnAndEquipped.CritDamage, sheathedInGrimoire.CritDamage);
        Assert.Equal(drawnAndEquipped.CritProbability.Value!.Value, sheathedInGrimoire.CritProbability.Value!.Value, 5);
        Assert.Equal(drawnAndEquipped.ChargeTime, sheathedInGrimoire.ChargeTime);
        Assert.Equal(drawnAndEquipped.HitsPerCast, sheathedInGrimoire.HitsPerCast);
        Assert.Equal(drawnAndEquipped.ExpectedDamagePerCycle.Max!.Value, sheathedInGrimoire.ExpectedDamagePerCycle.Max!.Value, 4);
        Assert.Equal(drawnAndEquipped.DamagePerSecond.Max!.Value, sheathedInGrimoire.DamagePerSecond.Max!.Value, 4);
    }

    // ---- independent review regression tests ----

    [Fact]
    public void ExplosionOnlyHitWithSignedInt32SumAndAbsIsUnscaledAndNotDropped()
    {
        var d = Game();
        var live = Live();
        // raw[0..6, 8] are all zero; weapon + spell carry signed int32 explosion (-25 + 10 = -15 -> |raw[12]| = 15)
        // and wrapping terrain mining wood (int.MaxValue + 1) does not throw or enter creature damage.
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(live, false)) with
        {
            StaffDamage = new PreviewItemDamage(14, new Dictionary<GearDamageKind, double>
            {
                [GearDamageKind.Explosion] = -25,
                [GearDamageKind.Wood] = int.MaxValue,
            }),
            SpellDamage = new PreviewItemDamage(94, new Dictionary<GearDamageKind, double>
            {
                [GearDamageKind.Explosion] = 10,
                [GearDamageKind.Wood] = 1,
            }),
        });
        Assert.Empty(r.HitDamage);
        Assert.Equal(0.0, r.BaseHitDamage.Value);
        // Must not be dropped when raw[0..6, 8] are zero, and must NOT be scaled by StatScale/WeaponScale/MagicMod/CritFactor
        Assert.Equal(15.0, r.Hit.Value);
        Assert.Equal(15.0, r.HitMax.Value);
        Assert.Equal(15.0, r.CritDamage.Value);
        Assert.Equal(15.0, r.CritDamageMax.Value);
    }

    [Fact]
    public void HealingOnStaffWithExplosionMakesHitAGapAndHealingSpellWithExplosionIsNotApplicable()
    {
        var d = Game();
        var staffHeal = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            StaffDamage = new PreviewItemDamage(14, new Dictionary<GearDamageKind, double>
            {
                [GearDamageKind.Healing] = 0.5,
                [GearDamageKind.Explosion] = 20,
            }),
            SpellDamage = new PreviewItemDamage(94, new Dictionary<GearDamageKind, double>()),
        });
        Assert.Null(staffHeal.Hit.Value);
        Assert.Equal(PreviewGap.NotMapped, staffHeal.Hit.Gap);
        Assert.Contains("healing", staffHeal.Hit.Why);
        Assert.Null(staffHeal.CritDamage.Value);

        var spellHeal = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            SpellDamage = new PreviewItemDamage(94, new Dictionary<GearDamageKind, double>
            {
                [GearDamageKind.Healing] = 1.0,
                [GearDamageKind.Explosion] = 20,
            }),
        });
        Assert.Equal(PreviewGap.NotApplicable, spellHeal.Hit.Gap);
        Assert.Equal(PreviewGap.NotApplicable, spellHeal.BaseHitDamage.Gap);
    }

    [Fact]
    public void LocateRefusesNonEmptySlot10AndEquippedNoneMismatch()
    {
        PreviewCasterReader.Slot S(uint item, uint pide, uint own = 0) => new(new ItemId(item), pide, own, [], [], 0);
        ItemInstanceRef R(uint item, uint pide) => new(new EntityRef(new EntityId(pide), 5), new ItemId(item));
        var empty11 = Enumerable.Range(0, 11).Select(_ => S(0, 0)).ToArray();

        // Slot 10 holds a DIFFERENT spell while previewing the equipped spell (spellEquipped = true) -> MUST refuse
        var otherSpell11 = empty11.ToArray();
        otherSpell11[0] = S(StaffItem, 5101);
        otherSpell11[10] = S(0x22229999, 8888);
        Assert.NotNull(PreviewCasterReader.Locate(otherSpell11, R(StaffItem, 5101), R(FireballItem, 7001), true).Why);

        // Slot 10 holds the same spell item with a different entity pide even when spellEquipped = true -> MUST refuse
        var wrongPide11 = empty11.ToArray();
        wrongPide11[0] = S(StaffItem, 5101);
        wrongPide11[10] = S(FireballItem, 7001);
        Assert.NotNull(PreviewCasterReader.Locate(wrongPide11, R(StaffItem, 5101), R(FireballItem, 7999), true).Why);

        // Slot 10 has stray running impact entities with Item == None even when spellEquipped = true -> MUST refuse
        var straySpell11 = empty11.ToArray();
        straySpell11[0] = S(StaffItem, 5101);
        straySpell11[10] = S(0, 0, own: 999);
        Assert.NotNull(PreviewCasterReader.Locate(straySpell11, R(StaffItem, 5101), R(FireballItem, 7001), true).Why);

        // Equipped == None while slot 10 still has an item or stray running impacts -> MUST refuse
        var noEquipNonEmpty = empty11.ToArray();
        noEquipNonEmpty[10] = S(FireballItem, 7001);
        Assert.NotNull(PreviewCasterReader.Locate(noEquipNonEmpty, ItemInstanceRef.None, ItemInstanceRef.None, false).Why);
        var noEquipStray = empty11.ToArray();
        noEquipStray[10] = S(0, 0, own: 999);
        Assert.NotNull(PreviewCasterReader.Locate(noEquipStray, ItemInstanceRef.None, ItemInstanceRef.None, false).Why);

        // Empty slots array with non-none held or equipped -> MUST refuse
        Assert.NotNull(PreviewCasterReader.Locate([], R(StaffItem, 5101), ItemInstanceRef.None, false).Why);
        Assert.NotNull(PreviewCasterReader.Locate([], ItemInstanceRef.None, R(FireballItem, 7001), false).Why);
    }

    [Fact]
    public void FilterConsecutiveHitsDisabledFlagAndUnreachableCallAreNotFalsePositives()
    {
        // filterConsecutiveHits args[2] == false disables filtering in the VM (0x185b60 -> 0x185c99)
        const uint FilterConsecutiveHits = ImpactProgramModel.FilterConsecutiveHits;
        V[] vars =
        [
            .. HitVars,                                             // 0..7
            new(0, TimeT, 8, T(0.5)),                               // 8: WaitTime
            new(0, BoolT, 1, [0]),                                  // 9: ignoreConsecutiveHits = false
            new(0, EntityT, 4),                                     // 10: raw stream
            new(0, EntityT, 4),                                     // 11: filtered stream
            new(0, EntityT, 4),                                     // 12: collision otherEntity
            new(0xabcdef01, BoolT, 1, [0]),                         // 13: filter enabled = false (configurable)
        ];
        var code = new Asm()
            .Label("top")
            .Call(ImpactProgramModel.ClearConsecutiveHits, 8)
            .Call(FilterConsecutiveHits, 11, 10, 13)
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 12), (10, 11))).Jump(BrT, "body")
            .Raw(Rvm).Jump(Br, "top")
            .Label("body")
            .Call(ImpactProgramModel.ApplyDamage, Args(25, (2, 12), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9)))
            .Jump(Br, "loop")
            .Done();
        var cfgModel = ImpactProgramModel.Decode(Blob(Zone, vars, code));
        var cfgAd = Assert.Single(cfgModel.Calls, c => c.Native == ImpactProgramModel.ApplyDamage);
        Assert.False(cfgModel.FiltersConsecutiveHits(cfgAd, Cfg()));
        Assert.True(cfgModel.FiltersConsecutiveHits(cfgAd, Cfg((0xabcdef01, [1]))));

        // Unreachable applyDamage behind constant-false branch must return false from IsZeroDamage and FiltersConsecutiveHits
        V[] deadVars = [new(0, DamageT, 52), new(0, OpT, 4, U(0)), new(0, BoolT, 1, [0]), new(0, EntityT, 4), new(0, EntityT, 4), new(0, EntityT, 4)];
        var deadCode = new Asm()
            .Raw(22, 2).Jump(BrT, "dead") // GLOAD var2 (false); BrT dead
            .Raw(Halt)
            .Label("dead")
            .Call(CreateDamageSetup, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1)
            .Call(FilterConsecutiveHits, 4, 3, -1)
            .CallKeep(ForEachCollision, Args(11, (0, 5), (10, 4))).Jump(BrT, "hit").Raw(Halt)
            .Label("hit")
            .Call(ImpactProgramModel.ApplyDamage, Args(25, (2, 5), (14, 0)))
            .Raw(Halt)
            .Done();
        var deadModel = ImpactProgramModel.Decode(Blob(Zone, deadVars, deadCode));
        var deadAd = Assert.Single(deadModel.Calls, c => c.Native == ImpactProgramModel.ApplyDamage);
        Assert.False(deadModel.IsZeroDamage(deadAd, Cfg()));
        Assert.False(deadModel.FiltersConsecutiveHits(deadAd, Cfg()));
    }

    [Fact]
    public void ZoneWithTinyRehitTimerDoesNotOverflowIntAndDisagreeingClearsStayUnbounded()
    {
        // 1. Tiny rehit timer (1 ns over 10 s -> 10_000_000_001 > int.MaxValue): must not overflow int to negative/wrong bound
        var d = Game();
        V[] zoneVars = [.. HitVars, new(0, TimeT, 8, BitConverter.GetBytes(1L)), new(0, BoolT, 1, [1])];
        d.Add(Zone, Blob(Zone, zoneVars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
            .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
        d.Templates[Zone] = new PreviewTemplate(Zone, "Overflow_Zone", Zone, 10_000_000_000L, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Zone };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.HitsPerCast.Value);
        Assert.Null(r.HitsPerCast.Max);
        Assert.False(r.HitsPerCast.HasBounds);

        // 2. Disagreeing ClearConsecutiveHits timers (0.1 s and 2.0 s) must not trust the last one
        var d2 = Game();
        V[] multiClearVars = [.. HitVars, new(0, TimeT, 8, T(0.1)), new(0, TimeT, 8, T(2.0)), new(0, BoolT, 1, [1])];
        d2.Add(Zone, Blob(Zone, multiClearVars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
            .. Call(ImpactProgramModel.ClearConsecutiveHits, 9),
            .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 10))), Rvm, Br, 0]));
        d2.Templates[Zone] = new PreviewTemplate(Zone, "MultiClear_Zone", Zone, 10_000_000_000L, Cfg());
        d2.Items[FireballItem] = d2.Items[FireballItem] with { PlacedEntity = Zone };
        var r2 = CombatPreview.Evaluate(Input(d2, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r2.HitsPerCast.Max);
        Assert.False(r2.HitsPerCast.HasBounds);

        // 3. Zero ClearConsecutiveHits timer: unbounded and must not claim "every 0 s"
        var d3 = Game();
        V[] zeroClearVars = [.. HitVars, new(0, TimeT, 8, T(0)), new(0, BoolT, 1, [1])];
        d3.Add(Zone, Blob(Zone, zeroClearVars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
            .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
        d3.Templates[Zone] = new PreviewTemplate(Zone, "ZeroClear_Zone", Zone, 10_000_000_000L, Cfg());
        d3.Items[FireballItem] = d3.Items[FireballItem] with { PlacedEntity = Zone };
        var r3 = CombatPreview.Evaluate(Input(d3, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r3.HitsPerCast.Max);
        Assert.DoesNotContain("every 0 s", r3.HitsPerCast.Why);
    }

    [Fact]
    public void MergedZoneSitesRequireAllSitesToFilterConsecutiveHits()
    {
        // Two ApplyDamage calls differing only in args[2] (target): site 0 uses filtered stream, site 1 uses raw stream
        var d = Game();
        V[] vars =
        [
            .. HitVars,                                             // 0..7
            new(0, TimeT, 8, T(1)),                                 // 8: WaitTime = 1s
            new(0, BoolT, 1, [0]),                                  // 9: ignoreConsecutiveHits = false
            new(0, EntityT, 4),                                     // 10: raw stream
            new(0, EntityT, 4),                                     // 11: filtered stream
            new(0, EntityT, 4),                                     // 12: targetFiltered
            new(0, EntityT, 4),                                     // 13: targetRaw
        ];
        var code = new Asm()
            .Label("top")
            .Call(ImpactProgramModel.ClearConsecutiveHits, 8)
            .Call(ImpactProgramModel.FilterConsecutiveHits, 11, 10, -1)
            .Label("loop1").CallKeep(ForEachCollision, Args(11, (0, 12), (10, 11))).Jump(BrT, "hit1")
            .Label("loop2").CallKeep(ForEachCollision, Args(11, (0, 13), (10, 10))).Jump(BrT, "hit2")
            .Raw(Rvm).Jump(Br, "top")
            .Label("hit1").Call(ImpactProgramModel.ApplyDamage, Args(25, (2, 12), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))).Jump(Br, "loop1")
            .Label("hit2").Call(ImpactProgramModel.ApplyDamage, Args(25, (2, 13), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))).Jump(Br, "loop2")
            .Done();
        d.Add(Zone, Blob(Zone, vars, code));
        d.Templates[Zone] = new PreviewTemplate(Zone, "MixedFilter_Zone", Zone, 10_000_000_000L, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Zone };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.HitsPerCast.Value);
        Assert.Null(r.HitsPerCast.Max);
        Assert.False(r.HitsPerCast.HasBounds);
    }

    [Fact]
    public void PerksUnlockedBoundsAndNoneEntityEquippedCandidateWorkCleanly()
    {
        // Equipped candidate with EntityId.None must still win over unequipped candidates
        Assert.Equal((3, (string?)null), PreviewCasterReader.ResolveOwnedSpellUnlocked(
            [new(EntityId.None, 45, 3, true), new(new EntityId(9002), 45, 1, false)], 0));

        // SpellUnlocked < 0 and > perks.Count must never throw and must clamp cleanly (all locked vs all unlocked)
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { Perks = [MagicCritPerk, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty] };
        var neg = CombatPreview.Evaluate(Input(d, StaffA, -1, Caster(Live(), false, spellEquipped: false)) with { SpellUnlocked = -1 });
        Assert.Equal((double)(0.05f + 0.1f + 0.05f), neg.CritProbability.Value!.Value, 6);
        Assert.Contains(neg.Effects, e => e.Id == "game:perk_magiccrit" && !e.Included && e.Detail == "locked");

        var over = CombatPreview.Evaluate(Input(d, StaffA, 99, Caster(Live(), false, spellEquipped: false)) with { SpellUnlocked = 99 });
        Assert.Equal((double)(0.05f + 0.1f + 0.05f + 0.05f), over.CritProbability.Value!.Value, 6);
        Assert.Contains(over.Effects, e => e.Id == "game:perk_magiccrit" && e.Included);
    }

    [Fact]
    public void InstantCastScaledIsChannelingAndNonFiniteCastTimesGuardBoundsAndDivisionByZero()
    {
        // 1. Instant cast (ChargeTime = 0, FireTime = 0): no division by zero, CastInterval/DPS unbounded, accurate Why
        var dZero = Game();
        dZero.Items[FireballItem] = dZero.Items[FireballItem] with
        {
            Configs = Cfg((ScaleAttrCfg, IntGuid.ToByteArray()), (CategoryCfg, U(0x24)),
                (SpellAnalysis.ChargeTimeConfig, F(0f)), (SpellAnalysis.FireTimeConfig, F(0f))),
        };
        var rZero = CombatPreview.Evaluate(Input(dZero, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(0.0, rZero.ChargeTime.Value);
        Assert.Equal(0.0, rZero.FireTime.Value);
        Assert.Null(rZero.CastInterval.Min);
        Assert.False(rZero.CastInterval.HasBounds);
        Assert.Null(rZero.DamagePerSecond.Max);
        Assert.False(rZero.DamagePerSecond.HasBounds);
        Assert.DoesNotContain("is the lower bound", rZero.CastInterval.Why);

        // 2. CastCodeWhy != null: CastInterval.Why must not claim ChargeTime + FireTime is the lower bound
        var rNoCode = CombatPreview.Evaluate(Input(Game(), StaffA, 1, Caster(Live(), false)) with
        {
            CastCodeWhy = "not verified (capability combat.preview_cast)",
        });
        Assert.Null(rNoCode.CastInterval.Min);
        Assert.False(rNoCode.CastInterval.HasBounds);
        Assert.Contains("combat.preview_cast", rNoCode.CastInterval.Why);
        Assert.DoesNotContain("is the lower bound", rNoCode.CastInterval.Why);

        // 3. Scaled/null IsChannelingConfig (0xd2a76272 -> null): must not assume non-channelled
        var dScaledCh = Game();
        var cfgScaled = new Dictionary<uint, byte[]?>(dScaledCh.Items[FireballItem].Configs) { [0xd2a76272] = null };
        dScaledCh.Items[FireballItem] = dScaledCh.Items[FireballItem] with { Configs = cfgScaled };
        var rScaledCh = CombatPreview.Evaluate(Input(dScaledCh, StaffA, 1, Caster(Live(), false)));
        Assert.Null(rScaledCh.CastInterval.Min);
        Assert.False(rScaledCh.CastInterval.HasBounds);
        Assert.Null(rScaledCh.DamagePerSecond.Max);
        Assert.False(rScaledCh.DamagePerSecond.HasBounds);

        // 4. NaN/negative cast duration mod: ChargeTime is NotMapped, CastInterval/DPS stay unbounded (no negative/NaN)
        var liveNaN = Live();
        liveNaN[SpellAnalysis.SpellChargeMod] = Bits(float.NaN);
        var rNaN = CombatPreview.Evaluate(Input(Game(), StaffA, 1, Caster(liveNaN, false)));
        Assert.Null(rNaN.ChargeTime.Value);
        Assert.Equal(PreviewGap.NotMapped, rNaN.ChargeTime.Gap);
        Assert.Null(rNaN.CastInterval.Min);
        Assert.False(rNaN.CastInterval.HasBounds);
        Assert.Null(rNaN.DamagePerSecond.Max);
        Assert.False(rNaN.DamagePerSecond.HasBounds);
    }

    [Fact]
    public void PlanSwapHandlesBowArrowSlot9SameSpellSwapAndRefusesSlot9Mismatch()
    {
        PreviewCasterReader.Slot S(uint item, uint pide, uint own = 0) => new(new ItemId(item), pide, own, [], [], 0);
        ItemInstanceRef R(uint item, uint pide) => new(new EntityRef(new EntityId(pide), 5), new ItemId(item));
        const uint BowItem = 0x99990001, ArrowItem = 0x99990002;
        var empty11 = Enumerable.Range(0, 11).Select(_ => S(0, 0)).ToArray();

        // 1. Bow in slot 0, Arrow in slot 9, slot 10 cleanly empty, Fireball equipped -> arrowAt = 9, heldChanges = true, spellRunning = false
        var bow = empty11.ToArray();
        bow[0] = S(BowItem, 8001);
        bow[9] = S(ArrowItem, 8002);
        var (plan, why) = PreviewCasterReader.PlanSwap(bow, StaffA, new ItemId(FireballItem), ItemInstanceRef.None,
            R(BowItem, 8001), R(FireballItem, 7001), () => R(ArrowItem, 8002));
        Assert.Null(why);
        Assert.NotNull(plan);
        Assert.Equal((0, -1, 9, true, false), (plan!.HeldAt, plan.SpellAt, plan.ArrowAt, plan.HeldChanges, plan.SpellRunning));

        // 2. Slot 9 mismatch (equipped arrow differs or is None) -> MUST refuse instead of leaking slot 9 into worn
        var (_, arrowMismatch) = PreviewCasterReader.PlanSwap(bow, StaffA, new ItemId(FireballItem), ItemInstanceRef.None,
            R(BowItem, 8001), R(FireballItem, 7001), () => ItemInstanceRef.None);
        Assert.NotNull(arrowMismatch);
        var (_, arrowOtherPide) = PreviewCasterReader.PlanSwap(bow, StaffA, new ItemId(FireballItem), ItemInstanceRef.None,
            R(BowItem, 8001), R(FireballItem, 7001), () => R(ArrowItem, 8999));
        Assert.NotNull(arrowOtherPide);

        // 3. Slot 9 has Item == None with stray running impact entities while heldChanges == true -> MUST refuse
        var strayArrow = empty11.ToArray();
        strayArrow[0] = S(BowItem, 8001);
        strayArrow[9] = S(0, 0, own: 777);
        var (_, strayWhy) = PreviewCasterReader.PlanSwap(strayArrow, StaffA, new ItemId(FireballItem), ItemInstanceRef.None,
            R(BowItem, 8001), R(FireballItem, 7001), () => ItemInstanceRef.None);
        Assert.NotNull(strayWhy);

        // 4. PreviewSpellInstance targeting a bag copy (7999) while another copy (7001) of the SAME spell is equipped in slot 10 ->
        //    SpellAt == 10, SpellRunning == false so Read takes slot 10 off and puts bag copy's perks on cleanly
        var staffWithSpell = empty11.ToArray();
        staffWithSpell[0] = S(StaffItem, 5101);
        staffWithSpell[10] = S(FireballItem, 7001);
        var (swapCopy, swapCopyWhy) = PreviewCasterReader.PlanSwap(staffWithSpell, StaffA, new ItemId(FireballItem), R(FireballItem, 7999),
            R(StaffItem, 5101), R(FireballItem, 7001), () => ItemInstanceRef.None);
        Assert.Null(swapCopyWhy);
        Assert.Equal((0, 10, -1, false, false), (swapCopy!.HeldAt, swapCopy.SpellAt, swapCopy.ArrowAt, swapCopy.HeldChanges, swapCopy.SpellRunning));
    }

    [Fact]
    public void NegativeModSpreadAndPartialPreviewValueBoundsPreserveMinMaxInvariants()
    {
        // Partial bounds ([Min, null] and [null, Max]) set HasBounds = true; NaN/swapped bounds are sanitized
        var minOnly = PreviewValue.NotMapped("s", "why", 3.0, null);
        Assert.True(minOnly.HasBounds);
        Assert.Equal(3.0, minOnly.Min);
        Assert.Null(minOnly.Max);

        var maxOnly = PreviewValue.NotMapped("dps", "why", null, 50.0);
        Assert.True(maxOnly.HasBounds);
        Assert.Null(maxOnly.Min);
        Assert.Equal(50.0, maxOnly.Max);

        var sanitized = PreviewValue.NotMapped("u", "why", 10.0, 5.0);
        Assert.Equal(5.0, sanitized.Min);
        Assert.Equal(10.0, sanitized.Max);

        var nanBound = PreviewValue.NotMapped("u", "why", double.NaN, double.PositiveInfinity);
        Assert.False(nanBound.HasBounds);
        Assert.Null(nanBound.Min);
        Assert.Null(nanBound.Max);

        // Random bolt with negative damageMod (flips attackMod monotonicity): Hit <= HitMax, CritDamage <= CritDamageMax, Expected.Min <= Expected.Max
        var db = Game();
        V[] boltVars = [.. HitVars, new(0, FloatT, 4), new(0, OpT, 4, U(0)), new(0, FloatT, 4, F(1f)), new(0, FloatT, 4), new(0, OpT, 4, U(2)),
            new(0, FloatT, 4), new(0, FloatT, 4, F(0.5f))];
        uint[] boltCode = [.. Call(ImpactProgramModel.RandomValue, 13), .. Call(ImpactProgramModel.MulValues, 11, 12, 13, 14),
            .. Call(ImpactProgramModel.AddValues, 8, 9, 10, 11), .. HitCall(8), DSelf, Rvm];
        db.Add(Bolt, Blob(Bolt, boltVars, boltCode));
        db.Templates[Bolt] = new PreviewTemplate(Bolt, "Fire_Bolt", Bolt, null, Cfg());
        db.Items[FireballItem] = db.Items[FireballItem] with { PlacedEntity = Bolt };
        var liveNeg = Live();
        liveNeg[SpellAnalysis.DamageMod] = Bits(-1f);
        liveNeg[DmBase] = Bits(-1f);
        var b = CombatPreview.Evaluate(Input(db, StaffA, 1, Caster(liveNeg, false)));
        Assert.True(b.Hit.Value <= b.HitMax.Value);
        Assert.True(b.CritDamage.Value <= b.CritDamageMax.Value);
        Assert.True(b.ExpectedDamagePerCycle.Min <= b.ExpectedDamagePerCycle.Max);
    }

    private sealed class Issue209Data(Data inner, uint chargeSlot, uint magicCritSlot, uint lightSlot, uint mcBase, uint ltBase, uint chBase) : IPreviewData
    {
        public Dictionary<uint, PreviewItemData> Items => inner.Items;
        public Dictionary<Guid, PreviewTemplate> Templates => inner.Templates;
        public Dictionary<Guid, PreviewEffectData> Perks => inner.Perks;
        public void Add(Guid g, byte[] blob) => inner.Add(g, blob);
        public PreviewItemData? Item(uint id) => inner.Item(id);
        public PreviewTemplate? Template(Guid guid) => inner.Template(guid);
        public ImpactProgramModel? Program(Guid guid) => inner.Program(guid);
        public PreviewEffectData? Perk(Guid guid) => inner.Perk(guid);
        public PreviewBuffData? Buff(uint id) => inner.Buff(id);
        public float? PerPoint => inner.PerPoint;
        public uint? CategoryMod(Guid category) => inner.CategoryMod(category);
        private static uint W(uint op, int arg = 0) => op << 16 | (uint)arg;
        public IReadOnlyList<PreviewAttrGroup> Groups { get; } =
        [
            new(SpellAnalysis.IntAttr, [IntAttr], [[]], "Intelligence"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.DamageMod, DmBase, DmMult, DmAdder], [[W(2, 1), W(2, 2), W(8), W(2, 3), W(6)], [], [], []], "DamageMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.CritChance, CcBase, CritAdder, SpellAnalysis.CritDamageMod], [[W(2, 1), W(2, 2), W(6)], [], [], []], "CritChance"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.CritAdderMagic, mcBase, magicCritSlot], [[W(2, 1), W(2, 2), W(6)], [], []], "CritChance_Adder_Magic"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.MagicDamageMod, .. SpellAnalysis.MagicPerType[..6]], Enumerable.Repeat(Array.Empty<uint>(), 7).ToArray(), "MagicDamageMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.MagicPerType[6], ltBase, lightSlot], [[W(2, 1), W(2, 2), W(6)], [], []], "MagicDamageMod_Magical_Lightning"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.SpellChargeMod, chBase, chargeSlot], [[W(2, 1), W(2, 2), W(6)], [], []], "RangedCombat_Spell_ChargeDurationMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.SpellFireMod], [[]], "RangedCombat_Spell_FireDurationMod"),
            new(SpellAnalysis.FloatAttr, [StaffCatMod], [[]], "WeaponCategoryDamageMod_Staff"),
        ];
    }

    [Fact]
    public void TheNativeTableMatchesTheSurvey()
    {
        using var doc = JsonDocument.Parse(File.ReadAllText(NativesPath()));
        var natives = doc.RootElement.GetProperty("natives");
        Assert.Equal(natives.GetArrayLength(), ImpactProgramModel.NativeTable.Count);
        foreach (var n in natives.EnumerateArray())
        {
            var name = n.GetProperty("name").GetString();
            Assert.True(ImpactProgramModel.NativeTable.TryGetValue(Convert.ToUInt32(n.GetProperty("hash").GetString(), 16), out var t), name);
            var args = n.GetProperty("args");
            Assert.Equal(args.GetArrayLength(), t.Argc);
            for (var k = 0; k < t.Argc; k++)
                if (args[k].GetProperty("dir").GetString() != "in") Assert.True((t.Writes >> k & 1) != 0, $"{name} args[{k}]");
        }
    }

    private static string NativesPath([CallerFilePath] string self = "") =>
        Path.GetFullPath(Path.Combine(Path.GetDirectoryName(self)!, "../../../tools/impact/data/natives.json"));
}
