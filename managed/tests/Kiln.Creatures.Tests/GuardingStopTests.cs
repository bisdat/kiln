// SPDX-License-Identifier: MIT
// Guarding.PumpStopsCore: verifies that stopping a guard whose enemy brain is already off (downed or standing down)
// completes with zero retries and zero "StopGuardingEvent sent 4x" warnings once native clears guardEntityId, while
// genuine stop failures on an active guard still retry 4x and log the warning.
using Xunit;

namespace Kiln.CreaturesTests;

[Collection("GuardingStops")]
public sealed class GuardingStopTests : IDisposable
{
    public GuardingStopTests() => Guarding.ResetStopsForTests();
    public void Dispose() => Guarding.ResetStopsForTests();

    [Fact]
    public void Cleared_guard_completes_without_retries_or_warning()
    {
        var guard = new EntityId(1268);
        var player = new EntityId(1);
        uint gameGuard = 0;  // native cleared guardEntityId immediately because enemy01 was disabled
        var sends = 0;
        var logs = new List<string>();

        Guarding.StopSentAt(guard, player, 1_000);
        Guarding.PumpStopsCore(1_400, _ => gameGuard, (_, _) => sends++, logs.Add);

        Assert.Equal(0, Guarding.PendingStopCount);
        Assert.Equal(0, sends);
        Assert.Empty(logs);
    }

    [Fact]
    public void Delayed_clear_on_retry_completes_without_4x_warning()
    {
        var guard = new EntityId(1268);
        var player = new EntityId(1);
        uint gameGuard = 1;  // initial stop was skipped when AI turned off in same tick; retry #2 clears it
        var sends = 0;
        var logs = new List<string>();

        Guarding.StopSentAt(guard, player, 1_000);
        Guarding.PumpStopsCore(1_500, _ => gameGuard, (_, _) => { sends++; gameGuard = 0; }, logs.Add);
        Assert.Equal(1, Guarding.PendingStopCount);
        Assert.Equal(0, sends);

        Guarding.PumpStopsCore(2_000, _ => gameGuard, (_, _) => { sends++; gameGuard = 0; }, logs.Add);
        Assert.Equal(1, sends);

        Guarding.PumpStopsCore(2_400, _ => gameGuard, (_, _) => sends++, logs.Add);
        Assert.Equal(0, Guarding.PendingStopCount);
        Assert.Empty(logs);
    }

    [Fact]
    public void Genuine_failure_still_retries_4x_and_logs_warning()
    {
        var guard = new EntityId(1268);
        var player = new EntityId(1);
        var sends = 0;
        var logs = new List<string>();

        Guarding.StopSentAt(guard, player, 1_000);
        Guarding.PumpStopsCore(2_000, _ => 1u, (_, _) => sends++, logs.Add);  // try 2
        Guarding.PumpStopsCore(3_000, _ => 1u, (_, _) => sends++, logs.Add);  // try 3
        Guarding.PumpStopsCore(4_000, _ => 1u, (_, _) => sends++, logs.Add);  // try 4
        Assert.Empty(logs);
        Guarding.PumpStopsCore(5_000, _ => 1u, (_, _) => sends++, logs.Add);  // gives up after 4x

        Assert.Equal(0, Guarding.PendingStopCount);
        Assert.Equal(3, sends);
        var line = Assert.Single(logs);
        Assert.Contains("StopGuardingEvent sent 4x, the game still guards 1", line);
    }
}
