// SPDX-License-Identifier: MIT
using System.Buffers.Binary;
using Xunit;

namespace Kiln.PlayerTests;

/// <summary>The ground ring's point without a game (ground-reticle, 0.2.0-dev.32.37): the cursor's position read from a
/// PlayerInput's bytes only when the server's verdict (ServerCursor.primaryFlags) is 0, which spells' rings Kiln's aim
/// follows, and the reach rule. The offsets come from kiln.types in a game; the read in a game is the lab's and a real
/// client's (dev32/out/ground-reticle/NOTES.md).</summary>
[Collection("ground cursor")]
public sealed class GroundCursorTests : IDisposable
{
    public GroundCursorTests() => GroundCursor.Reset();

    public void Dispose() => GroundCursor.Reset();

    private const double Fixed = 4294967296.0;

    private static byte[] Input(int at, double x, double y, double z)
    {
        var b = new byte[at + 56];
        BinaryPrimitives.WriteInt64LittleEndian(b.AsSpan(at), (long)(x * Fixed));
        BinaryPrimitives.WriteInt64LittleEndian(b.AsSpan(at + 8), (long)(y * Fixed));
        BinaryPrimitives.WriteInt64LittleEndian(b.AsSpan(at + 16), (long)(z * Fixed));
        return b;
    }

    private static byte[] Cursor(int at, uint flags)
    {
        var b = new byte[at + 8];
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(at), flags);
        return b;
    }

    [Fact]
    public void The_cursor_is_the_point_only_when_the_server_passed_it()
    {
        // offsets as server 27235125 has them (PlayerInput + 0x300, ServerCursor + 0xc); any offsets work
        var input = Input(0x300, 3841.5, 837.25, -1479.75);
        Assert.Equal(new WorldPosition(3841.5, 837.25, -1479.75), GroundCursor.Decode(input, 0x300, Cursor(0xc, 0), 0xc));
        Assert.Null(GroundCursor.Decode(input, 0x300, Cursor(0xc, 1u << 3), 0xc));   // CursorTooFarAway: the game spawns nothing there either
        Assert.Null(GroundCursor.Decode(Input(0x300, 0, 0, 0), 0x300, Cursor(0xc, 0), 0xc));   // nothing sent yet
        Assert.Null(GroundCursor.Decode(input.AsSpan(0, 0x310), 0x300, Cursor(0xc, 0), 0xc)); // too short
        Assert.Null(GroundCursor.Decode(input, 0x300, new byte[0xe], 0xc));
        Assert.Null(GroundCursor.Decode(input, -1, Cursor(0xc, 0), 0xc));
    }

    [Fact]
    public void Only_a_ground_aimed_spell_in_the_spell_slot_with_the_staff_or_it_in_hand_shows_the_ring()
    {
        const uint Spell = 0x1234, Staff = 0x77, Sword = 0x99;
        Assert.False(GroundCursor.Shows(Spell, Staff, Staff));   // not registered
        Assert.False(GroundCursor.Any);
        GroundCursor.Add(Spell);
        GroundCursor.Add(0);                                      // no item: ignored
        Assert.True(GroundCursor.Any);
        Assert.True(GroundCursor.Follows(Spell));
        Assert.False(GroundCursor.Follows(0));
        Assert.True(GroundCursor.Shows(Spell, Staff, Staff));
        Assert.True(GroundCursor.Shows(Spell, Staff, Spell));    // what the running cast uses
        Assert.True(GroundCursor.Shows(Spell, Staff, 0));        // in hand not known
        Assert.False(GroundCursor.Shows(Spell, Staff, Sword));   // a sword's cursor is no ring
        Assert.False(GroundCursor.Shows(0x5678, Staff, Staff));  // another spell selected
    }

    [Fact]
    public void The_ring_counts_within_the_range_and_two_metres_more()
    {
        var chest = new WorldPosition(0, 11.5, 0);
        Assert.True(GroundCursor.Within(chest, new WorldPosition(0, 11.5, 31), 30));
        Assert.True(GroundCursor.Within(chest, new WorldPosition(0, 11.5, 32), 30));
        Assert.False(GroundCursor.Within(chest, new WorldPosition(0, 11.5, 32.5), 30));
    }
}
