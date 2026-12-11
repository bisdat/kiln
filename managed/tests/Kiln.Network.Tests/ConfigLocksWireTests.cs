// SPDX-License-Identifier: MIT
// kiln:config message LOCKS (server-locked mod settings, docs/kiln/server-locked-settings.md): the encoding round-trips,
// and a large lock state is split into parts that each stay under the channel's message limit and the 512 configs a
// client reads of one message; a config that alone is over the limit is left out and named.
using Xunit;

namespace Kiln.Network.Tests;

public sealed class ConfigLocksWireTests
{
    private static ConfigSync.Item I(string id, int valueBytes, ConfigKind kind = ConfigKind.Client) =>
        new(id, "mod-" + id, kind, "{\"v\":\"" + new string('x', Math.Max(0, valueBytes - 8)) + "\"}");

    private static byte[] Encode(ConfigSync.Locks m)
    {
        var w = new NetWriter();
        m.Encode(w);
        return w.ToArray();
    }

    [Fact]
    public void A_part_round_trips()
    {
        var m = new ConfigSync.Locks(ConfigSync.Format, 0xdeadbeef, 1, 3,
            [I("kiln-auto-loot-client", 40), new ConfigSync.Item("ünï", "m", ConfigKind.Server, "{\"a\":1}")]);
        var bytes = Encode(m);
        var r = new NetReader(bytes);
        var back = ConfigSync.Locks.Decode(ref r);
        Assert.Equal(m.StateId, back.StateId);
        Assert.Equal((ushort)1, back.Part);
        Assert.Equal((ushort)3, back.Parts);
        Assert.Equal(m.Items, back.Items);
        Assert.Equal(bytes.Length, 2 + 4 + 2 + 2 + 1 + m.Items.Sum(ConfigSync.Locks.Size));
    }

    [Fact]
    public void Nothing_locked_is_one_empty_part()
    {
        var parts = ConfigSync.Split(7, [], 4096, out var skipped);
        var p = Assert.Single(parts);
        Assert.Empty(p.Items);
        Assert.Equal((ushort)1, p.Parts);
        Assert.Empty(skipped);
    }

    [Fact]
    public void Large_states_are_split_under_the_message_limit()
    {
        const int budget = 64 * 1024;
        var items = Enumerable.Range(0, 40).Select(k => I("c" + k, 5000)).ToList();
        var parts = ConfigSync.Split(9, items, budget, out var skipped);
        Assert.Empty(skipped);
        Assert.True(parts.Count >= 4);
        Assert.All(parts, p => Assert.True(Encode(p).Length <= budget, $"part {p.Part}: {Encode(p).Length} bytes"));
        Assert.All(parts, p => Assert.Equal((ushort)parts.Count, p.Parts));
        Assert.Equal(Enumerable.Range(0, parts.Count).Select(k => (ushort)k), parts.Select(p => p.Part));
        Assert.Equal(items.Select(i => i.Id), parts.SelectMany(p => p.Items).Select(i => i.Id));
    }

    [Fact]
    public void A_part_holds_at_most_512_configs()
    {
        var items = Enumerable.Range(0, 1100).Select(k => I("c" + k, 10)).ToList();
        var parts = ConfigSync.Split(9, items, 16 << 20, out _);
        Assert.Equal([512, 512, 76], parts.Select(p => p.Items.Count));
    }

    [Fact]
    public void A_config_over_the_limit_is_left_out_and_named()
    {
        var items = new List<ConfigSync.Item> { I("small", 100), I("huge", 70_000), I("after", 100) };
        var parts = ConfigSync.Split(9, items, 64 * 1024, out var skipped);
        Assert.Equal(["huge"], skipped);
        Assert.Equal(["small", "after"], parts.SelectMany(p => p.Items).Select(i => i.Id));
    }
}
