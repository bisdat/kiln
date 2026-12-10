// SPDX-License-Identifier: MIT
// The all-session search for unbound world holders (InstanceStore.ResolveWorldHolders): one world search per template per
// tick pass instead of one per holder, a back-off for holders that keep finding nothing, a holder that comes back later is
// still bound within a few passes, and the same holders bind to the same entities as with one search per holder.
using System.Text.RegularExpressions;
using Xunit;
using static Kiln.InstanceHarness;

namespace Kiln;

[Collection("instance data")]
public sealed class InstanceHolderSearchTests
{
    private static readonly Guid Barrel = Guid.Parse("0000c4e5-0000-0000-0000-000000000002");
    private static readonly Guid Crate = Guid.Parse("0000c4e5-0000-0000-0000-000000000003");
    private static readonly InstanceFields Ring = Rec.Of(Rec.Ring, level: 2, perksAvailable: 2);

    /// <summary>Saves <paramref name="count"/> tagged chests (templates in turn), loads the save in a new world without
    /// the ones <paramref name="gone"/> picks (destroyed for good), and restarts the store on it without a tick.</summary>
    private static FakeInstanceWorld Load(InstanceHarness h, int count, Guid[] templates, Func<int, bool> gone)
    {
        var w = h.World;
        for (var i = 0; i < count; i++)
            h.Tag(w.Give(w.Chest(templates[i % templates.Length], new WorldPosition(10 * i, 0, 0)), 0, Ring), i);
        h.Save(1);
        var loaded = FakeInstanceWorld.Load(w.SaveGame());
        for (var i = 0; i < count; i++)
            if (gone(i)) loaded.Unload(loaded.HolderAt(templates[i % templates.Length], new WorldPosition(10 * i, 0, 0)));
        h.Restart(1, loaded, tick: false);
        return loaded;
    }

    private static void Pass(InstanceHarness h)
    {
        h.World.Step += 25;  // about a second; well inside the 10-minute match window
        h.Tick();
    }

    private static int Unbound => Store.Instances.Holders.Count(x => x.Key.Kind == HolderKind.World && !x.IsBound);

    // ---- searches per pass ----

    [Theory]
    [InlineData(16)]
    [InlineData(100)]
    public void One_search_per_template_per_pass_however_many_holders_wait(int count)
    {
        using var h = new InstanceHarness();
        var loaded = Load(h, count, [ChestTemplate], _ => true);
        Pass(h);
        Assert.Equal(1, loaded.FindCalls);                       // was min(16, count) radius finds, each a whole-world scan
        Assert.Equal(1, loaded.CaptureCalls);
        Assert.Equal(count, Unbound);
    }

    [Fact]
    public void Holders_of_three_templates_cost_three_searches_and_a_lone_holder_keeps_its_radius_find()
    {
        using var h = new InstanceHarness();
        // 15 holders: 7 chests, 7 barrels, 1 crate (a template with one holder: kiln.spawn's own radius find)
        var loaded = Load(h, 15, [ChestTemplate, Barrel, ChestTemplate, Barrel, ChestTemplate, Barrel, ChestTemplate, Barrel,
                                  ChestTemplate, Barrel, ChestTemplate, Barrel, ChestTemplate, Barrel, Crate], _ => true);
        Pass(h);
        Assert.Equal(3, loaded.FindCalls);
        Assert.Equal(2, loaded.CaptureCalls);
    }

    [Fact]
    public void Bindable_holders_bind_in_the_same_passes_as_before_with_one_search_a_pass()
    {
        using var h = new InstanceHarness();
        var loaded = Load(h, 40, [ChestTemplate], _ => false);
        Pass(h);
        Assert.Equal(40 - InstanceStore.ResolvePerTick, Unbound);    // the budget of 16 per pass is unchanged
        Pass(h);
        Assert.Equal(40 - 2 * InstanceStore.ResolvePerTick, Unbound);
        Pass(h);
        Assert.Equal(0, Unbound);
        Assert.Equal(3, loaded.FindCalls);                       // was 40
        Assert.Equal(40, h.Of<InstanceDataRestoredEvent>().Count);
    }

    // ---- back-off ----

    [Theory]
    [InlineData(16)]
    [InlineData(100)]
    public void Holders_that_never_bind_back_off_but_are_kept(int count)
    {
        using var h = new InstanceHarness();
        var loaded = Load(h, count, [ChestTemplate], _ => true);
        var perPass = new List<int>();
        for (var pass = 1; pass <= 60; pass++)
        {
            var before = loaded.FindCalls;
            Pass(h);
            perPass.Add(loaded.FindCalls - before);
        }
        // passes 1-5 at full rate, then every 2, 4, 8 passes: 6, 8, 12, 20, 28, 36, 44, 52, 60
        Assert.Equal(Enumerable.Repeat(1, InstanceStore.ResolveFullRateMisses), perPass.Take(InstanceStore.ResolveFullRateMisses));
        Assert.Equal(14, perPass.Sum());                         // was 960 (16 a pass)
        Assert.True(perPass.Skip(20).Chunk(InstanceStore.ResolveBackoffMaxPasses).All(c => c.Sum() <= 1));
        // nothing dropped or set aside for it: the match window alone counts missed sessions
        Assert.Equal(count, Unbound);
        Assert.All(Store.Instances.Holders, x => Assert.Null(x.Aside));
        Assert.Empty(h.Of<InstanceDataLostEvent>());
        h.EndWindow();
        Assert.Equal(count, h.Parked().Count(p => p.SessionsMissed == 1));
    }

    [Fact]
    public void The_back_off_schedule_is_capped()
    {
        var delays = Enumerable.Range(1, 12).Select(InstanceStore.ResolveBackoffPasses).ToArray();
        Assert.Equal([1UL, 1, 1, 1, 1, 2, 4, 8, 8, 8, 8, 8], delays);
    }

    [Fact]
    public void A_new_session_looks_for_backed_off_holders_at_full_rate_again()
    {
        using var h = new InstanceHarness();
        var loaded = Load(h, 16, [ChestTemplate], _ => true);
        for (var i = 0; i < 20; i++) Pass(h);
        Assert.All(Store.Instances.Holders, x => Assert.True(x.ResolveMisses > InstanceStore.ResolveFullRateMisses));
        Store.Instances.StartMatching();
        loaded.FindCalls = 0;
        Pass(h);
        Pass(h);
        Assert.Equal(2, loaded.FindCalls);
    }

    // ---- a holder that comes back later ----

    [Theory]
    [InlineData(1)]     // a lone holder: its own radius find on its own back-off
    [InlineData(16)]
    [InlineData(100)]
    public void A_backed_off_holder_that_comes_back_is_bound_within_the_back_off_cap_plus_one(int count)
    {
        for (var comeBack = 20; comeBack < 20 + InstanceStore.ResolveBackoffMaxPasses; comeBack++)  // every phase of the cap
        {
            using var h = new InstanceHarness();
            var loaded = Load(h, count, [ChestTemplate], _ => true);
            for (var i = 0; i < comeBack; i++) Pass(h);
            var area = (HolderIdentity.OfWorld(ChestTemplate, new WorldPosition(0, 0, 0), false, "Chest"), new List<(int, InstanceFields)> { (0, Ring) });
            var chest = loaded.Reload(area);                     // the chest at slot 0 streams in again
            var passes = 0;
            while (Store.Instances.Holders.All(x => x.Bound != chest) && passes < 50)
            {
                Pass(h);
                passes++;
            }
            // at most the cap; one more when more than 16 are due at once and its look was the capture's, not its own
            Assert.InRange(passes, 1, InstanceStore.ResolveBackoffMaxPasses + (count > InstanceStore.ResolvePerTick ? 1 : 0));
            Assert.Equal(0, h.Count(loaded.At(chest, 0)));
        }
    }

    [Fact]
    public void A_backed_off_holder_whose_template_another_holder_searches_is_due_on_the_next_pass()
    {
        using var h = new InstanceHarness();
        var loaded = Load(h, 17, [ChestTemplate], i => i < 16);  // 16 gone for good; #16 is there
        for (var i = 0; i < 20; i++) Pass(h);
        Assert.Equal(16, Unbound);
        var back = loaded.Reload((HolderIdentity.OfWorld(ChestTemplate, new WorldPosition(0, 0, 0), false, "Chest"), [(0, Ring)]));
        var noise = loaded.Chest(ChestTemplate, new WorldPosition(10, 0, 50));  // not a saved holder's place
        // the other 15 are due now (#0 is not: its next look is 8 passes after the last): their search captures the template
        var other = Store.Instances.Holders.Where(x => !x.IsBound && x.Key.Position.X > 0).ToArray();
        foreach (var x in other) x.ResolveNext = 0;
        Pass(h);                                                 // the capture shows #0's chest within reach
        Assert.Equal(0UL, Store.Instances.Holders.Single(x => x.Key.Position.X == 0).ResolveNext);
        Pass(h);
        Assert.Contains(Store.Instances.Holders, x => x.Bound == back);
        Assert.DoesNotContain(Store.Instances.Holders, x => x.Bound == noise);
    }

    // ---- parity with one search per holder ----

    [Theory]
    [InlineData(1)]
    [InlineData(2)]
    [InlineData(3)]
    [InlineData(4)]
    [InlineData(5)]
    [InlineData(6)]
    public void The_same_holders_bind_to_the_same_entities_as_with_one_search_per_holder(int seed)
    {
        var batched = Scenario(seed, capture: true);
        var single = Scenario(seed, capture: false);
        Assert.Equal(single.FullRate, batched.FullRate);         // pass by pass while every holder is still due each pass
        Assert.Equal(single.End, batched.End);
        Assert.Equal(single.Events, batched.Events);
        Assert.True(batched.Searches < single.Searches, $"batched {batched.Searches} >= per-holder {single.Searches}");
    }

    private sealed record Outcome(List<string> FullRate, string End, List<string> Events, int Searches);

    /// <summary>40-odd tagged chests of three templates, some mobile (16 m reach), some crowded at the save; after the load
    /// some are gone for good, some come back later, some stream in late, and look-alikes appear next to some (not certain
    /// which one it is).</summary>
    private static Outcome Scenario(int seed, bool capture)
    {
        using var h = new InstanceHarness();
        var rng = new Random(seed);
        Guid[] templates = [ChestTemplate, Barrel, Crate];
        var w = h.World;
        var n = 0;
        var cells = Enumerable.Range(0, 64).OrderBy(_ => rng.Next()).Take(36).ToArray();
        foreach (var cell in cells)
        {
            var template = templates[rng.Next(templates.Length)];
            var at = new WorldPosition(cell % 8 * 40.0, 0, cell / 8 * 40.0);
            var mobile = rng.Next(6) == 0;
            h.Tag(w.Give(w.Chest(template, at, mobile), 0, Ring), n++);
            if (rng.Next(6) == 0)  // a second one within reach at the save: crowded
                h.Tag(w.Give(w.Chest(template, at with { X = at.X + (mobile ? 9 : 0.3) }), 1, Ring), n++);
        }
        h.Save(1);
        var loaded = FakeInstanceWorld.Load(w.SaveGame());
        loaded.CaptureOff = !capture;
        h.Restart(1, loaded, tick: false);

        var later = new List<(int Pass, Action Act)>();
        foreach (var holder in loaded.Holders.Values.Where(x => x.Identity.Kind == HolderKind.World).OrderBy(x => x.Entity.Value).ToArray())
        {
            var id = holder.Identity;
            switch (rng.Next(12))
            {
                case 0:  // gone for good
                    loaded.Unload(holder.Entity);
                    break;
                case 1:  // its area unloads now and comes back later
                    var area = loaded.Unload(holder.Entity);
                    later.Add((rng.Next(2, 30), () => loaded.Reload(area)));
                    break;
                case 2:  // streams in late
                    holder.Initialized = false;
                    later.Add((rng.Next(2, 30), () => holder.Initialized = true));
                    break;
                case 3:  // a look-alike placed next to it after the load
                    loaded.Chest(id.Template, id.Position with { Z = id.Position.Z + (id.Mobile ? 5 : 0.2) });
                    break;
                case 4:  // a look-alike placed next to it later
                    later.Add((rng.Next(2, 30), () => loaded.Chest(id.Template, id.Position with { Z = id.Position.Z + 0.1 })));
                    break;
            }
        }

        string State() => string.Join("\n", Store.Instances.Holders.Where(x => x.Key.Kind == HolderKind.World).OrderBy(x => x.Key.Text)
            .Select(x => $"{x.Key.Text} bound={x.Bound.Value} aside={x.Aside} missed={x.Missed} records={x.Records.Count}"));

        var fullRate = new List<string>();
        for (var pass = 1; pass <= 80; pass++)
        {
            foreach (var (_, act) in later.Where(l => l.Pass == pass)) act();
            Pass(h);
            if (pass <= InstanceStore.ResolveFullRateMisses) fullRate.Add(State());
        }
        h.EndWindow();
        // as a set: a holder that comes back is bound in a later pass without the capture's look (same entity, same result)
        // (item stamps come from one per-process counter: compared without them)
        var events = h.Events.Select(e => Regex.Replace(e.ToString() ?? "", "#[0-9]+", "#")).Order(StringComparer.Ordinal).ToList();
        return new Outcome(fullRate, State(), events, loaded.FindCalls);
    }
}
