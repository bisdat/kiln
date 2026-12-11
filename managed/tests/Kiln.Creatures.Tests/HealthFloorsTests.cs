// SPDX-License-Identifier: MIT
// /creature set <e> min-health and max-health, /creature dummy (0.2.0-dev.32.37): the floor's arithmetic and max-health's value.
using Kiln;
using Xunit;

namespace Kiln.CreaturesTests;

public sealed class HealthFloorsTests
{
    [Theory]
    [InlineData(100, 30, 1, 30)]   // above the floor: the whole hit
    [InlineData(20, 30, 1, 19)]    // would kill: down to the floor
    [InlineData(1, 30, 1, 0)]      // at the floor: nothing
    [InlineData(60, 30, 50, 10)]   // a higher floor
    [InlineData(40, 30, 50, 0)]    // already under it: nothing more
    [InlineData(-1, 30, 1, 30)]    // unknown health: unchanged
    public void A_hit_never_takes_health_below_the_floor(int before, int amount, int min, int expected) =>
        Assert.Equal(expected, HealthFloors.Clamp(before, amount, min));

    [Theory]
    [InlineData(70, 100, 1, false)]
    [InlineData(50, 100, 1, true)]   // half: refilled
    [InlineData(1, 100, 1, true)]    // at the floor
    [InlineData(1, 0, 1, true)]
    public void A_dummy_refills_once_it_is_low(int after, int max, int min, bool expected) =>
        Assert.Equal(expected, HealthFloors.NeedsRefill(after, max, min));

    [Fact]
    public void Max_health_takes_a_number_or_a_factor_of_the_creatures_own()
    {
        Assert.Equal(5000, HealthFloors.MaxHealthTarget("5000", 99));
        Assert.Equal(990, HealthFloors.MaxHealthTarget("x10", 99));
        Assert.Equal(149, HealthFloors.MaxHealthTarget("X1.5", 99));
        Assert.Throws<FormatException>(() => HealthFloors.MaxHealthTarget("0", 99));
        Assert.Throws<FormatException>(() => HealthFloors.MaxHealthTarget("x0", 99));
        Assert.Throws<FormatException>(() => HealthFloors.MaxHealthTarget("x2", 0));
        Assert.Throws<FormatException>(() => HealthFloors.MaxHealthTarget("lots", 99));
    }
}
