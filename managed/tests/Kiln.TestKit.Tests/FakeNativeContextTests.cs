// SPDX-License-Identifier: MIT
// FakeNativeContext (0.2.0-dev.32.37, the More Spells report): an [ImpactNative] method's NativeContext in a plain unit test, with the
// fields the test sets; a default NativeContext's ImpactId threw, so a native keyed by its instance could not be tested offline.
using System.Collections.Concurrent;
using Xunit;

namespace Kiln.TestKit.Tests;

public sealed class FakeNativeContextTests
{
    // the shape of a mod's native that keeps a pick per program instance (More Spells' Prismatic Spray)
    private static readonly ConcurrentDictionary<(uint Impact, EntityId Target), int> Picks = new();
    private static int PickOf(in NativeContext ctx, EntityId target) => Picks.GetOrAdd((ctx.ImpactId, target), _ => Picks.Count % 5);
    private static string Where(in NativeContext ctx) => $"{ctx.Self.Value}/{ctx.ImpactId}/{ctx.Program:x8}/{ctx.Site}";

    private sealed class PostingMod : Mod;

    [Fact]
    public void Its_fields_are_what_the_context_answers_and_can_change_between_calls()
    {
        using var fake = new FakeNativeContext(new EntityId(12), impactId: 7, program: 0xabcdef01, site: 3);
        Assert.Equal("12/7/abcdef01/3", Where(fake.Context));
        var target = new EntityId(40);
        var first = PickOf(fake.Context, target);
        Assert.Equal(first, PickOf(fake.Context, target));  // the same instance keeps its pick
        fake.ImpactId = 8;
        fake.Self = new EntityId(13);
        fake.Program = 2;
        fake.Site = 9;
        Assert.Equal("13/8/00000002/9", Where(fake.Context));
        Assert.Equal(PickOf(fake.Context, target), PickOf(fake.Context, target));  // the other instance keeps its own
        Assert.True(Picks.ContainsKey((8, target)));
    }

    [Fact]
    public void World_reads_answer_as_with_the_bridge_off_and_a_post_without_an_owner_is_dropped()
    {
        using var fake = new FakeNativeContext(new EntityId(5), impactId: 1);
        var ctx = fake.Context;
        Assert.Equal(EntityId.None, ctx.Root);
        ctx.Post(() => throw new InvalidOperationException("no owner: never run"));
        Assert.Equal(0u, new FakeNativeContext().Context.ImpactId);  // all zero by default, never a throw
    }

    [Fact]
    public void A_post_goes_to_the_owners_scheduler()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<PostingMod>(new ModManifest("tk-fake-ctx"));
        kiln.Step(1);
        using var fake = new FakeNativeContext(impactId: 4) { Owner = mod.Context };
        var ran = 0;
        fake.Context.Post(() => ran++);
        kiln.Step(1);
        Assert.Equal(1, ran);
    }

    [Fact]
    public void A_disposed_fake_says_so()
    {
        var fake = new FakeNativeContext(impactId: 2);
        fake.Dispose();
        Assert.Throws<ObjectDisposedException>(() => fake.ImpactId);
        Assert.Throws<ObjectDisposedException>(() => _ = fake.Context.ImpactId);
        fake.Dispose();  // twice is fine
    }
}
