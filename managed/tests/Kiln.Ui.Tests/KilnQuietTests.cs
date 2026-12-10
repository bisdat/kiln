// SPDX-License-Identifier: MIT
// The player's switch "Show Kiln in the game's menus and notices" makes Kiln quiet about being there (its Mods entry, its
// footer line, its What's new window) and never about a problem the player has to act on (KilnQuiet.cs). The line between
// the two is a table (KilnNotice), the footer and What's new ask it, and the notices that stay never do. No game.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033 // the redesign's experimental surface

namespace Kiln.KilnMenuEntryTests;

[Collection(UiSerial.Name)]
public sealed unsafe class KilnQuietTests : KilnMenuEntryFixture
{
    private static readonly KilnNotice[] Quieted = [KilnNotice.MainMenuEntry, KilnNotice.FooterLine, KilnNotice.WhatsNew];

    [Fact]
    public void The_switch_quiets_only_what_tells_the_player_nothing_to_act_on()
    {
        foreach (var notice in Enum.GetValues<KilnNotice>())
            Assert.Equal(Quieted.Contains(notice), KilnQuiet.Quiets(notice));
    }

    [Fact]
    public void The_notices_that_ask_something_of_the_player_are_all_in_the_table_and_never_quiet()
    {
        // a mod that did not start, a server's refusal, the do-not-save warning, a feature a crash turned off, a joined world's edit
        KilnNotice[] stay = [KilnNotice.ModsDidNotStart, KilnNotice.ServerRefusal, KilnNotice.DoNotSave, KilnNotice.MenuScrollOff, KilnNotice.JoinedWorldEdit];
        Assert.Equal(Enum.GetValues<KilnNotice>().Length, Quieted.Length + stay.Length);
        PlayerLook.Use(LookSettings.Default with { KilnMenusAndNotices = false });
        Assert.True(KilnQuiet.Active);
        foreach (var n in stay) Assert.True(KilnQuiet.Shown(n), n.ToString());
        foreach (var n in Quieted) Assert.False(KilnQuiet.Shown(n), n.ToString());
        PlayerLook.Use(LookSettings.Default);
        Assert.False(KilnQuiet.Active);
        foreach (var n in Enum.GetValues<KilnNotice>()) Assert.True(KilnQuiet.Shown(n), n.ToString());
    }

    [Fact]
    public void The_footer_line_flag_needs_Kiln_s_setting_and_the_player_s_switch()
    {
        Assert.Equal(UiNative.FooterShown, MainMenuFooter.FlagsFor(true));
        Assert.Equal(0u, MainMenuFooter.FlagsFor(false));
        PlayerLook.Use(LookSettings.Default with { KilnMenusAndNotices = false });
        Assert.Equal(0u, MainMenuFooter.FlagsFor(true));
        Assert.Equal(0u, MainMenuFooter.FlagsFor(false));
    }

    private static readonly List<(int Mods, uint Flags)> Footer = [];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void RecordFooter(int mods, uint flags)
    {
        lock (Footer) Footer.Add((mods, flags));
    }

    private static (int Mods, uint Flags) LastFooter()
    {
        lock (Footer) return Footer[^1];
    }

    [Fact]
    public void Turning_the_switch_off_takes_Kiln_s_footer_line_away_and_on_again_brings_it_back()
    {
        var old = FakeUiTable.Table;
        var t = (UiNative.TableFooter*)NativeMemory.AllocZeroed((nuint)sizeof(UiNative.TableFooter));
        try
        {
            ((UiNative.Table*)t)->Header.Size = (uint)sizeof(UiNative.TableConstraints);
            ((UiNative.Table*)t)->Header.Version = 7;
            t->MenuFooter = &RecordFooter;
            FakeUiTable.Table = (UiNative.Table4*)t;
            UiNative.ResetForTests();
            UiNative.T->Header.Size = (uint)sizeof(UiNative.TableFooter);
            lock (Footer) Footer.Clear();
            MainMenuFooter.ResetForTests();
            MainMenuFooter.SnapshotSource = static () => new CatalogSnapshot
            {
                Mods = [new CatalogMod { Engine = "kiln", Id = "a", Name = "a", State = ModRunState.Loaded }],
            };
            MainMenuFooter.Start();
            MainMenuFooter.Push();
            Assert.Equal((1, UiNative.FooterShown), LastFooter());

            PlayerLook.Use(LookSettings.Default with { KilnMenusAndNotices = false });   // the setting changed: no push of the footer's own
            Assert.Equal((1, 0u), LastFooter());                                            // kiln.ui is told the line is off
            PlayerLook.Use(LookSettings.Default);
            Assert.Equal((1, UiNative.FooterShown), LastFooter());
        }
        finally
        {
            MainMenuFooter.ResetForTests();
            FakeUiTable.Table = old;
            UiNative.ResetForTests();
            NativeMemory.Free(t);
        }
    }

    [Fact]
    public void What_s_new_waits_only_while_the_switch_is_off()
    {
        Assert.False(ModChangelogNotice.Quieted());
        PlayerLook.Use(LookSettings.Default with { KilnMenusAndNotices = false });
        Assert.True(ModChangelogNotice.Quieted());
        PlayerLook.Use(LookSettings.Default);
        Assert.False(ModChangelogNotice.Quieted());
    }

    [Fact]
    public void Only_the_quiet_surfaces_ask_the_switch()
    {
        // the notices that stay must not consult KilnQuiet: a new reader of the switch is a decision (KilnNotice), so this list is
        // the one place a change to it shows
        var dir = Path.Combine(RepoRoot(), "managed", "services", "Kiln.Ui");
        var readers = Directory.GetFiles(dir, "*.cs")
            .Where(f => Path.GetFileName(f) != "KilnQuiet.cs" && File.ReadAllText(f).Contains("KilnQuiet.", StringComparison.Ordinal))
            .Select(Path.GetFileName).Order().ToArray();
        Assert.Equal(["MainMenuFooter.cs", "ModChangelog.cs"], readers);
        foreach (var stays in new[] { "ModStartNotice.cs", "RefusalNotice.cs", "SfiNotice.cs", "ShroudForgeJoinedNotice.cs" })
            Assert.DoesNotContain("KilnQuiet", File.ReadAllText(Path.Combine(dir, stays)));
    }

    private static string RepoRoot([CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        return d ?? throw new InvalidOperationException("no repository above " + source);
    }
}
