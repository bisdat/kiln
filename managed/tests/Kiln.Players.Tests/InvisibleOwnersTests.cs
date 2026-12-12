// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.PlayerTests;

/// <summary>Players.SetInvisible's walk from an entity drawn on a character to its player (InvisibleOwners.OwnerOf): which
/// weapon, dagger, back item or mod copy the server hides with an invisible player, and which it shows again at the end.</summary>
public sealed class InvisibleOwnersTests
{
    // A DespawnLink table: entity -> parent (0: none).
    private static Func<uint, uint> Links(params (uint Entity, uint Parent)[] links)
    {
        var map = links.ToDictionary(l => l.Entity, l => l.Parent);
        return e => map.TryGetValue(e, out var p) ? p : 0;
    }

    private static readonly Func<uint, bool> SevenHeld = p => p == 7;

    [Fact]
    public void A_weapon_on_a_held_player_is_theirs()
    {
        Assert.Equal(7u, InvisibleOwners.OwnerOf(3001, Links((3001, 7)), SevenHeld));
        Assert.Equal(1023u, InvisibleOwners.OwnerOf(3001, Links((3001, 1023)), p => p == 1023));
    }

    [Fact]
    public void A_weapon_on_a_player_who_is_not_held_is_no_ones()
    {
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links((3001, 3)), SevenHeld));
        // the first player up the chain decides: a copy under player 3 is not player 7's even if 3 hangs under 7
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links((3001, 3), (3, 7)), SevenHeld));
    }

    [Fact]
    public void A_dagger_under_its_pair_and_a_visual_under_a_mods_copy_are_the_players()
    {
        // the two daggers of a pair link to the pair's entity, which links to the player
        var links = Links((3002, 7), (3003, 3002), (3004, 3002));
        Assert.Equal(7u, InvisibleOwners.OwnerOf(3003, links, SevenHeld));
        Assert.Equal(7u, InvisibleOwners.OwnerOf(3004, links, SevenHeld));
        Assert.Equal(7u, InvisibleOwners.OwnerOf(3002, links, SevenHeld));
        // Dressed to Kill: a copy of a hotbar pair of daggers (linked to the player), its daggers, an effect under a dagger
        var copy = Links((5000, 7), (5001, 5000), (5002, 5001));
        Assert.Equal(7u, InvisibleOwners.OwnerOf(5002, copy, SevenHeld));
    }

    [Fact]
    public void The_walk_stops_at_its_depth()
    {
        var links = Links((6004, 6003), (6003, 6002), (6002, 6001), (6001, 7));
        Assert.Equal(4, InvisibleOwners.MaxDepth);
        Assert.Equal(7u, InvisibleOwners.OwnerOf(6004, links, SevenHeld));  // four links up
        var deeper = Links((6005, 6004), (6004, 6003), (6003, 6002), (6002, 6001), (6001, 7));
        Assert.Equal(0u, InvisibleOwners.OwnerOf(6005, deeper, SevenHeld));  // five: no owner
    }

    [Fact]
    public void Loops_ends_and_non_players_have_no_owner()
    {
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links(), SevenHeld));                              // no DespawnLink
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links((3001, 3001)), SevenHeld));                  // its own parent
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links((3001, 3002), (3002, 3001)), SevenHeld));    // a loop
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links((3001, 70000)), _ => true));                 // an NPC's weapon
        Assert.Equal(0u, InvisibleOwners.OwnerOf(3001, Links((3001, 1024), (1024, 0)), _ => true));       // 1024 is no player
        Assert.Equal(0u, InvisibleOwners.OwnerOf(7, Links((7, 8)), _ => true));                           // a player itself
    }

    [Fact]
    public void At_the_end_only_entities_still_on_that_player_are_shown()
    {
        // the end check: the walk with "held" = that one player. An id Kiln hid that names another player's weapon now
        // (despawned and reused) is left alone.
        Func<uint, bool> sevenOnly = p => p == 7;
        Assert.Equal(7u, InvisibleOwners.OwnerOf(3001, Links((3001, 7)), sevenOnly));
        Assert.NotEqual(7u, InvisibleOwners.OwnerOf(3001, Links((3001, 9)), sevenOnly));
        Assert.NotEqual(7u, InvisibleOwners.OwnerOf(3001, Links(), sevenOnly));
    }
}
