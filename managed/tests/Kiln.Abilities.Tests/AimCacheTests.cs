// SPDX-License-Identifier: MIT
using System.Buffers.Binary;
using System.Numerics;
using Xunit;

namespace Kiln.AbilitiesTests;

/// <summary>kiln.AimPoint's cache without a game (0.2.0-dev.32.37): which answer a call gets from what Pre cast, how old an
/// answer may be, the ranges kept, and the WorldTransform the native writes. The rays and the native in a program are the
/// lab's (mods/tests/aim-effects-test).</summary>
[Collection("aim cache")]
public sealed class AimCacheTests : IDisposable
{
    private long _now = 100_000;

    public AimCacheTests()
    {
        AimCache.Reset();
        AimCache.Clock = () => _now;
    }

    public void Dispose()
    {
        AimCache.Clock = null;
        AimCache.Reset();
    }

    private static readonly WorldPosition Chest = new(0, 11.5, 0);

    private AimEntry Entry(WorldPosition? surface, double distance, params (float Range, WorldPosition? Ground)[] ground) =>
        new(_now, 7, Chest, 30f, 50, surface, distance, ground.ToDictionary(g => g.Range, g => g.Ground));

    [Fact]
    public void A_surface_within_the_range_is_the_answer_and_faces_from_the_chest()
    {
        var e = Entry(new WorldPosition(10, 10, 0), 12);
        var a = AimCache.Answer(e, 20, _now);
        Assert.NotNull(a);
        Assert.Equal(new WorldPosition(10, 10, 0), a!.Value.Point);
        Assert.Equal(MathF.PI / 2, a.Value.Yaw, 4);  // +X
    }

    [Fact]
    public void Beyond_the_surface_a_shorter_range_takes_its_ground()
    {
        var e = Entry(new WorldPosition(0, 0, 40), 40, (20f, new WorldPosition(0, 2, 20)));
        Assert.Equal(new WorldPosition(0, 2, 20), AimCache.Answer(e, 20, _now)!.Value.Point);
        Assert.Equal(new WorldPosition(0, 0, 40), AimCache.Answer(e, 50, _now)!.Value.Point);
        // a range Pre did not cast: no answer yet
        Assert.Null(AimCache.Answer(e, 30, _now));
        // ground none (air): no answer
        Assert.Null(AimCache.Answer(Entry(null, double.PositiveInfinity, (50f, null)), 50, _now));
    }

    [Fact]
    public void An_old_entry_is_no_answer()
    {
        var e = Entry(new WorldPosition(1, 1, 1), 3);
        Assert.NotNull(AimCache.Answer(e, 50, _now + AimCache.MaxAgeMs));
        Assert.Null(AimCache.Answer(e, 50, _now + AimCache.MaxAgeMs + 1));
        Assert.Null(AimCache.Answer(null, 50, _now));
    }

    [Fact]
    public void Ranges_round_up_to_half_a_metre_and_the_last_four_are_kept()
    {
        Assert.Equal(20f, AimCache.Key(19.6f));
        Assert.Equal(20.5f, AimCache.Key(20.01f));
        Assert.Equal(0.5f, AimCache.Key(0.1f));
        Assert.Equal(200f, AimCache.Key(5000));
        Assert.Equal(AimCache.DefaultRange, AimCache.Key(float.NaN));
        Assert.Equal(AimCache.DefaultRange, AimCache.Key(0));
        for (var i = 1; i <= 6; i++)
        {
            _now += 10;
            AimCache.Want(i * 10);
        }
        Assert.Equal([30f, 40f, 50f, 60f], AimCache.WantedRanges.Order());
        Assert.True(AimCache.Demand);
    }

    [Fact]
    public void A_call_makes_its_player_hot_and_its_range_wanted()
    {
        Assert.False(AimCache.Demand);
        AimCache.Touch(3, 33);
        Assert.True(AimCache.Demand);
        Assert.Contains(33f, AimCache.WantedRanges);
    }

    [Fact]
    public void The_transform_is_the_games_WorldTransform()
    {
        var t = new byte[56];
        Assert.True(AimCache.WriteTransform(t, new WorldPosition(1.5, -2, 3.25), MathF.PI / 2));
        Assert.Equal((long)(1.5 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(t));
        Assert.Equal((long)(-2 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(t.AsSpan(8)));
        Assert.Equal((long)(3.25 * 4294967296.0), BinaryPrimitives.ReadInt64LittleEndian(t.AsSpan(16)));
        var q = new Quaternion(BitConverter.ToSingle(t, 24), BitConverter.ToSingle(t, 28), BitConverter.ToSingle(t, 32), BitConverter.ToSingle(t, 36));
        var forward = Vector3.Transform(Vector3.UnitZ, q);
        Assert.Equal(1f, forward.X, 4);  // a yaw of 90 degrees turns the game's forward +Z to +X
        Assert.Equal(0f, forward.Z, 4);
        Assert.Equal([1f, 1f, 1f], new[] { BitConverter.ToSingle(t, 40), BitConverter.ToSingle(t, 44), BitConverter.ToSingle(t, 48) });
        Assert.False(AimCache.WriteTransform(new byte[12], default, 0));
    }

    [Fact]
    public void The_entry_put_is_the_entry_read()
    {
        var e = Entry(new WorldPosition(1, 1, 1), 2);
        AimCache.Put(9, e);
        Assert.Same(e, AimCache.EntryOf(9));
        Assert.Null(AimCache.EntryOf(10));
    }
}
