// SPDX-License-Identifier: MIT
// Abilities.SpecialAbility without the game: the C ABI layouts (native/core/abi/services/kiln_special_ability.h) and
// the record mapping (kiln#259).
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed unsafe class SpecialAbilityTests
{
    [Fact]
    public void AbiStructLayoutsMatchC11()
    {
        Assert.Equal(40, sizeof(SpecialAbilityNative.Record));
        Assert.Equal(40 + SpecialAbilityNative.ReasonMax, sizeof(SpecialAbilityNative.Status));
        Assert.Equal(8 + 3 * 8, sizeof(SpecialAbilityNative.Table));
    }

    [Fact]
    public void RecordMapsWorldFiredAndValues()
    {
        var full = SpecialAbilityNative.ToFull(new SpecialAbilityNative.Record
        {
            Entity = 7, World = 1, Flags = 1, Previous = 40, Value = 60, Max = 100, Seq = 3,
        });
        Assert.Equal(new EntityId(7), full.Entity);
        Assert.Equal(SpecialAbilityWorld.Prediction, full.World);
        Assert.True(full.Fired);
        Assert.Equal(60, full.Value);
        Assert.Equal(3UL, full.Sequence);
        Assert.Contains("fired", full.DisplayName);
        Assert.False(string.IsNullOrEmpty(default(SpecialAbilityFull).DisplayName));
        Assert.Equal(SpecialAbilityWorld.Server, SpecialAbilityNative.ToFull(default).World);
    }
}
