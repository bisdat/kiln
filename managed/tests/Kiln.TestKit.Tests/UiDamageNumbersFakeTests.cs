// SPDX-License-Identifier: MIT
// Offline TestKit fake checks for Ui.DamageNumbers: Option 1 (text & colour edits, order, composition, 5-fault stop),
// Option 2 (global Hidden & per-hit Hide, mod unload cleanup), Option 3 (Live snapshots: screen position, age, scale,
// alpha, metadata), and unavailable capability gating.
using System.Numerics;
using Xunit;

namespace Kiln.TestKit.Tests;

[Collection("UiDamageNumbersFake")]
public sealed class UiDamageNumbersFakeTests
{
    private sealed class DmgMod : Mod;

    [Fact]
    public void HandlersChangeTextAndColourComposeInOrderAndRunOncePerInstance()
    {
        using var h = new KilnHarness();
        h.Step();

        var calls = 0;
        using var late = h.Run(() => Ui.DamageNumbers.Subscribe(e =>
        {
            e.Text = $"{e.Text}!";
        }, order: 10));
        using var early = h.Run(() => Ui.DamageNumbers.Subscribe(e =>
        {
            calls++;
            if (e.IsCritical)
            {
                e.Text = $"{e.OriginalText} CRIT";
                e.Color = Color.Yellow;
            }
        }, order: -5));

        var hit = new FakeDamageNumber
        {
            GameInstanceId = 10,
            Target = new EntityId(100),
            Part = new EntityId(101),
            Attacker = new EntityId(200),
            Source = new EntityId(201),
            ImpactId = 55,
            HealthChange = -142,
            Flags = HitFlags.Crit | HitFlags.Weakspot,
            DamageTypes = (ushort)(1 << (int)DamageType.Fire),
            WorldPosition = new WorldPosition(1, 2, 3),
            CanvasPosition = new Vector2(400, 300),
            ScreenPosition = new Vector2(600, 450),
            AgeSeconds = 0.1f,
            DurationSeconds = 1.1f,
            Alpha = 1.0f,
            Scale = 1.2f,
        };

        var drawn1 = h.UiDamageNumbers.Frame(hit);
        Assert.Single(drawn1);
        Assert.Equal("142 CRIT!", drawn1[0].Text);
        Assert.Equal(Color.Yellow, drawn1[0].Color);
        Assert.False(drawn1[0].Hidden);
        Assert.Equal(1, calls);

        // Second frame of the same number: handler is NOT re-run, live tracking updates screen position and age
        var drawn2 = h.UiDamageNumbers.Frame(hit with
        {
            ScreenPosition = new Vector2(605, 420),
            AgeSeconds = 0.35f,
            Alpha = 0.8f,
        });
        Assert.Equal(1, calls);
        Assert.Equal("142 CRIT!", drawn2[0].Text);

        var live = h.Run(() => Ui.DamageNumbers.Live);
        Assert.Single(live);
        Assert.Equal(new Vector2(605, 420), live[0].ScreenPosition);
        Assert.Equal(0.35f, live[0].AgeSeconds, 3);
        Assert.Equal(0.8f, live[0].Alpha, 3);
        Assert.Equal(Color.Yellow, live[0].Color);
        Assert.Equal("142 CRIT!", live[0].Text);
        Assert.Equal(new EntityId(100), live[0].Target);
        Assert.Equal(new EntityId(101), live[0].Part);
        Assert.Equal(new EntityId(200), live[0].Attacker);
        Assert.True(live[0].HasDamageType(DamageType.Fire));

        // Empty frame clears live snapshots
        h.UiDamageNumbers.Frame();
        Assert.Empty(h.Run(() => Ui.DamageNumbers.Live));
    }

    [Fact]
    public void GlobalHiddenAndPerHitHideSuppressDrawingWhileKeepingLiveTracking()
    {
        using var h = new KilnHarness();
        h.Step();

        var hitA = new FakeDamageNumber { GameInstanceId = 1, HealthChange = -50 };
        var hitB = new FakeDamageNumber { GameInstanceId = 2, HealthChange = -999 };

        using var sub = h.Run(() => Ui.DamageNumbers.Subscribe(e =>
        {
            if (e.Amount == 999) e.Hide = true;
        }));

        var d1 = h.UiDamageNumbers.Frame(hitA, hitB);
        Assert.False(d1[0].Hidden);
        Assert.True(d1[1].Hidden);

        h.Run(() => Ui.DamageNumbers.Hidden = true);
        Assert.True(h.Run(() => Ui.DamageNumbers.Hidden));

        var d2 = h.UiDamageNumbers.Frame(hitA with { AgeSeconds = 0.2f }, hitB with { AgeSeconds = 0.2f });
        Assert.True(d2[0].Hidden);
        Assert.True(d2[1].Hidden);
        var live = h.Run(() => Ui.DamageNumbers.Live);
        Assert.Equal(2, live.Count);
        Assert.All(live, s => Assert.True(s.Hidden));

        h.Run(() => Ui.DamageNumbers.Hidden = false);
        var d3 = h.UiDamageNumbers.Frame(hitA with { AgeSeconds = 0.4f }, hitB with { AgeSeconds = 0.4f });
        Assert.False(d3[0].Hidden);
        Assert.True(d3[1].Hidden);
    }

    [Fact]
    public void FiveConsecutiveFaultsStopHandlerAndDisposeRetiresCleanly()
    {
        using var h = new KilnHarness();
        h.Step();

        var calls = 0;
        using var bad = h.Run(() => Ui.DamageNumbers.Subscribe(_ =>
        {
            calls++;
            throw new InvalidOperationException("bad dmg handler");
        }));
        for (ulong i = 1; i <= 8; i++)
            h.UiDamageNumbers.Frame(new FakeDamageNumber { GameInstanceId = i, HealthChange = -10 });

        Assert.Equal(5, calls);

        bad.Dispose();
    }

    [Fact]
    public void ModUnloadClearsSubscriptionsAndGlobalHide()
    {
        using var h = new KilnHarness();
        var calls = 0;
        var mod = h.Load<DmgMod>(new ModManifest("dmg-mod"));
        h.Step();
        h.As(mod, () =>
        {
            Ui.DamageNumbers.Hidden = true;
            Ui.DamageNumbers.Subscribe(_ => Interlocked.Increment(ref calls));
        });

        var d1 = h.UiDamageNumbers.Frame(new FakeDamageNumber { GameInstanceId = 1, HealthChange = -25 });
        Assert.Equal(1, calls);
        Assert.True(d1[0].Hidden);

        h.Unload(mod);
        Assert.False(h.Run(() => Ui.DamageNumbers.Hidden));
        var d2 = h.UiDamageNumbers.Frame(new FakeDamageNumber { GameInstanceId = 2, HealthChange = -25 });
        Assert.Equal(1, calls);
        Assert.False(d2[0].Hidden);
    }

    [Fact]
    public void UnavailableCapabilityFailsClosed()
    {
        using var h = new KilnHarness();
        h.Step();
        h.Capabilities.Override(Ui.DamageNumbers.Capability, false);

        Assert.False(h.Run(() => Ui.DamageNumbers.Available));
        Assert.Throws<ArgumentNullException>(() => h.Run(() => Ui.DamageNumbers.Subscribe(null!)));
        Assert.Throws<KilnUnavailableException>(() => h.Run(() => Ui.DamageNumbers.Subscribe(_ => { })));
        Assert.Throws<KilnUnavailableException>(() => h.Run(() => Ui.DamageNumbers.Hidden = true));
    }
}
