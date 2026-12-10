// SPDX-License-Identifier: MIT
// Kiln.Visuals' per-item colours (since 0.2.0-dev.32.35) on the instance-data store against the fake game: the colours are
// Kiln's own value (owner kiln:visuals, key "colors"), so they follow the item from a chest to a player and back, ride the
// same bundles through a save and a restart (a chest's and a character's), and go with the item when it is destroyed.
using Xunit;
using static Kiln.InstanceHarness;

namespace Kiln;

[Collection("instance data")]
public sealed class VisualsItemColorsSaveTests : IDisposable
{
    private readonly InstanceHarness _h = new();
    private static readonly InstanceFields Cloak = Rec.Of(Rec.Sword, level: 3);
    private static readonly VisualColors Teal = new(new Color(0x10, 0x80, 0x90), new Color(0x20, 0x30, 0x40), new Color(0xff, 0xee, 0xdd, 0x80));
    private static readonly VisualColors Gold = VisualColors.All(new Color(0xd4, 0xaf, 0x37));

    private static IItemColorHost Host => LiveItemColorHost.Instance;

    public void Dispose() => _h.Dispose();

    private static VisualColors? ColorsOf(ItemInstanceRef item) => Host.TryGet(item, out var c) ? c : null;

    [Fact]
    public void Item_colours_follow_the_item_between_holders_and_come_back_after_a_save_and_restart()
    {
        var w = _h.World;
        var a = w.Chest(ChestTemplate, A);
        var b = w.Chest(ChestTemplate, B);
        var cloak = w.Give(a, 2, Cloak);
        var plain = w.Give(a, 3, Cloak);        // the same item type, no colours
        _h.Tag(plain, 7);                       // a mod's value beside Kiln's

        Host.Set(cloak, Teal);
        Assert.Equal(Teal, ColorsOf(cloak));
        Assert.Null(ColorsOf(plain));
        Assert.True(Host.AnyColored());

        w.Move(cloak, b, 0);                    // to another chest
        Assert.Equal(Teal, ColorsOf(cloak));
        _h.Save(1);
        Assert.Contains("instances/kiln:visuals", _h.Scopes(1));

        Assert.Equal(DataMatch.Exact, _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame())));
        w = _h.World;
        var nb = w.HolderAt(ChestTemplate, B);
        var na = w.HolderAt(ChestTemplate, A);
        var back = w.At(nb, 0);
        Assert.NotEqual(cloak, back);           // the game gave it a new id
        Assert.Equal(Teal, ColorsOf(back));
        Assert.Null(ColorsOf(w.At(na, 3)));
        Assert.Equal(7, _h.Count(w.At(na, 3)));
        Assert.Equal(Teal, Assert.Single(InstanceData.All(LiveItemColorHost.Key())).Value.ToColors());

        // To a player, recoloured, then the character's bundle carries it across another restart.
        var p = w.Join(Hero);
        w.Move(back, p, 12);
        Host.Set(back, Gold);
        _h.Save(2);
        Assert.Contains($"character-instances/{Hero.Text}/kiln:visuals", _h.Scopes(2));
        _h.Restart(2, FakeInstanceWorld.Load(w.SaveGame()));
        var again = _h.World.Join(Hero);
        _h.Tick();
        Assert.Equal(Gold, ColorsOf(_h.World.At(again, 12)));

        // Cleared: gone from the next save on.
        Assert.True(Host.Remove(_h.World.At(again, 12)));
        Assert.False(Host.Remove(_h.World.At(again, 12)));
        Assert.Null(ColorsOf(_h.World.At(again, 12)));
        Assert.False(Host.AnyColored());
    }

    [Fact]
    public void Mods_hear_no_instance_data_events_about_Kilns_item_colours()
    {
        // Kiln's own owners (kiln:gate's marks, kiln:visuals' colours: a ':' in the name, which no mod id has) are not a
        // mod's data: InstanceData's events never name them. A mod's values beside them are told as always.
        var changed = new List<InstanceDataChangedEvent>();
        using var sub = Events.On<InstanceDataChangedEvent>(changed.Add);
        var w = _h.World;
        var a = w.Chest(ChestTemplate, A);
        var cloak = w.Give(a, 2, Cloak);
        Host.Set(cloak, Teal);
        _h.Tag(cloak, 7);                       // a mod's value on the same item
        Host.Set(cloak, Gold);
        Assert.True(Host.Remove(cloak));
        Host.Set(cloak, Teal);
        Assert.Equal("sword-mod", Assert.Single(changed).Mod);

        _h.Save(1);
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()));
        w = _h.World;
        var back = w.At(w.HolderAt(ChestTemplate, A), 2);
        Assert.Equal(Teal, ColorsOf(back));
        Assert.Equal("sword-mod", Assert.Single(_h.Of<InstanceDataRestoredEvent>()).Mod);

        w.Destroy(back);
        _h.Tick();
        Assert.Equal("sword-mod", Assert.Single(_h.Of<InstanceDataLostEvent>()).Mod);
        Assert.DoesNotContain(_h.Events, e => e is InstanceDataParkedEvent { Mod: LiveItemColorHost.Owner });
    }

    [Fact]
    public void A_destroyed_item_takes_its_colours_with_it()
    {
        var w = _h.World;
        var a = w.Chest(ChestTemplate, A);
        var cloak = w.Give(a, 4, Cloak);
        Host.Set(cloak, Teal);
        Assert.True(Host.AnyColored());

        w.Destroy(cloak);
        _h.Tick();
        Assert.False(Host.AnyColored());
        _h.Save(1);
        _h.Restart(1, FakeInstanceWorld.Load(w.SaveGame()));
        Assert.False(Host.AnyColored());
        Assert.Empty(InstanceData.Parked(LiveItemColorHost.Key()));
    }
}
