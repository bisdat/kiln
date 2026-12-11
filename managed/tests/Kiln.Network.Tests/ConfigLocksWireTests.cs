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

    [Fact]
    public void A_state_never_has_more_parts_or_values_than_a_client_takes()
    {
        // 200 configs of ~60 KB each: far more than 64 parts of 64 KiB; the rest is left out and named
        var items = Enumerable.Range(0, 200).Select(k => I("c" + k, 60_000)).ToList();
        var parts = ConfigSync.Split(9, items, 64 * 1024, out var skipped);
        Assert.Equal(ConfigSync.MaxParts, parts.Count);
        Assert.All(parts, p => Assert.Equal((ushort)ConfigSync.MaxParts, p.Parts));
        Assert.Equal(200, parts.Sum(p => p.Items.Count) + skipped.Count);
        Assert.NotEmpty(skipped);
        Assert.True(parts.Sum(p => p.Items.Sum(i => (long)i.Values.Length)) <= ConfigSync.MaxStateChars);

        // every part goes through a client's assembly
        var have = new Dictionary<ushort, ConfigSync.Locks>();
        Dictionary<string, System.Text.Json.JsonElement>? done = null;
        foreach (var p in parts)
        {
            done = ConfigSync.Assemble(have, p, out var refused);
            Assert.Null(refused);
        }
        Assert.NotNull(done);
        Assert.Equal(parts.Sum(p => p.Items.Count), done.Count);
    }

    private static ConfigSync.Locks P(uint state, ushort part, ushort parts, params ConfigSync.Item[] items) =>
        new(ConfigSync.Format, state, part, parts, items);

    [Fact]
    public void A_client_puts_the_parts_together_and_starts_over_for_another_state()
    {
        var have = new Dictionary<ushort, ConfigSync.Locks>();
        Assert.Null(ConfigSync.Assemble(have, P(1, 0, 2, I("a", 20)), out var r0));
        Assert.Null(r0);
        // a part of a newer state: the old one's parts are dropped
        Assert.Null(ConfigSync.Assemble(have, P(2, 1, 2, I("b", 20)), out _));
        Assert.Single(have);
        var done = ConfigSync.Assemble(have, P(2, 0, 2, I("c", 20), new ConfigSync.Item("sync", "kiln", ConfigKind.Common, "{\"acceptConfigs\":false}"),
            new ConfigSync.Item("not-object", "m", ConfigKind.Client, "[1,2]"), new ConfigSync.Item("not-json", "m", ConfigKind.Client, "{")), out var r1);
        Assert.Null(r1);
        Assert.NotNull(done);
        // Kiln's sync switches are never the server's; values that are not one JSON object are left out
        Assert.Equal(["b", "c"], done.Keys.Order());
        Assert.Empty(have);
    }

    [Fact]
    public void A_client_refuses_parts_that_do_not_fit_and_holds_nothing_of_them()
    {
        var have = new Dictionary<ushort, ConfigSync.Locks>();
        Assert.Null(ConfigSync.Assemble(have, P(1, 0, 3, I("a", 20)), out _));
        Assert.Null(ConfigSync.Assemble(have, P(1, 3, 3, I("b", 20)), out var r0));  // a part number past the count
        Assert.NotNull(r0);
        Assert.Empty(have);
        Assert.Null(ConfigSync.Assemble(have, P(1, 0, ushort.MaxValue, I("a", 20)), out var r1));  // 65535 parts announced
        Assert.NotNull(r1);
        Assert.Empty(have);
        // parts that together hold more values than a state may: refused once over, nothing kept
        var big = new string('x', 1 << 20);
        string? refused = null;
        for (ushort k = 0; k < ConfigSync.MaxParts && refused is null; k++)
            ConfigSync.Assemble(have, P(5, k, (ushort)ConfigSync.MaxParts,
                Enumerable.Range(0, 1).Select(j => new ConfigSync.Item($"c{k}", "m", ConfigKind.Client, "{\"v\":\"" + big + "\"}")).ToArray()), out refused);
        Assert.NotNull(refused);
        Assert.Empty(have);
    }
}
