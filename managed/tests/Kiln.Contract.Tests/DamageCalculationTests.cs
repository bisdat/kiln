// SPDX-License-Identifier: MIT
// Combat.OnDamageCalculated (kiln.combat.damage, 0.2.0-dev.32.9, kiln#174) on a fake native table: the parts a handler
// reads, what it may change and how the change reaches the native record, the chain of several mods, a throwing handler,
// the handle and the mod's unload, the joined client, the capability when the service or the build is off; and the
// value types (DamageVector, DamageTypes, the game's rounding). The numbers are kiln#174's Blizzard tick: normal 124,
// crit 179 with crit damage x1.64 (base 85.9375 ice, +44 % bonuses), 203 when crit = hit x crit damage.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("damage")]
public sealed unsafe class DamageCalculationTests : FakeTableTest
{
    private static readonly List<string> Calls = [];
    private static int _setRc;
    private static string _detail = "";
    private static uint _available = 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSet(delegate* unmanaged[Cdecl]<DamageNative.Hit*, void*, void> fn, void* user)
    {
        Calls.Add(fn == null ? "set null" : "set dispatcher");
        return fn == null ? 0 : _setRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeStatus(DamageNative.Status* s)
    {
        s->Available = _available;
        var text = System.Text.Encoding.UTF8.GetBytes(_detail);
        for (var i = 0; i < text.Length && i < DamageNative.DetailSize - 1; i++) s->Detail[i] = text[i];
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeParts(ulong id, float* values, uint count)
    {
        if (id != 42 || count != DamageNative.Types) return 2;
        for (var i = 0; i < DamageNative.Types; i++) values[i] = 0;
        values[(int)DamageType.Cut] = 1f;
        values[(int)DamageType.Ice] = 3f;
        return 0;
    }

    private bool _joined;
    private readonly ModContext _other;

    public DamageCalculationTests()
    {
        Calls.Clear();
        _setRc = 0;
        _detail = "";
        _available = 1;
        DamageDispatch.Reset();
        var t = Alloc<DamageNative.Table>();
        t->Header = new ServiceHeader { Size = (uint)sizeof(DamageNative.Table), Version = 1 };
        t->SetDispatcher = &FakeSet;
        t->GetStatus = &FakeStatus;
        t->EventParts = &FakeParts;
        Serve("kiln.combat.damage", t, typeof(DamageNative), "_t");
        Swap(typeof(ActionSpeedState), nameof(ActionSpeedState.IsJoinedClient), (Func<bool>)(() => _joined));
        _other = HostAccess.CreateContext(new ModInfo("other", "Other", "1.0.0", "."), 78, ".");
    }

    public override void Dispose()
    {
        DamageDispatch.Reset();
        base.Dispose();
    }

    private const int Ice = (int)DamageType.Ice;

    // The Blizzard tick as kiln.combat.damage hands it over: a crit (the game's: hit + 0.64 x base).
    private static DamageNative.Hit Blizzard(bool crit = true)
    {
        var h = new DamageNative.Hit { Size = (uint)sizeof(DamageNative.Hit) };
        h.Flags = DamageNative.FlagPlayerAttacker | DamageNative.FlagRaw | DamageNative.FlagTarget;
        h.Attacker = 1;
        h.Target = 2023;
        h.ImpactId = 0xABC;
        h.ProgramId = 0x62b4d50e;
        h.AttackCategory = 0x24;
        h.Raw[Ice] = 60f;
        h.Base[Ice] = 85.9375f;
        h.HitValue[Ice] = 123.75f;
        var pre = crit ? 123.75f + 0.64f * 85.9375f : 123.75f;
        h.PreTarget[Ice] = pre;
        h.Susceptible[Ice] = pre;
        h.Final[Ice] = pre;
        h.StatScale = 1.4322917f;
        h.WeaponScale = 1f;
        h.AttackMod = 1f;
        h.CritChance = 0.3f;
        h.CritFactor = 1.64f;
        h.RawAmount = -60;
        h.HitAmount = -124;
        h.GameAmount = h.Amount = crit ? -179 : -124;
        h.GameCrit = h.Crit = crit ? (byte)1 : (byte)0;
        return h;
    }

    private static void Run(ref DamageNative.Hit h)
    {
        fixed (DamageNative.Hit* p = &h) DamageDispatch.Run(p);
    }

    [Fact]
    public void A_handler_reads_the_hit_s_parts()
    {
        var seen = "";
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            Assert.Equal(new EntityId(1), hit.Attacker);
            Assert.Equal(new EntityId(2023), hit.Target);
            Assert.True(hit.IsPlayerAttacker);
            Assert.False(hit.IsHealing);
            Assert.False(hit.TargetImmune);
            Assert.True(hit.HasRaw);
            Assert.True(hit.HasPreTarget);
            Assert.Equal(0xABCu, hit.ImpactId);
            Assert.Equal(0x62b4d50eu, hit.ProgramId);
            Assert.Equal(0x24u, hit.AttackCategoryMask);
            Assert.Equal(60f, hit.Raw.Ice);
            Assert.Equal(85.9375f, hit.Base[DamageType.Ice]);
            Assert.Equal(123.75f, hit.Hit.Ice);
            Assert.Equal(178.75f, hit.PreTarget.Ice, 3);
            Assert.Equal(178.75f, hit.Susceptible.Ice, 3);
            Assert.Equal(178.75f, hit.Final.Damage, 3);
            Assert.Equal(1.4322917f, hit.StatScale);
            Assert.Equal(1f, hit.WeaponScale);
            Assert.Equal(1f, hit.AttackMod);
            Assert.Equal(0.3f, hit.CritChance);
            Assert.Equal(1.64f, hit.CritFactor);
            Assert.True(hit.GameCrit);
            Assert.True(hit.Crit);
            Assert.Equal(60, hit.RawAmount);
            Assert.Equal(124, hit.HitAmount);
            Assert.Equal(179, hit.GameAmount);
            Assert.Equal(179, hit.Amount);
            Assert.Equal(-179, hit.HealthChange);
            Assert.Equal(1f, hit.TargetFactor(DamageType.Ice), 3);
            Assert.Equal(1f, hit.TargetFactor(DamageType.Cut));  // no damage there: unknown, 1
            Assert.Equal(0.44f, hit.Bonus(DamageType.Ice), 4);    // ice +30 % and +14 %: added next to the crit
            Assert.Equal(0f, hit.Bonus(DamageType.Cut));
            Assert.False(hit.IsBlocked);
            seen = hit.ToString();  // last: a failed assert above throws into the dispatcher, which logs it
        });
        Assert.Equal(["set dispatcher"], Calls);
        var h = Blizzard();
        Run(ref h);
        Assert.DoesNotContain(Backend.Lines, l => l.Contains("threw", StringComparison.Ordinal));
        Assert.Contains("game 179 crit", seen);
        Assert.Equal(-179, h.Amount);  // nothing changed
        Assert.Equal(1, h.Crit);
    }

    [Fact]
    public void Kiln_174_crit_times_hit_gives_his_expected_203()
    {
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            if (!hit.GameCrit || hit.IsHealing) return;
            var total = 0f;
            foreach (var t in DamageTypes.All) total += hit.Hit[t] * hit.CritFactor * hit.TargetFactor(t);
            hit.Amount = (int)MathF.Round(total, MidpointRounding.AwayFromZero);
        });
        var crit = Blizzard();
        Run(ref crit);
        Assert.Equal(-203, crit.Amount);  // 124 x 1.64 = 203.4 (his table's "hit x critDamage")
        Assert.Equal(1, crit.Crit);
        var normal = Blizzard(crit: false);
        Run(ref normal);
        Assert.Equal(-124, normal.Amount);
    }

    [Fact]
    public void A_handler_decides_the_crit_and_the_flag_reaches_the_record()
    {
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            hit.Crit = true;
            hit.Amount = 250;
        });
        var h = Blizzard(crit: false);
        Run(ref h);
        Assert.Equal(1, h.Crit);
        Assert.Equal(0, h.GameCrit);
        Assert.Equal(-250, h.Amount);
    }

    [Fact]
    public void Handlers_chain_by_priority_and_each_sees_the_amount_the_one_before_left()
    {
        var order = new List<string>();
        using var low = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            order.Add($"low {hit.Amount} game {hit.GameAmount}");
            hit.Amount += 1;
        }, priority: -5);
        HostAccess.Current = _other;
        using var high = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            order.Add($"high {hit.Amount}");
            hit.Amount = 200;
        }, priority: 10);
        using var mid = Combat.OnDamageCalculated((ref DamageCalculation hit) => order.Add($"mid {hit.Amount}"));
        var h = Blizzard();
        Run(ref h);
        Assert.Equal(["high 179", "mid 200", "low 200 game 179"], order);
        Assert.Equal(-201, h.Amount);
        Assert.Equal(["set dispatcher"], Calls);  // one native dispatcher for every handler
    }

    [Fact]
    public void A_throwing_handler_is_skipped_and_the_chain_goes_on()
    {
        var after = 0;
        using var bad = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            hit.Amount = 1;
            hit.Crit = false;
            throw new InvalidOperationException("boom");
        }, priority: 1);
        using var good = Combat.OnDamageCalculated((ref DamageCalculation hit) => after = hit.Amount);
        for (var i = 0; i < 5; i++)
        {
            var h = Blizzard();
            Run(ref h);
            Assert.Equal(1, h.Crit);
        }
        Assert.Equal(179, after);  // a skipped handler leaves the preceding handler's decision intact
        Assert.Equal(3, Backend.Lines.Count(l => l.Contains("OnDamageCalculated handler threw", StringComparison.Ordinal)));
    }

    [Fact]
    public void Disposing_the_last_handler_lets_the_native_dispatcher_go()
    {
        var calls = 0;
        var a = Combat.OnDamageCalculated((ref DamageCalculation _) => calls++);
        var b = Combat.OnDamageCalculated((ref DamageCalculation _) => calls++);
        a.Dispose();
        var h = Blizzard();
        Run(ref h);
        Assert.Equal(1, calls);
        b.Dispose();
        b.Dispose();
        Run(ref h);
        Assert.Equal(1, calls);
        Assert.Equal(["set dispatcher", "set null"], Calls);
        using var c = Combat.OnDamageCalculated((ref DamageCalculation _) => calls++);
        Assert.Equal(["set dispatcher", "set null", "set dispatcher"], Calls);
    }

    [Fact]
    public void A_mod_s_unload_removes_its_handlers()
    {
        var mine = 0;
        var theirs = 0;
        HostAccess.Current = _other;
        _ = Combat.OnDamageCalculated((ref DamageCalculation _) => theirs++);
        HostAccess.Current = Mod;
        using var keep = Combat.OnDamageCalculated((ref DamageCalculation _) => mine++);
        _other.Retire();
        var h = Blizzard();
        Run(ref h);
        Assert.Equal((1, 0), (mine, theirs));
    }

    [Fact]
    public void A_blocked_hit_reads_zero_and_a_handler_may_give_it_an_amount()
    {
        var read = (false, -1, -1);
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            read = (hit.IsBlocked, hit.GameAmount, hit.HitAmount);
            hit.Amount = 12;  // chip damage through the block: the mod's choice
        });
        var h = Blizzard(crit: false);
        h.Flags |= DamageNative.FlagBlocked;
        h.GameAmount = h.Amount = 0;
        Run(ref h);
        Assert.Equal((true, 0, 124), read);
        Assert.Equal(-12, h.Amount);  // a damage hit: the native amount is negative
    }

    [Fact]
    public void A_backstab_crit_shows_its_bonus_apart_from_the_crit()
    {
        // kiln#174 run H: hammer 138 blunt, a backstab crit = 138 x (1.5 + 0.1) = 220.8 -> 221
        var read = (false, 0f, 0f, 0f);
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
            read = (hit.IsBackstab, hit.BackstabBonus(DamageType.Blunt), hit.Bonus(DamageType.Blunt), hit.BackstabBonus(DamageType.Ice)));
        var h = new DamageNative.Hit { Flags = DamageNative.FlagBackstab | DamageNative.FlagRaw | DamageNative.FlagTarget, CritFactor = 1.5f, GameCrit = 1, Crit = 1 };
        const int blunt = (int)DamageType.Blunt;
        h.Base[blunt] = 138f;
        h.HitValue[blunt] = 138f;
        h.PreTarget[blunt] = 138f + 0.5f * 138f + 0.1f * 138f;
        h.Final[blunt] = h.PreTarget[blunt];
        h.GameAmount = h.Amount = -221;
        Run(ref h);
        Assert.True(read.Item1);
        Assert.Equal(0.1f, read.Item2, 4);
        Assert.Equal(0f, read.Item3);
        Assert.Equal(0f, read.Item4);
    }

    [Fact]
    public void Crit_sample_preserves_backstab_and_does_not_undo_blocks_or_visceral_kills()
    {
        var method = typeof(global::CritMultiplies.CritMultipliesMod).GetMethod("Crit",
            System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)!;
        var sample = method.CreateDelegate<DamageCalculationHandler>();
        var h = Blizzard();
        h.Flags |= DamageNative.FlagBackstab;
        h.PreTarget[Ice] += 0.1f * h.Base[Ice];
        h.Final[Ice] = h.PreTarget[Ice];
        var calc = new DamageCalculation(&h);
        sample(ref calc);
        Assert.Equal(212, calc.Amount);  // 123.75 x 1.64 + 0.1 x 85.9375, backstab preserved
        h.Flags |= DamageNative.FlagBlocked;
        h.GameAmount = h.Amount = 0;
        sample(ref calc);
        Assert.Equal(0, calc.Amount);
        h.Flags = DamageNative.FlagPlayerAttacker | DamageNative.FlagVisceral;
        h.GameAmount = h.Amount = -1000;
        sample(ref calc);
        Assert.Equal(1000, calc.Amount);
    }

    [Fact]
    public void Healing_hits_keep_a_positive_amount()
    {
        var read = (false, 0);
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            read = (hit.IsHealing, hit.Amount);
            hit.Amount = 55;
        });
        var h = new DamageNative.Hit { Flags = DamageNative.FlagHealing, GameAmount = 40, Amount = 40, HitAmount = 40 };
        h.HitValue[(int)DamageType.Healing] = 40f;
        Run(ref h);
        Assert.Equal((true, 40), read);
        Assert.Equal(55, h.Amount);
    }

    [Fact]
    public void Negative_amounts_count_as_zero_and_HealthChange_is_the_raw_sign()
    {
        var clamped = -1;
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation hit) =>
        {
            hit.Amount = -20;
            clamped = hit.Amount;
            hit.HealthChange = 12;  // a mod turning the hit into a heal
        });
        var h = Blizzard();
        Run(ref h);
        Assert.Equal(0, clamped);
        Assert.Equal(12, h.Amount);
    }

    [Fact]
    public void A_joined_client_keeps_the_handler_and_installs_nothing()
    {
        _joined = true;
        var calls = 0;
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation _) => calls++);
        Assert.Empty(Calls);
        Assert.Equal(1, DamageDispatch.Count);
    }

    [Fact]
    public void Off_on_this_build_names_the_row_and_the_reason()
    {
        _setRc = DamageNative.ErrUnavailable;
        _available = 0;
        _detail = "sigdb combat.damage_calc did not resolve on this build (applyDamage's sites or frame slots)";
        var e = Assert.Throws<KilnUnavailableException>(() => Combat.OnDamageCalculated((ref DamageCalculation _) => { }));
        Assert.Equal("combat.damage_calc", e.Capability);
        Assert.Contains("applyDamage", e.Message);
        Assert.Equal(0, DamageDispatch.Count);
    }

    [Fact]
    public void Without_the_service_the_call_names_the_row()
    {
        Swap(typeof(DamageNative), "_t", Box<DamageNative.Table>(null));
        Backend.Tables.Remove("kiln.combat.damage");
        var e = Assert.Throws<KilnUnavailableException>(() => Combat.OnDamageCalculated((ref DamageCalculation _) => { }));
        Assert.Equal("combat.damage_calc", e.Capability);
        Assert.Contains("not loaded", e.Message);
    }

    // ---- the item the hit came from (since 0.2.0-dev.32.37) ----

    [Fact]
    public void A_handler_reads_the_weapon_and_ammunition_and_scales_its_own_bow()
    {
        var myBow = new ItemId(0xB0B0B0B0);
        var seen = new List<(EntityId Source, ItemId Weapon, ItemId Ammo)>();
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation h) =>
        {
            seen.Add((h.Source, h.Weapon, h.Ammunition));
            if (h.Weapon == myBow) h.Amount = (int)(h.Amount * 1.2f);
        });
        var shot = Blizzard(crit: false);  // 124
        shot.Source = 0x5002;
        shot.Weapon = myBow.Value;
        shot.Ammunition = 0xA770A770;
        Run(ref shot);
        Assert.Equal(-148, shot.Amount);  // 124 x 1.2
        var swing = Blizzard(crit: false);
        swing.Source = 0x5001;
        swing.Weapon = 0x5A0D5A0D;
        Run(ref swing);
        Assert.Equal(-124, swing.Amount);  // another weapon: the game's
        var creature = Blizzard(crit: false);  // no record of the source: unknown
        Run(ref creature);
        Assert.Equal([(new EntityId(0x5002), myBow, new ItemId(0xA770A770)), (new EntityId(0x5001), new ItemId(0x5A0D5A0D), ItemId.None),
                      (EntityId.None, ItemId.None, ItemId.None)], seen);
    }

    [Fact]
    public void A_hit_from_an_older_kiln_combat_dll_has_no_weapon()
    {
        // a 384-byte record (0.2.0-dev.32.9 to .36): whatever follows it is not read
        ItemId weapon = new(1), ammo = new(1);
        var source = new EntityId(1);
        using var sub = Combat.OnDamageCalculated((ref DamageCalculation h) => (source, weapon, ammo) = (h.Source, h.Weapon, h.Ammunition));
        var old = Blizzard();
        old.Size = DamageNative.SizeV1;
        old.Source = 0x5002;
        old.Weapon = 0xB0B0B0B0;
        old.Ammunition = 0xA770A770;
        Run(ref old);
        Assert.Equal((EntityId.None, ItemId.None, ItemId.None), (source, weapon, ammo));
    }

    [Fact]
    public void The_mirrors_are_the_native_sizes()
    {
        Assert.Equal(400, sizeof(DamageNative.Hit));  // 384 until 0.2.0-dev.32.36, then source, weapon, ammunition
        Assert.Equal(384u, DamageNative.SizeV1);
        Assert.Equal(384, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.Source)));
        Assert.Equal(388, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.Weapon)));
        Assert.Equal(392, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.Ammunition)));
        Assert.Equal(256, sizeof(DamageNative.Status));
        Assert.Equal(DamageTypes.Count, DamageNative.Types);
        // the header's layout: 8 words, 6 vectors of 13 floats, 5 floats, then the sums
        Assert.Equal(0x20, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.Raw)));
        Assert.Equal(0x20 + 6 * 52, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.StatScale)));
        Assert.Equal(364, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.RawAmount)));
        Assert.Equal(376, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.Amount)));
        Assert.Equal(380, (int)Marshal.OffsetOf<DamageNative.Hit>(nameof(DamageNative.Hit.GameCrit)));
    }

    [Fact]
    public void Per_type_amounts_round_to_the_current_total_without_changing_engine_vectors()
    {
        var h = Blizzard();
        h.Final[Ice] = 64.5f;
        h.Final[(int)DamageType.Cut] = 64.5f;
        h.GameAmount = h.Amount = -129;
        var calc = new DamageCalculation(&h);
        Assert.Equal(65, calc.DamageByType[DamageType.Cut]);  // equal remainders: type order wins
        Assert.Equal(64, calc.DamageByType[DamageType.Ice]);
        Assert.Equal(129, calc.DamageByType.Total);
        calc.Amount = 7;
        Assert.Equal(4, calc.DamageByType[DamageType.Cut]);
        Assert.Equal(3, calc.DamageByType[DamageType.Ice]);
        Assert.Equal(7, calc.DamageByType.Total);
        Assert.Equal(64.5f, calc.Final.Cut);
        calc.HealthChange = 12;
        Assert.Equal(12, calc.DamageByType[DamageType.Healing]);
        h.Flags |= DamageNative.FlagImmune;
        Assert.Equal(0, calc.DamageByType.Total);
    }

    [Fact]
    public void Hurt_per_type_amounts_follow_edits_cancellation_and_untyped_hits()
    {
        var e = new CombatNative.Event { Amount = 130, Kind = CombatNative.Hurt };
        var hurt = new EntityHurtEvent(e, new DamageVector([1f, 0f, 0f, 0f, 1f]));
        Assert.Equal(65, hurt.DamageByType[DamageType.Cut]);
        Assert.Equal(65, hurt.DamageByType[DamageType.Ice]);
        hurt.Amount = 131;
        Assert.Equal(66, hurt.DamageByType[DamageType.Cut]);
        Assert.Equal(65, hurt.DamageByType[DamageType.Ice]);
        Assert.Equal(131, hurt.DamageByType.Total);
        hurt.Cancel();
        Assert.Equal(0, hurt.DamageByType.Total);
        var untyped = new EntityHurtEvent(e);
        Assert.Equal(130, untyped.DamageByType.Unattributed);
        Assert.Equal(130, untyped.DamageByType.Total);
        var huge = new EntityHurtEvent(e, new DamageVector([1f, 1f, 1f]));
        huge.Amount = int.MaxValue;
        Assert.Equal(int.MaxValue, huge.DamageByType.Total);
        e.Id = 42;
        var transported = new EntityHurtEvent(e);
        Assert.Equal(33, transported.DamageByType[DamageType.Cut]);
        Assert.Equal(97, transported.DamageByType[DamageType.Ice]);
        Assert.Equal(130, transported.DamageByType.Total);
        // A short older damage table has no event_parts member: never read past its header size.
        DamageNative.T->Header.Size = (uint)sizeof(ServiceHeader) + 2 * (uint)sizeof(void*);
        Assert.Equal(130, new EntityHurtEvent(e).DamageByType.Unattributed);
    }

    [Fact]
    public void Damage_vectors_types_and_the_game_s_rounding()
    {
        Span<float> v = stackalloc float[DamageTypes.Count];
        v[(int)DamageType.Cut] = 81f;
        v[(int)DamageType.Ice] = 61f;
        v[(int)DamageType.Healing] = 5f;
        var d = new DamageVector(v);
        Assert.Equal(81f, d.Cut);
        Assert.Equal(61f, d[DamageType.Ice]);
        Assert.Equal(142f, d.Damage);  // healing is not damage
        Assert.Equal(0f, d[(DamageType)99]);
        Assert.Equal("Cut 81, Ice 61, Healing 5", d.ToString());
        Assert.Equal("none", default(DamageVector).ToString());
        Assert.Equal(-137, DamageCalculation.HealthChangeOf(d));  // |5| - 142
        Assert.Equal(-1, DamageCalculation.HealthChangeOf(new DamageVector([0.5f])));   // half away from zero
        Assert.Equal(0, DamageCalculation.HealthChangeOf(new DamageVector([0.49f])));
        Assert.Equal(13, DamageTypes.All.Count);
        Assert.Equal(DamageType.Explosion, DamageTypes.All[12]);
        Assert.Equal("Lightning", DamageTypes.DisplayNameOf(DamageType.Lightning));
        Assert.Equal("Damage type 40", DamageTypes.DisplayNameOf((DamageType)40));
        foreach (var t in DamageTypes.All) Assert.False(string.IsNullOrEmpty(DamageTypes.DisplayNameOf(t)));
    }

    [Fact]
    public void Gem_tracking_installs_dispatcher_without_mod_handlers_and_captures_negative_damage_amounts()
    {
        var seen = new List<(uint ImpactId, EntityId Target, float Fire, int Amount)>();
        var oldObserver = DamageDispatch.GemDamageCalcObserver;
        DamageDispatch.GemDamageCalcObserver = (id, target, parts, amount) => seen.Add((id, target, parts.Fire, amount));
        try
        {
            Combat.SetGemDamageTracking(damaged: true, died: true);
            Assert.Equal(["set dispatcher"], Calls);

            // Damage hits have negative native Amount; zero/healing/immune hits must not trigger observer.
            var dmg = Blizzard(crit: false);
            dmg.Final[(int)DamageType.Fire] = 50f;
            dmg.Final[Ice] = 0f;
            dmg.Amount = -124;
            Run(ref dmg);
            Assert.Single(seen);
            Assert.Equal((0xABCu, new EntityId(2023), 50f, 124), seen[0]);

            var heal = new DamageNative.Hit { Flags = DamageNative.FlagHealing, ImpactId = 0x101, Target = 2023, Amount = 40 };
            Run(ref heal);
            var immune = dmg with { Flags = dmg.Flags | DamageNative.FlagImmune };
            Run(ref immune);
            Assert.Single(seen);

            // Disposing a mod's OnDamageCalculated handler keeps dispatcher installed while gem tracking is active.
            var sub = Combat.OnDamageCalculated((ref DamageCalculation _) => { });
            sub.Dispose();
            Assert.Equal(["set dispatcher"], Calls);

            // Turning gem tracking off when no mod handlers remain releases native dispatcher.
            Combat.SetGemDamageTracking(damaged: false, died: false);
            Assert.Equal(["set dispatcher", "set null"], Calls);
        }
        finally
        {
            DamageDispatch.GemDamageCalcObserver = oldObserver;
            Combat.SetGemDamageTracking(false, false);
        }
    }

    [Fact]
    public void Gem_tracker_rehooks_service_tick_after_ServiceTick_Reset()
    {
        try
        {
            GemDamageTracker.EnsureActivated();
            Step();
            var tickField = typeof(GemDamageTracker).GetField("_trackerTick", System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!;
            var t1 = (ulong)tickField.GetValue(null)!;
            Assert.True(t1 >= 1ul);

            ServiceTick.Reset();
            ServiceTick.AutoStartEnabled = false;
            GemDamageTracker.EnsureActivated();
            Step();
            var t2 = (ulong)tickField.GetValue(null)!;
            Assert.True(t2 > t1);
        }
        finally
        {
            GemDamageTracker.ResetForTests();
        }
    }
}
