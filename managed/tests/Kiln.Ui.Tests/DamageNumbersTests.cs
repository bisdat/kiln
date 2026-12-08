// SPDX-License-Identifier: MIT
// Ui.DamageNumbers without the game: native C ABI struct layouts, UTF-8 text truncation, HitFlags/DamageType helpers,
// DisplayName non-nullness, and fail-closed behavior when the native table is absent.
using System.Numerics;
using Xunit;

namespace Kiln.DamageNumbersTests;

public sealed unsafe class DamageNumbersTests
{
    [Fact]
    public void NativeLayoutsMatchTheHeader()
    {
        Assert.Equal(224, sizeof(DamageNumbersNative.NativeEvent));
        Assert.Equal(144, sizeof(DamageNumbersNative.NativeEdit));
        Assert.Equal(264, sizeof(DamageNumbersNative.NativeSnapshot));
        Assert.Equal(192, sizeof(DamageNumbersNative.NativeStatus));
        Assert.Equal(56, sizeof(DamageNumbersNative.Table));
    }

    [Fact]
    public void Utf8TextTruncationPreservesWholeCodePointsAndDropsNul()
    {
        var tooLong = new string('a', 127) + "é";  // 129 UTF-8 bytes
        Span<byte> buf = stackalloc byte[DamageNumbersNative.TextMax];
        var len = DamageNumbersNative.WriteUtf8(tooLong, buf);
        Assert.Equal(127u, len);

        len = DamageNumbersNative.WriteUtf8("ab\0cd", buf);
        Assert.Equal(4u, len);
        Assert.Equal("abcd", System.Text.Encoding.UTF8.GetString(buf[..(int)len]));
    }

    [Fact]
    public void EventExposesMetadataFlagsDamageTypesAndEditableTextAndColor()
    {
        var ev = new DamageNumberEvent(
            id: 42,
            gameInstanceId: 21,
            target: new EntityId(10),
            part: new EntityId(11),
            attacker: new EntityId(20),
            source: new EntityId(21),
            impactId: 333,
            amount: 142,
            healthChange: -142,
            flags: HitFlags.Crit | HitFlags.Weakspot,
            damageTypes: (ushort)((1 << (int)DamageType.Cut) | (1 << (int)DamageType.Fire)),
            weaponCategory: 7,
            attackCategory: 2,
            reaction: (HitReaction)3,
            worldPosition: new WorldPosition(1, 2, 3),
            originalText: "142",
            isImmune: false,
            isResourceChange: false);

        Assert.Equal(42ul, ev.Id);
        Assert.Equal(21ul, ev.GameInstanceId);
        Assert.Equal(new EntityId(10), ev.Target);
        Assert.Equal(new EntityId(11), ev.Part);
        Assert.Equal(new EntityId(20), ev.Attacker);
        Assert.Equal(new EntityId(21), ev.Source);
        Assert.Equal(333u, ev.ImpactId);
        Assert.Equal(142u, ev.Amount);
        Assert.Equal(-142, ev.HealthChange);
        Assert.True(ev.IsCritical);
        Assert.True(ev.IsWeakspot);
        Assert.False(ev.IsBackstab);
        Assert.False(ev.IsHealing);
        Assert.False(ev.IsImmune);
        Assert.False(ev.IsResourceChange);
        Assert.True(ev.HasDamageType(DamageType.Cut));
        Assert.True(ev.HasDamageType(DamageType.Fire));
        Assert.False(ev.HasDamageType(DamageType.Ice));
        Assert.Equal("142", ev.OriginalText);
        Assert.Equal("142", ev.Text);
        Assert.Equal("142", ev.DisplayName);
        Assert.Null(ev.Color);
        Assert.False(ev.Hide);

        ev.Text = "CRIT 142!";
        ev.Color = Color.Orange;
        ev.Hide = true;
        Assert.Equal("CRIT 142!", ev.DisplayName);
        Assert.Equal(Color.Orange, ev.Color);
        Assert.True(ev.Hide);
    }

    [Fact]
    public void SnapshotAndEventDisplayNamesAreNeverNull()
    {
        var evEmpty = new DamageNumberEvent(1, 0, EntityId.None, EntityId.None, EntityId.None, EntityId.None,
            0, 0, 0, HitFlags.None, 0, 0, 0, default, default, "", false, true);
        Assert.NotNull(evEmpty.DisplayName);
        Assert.True(evEmpty.IsResourceChange);

        var snap = new DamageNumberSnapshot(
            id: 2, gameInstanceId: 1, target: new EntityId(5), part: new EntityId(5),
            attacker: new EntityId(6), source: new EntityId(6), impactId: 9,
            amount: 55, healthChange: -55, flags: HitFlags.None, damageTypes: 1,
            weaponCategory: 0, attackCategory: 0, reaction: default,
            worldPosition: default, screenPosition: new Vector2(100, 200), canvasPosition: new Vector2(50, 100),
            ageSeconds: 0.25f, durationSeconds: 1.1f, alpha: 0.9f, scale: 1.2f,
            text: "", color: null, hidden: false, isImmune: false, isResourceChange: false);
        Assert.NotNull(snap.DisplayName);
        Assert.Equal("55", snap.DisplayName);
    }

    [Fact]
    public void WithoutNativeServiceAvailableIsFalseAndMutationsThrowUnavailable()
    {
        // Note: other tests in Kiln.Ui.Tests declare `namespace Kiln.Ui.Tests`, which hides the static class `Kiln.Ui`.
        var dmg = typeof(DamageNumberEvent).Assembly.GetType("Kiln.Ui+DamageNumbers", throwOnError: true)!;
        Assert.False((bool)dmg.GetProperty("Available")!.GetValue(null)!);
        Assert.NotEmpty((string)dmg.GetProperty("UnavailableReason")!.GetValue(null)!);
        Assert.False((bool)dmg.GetProperty("Hidden")!.GetValue(null)!);
        var live = (System.Collections.Generic.IReadOnlyList<DamageNumberSnapshot>)dmg.GetProperty("Live")!.GetValue(null)!;
        Assert.Empty(live);

        var setHidden = dmg.GetProperty("Hidden")!.SetMethod!;
        var exHide = Assert.Throws<System.Reflection.TargetInvocationException>(() => setHidden.Invoke(null, [true]));
        Assert.IsType<KilnUnavailableException>(exHide.InnerException);

        var subscribe = dmg.GetMethod("Subscribe")!;
        Action<DamageNumberEvent> handler = _ => { };
        var exSub = Assert.Throws<System.Reflection.TargetInvocationException>(() => subscribe.Invoke(null, [handler, 0]));
        Assert.IsType<KilnUnavailableException>(exSub.InnerException);
    }

    [Fact]
    public void CopyLiveClearsDestinationAndThrowsOnNull()
    {
        var dmg = typeof(DamageNumberEvent).Assembly.GetType("Kiln.Ui+DamageNumbers", throwOnError: true)!;
        var copyLive = dmg.GetMethod("CopyLive")!;
        var exNull = Assert.Throws<System.Reflection.TargetInvocationException>(() => copyLive.Invoke(null, [null!]));
        Assert.IsType<ArgumentNullException>(exNull.InnerException);

        var stale = new DamageNumberSnapshot(
            id: 1, gameInstanceId: 2, target: EntityId.None, part: EntityId.None,
            attacker: EntityId.None, source: EntityId.None, impactId: 0,
            amount: 10, healthChange: -10, flags: HitFlags.None, damageTypes: 0,
            weaponCategory: 0, attackCategory: 0, reaction: default,
            worldPosition: default, screenPosition: default, canvasPosition: default,
            ageSeconds: 0, durationSeconds: 1, alpha: 1, scale: 1,
            text: "10", color: null, hidden: false, isImmune: false, isResourceChange: false);
        var list = new System.Collections.Generic.List<DamageNumberSnapshot> { stale };

        var frame = (ulong)copyLive.Invoke(null, [list])!;
        Assert.Equal(0ul, frame);
        Assert.Empty(list);
    }
}
