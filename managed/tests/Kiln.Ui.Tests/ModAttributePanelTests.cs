// SPDX-License-Identifier: MIT
// The Kiln panel of mods' own attributes beside the character screen (since 0.2.0-dev.32.37): one row per shown attribute,
// its display name and its value as its format shows it, its description and mod on hover; hidden ones left out.
using Kiln;
using Xunit;

namespace UiModAttributePanelTestSuite;

public sealed class ModAttributePanelTests
{
    [Fact]
    public void The_panel_lists_the_shown_attributes_with_their_formatted_values()
    {
        Attributes.Define("panel-echo", new() { DisplayName = "Spell Echo", Description = "Casts again.", Format = AttributeFormat.Percent, Default = 0.25 });
        Attributes.Define("panel-hidden", new() { Shown = false });
        Attributes.Define("panel-rage", new() { Format = AttributeFormat.Points, Default = 3 });
        var rows = ModAttributePanel.Rows(new EntityId(1));
        var echo = Assert.Single(rows, r => r.Name == "Spell Echo");
        Assert.Equal("25%", echo.Value);  // no native store here: the default
        Assert.Equal("Casts again.\n(kiln)", echo.Hover);
        Assert.Contains(rows, r => r.Name == "Panel Rage" && r.Value == "3" && r.Hover == "(kiln)");
        Assert.DoesNotContain(rows, r => r.Name == "Panel Hidden");
    }
}
