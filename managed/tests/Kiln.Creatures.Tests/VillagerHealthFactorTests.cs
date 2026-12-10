// SPDX-License-Identifier: MIT
// GameVillagerCombat.Values and Clear over a fake kiln.creatures table:
// verifies the exact native calls for same-level HealthFactor changes, HealthFactor reset to 1.0,
// and Stand -> Fight with the same level and a new factor (no double-scaling, clean reset).
using System.Globalization;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.CreaturesTests;

[Collection("VillagerHealthFactor")]
public sealed unsafe class VillagerHealthFactorTests
{
    private const string HealthScaleComp = "EnemyScaling";
    private const string HealthScalePath = "enemyLevelScaling.healthScaleFactor";

    private sealed class FakeNativeState
    {
        public double TemplateHealthScale = 1.2;
        public readonly Dictionary<(ulong Owner, uint Entity, string Comp, string Path), string> AiLayers = [];
        public readonly Dictionary<(ulong Owner, uint Entity, uint Field), double> FieldLayers = [];
        public readonly List<string> Calls = [];

        public string EffectiveHealthScale(uint entity, out bool isPrivate)
        {
            foreach (var (k, v) in AiLayers)
            {
                if (k.Entity == entity &&
                    k.Comp.Equals(HealthScaleComp, StringComparison.OrdinalIgnoreCase) &&
                    k.Path.Equals(HealthScalePath, StringComparison.OrdinalIgnoreCase))
                {
                    isPrivate = true;
                    return v;
                }
            }
            isPrivate = false;
            return TemplateHealthScale.ToString("R", CultureInfo.InvariantCulture);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct RawStr
    {
        public byte* Ptr;
        public nuint Len;
    }

    private static FakeNativeState? _state;

    private static string ReadStr(RawStr s) =>
        s.Ptr == null || s.Len == 0 ? "" : Encoding.UTF8.GetString(s.Ptr, (int)s.Len);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSet(ulong owner, uint e, uint field, uint index, CreaturesNative.Value* v)
    {
        var s = _state!;
        s.FieldLayers[(owner, e, field)] = v->Number;
        s.Calls.Add($"Set({field}={v->Number.ToString("R", CultureInfo.InvariantCulture)})");
        return CreaturesNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeReset(ulong owner, uint e, uint field, uint index, uint* count)
    {
        var s = _state!;
        var removed = 0u;
        foreach (var k in s.FieldLayers.Keys.Where(k => k.Owner == owner && k.Entity == e && (field == 0 || k.Field == field)).ToList())
        {
            s.FieldLayers.Remove(k);
            removed++;
        }
        if (count != null) *count = removed;
        s.Calls.Add($"Reset({field}):{removed}");
        return CreaturesNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeAiSet(ulong owner, uint e, RawStr comp, RawStr path, RawStr value)
    {
        var s = _state!;
        var c = ReadStr(comp);
        var p = ReadStr(path);
        var v = ReadStr(value);
        s.AiLayers[(owner, e, c, p)] = v;
        s.Calls.Add($"AiSet({c}.{p}={v})");
        return CreaturesNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeAiGet(uint e, RawStr comp, RawStr path, byte* buf, nuint cap, nuint* len, uint* isPrivate)
    {
        var s = _state!;
        var c = ReadStr(comp);
        var p = ReadStr(path);
        string val;
        bool priv;
        if (c.Equals(HealthScaleComp, StringComparison.OrdinalIgnoreCase) &&
            p.Equals(HealthScalePath, StringComparison.OrdinalIgnoreCase))
        {
            val = s.EffectiveHealthScale(e, out priv);
        }
        else
        {
            priv = false;
            val = "0";
        }
        var bytes = Encoding.UTF8.GetBytes(val);
        if (len != null) *len = (nuint)bytes.Length;
        if (isPrivate != null) *isPrivate = priv ? 1u : 0u;
        if (buf == null || cap < (nuint)(bytes.Length + 1)) return CreaturesNative.BufferTooSmall;
        Marshal.Copy(bytes, 0, (nint)buf, bytes.Length);
        buf[bytes.Length] = 0;
        s.Calls.Add($"AiGet({c}.{p})={val}");
        return CreaturesNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeAiReset(ulong owner, uint e, RawStr comp, RawStr path, uint* count)
    {
        var s = _state!;
        var c = ReadStr(comp);
        var p = ReadStr(path);
        var removed = 0u;
        foreach (var k in s.AiLayers.Keys.Where(k =>
                     k.Owner == owner && k.Entity == e &&
                     (c.Length == 0 || k.Comp.Equals(c, StringComparison.OrdinalIgnoreCase)) &&
                     (p.Length == 0 || k.Path.Equals(p, StringComparison.OrdinalIgnoreCase))).ToList())
        {
            s.AiLayers.Remove(k);
            removed++;
        }
        if (count != null) *count = removed;
        s.Calls.Add($"AiReset({c}.{p}):{removed}");
        return CreaturesNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetReady(ulong owner, uint e, uint mode) => CreaturesNative.Ok;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetAttackOverride(ulong owner, uint e, CreaturesNative.AttackOverride* o) => CreaturesNative.Ok;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeAiSwitchGet(uint e, uint* on)
    {
        if (on != null) *on = 1;
        return CreaturesNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeAiSwitch(ulong owner, uint e, uint on) => CreaturesNative.Ok;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeTargetPrefer(ulong owner, uint e, uint target, float seconds) => CreaturesNative.Ok;

    private static void WithFakeCreatures(Action<KilnHarness, GameVillagerCombat, FakeNativeState, EntityId> run)
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        kiln.Step(1);
        var villager = kiln.Entities.Create(new WorldPosition(100, 50, 100));

        var table = (CreaturesNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(CreaturesNative.Table));
        ((uint*)table)[0] = (uint)sizeof(CreaturesNative.Table);
        ((uint*)table)[1] = 1;
        table->Set = &FakeSet;
        table->Reset = &FakeReset;
        *(nint*)&table->AiSet = (nint)(delegate* unmanaged[Cdecl]<ulong, uint, RawStr, RawStr, RawStr, int>)&FakeAiSet;
        *(nint*)&table->AiGet = (nint)(delegate* unmanaged[Cdecl]<uint, RawStr, RawStr, byte*, nuint, nuint*, uint*, int>)&FakeAiGet;
        *(nint*)&table->AiReset = (nint)(delegate* unmanaged[Cdecl]<ulong, uint, RawStr, RawStr, uint*, int>)&FakeAiReset;
        table->SetReady = &FakeSetReady;
        table->SetAttackOverride = &FakeSetAttackOverride;
        table->AiSwitchGet = &FakeAiSwitchGet;
        table->AiSwitch = &FakeAiSwitch;
        table->TargetPrefer = &FakeTargetPrefer;

        var restore = new List<(FieldInfo Field, object? Was)>();
        void Swap(Type type, string field, object? value)
        {
            var f = type.GetField(field, BindingFlags.Static | BindingFlags.NonPublic)
                ?? throw new MissingFieldException(type.Name, field);
            restore.Add((f, f.GetValue(null)));
            f.SetValue(null, value);
        }

        _state = new FakeNativeState();
        try
        {
            Swap(typeof(CreaturesNative), "_t", Pointer.Box(table, typeof(CreaturesNative.Table*)));
            Swap(typeof(Creatures), "_listening", 1);
            var game = new GameVillagerCombat();
            kiln.Run(() => run(kiln, game, _state, villager));
        }
        finally
        {
            _state = null;
            for (var i = restore.Count - 1; i >= 0; i--)
                restore[i].Field.SetValue(null, restore[i].Was);
            NativeMemory.Free(table);
        }
    }

    [Fact]
    public void Same_level_health_factor_changes_reset_to_base_first_and_never_compound()
    {
        WithFakeCreatures((_, game, s, v) =>
        {
            var arsenal = new Guid("11111111-1111-1111-1111-111111111111");

            // First Fight: level 4, HealthFactor 2.0 -> 1.2 * 2.0 = 2.4
            game.Values(v, level: 4, healthFactor: 2.0, damageFactor: 1.5, VillagerFightStyle.SwordAndShield, arsenal);
            Assert.Equal(2.4, double.Parse(s.EffectiveHealthScale(v.Value, out var priv1), CultureInfo.InvariantCulture), 6);
            Assert.True(priv1);
            Assert.Equal(4.0, s.FieldLayers[(GameVillagerCombat.Owner.Native, v.Value, CreaturesNative.Level)]);

            // Second Fight at SAME level 4, new HealthFactor 6.04 -> must reset 2.4 -> 1.2 first, then set 1.2 * 6.04 = 7.248
            s.Calls.Clear();
            game.Values(v, level: 4, healthFactor: 6.04, damageFactor: 1.5, VillagerFightStyle.SwordAndShield, arsenal);
            Assert.Equal(1.2 * 6.04, double.Parse(s.EffectiveHealthScale(v.Value, out var priv2), CultureInfo.InvariantCulture), 6);
            Assert.True(priv2);
            var iReset = s.Calls.FindIndex(c => c.StartsWith($"AiReset({HealthScaleComp}.{HealthScalePath})", StringComparison.Ordinal));
            var iGet = s.Calls.FindIndex(c => c.StartsWith($"AiGet({HealthScaleComp}.{HealthScalePath})", StringComparison.Ordinal));
            var iSet = s.Calls.FindIndex(c => c.StartsWith($"AiSet({HealthScaleComp}.{HealthScalePath}=", StringComparison.Ordinal));
            var iLevel = s.Calls.FindIndex(c => c == $"Set({CreaturesNative.Level}=4)");
            Assert.True(iReset >= 0 && iReset < iGet && iGet < iSet && iSet < iLevel,
                $"expected AiReset < AiGet < AiSet < Level, got: {string.Join(", ", s.Calls)}");
        });
    }

    [Fact]
    public void Health_factor_reset_to_one_drops_the_private_override_and_rewrites_level()
    {
        WithFakeCreatures((_, game, s, v) =>
        {
            var arsenal = new Guid("11111111-1111-1111-1111-111111111111");

            game.Values(v, level: 4, healthFactor: 6.04, damageFactor: 1.0, VillagerFightStyle.SwordAndShield, arsenal);
            Assert.True(s.EffectiveHealthScale(v.Value, out var privBefore).Length > 0 && privBefore);

            // Returning HealthFactor to 1.0 at the same level drops the EnemyScaling override and sets Level
            s.Calls.Clear();
            game.Values(v, level: 4, healthFactor: 1.0, damageFactor: 1.0, VillagerFightStyle.SwordAndShield, arsenal);
            Assert.Equal(1.2, double.Parse(s.EffectiveHealthScale(v.Value, out var privAfter), CultureInfo.InvariantCulture), 6);
            Assert.False(privAfter);
            Assert.Contains($"AiReset({HealthScaleComp}.{HealthScalePath}):1", s.Calls);
            Assert.DoesNotContain(s.Calls, c => c.StartsWith($"AiSet({HealthScaleComp}.{HealthScalePath}=", StringComparison.Ordinal));
            Assert.Contains($"Set({CreaturesNative.Level}=4)", s.Calls);
        });
    }

    [Fact]
    public void Stand_clears_layers_and_following_fight_at_same_level_applies_new_factor()
    {
        WithFakeCreatures((_, game, s, v) =>
        {
            var arsenal = new Guid("11111111-1111-1111-1111-111111111111");

            game.Values(v, level: 4, healthFactor: 2.0, damageFactor: 1.0, VillagerFightStyle.SwordAndShield, arsenal);
            Assert.Equal(2.4, double.Parse(s.EffectiveHealthScale(v.Value, out bool _), CultureInfo.InvariantCulture), 6);

            // Stand -> Clear -> CreatureRef.Reset drops both field layers (Level, Damage) and AI copies (EnemyScaling, Arsenal)
            s.Calls.Clear();
            game.Clear(v);
            Assert.Equal(1.2, double.Parse(s.EffectiveHealthScale(v.Value, out var privAfterStand), CultureInfo.InvariantCulture), 6);
            Assert.False(privAfterStand);
            Assert.Empty(s.FieldLayers);
            Assert.Empty(s.AiLayers);
            Assert.Contains("Reset(0):2", s.Calls);
            Assert.Contains("AiReset(.):2", s.Calls);

            // Subsequent Fight at the same level 4 with a new factor 6.04
            s.Calls.Clear();
            game.Values(v, level: 4, healthFactor: 6.04, damageFactor: 1.0, VillagerFightStyle.SwordAndShield, arsenal);
            Assert.Equal(1.2 * 6.04, double.Parse(s.EffectiveHealthScale(v.Value, out var privFight2), CultureInfo.InvariantCulture), 6);
            Assert.True(privFight2);
            Assert.Equal(4.0, s.FieldLayers[(GameVillagerCombat.Owner.Native, v.Value, CreaturesNative.Level)]);
            Assert.Contains($"Set({CreaturesNative.Level}=4)", s.Calls);
        });
    }
}
