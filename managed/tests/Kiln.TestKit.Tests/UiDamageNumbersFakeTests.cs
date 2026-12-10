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

    [Fact]
    public void ResourceChangeTicksOnSameTargetFireSeparatelyWhenConcurrentOrAfterExpiry()
    {
        using var h = new KilnHarness();
        h.Step();

        var calls = 0;
        var seenIds = new List<ulong>();
        using var sub = h.Run(() => Ui.DamageNumbers.Subscribe(e =>
        {
            calls++;
            seenIds.Add(e.Id);
            e.Text = $"{e.HealthChange}";
        }));

        var tickA = new FakeDamageNumber
        {
            GameInstanceId = 0,
            IsResourceChange = true,
            Target = new EntityId(42),
            HealthChange = -5,
            Flags = HitFlags.None,
        };
        var tickB = tickA with { HealthChange = -8 };

        // Two concurrent passive ticks on the same target in one frame must each fire Subscribe with unique Ids
        var d1 = h.UiDamageNumbers.Frame(tickA, tickB);
        Assert.Equal(2, calls);
        Assert.NotEqual(d1[0].Id, d1[1].Id);
        Assert.Equal("-5", d1[0].Text);
        Assert.Equal("-8", d1[1].Text);

        // Still live in frame 2: neither re-fires Subscribe
        var d2 = h.UiDamageNumbers.Frame(tickA with { AgeSeconds = 0.2f }, tickB with { AgeSeconds = 0.2f });
        Assert.Equal(2, calls);
        Assert.Equal(d1[0].Id, d2[0].Id);
        Assert.Equal(d1[1].Id, d2[1].Id);

        var copied = new List<DamageNumberSnapshot>();
        var frame2 = h.Run(() => Ui.DamageNumbers.CopyLive(copied));
        Assert.True(frame2 > 0);
        Assert.Equal(2, copied.Count);
        Assert.Equal("-5", copied[0].Text);
        Assert.Equal("-8", copied[1].Text);

        // Empty frame clears active ticks; subsequent tick on same target fires Subscribe fresh
        h.UiDamageNumbers.Frame();
        var frame3 = h.Run(() => Ui.DamageNumbers.CopyLive(copied));
        Assert.True(frame3 > frame2);
        Assert.Empty(copied);
        var d3 = h.UiDamageNumbers.Frame(tickA);
        Assert.Equal(3, calls);
        Assert.NotEqual(d1[0].Id, d3[0].Id);
    }

    [Fact]
    public void TwoModsEnablingHiddenKeepHidingUntilBothUnload()
    {
        using var h = new KilnHarness();
        var modA = h.Load<DmgMod>(new ModManifest("dmg-mod-a"));
        var modB = h.Load<DmgMod>(new ModManifest("dmg-mod-b"));
        h.Step();

        h.As(modA, () => Ui.DamageNumbers.Hidden = true);
        h.As(modB, () => Ui.DamageNumbers.Hidden = true);
        Assert.True(h.Run(() => Ui.DamageNumbers.Hidden));

        h.Unload(modB);
        Assert.True(h.Run(() => Ui.DamageNumbers.Hidden));

        h.Unload(modA);
        Assert.False(h.Run(() => Ui.DamageNumbers.Hidden));
    }

    [Fact]
    public void LabelsHiddenAndPerHitLabelOverridesWorkAcrossHandlersAndModUnload()
    {
        using var h = new KilnHarness();
        var modA = h.Load<DmgMod>(new ModManifest("lbl-mod-a"));
        var modB = h.Load<DmgMod>(new ModManifest("lbl-mod-b"));
        h.Step();

        Assert.True(h.Run(() => Ui.DamageNumbers.LabelsAvailable));
        Assert.False(h.Run(() => Ui.DamageNumbers.LabelsHidden));

        // Chained handlers: modA sets Critical text/color and hides Effective; modB inspects and overrides Resisted
        using var s1 = h.As(modA, () => Ui.DamageNumbers.Subscribe(ev =>
        {
            Assert.True(ev.HasLabel(DamageLabel.Critical));
            Assert.True(ev.HasLabel(DamageLabel.Effective));
            Assert.True(ev.IsSkillShot);
            Assert.True(ev.IsResisted);
            ev.SetLabelText(DamageLabel.Critical, "BOOM!");
            ev.SetLabelColor(DamageLabel.Critical, Color.Yellow);
            ev.HideLabel(DamageLabel.Effective);
        }, order: -5));
        using var s2 = h.As(modB, () => Ui.DamageNumbers.Subscribe(ev =>
        {
            Assert.Equal("BOOM!", ev.GetLabelText(DamageLabel.Critical));
            Assert.Equal(Color.Yellow, ev.GetLabelColor(DamageLabel.Critical));
            Assert.True(ev.IsLabelHidden(DamageLabel.Effective));
            if (ev.GameInstanceId == 2) ev.HideLabels = true;
            else ev.SetLabelText(DamageLabel.Resisted, "TANKED");
        }, order: 10));

        var hit1 = new FakeDamageNumber
        {
            GameInstanceId = 1,
            HealthChange = -150,
            Flags = HitFlags.Crit | HitFlags.Weakspot | HitFlags.SkillShot | HitFlags.Resistance,
        };
        var hit2 = hit1 with { GameInstanceId = 2 };

        var drawn = h.UiDamageNumbers.Frame(hit1, hit2);
        Assert.Equal(2, drawn.Count);

        Assert.False(drawn[0].LabelsHidden);
        Assert.True(drawn[0].Labels[DamageLabel.Critical].Visible);
        Assert.Equal("BOOM!", drawn[0].Labels[DamageLabel.Critical].Text);
        Assert.Equal(Color.Yellow, drawn[0].Labels[DamageLabel.Critical].Color);
        Assert.False(drawn[0].Labels[DamageLabel.Effective].Visible);
        Assert.True(drawn[0].Labels[DamageLabel.SkillShot].Visible);
        Assert.Equal("Skillshot", drawn[0].Labels[DamageLabel.SkillShot].Text);
        Assert.True(drawn[0].Labels[DamageLabel.Resisted].Visible);
        Assert.Equal("TANKED", drawn[0].Labels[DamageLabel.Resisted].Text);

        Assert.True(drawn[1].LabelsHidden);
        Assert.All(drawn[1].Labels.Values, l => Assert.False(l.Visible));

        // Global LabelsHidden stays active until both modA and modB unload
        h.As(modA, () => Ui.DamageNumbers.LabelsHidden = true);
        h.As(modB, () => Ui.DamageNumbers.LabelsHidden = true);
        Assert.True(h.Run(() => Ui.DamageNumbers.LabelsHidden));

        var hit3 = hit1 with { GameInstanceId = 3 };
        var d3 = h.UiDamageNumbers.Frame(hit3);
        Assert.True(d3[0].LabelsHidden);
        Assert.All(d3[0].Labels.Values, l => Assert.False(l.Visible));

        h.Unload(modB);
        Assert.True(h.Run(() => Ui.DamageNumbers.LabelsHidden));
        h.Unload(modA);
        Assert.False(h.Run(() => Ui.DamageNumbers.LabelsHidden));
    }
}
