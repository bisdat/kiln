// SPDX-License-Identifier: MIT
// Mod attribute bonuses in item tooltips (lane modattr-equip, since 0.2.0-dev.32.37): a line per bonus of any item, as the world
// that runs has them; on a joined client its copy of the server's table (never its own registry), made again when the server
// sends a new table, cached while it is the same.
using Kiln;
using Xunit;

namespace UiModAttributeItemLinesTestSuite;

[Collection("modattr")]
public sealed class ModAttributeItemLinesTests : IDisposable
{
    public ModAttributeItemLinesTests()
    {
        ModAttributeItems.ResetForTests();
        ModAttributeItemLines.ResetForTests();
        ModAttributeItems.IsJoinedClient = static () => true;
    }

    public void Dispose()
    {
        ModAttributeItems.ResetForTests();
        ModAttributeItemLines.ResetForTests();
    }

    [Fact]
    public void A_joined_client_shows_its_server_s_bonuses_on_any_item()
    {
        var echo = Attributes.Define("lines-echo", new() { DisplayName = "Line Echo", Format = AttributeFormat.Percent });
        var rage = Attributes.Define("lines-rage", new() { Format = AttributeFormat.Points });
        const uint GameSword = 0x5307d001, Ring = 0x0a1a0001;
        Assert.Same(UiTooltipLines.None, ModAttributeItemLines.LinesFor(new ItemId(GameSword)));   // no table yet: nothing
        ModAttributeItems.ApplyRemote(1, 3, 0, new (uint, uint, double)[]
        {
            (GameSword, echo.Id.Value, 0.15), (GameSword, rage.IdOf(ModAttributeSlot.Multiplier).Value, 0.2), (Ring, rage.Id.Value, -3.0),
        });
        var sword = ModAttributeItemLines.LinesFor(new ItemId(GameSword));
        Assert.Equal(new[] { "+15% Line Echo", "+20% Lines Rage (base)" }, sword.Lines.Select(l => l.Text.ToString()));
        Assert.All(sword.Lines, l => Assert.Equal(TooltipColor.Positive, l.Color));
        var ring = ModAttributeItemLines.LinesFor(new ItemId(Ring));
        Assert.Equal(TooltipColor.Negative, Assert.Single(ring.Lines).Color);
        Assert.Same(sword, ModAttributeItemLines.LinesFor(new ItemId(GameSword)));   // the same table: the same lines
        // the server's next table: the lines follow it
        ModAttributeItems.ApplyRemote(2, 1, 0, new (uint, uint, double)[] { (GameSword, echo.Id.Value, 0.05) });
        Assert.Equal("+5% Line Echo", Assert.Single(ModAttributeItemLines.LinesFor(new ItemId(GameSword)).Lines).Text.ToString());
        Assert.Same(UiTooltipLines.None, ModAttributeItemLines.LinesFor(new ItemId(Ring)));
        Assert.Same(UiTooltipLines.None, ModAttributeItemLines.LinesFor(default));
    }

    // review of lane modattr-equip: an attribute only the server's mods define reads by the server's name and format (it sent them
    // before the table), and its line is made once, not every frame
    [Fact]
    public void A_server_only_attribute_reads_by_the_server_s_name()
    {
        var echo = Attributes.Define("lines-server-echo", new() { DisplayName = "Server Line Echo", Format = AttributeFormat.Percent });
        var names = ModAttributeRelay.NameMessagesFor([(0x5307d001u, echo.Id.Value, 0.1)], 4096).Single().Names;
        ModAttributeRegistry.ResetForTests();   // this client never defines it
        ModAttributeItems.IsJoinedClient = static () => true;
        ModAttributeItems.ApplyRemoteNames(names);
        ModAttributeItems.ApplyRemote(3, 1, 0, new (uint, uint, double)[] { (0x5307d001, echo.Id.Value, 0.1) });
        var lines = ModAttributeItemLines.LinesFor(new ItemId(0x5307d001));
        Assert.Equal("+10% Server Line Echo", Assert.Single(lines.Lines).Text.ToString());
        Assert.Same(lines, ModAttributeItemLines.LinesFor(new ItemId(0x5307d001)));   // final: cached
    }
}
