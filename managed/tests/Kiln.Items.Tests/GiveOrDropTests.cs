// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.ItemsTests;

/// <summary>Items.GiveOrDrop without a game (0.2.0-dev.32.37): how many drop after a give. The give and the drop are the
/// lab's (mods/tests/aim-effects-test).</summary>
public sealed class GiveOrDropTests
{
    private static ItemsResult R(ItemsStatus s, int done) => new(s, new EntityId(1), new ItemId(5), 10, done, [], "", 0, 1, false);

    [Fact]
    public void Only_what_found_no_room_drops()
    {
        Assert.Equal(0, Items.RestOf(R(ItemsStatus.Done, 10), 10));
        Assert.Equal(4, Items.RestOf(R(ItemsStatus.Partial, 6), 10));
        Assert.Equal(10, Items.RestOf(R(ItemsStatus.NoRoom, 0), 10));
        foreach (var s in new[] { ItemsStatus.UnknownItem, ItemsStatus.NoInventory, ItemsStatus.Refused, ItemsStatus.Unavailable, ItemsStatus.Dropped, ItemsStatus.Filtered })
            Assert.Equal(-1, Items.RestOf(R(s, 0), 10));
    }

    [Fact]
    public async Task A_count_out_of_range_throws()
    {
        await Assert.ThrowsAsync<ArgumentOutOfRangeException>(() => Items.GiveOrDrop(new EntityId(1), new ItemId(5), 0));
        await Assert.ThrowsAsync<ArgumentOutOfRangeException>(() => Items.GiveOrDrop(new EntityId(1), new ItemId(5), 65536));
        Assert.True(new GiveOrDropResult(R(ItemsStatus.Done, 10), 0, EntityId.None, null).Ok);
        Assert.False(new GiveOrDropResult(R(ItemsStatus.Refused, 0), 0, EntityId.None, "no").Ok);
    }

    [Fact]
    public void Its_display_name_is_never_empty()
    {
        // 0.2.0-dev.32.37 review: never-null DisplayName; an item no catalog knows still has Kiln's name for it
        Assert.False(string.IsNullOrEmpty(new GiveOrDropResult(R(ItemsStatus.Done, 10), 0, EntityId.None, null).DisplayName));
        var none = R(ItemsStatus.UnknownItem, 0) with { Item = ItemId.None };
        Assert.Equal("Nothing", new GiveOrDropResult(none, 0, EntityId.None, "unknown").DisplayName);
    }
}
