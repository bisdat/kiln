// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Rules.Tests;

[CollectionDefinition(nameof(CreativeFlameTests), DisableParallelization = true)]
public sealed class CreativeFlameCollection;

/// <summary>Kiln's creative mode beside Creative Mode (a Flame mod) in the same game.</summary>
[Collection(nameof(CreativeFlameTests))]
public sealed class CreativeFlameTests : IDisposable
{
    private static readonly EntityId P = new(5);

    public CreativeFlameTests() => CreativeFlame.Reset();

    public void Dispose()
    {
        CreativeFlame.Probe = null;
        CreativeFlame.SymbolsProbe = null;
        CreativeFlame.Reset();
    }

    private const string Sigs = @"S:\steamapps\common\Enshrouded\mods\creative\sigs\6AEB144C-2A3F000.json";

    /// <summary>The player's start of 2026-11-11: kiln-flame started Creative Mode from the launcher's Library, the mod
    /// looked for its files in &lt;game&gt;\mods\creative, found no symbol file for the build and no recipes there, and
    /// switched its game features off. Kiln's creative mode must not go idle for it, and says why.</summary>
    [Fact]
    public void ACreativeModeWithoutSymbolsForThisBuildLeavesKilnsCreativeModeAvailableAndSaysWhy()
    {
        CreativeFlame.Probe = () => true;
        CreativeFlame.SymbolsProbe = () => (CreativeFlame.SymbolsNone, Sigs);
        Assert.False(CreativeFlame.Running);
        Assert.False((CreativeServer.StateOf(P).Access & CreativeAccess.Idle) != 0);
        var status = Creative.Status();
        Assert.Contains("switches its game features off", status);
        Assert.Contains(Sigs, status);
        Assert.Contains("Kiln's creative mode is available", status);
        Assert.DoesNotContain(CreativeFlame.Note, status);
        Assert.Contains("6AEB144C-2A3F000", CreativeFlame.SwitchedOff);
    }

    /// <summary>A Creative Mode that has no symbol file for this build but recipes may still resolve the build: it counts
    /// as running, and /creative status says what to do if the mod's menu does not open.</summary>
    [Fact]
    public void ACreativeModeThatMayResolveTheBuildCountsAsRunningAndStatusSaysWhatToDo()
    {
        CreativeFlame.Probe = () => true;
        CreativeFlame.SymbolsProbe = () => (CreativeFlame.SymbolsRecipes, Sigs);
        Assert.True(CreativeFlame.Running);
        var status = Creative.Status();
        Assert.Contains("no symbol file for this game build", status);
        Assert.Contains(Sigs, status);
        Assert.Null(CreativeFlame.SwitchedOff);
    }

    /// <summary>Whatever kiln.flame says, /creative (Creative.Set, its reply in chat) never answers with nothing.</summary>
    [Theory]
    [InlineData(false, 0u)]
    [InlineData(true, 0u)]
    [InlineData(true, 1u)]
    [InlineData(true, 2u)]
    [InlineData(true, 3u)]
    public void CreativeAlwaysAnswers(bool running, uint symbols)
    {
        CreativeFlame.Probe = () => running;
        CreativeFlame.SymbolsProbe = () => (symbols, Sigs);
        Assert.False(string.IsNullOrWhiteSpace(Creative.Set(P, true).Message));
        Assert.False(string.IsNullOrWhiteSpace(Creative.Set(P, false).Message));
        Assert.False(string.IsNullOrWhiteSpace(Creative.Status()));
    }

    [Fact]
    public void WithoutKilnFlameNothingIsIdle()
    {
        // the unit-test host has no services: no kiln.flame, so Kiln's creative mode works as before
        Assert.False(CreativeFlame.Running);
        Assert.DoesNotContain("Creative Mode", Creative.Status());
    }

    /// <summary>Since 0.2.0-dev.32.37 Kiln's creative mode runs beside Creative Mode: nothing refuses for it; the player
    /// picks the overlaps.</summary>
    [Fact]
    public void CreativeModeRunningRefusesNothing()
    {
        CreativeFlame.Probe = () => true;
        Assert.True(CreativeFlame.Running);
        Assert.DoesNotContain("Creative Mode", CreativeTools.SetTime(12, "the console").Message);
        Assert.DoesNotContain("Creative Mode", CreativeTools.SetCycle(TimeCycle.Stopped, "the console").Message);
        var give = CreativeTools.Give(P, new ItemId(1)).GetAwaiter().GetResult();
        Assert.DoesNotContain("Creative Mode", give.Message);  // refused for not being in creative mode, not for Creative Mode
        Assert.DoesNotContain("Creative Mode", CreativeMap.Set(1) ?? "");
        Assert.StartsWith(CreativeFlame.Note, Creative.Status());
        Assert.Contains("/creative effect", CreativeFlame.Note);
    }

    [Fact]
    public void TheStateNeverTellsTheMenuToGoIdle()
    {
        CreativeFlame.Probe = () => true;
        var st = CreativeServer.StateOf(P);
        Assert.Equal(CreativeAccess.None, st.Access & CreativeAccess.Idle);
    }

    [Fact]
    public void OnceSeenRunningItStaysSeen()
    {
        var asks = 0;
        CreativeFlame.Probe = () => ++asks == 1;
        Assert.True(CreativeFlame.Running);
        Assert.True(CreativeFlame.Running);  // a mod that entered keeps its hooks: no second ask
        Assert.Equal(1, asks);
    }

    [Fact]
    public void LateCreativeModeKeepsAnExistingCreativeSession()
    {
        var set = new RuleSet(RuleScope.ForPlayer(P), PlayerRules.Creative, "kiln", "creative", null);
        var sets = (Dictionary<EntityId, RuleSet>)typeof(Creative).GetField("Sets",
            System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)!.GetValue(null)!;
        sets[P] = set;
        try
        {
            CreativeFlame.Probe = () => false;
            Assert.True(Creative.IsOn(P));
            CreativeFlame.Probe = () => true;
            Assert.True(Creative.IsOn(P));
            Assert.True(Creative.Set(P, true).Ok);  // "already on"
            Assert.True(set.Active);
            Assert.Contains(P, Creative.Players);
        }
        finally { sets.Remove(P); set.Dispose(); Creative.Forget(); }
    }
}
