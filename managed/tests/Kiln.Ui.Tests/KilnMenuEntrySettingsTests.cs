// SPDX-License-Identifier: MIT
// The player's switch "Show Kiln in the game's menus" in the game, Settings > Kiln (KilnSettingsPage.cs): a toggle in "Kiln's
// menus"; showing the entry again applies at once, hiding it asks first (ConfirmPanel) and says what still opens Kiln's menu
// and where the entry comes back, Reset to defaults shows it again without asking. No game.
using Kiln;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033 // the redesign's experimental surface

namespace Kiln.KilnMenuEntryTests;

[Collection(UiSerial.Name)]
public sealed class KilnMenuEntrySettingsTests : KilnMenuEntryFixture
{
    [Fact]
    public void Settings_Kiln_has_the_switch_and_hiding_asks_first_and_says_how_to_get_it_back()
    {
        ConfirmPanel.Observe(ConfirmHost.Shell, shellOpen: true);
        var src = SettingsOwners.Source("kiln")!;
        var field = src.Owner().Fields.Single(f => f.Key == "menu.kiln_entry");
        Assert.Equal(("Show Kiln in the game's menus", SettingControl.Toggle), (field.Label, field.Kind));
        Assert.Equal(true, field.Value);
        Assert.Equal(true, field.Default);
        Assert.Equal("kiln.json · ui.kilnMenuEntry", field.RawId);
        Assert.Contains("Mods", field.Description);

        Assert.True(src.Set("menu.kiln_entry", false));
        var q = ConfirmPanel.Current!.Question;                  // asked: nothing changed yet
        Assert.True(PlayerLook.Current.KilnEntry);
        Assert.Contains("Insert", q.Body);                        // the key that opens Kiln's menu without the entry
        Assert.Contains("launcher", q.Body);                      // and the way back in
        Assert.Contains("Game & Kiln", q.Body);
        Assert.Contains("Settings > Kiln", q.Body);
        Assert.Contains("mods keep working", q.Body);
        ConfirmPanel.Choose(false);                               // keep it shown
        Assert.True(PlayerLook.Current.KilnEntry);
        Assert.True((bool)src.Owner().Fields.Single(f => f.Key == "menu.kiln_entry").Value!);

        Assert.True(src.Set("menu.kiln_entry", false));
        Assert.NotNull(ConfirmPanel.Current);                     // the panel shows it (as its frame does), then the player answers
        ConfirmPanel.Choose(true);                                // hide it
        Assert.False(PlayerLook.Current.KilnEntry);
        Assert.Equal(Hidden, Told());
        Assert.False((bool)src.Owner().Fields.Single(f => f.Key == "menu.kiln_entry").Value!);
        Assert.Equal(SettingsMarker.Modified, src.Owner().Marker);

        Assert.True(src.Set("menu.kiln_entry", false));           // already hidden: nothing to ask
        Assert.Null(ConfirmPanel.Current);
        Assert.True(src.Set("menu.kiln_entry", true));            // showing it again asks nothing
        Assert.Null(ConfirmPanel.Current);
        Assert.True(PlayerLook.Current.KilnEntry);
        Assert.Equal(0u, Told());
    }

    [Fact]
    public void Without_a_Kiln_surface_to_ask_in_the_entry_stays_shown()
    {
        var src = SettingsOwners.Source("kiln")!;
        Assert.False(ConfirmPanel.SurfaceOpen);
        Assert.False(src.Set("menu.kiln_entry", false));
        Assert.True(PlayerLook.Current.KilnEntry);
        Assert.False(src.Set("menu.kiln_entry", "no"));           // not a switch's value
    }

    [Fact]
    public void Reset_to_defaults_shows_the_entry_again_without_asking()
    {
        ConfirmPanel.Observe(ConfirmHost.Shell, shellOpen: true);
        PlayerLook.Use(LookSettings.Default with { KilnEntry = false });
        var src = SettingsOwners.Source("kiln")!;
        var fields = src.Owner().Fields;
        Assert.Contains(SettingsEditor.ResetPlan(fields), f => f.Key == "menu.kiln_entry");
        new SettingsEditor().Reset(new SettingsOwners.Target(), "kiln", fields, 0);
        Assert.Null(ConfirmPanel.Current);
        Assert.True(PlayerLook.Current.KilnEntry);
        Assert.Equal(0u, Told());
    }
}
