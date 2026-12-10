// SPDX-License-Identifier: MIT
// Offline TestKit fake checks for Ui.EnemyBars: multi-mod Hidden ownership, per-entity refcounted Hide/Show/ClearHidden,
// mod unload and world-reset cleanup, live screen/canvas anchor reads while hidden, and unavailable capability gating.
using System.Numerics;
using Xunit;

namespace Kiln.TestKit.Tests;

[Collection("UiEnemyBarsFake")]
public sealed class UiEnemyBarsFakeTests
{
    private sealed class CombatModA : Mod;
    private sealed class CombatModB : Mod;

    [Fact]
    public void GlobalHiddenRefcountsAcrossModsLeavesFriendlyAndBossUntouched()
    {
        using var h = new KilnHarness();
        var modA = h.Load<CombatModA>(new ModManifest("combat-a"));
        var modB = h.Load<CombatModB>(new ModManifest("combat-b"));
        h.Step();

        var hostile = new FakeEnemyBar
        {
            Entity = new EntityId(101),
            Kind = EnemyBarKind.Hostile,
            Health = 70,
            MaxHealth = 100,
            Level = 9,
            CanvasPosition = new Vector2(400, 300),
            ScreenPosition = new Vector2(600, 450),
            Alpha = 0.9f,
            Scale = 1.2f,
        };
        var friendly = new FakeEnemyBar
        {
            Entity = new EntityId(102),
            Kind = EnemyBarKind.Friendly,
            Health = 100,
            MaxHealth = 100,
            Level = 4,
            CanvasPosition = new Vector2(100, 120),
            ScreenPosition = new Vector2(150, 180),
        };
        var boss = new FakeEnemyBar
        {
            Entity = new EntityId(103),
            Kind = EnemyBarKind.Boss,
            Health = 2000,
            MaxHealth = 5000,
            Level = 25,
            CanvasPosition = new Vector2(640, 80),
            ScreenPosition = new Vector2(960, 120),
        };

        h.As(modA, () => Ui.EnemyBars.Hidden = true);
        h.As(modB, () => Ui.EnemyBars.Hidden = true);
        Assert.True(h.Run(() => Ui.EnemyBars.Hidden));

        // Mod B clears its hold; Mod A still keeps hostile bars hidden.
        h.As(modB, () => Ui.EnemyBars.Hidden = false);
        Assert.True(h.Run(() => Ui.EnemyBars.Hidden));

        var drawn = h.UiEnemyBars.Frame(hostile, friendly, boss);
        Assert.Equal(3, drawn.Count);
        Assert.True(drawn[0].Hidden && drawn[0].HiddenByMod);
        Assert.False(drawn[1].Hidden);
        Assert.False(drawn[2].Hidden);

        // Live anchor & metadata still captured while globally hidden.
        var ok = h.Run(() => Ui.EnemyBars.TryGetAnchor(new EntityId(101), out var snap) ? snap : null);
        Assert.NotNull(ok);
        Assert.Equal(new Vector2(600, 450), ok.ScreenPosition);
        Assert.Equal(new Vector2(400, 300), ok.CanvasPosition);
        Assert.Equal(70, ok.Health);
        Assert.Equal(9, ok.Level);
        Assert.True(ok.IsHiddenByMod);
        Assert.False(ok.IsVisible);
        Assert.True(ok.IsHostile);

        // Unloading Mod A reverts Hidden cleanly.
        h.Unload(modA);
        Assert.False(h.Run(() => Ui.EnemyBars.Hidden));

        var afterUnload = h.UiEnemyBars.Frame(hostile);
        Assert.False(afterUnload[0].Hidden);
    }

    [Fact]
    public void PerEnemyHideRefcountsAcrossModsClearsOnUnloadAndWorldReset()
    {
        using var h = new KilnHarness();
        var modA = h.Load<CombatModA>(new ModManifest("combat-a"));
        var modB = h.Load<CombatModB>(new ModManifest("combat-b"));
        h.Step();

        var e1 = new EntityId(201);
        var e2 = new EntityId(202);
        var e3 = new EntityId(203);
        var eBoss = new EntityId(204);
        var eUnknown = new EntityId(205);

        h.As(modA, () =>
        {
            Ui.EnemyBars.Hidden = true;
            Ui.EnemyBars.Hide(e1);
            Ui.EnemyBars.Hide(e2);
        });
        h.As(modB, () =>
        {
            Ui.EnemyBars.Hide(e2);
            Ui.EnemyBars.Hide(e3);
            Ui.EnemyBars.Hide(eBoss);
            Ui.EnemyBars.Hide(eUnknown);
        });

        Assert.True(h.Run(() => Ui.EnemyBars.IsHidden(e1)));
        Assert.True(h.Run(() => Ui.EnemyBars.IsHidden(e2)));
        Assert.True(h.Run(() => Ui.EnemyBars.IsHidden(e3)));

        // Friendly & Tamed explicitly hidden by Mod B appear in Live and suppress drawing;
        // Boss and non-gated kinds bypass EnemyBarGate and remain unaffected without UB.
        var drawn = h.UiEnemyBars.Frame(
            new FakeEnemyBar { Entity = e2, Kind = EnemyBarKind.Friendly, CanvasPosition = new Vector2(10, 20), ScreenPosition = new Vector2(15, 30) },
            new FakeEnemyBar { Entity = e3, Kind = EnemyBarKind.Tamed, CanvasPosition = new Vector2(30, 40), ScreenPosition = new Vector2(45, 60) },
            new FakeEnemyBar { Entity = eBoss, Kind = EnemyBarKind.Boss, CanvasPosition = new Vector2(50, 60), ScreenPosition = new Vector2(75, 90) },
            new FakeEnemyBar { Entity = eUnknown, Kind = (EnemyBarKind)99, CanvasPosition = new Vector2(70, 80), ScreenPosition = new Vector2(105, 120) });
        Assert.True(drawn[0].Hidden);
        Assert.True(drawn[1].Hidden);
        Assert.False(drawn[2].Hidden);
        Assert.False(drawn[2].HiddenByMod);
        Assert.False(drawn[3].Hidden);
        Assert.False(drawn[3].HiddenByMod);

        var list = new List<EnemyBarSnapshot>();
        var frame = h.Run(() => Ui.EnemyBars.CopyLive(list));
        Assert.Equal(1ul, frame);
        Assert.Equal(2, list.Count);
        Assert.Equal(e2, list[0].Entity);
        Assert.Equal(e3, list[1].Entity);

        // Mod B Show on shared e2 leaves e2 hidden (Mod A still holds ref); Unload Mod A clears e1 and global Hidden, keeps Mod B's e3.
        h.As(modB, () => Ui.EnemyBars.Show(e2));
        Assert.True(h.Run(() => Ui.EnemyBars.IsHidden(e2)));

        h.Unload(modA);
        Assert.False(h.Run(() => Ui.EnemyBars.Hidden));
        Assert.False(h.Run(() => Ui.EnemyBars.IsHidden(e1)));
        Assert.False(h.Run(() => Ui.EnemyBars.IsHidden(e2)));
        Assert.True(h.Run(() => Ui.EnemyBars.IsHidden(e3)));

        // ResetWorld clears stale per-entity holds while preserving global Hidden.
        h.As(modB, () => Ui.EnemyBars.Hidden = true);
        h.UiEnemyBars.ResetWorld();
        Assert.True(h.Run(() => Ui.EnemyBars.Hidden));
        Assert.False(h.Run(() => Ui.EnemyBars.IsHidden(e3)));
        Assert.Empty(h.Run(() => Ui.EnemyBars.Live));

        // ClearHidden removes only caller's per-entity holds, leaving global Hidden untouched.
        h.As(modB, () =>
        {
            Ui.EnemyBars.Hide(e1);
            Ui.EnemyBars.ClearHidden();
        });
        Assert.False(h.Run(() => Ui.EnemyBars.IsHidden(e1)));
        Assert.True(h.Run(() => Ui.EnemyBars.Hidden));
    }

    [Fact]
    public void UnavailableCapabilityFailsClosed()
    {
        using var h = new KilnHarness();
        h.Step();

        var e = new EntityId(10);
        h.Run(() =>
        {
            Ui.EnemyBars.Hidden = true;
            Ui.EnemyBars.Hide(e);
        });
        Assert.True(h.Run(() => Ui.EnemyBars.Hidden));
        Assert.True(h.Run(() => Ui.EnemyBars.IsHidden(e)));

        h.Capabilities.Override(Ui.EnemyBars.Capability, false);

        Assert.False(h.Run(() => Ui.EnemyBars.Available));
        Assert.False(string.IsNullOrEmpty(h.Run(() => Ui.EnemyBars.UnavailableReason)));
        Assert.False(h.Run(() => Ui.EnemyBars.Hidden));
        Assert.False(h.Run(() => Ui.EnemyBars.IsHidden(e)));
        Assert.Throws<KilnUnavailableException>(() => h.Run(() => Ui.EnemyBars.Hidden = true));
        Assert.Throws<KilnUnavailableException>(() => h.Run(() => Ui.EnemyBars.Hide(e)));

        // Releasing holds remains safe while unavailable and persists once re-enabled.
        h.Run(() =>
        {
            Ui.EnemyBars.Hidden = false;
            Ui.EnemyBars.Show(e);
        });

        var dest = new List<EnemyBarSnapshot>();
        Assert.Equal(0ul, h.Run(() => Ui.EnemyBars.CopyLive(dest)));
        Assert.False(h.Run(() => Ui.EnemyBars.TryGetAnchor(e, out _)));

        h.Capabilities.Override(Ui.EnemyBars.Capability, true);
        Assert.False(h.Run(() => Ui.EnemyBars.Hidden));
        Assert.False(h.Run(() => Ui.EnemyBars.IsHidden(e)));
    }
}
