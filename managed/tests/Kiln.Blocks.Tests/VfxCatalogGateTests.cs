// SPDX-License-Identifier: MIT
// K12 review (0.2.0-dev.32.37): the game VFX catalog is one game data build's (its header's svn=). In a game of another data build, or one Kiln has no
// record of, no game VFX has a layout: a block's parameters, tint and size are left out with a warning (the VFX plays as the game made it), and the C#
// setters refuse; never a block laid out from an old layout. Out of a game (tests, tools) the catalog is used as it is.
using Xunit;

namespace Kiln.BlockTests;

[CollectionDefinition("vfx catalog gate", DisableParallelization = true)]
public sealed class VfxCatalogGateCollection;

[Collection("vfx catalog gate")]
public sealed class VfxCatalogGateTests
{
    private static readonly Guid Lantern = Guid.Parse("0043def4-4a46-4df3-9c35-ded487281eb6");

    private sealed class InGame : IDisposable
    {
        private readonly Func<bool> _hosted = VfxLayouts.Hosted;
        private readonly Func<int?> _running = VfxLayouts.RunningDataBuild;

        public InGame(int? dataBuild)
        {
            VfxLayouts.Hosted = () => true;
            VfxLayouts.RunningDataBuild = () => dataBuild;
        }

        public void Dispose()
        {
            VfxLayouts.Hosted = _hosted;
            VfxLayouts.RunningDataBuild = _running;
        }
    }

    [Fact]
    public void The_catalog_names_its_data_build()
    {
        Assert.Equal([1321983], VfxLayouts.DataBuilds);
        Assert.Equal([1321983, 1330000], VfxLayouts.DataBuildsOf("# ... (client 1, svn=1321983,1330000; x)"));
        Assert.Empty(VfxLayouts.DataBuildsOf("# ... game data 27234833"));
        Assert.Null(VfxLayouts.Unusable);   // out of a game
    }

    [Fact]
    public void In_a_game_of_the_catalogs_build_every_layout_is_there()
    {
        using var _ = new InGame(1321983);
        Assert.Null(VfxLayouts.Unusable);
        Assert.NotNull(Vfx.Layout(VfxId.Of(Lantern)));
        Assert.True(Vfx.GameLayouts.Count > 1000);
    }

    [Theory]
    [InlineData(1330000, "this game is 1330000")]
    [InlineData(null, "no record of this game's data build")]
    public void In_another_game_no_game_vfx_has_a_layout_and_nothing_is_written(int? running, string why)
    {
        using var _ = new InGame(running);
        Assert.Contains(why, VfxLayouts.Unusable);
        Assert.Null(Vfx.Layout(VfxId.Of(Lantern)));
        Assert.Empty(Vfx.GameLayouts);
        Assert.Contains("not used here", Vfx.GameLayoutsSource);
        // Kiln's own VFX keep their one layout
        Assert.NotNull(Vfx.Layout(VfxId.Named("gate-test", "burst")));
        // C#: refused, saying why
        var e = Assert.Throws<ArgumentException>(() => new GameDataClone { Guid = Guid.NewGuid(), Name = "t.x", Base = "VFX_NPC_Place" }.WithVfxParameters(VfxId.Of(Lantern)));
        Assert.Contains(why, e.Message);
        // a block: loads, its game VFX plays as the game made it, and the mod is told
        var mod = ItemCompileGoldenTests.NewMod();
        var low = Compiler.Lower(mod, "glow", BlockJson.Parse<SpellBlock>(
            $$"""{ "name": "Glow", "cast": { "manaCost": 8 }, "delivery": { "type": "projectile", "vfx": { "name": "{{Lantern}}", "parameters": { "light_radius": 6 }, "tint": "#ff0000" }, "onHit": [ { "damage": { "ice": 9 } } ] } }""")).Low.Json;
        var t = low["templates"]!.AsArray().Select(x => x!.AsObject()).Single(x => ((string)x["name"]!).EndsWith(".projectile", StringComparison.Ordinal));
        Assert.Null(t["addComponents"]);
        Assert.DoesNotContain("VfxParameters", t.ToJsonString());
        Assert.Contains(mod.Warnings, w => w.Contains("delivery.vfx", StringComparison.Ordinal) && w.Contains(why, StringComparison.Ordinal));
    }
}
