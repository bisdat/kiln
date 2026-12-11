// SPDX-License-Identifier: MIT
// Resistances past 100% (0.2.0-dev.32.37): the clamp Kiln puts in once a status adds a resistance. Lab: fire resist 0.9 + 0.5
// healed a Vukah 12 from a 30 fire blast before it (server 27235125, lab-answers run1).
using Kiln;
using Xunit;

namespace Kiln.BlockTests;

public sealed class ResistOverflowTests
{
    [Theory]
    [InlineData(false, 12, 0)]     // a damage hit the target's resistances turned into a heal: nothing
    [InlineData(false, -30, -30)]  // ordinary damage stands
    [InlineData(false, 0, 0)]
    [InlineData(true, 25, 25)]     // a healing hit heals
    [InlineData(true, -5, -5)]
    public void A_hit_that_is_not_a_heal_never_heals(bool isHealing, int change, int expected) =>
        Assert.Equal(expected, ResistOverflow.Clamp(isHealing, change));

    [Fact]
    public void Only_a_status_that_adds_a_resistance_asks_for_it()
    {
        Assert.True(ResistOverflow.Adds(new Dictionary<Stat, double> { [Stat.ResistFire] = 0.5 }));
        Assert.True(ResistOverflow.Adds(new Dictionary<Stat, double> { [Stat.MoveSpeed] = 0.1, [Stat.ResistPhysical] = 0.2 }));
        Assert.False(ResistOverflow.Adds(new Dictionary<Stat, double> { [Stat.ResistFire] = -0.25 }));  // a vulnerability
        Assert.False(ResistOverflow.Adds(new Dictionary<Stat, double> { [Stat.MoveSpeed] = 0.5, [Stat.Strength] = 5 }));
        Assert.False(ResistOverflow.Adds(new Dictionary<Stat, double>()));
    }
}
