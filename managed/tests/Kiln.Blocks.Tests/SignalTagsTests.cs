// SPDX-License-Identifier: MIT
// Kiln's own kiln.Signal tag spaces (SignalTags): no two overlap. Until the 32.37 merge a status's start and end tags (0xB10E, the
// whole 16 bits) were also the charges-taken tags (0xB10E8000), so a status's end could take charges and a take could end a status.
using Xunit;

namespace Kiln.BlockTests;

public sealed class SignalTagsTests
{
    [Fact]
    public void No_two_of_Kilns_signal_tag_spaces_overlap()
    {
        var all = SignalTags.All;
        for (var i = 0; i < all.Length; i++)
            for (var j = i + 1; j < all.Length; j++)
                Assert.False(SignalTags.Overlap(all[i], all[j]), $"{all[i].Name} (0x{all[i].Prefix:x8}) overlaps {all[j].Name} (0x{all[j].Prefix:x8})");
    }

    [Fact]
    public void Overlap_sees_a_space_inside_another()
    {
        // the bug this table ended: a 16-bit space over a 15-bit one in its upper half
        Assert.True(SignalTags.Overlap(("status", 0xB10E0000, 0xFFFF0000), ("take", 0xB10E8000, 0xFFFF8000)));
        Assert.False(SignalTags.Overlap(("status", 0xB1130000, 0xFFFF0000), ("take", 0xB10E8000, 0xFFFF8000)));
    }

    [Fact]
    public void Every_space_holds_its_runtimes_tags()
    {
        // each runtime's tags carry its own prefix under its mask
        Assert.Contains(SignalTags.All, s => s.Prefix == StatusControls.TagBit && s.Mask == 0xFFFF0000);
        Assert.Contains(SignalTags.All, s => s.Prefix == EffectActions.TagBit && s.Mask == 0xFFFF0000);
        var status = StatusControls.TagOf("signal-tags-test", "s");
        Assert.Equal(SignalTags.Status, status & 0xFFFF0000);
        Assert.Equal(SignalTags.Status, (status | StatusControls.EndBit) & 0xFFFF0000);
        var take = AbilityRuntime.TakeTag("signal-tags-test.item", 2);
        Assert.Equal(SignalTags.Take, take & 0xFFFF8000);
        Assert.NotEqual(SignalTags.Status, take & 0xFFFF0000);
        var cleanse = AbilityRuntime.CleanseTag(BuffTag.Poison);
        Assert.Equal(SignalTags.Cleanse, cleanse & 0xFFFF8000);
    }
}
