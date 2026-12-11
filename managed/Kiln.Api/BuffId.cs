// SPDX-License-Identifier: MIT
using System.Globalization;

namespace Kiln;

/// <summary>A buff or debuff type: the game's BuffTypeId, FNV-1a-32 of the buff's 16 GUID bytes (the id the game's buff
/// slots, saves and network carry, <c>GameBuffs.Ids.X</c>, <c>EntityBuff.Id</c>, the registry's
/// <c>game:buff_&lt;8 hex digits&gt;</c>). One handle for the three ways a buff is named: it converts from a
/// <see cref="uint"/> id and from a buff's <see cref="Guid"/> (hashed as the game hashes it), and to a <see cref="uint"/>,
/// so every buff API that takes a <c>uint</c> id takes a <see cref="BuffId"/> too. <c>default</c> is <see cref="None"/>.
/// Since 0.2.0-dev.32.37.</summary>
/// <remarks>The conversion to <see cref="uint"/> also reaches any number parameter (C# widens a <c>uint</c> further), so
/// pass a <see cref="BuffId"/> only where a buff id is meant. A <c>switch</c> with <c>GameBuffs.Ids.X</c> cases switches on
/// <see cref="Value"/> (a pattern takes no user conversion): <c>switch (e.Buff.Value) { case GameBuffs.Ids.Hemotoxin_5ac4f364: ... }</c>.</remarks>
/// <example><code>
/// BuffId hemotoxin = GameBuffs.Ids.Hemotoxin_5ac4f364;      // from the generated id
/// BuffId heal = new Guid("be0e7626-e95f-4a14-844a-2af52501698e");  // from a GUID: 0x339519bd
/// var fatigue = BuffId.Parse("game:buff_51098401");          // registry id, "0x51098401" or "buff_51098401"
/// Log.Info($"{hemotoxin.DisplayName} {hemotoxin}");          // "Hemotoxin 0x5ac4f364"
/// </code></example>
/// <param name="Value">The id; 0 is none.</param>
public readonly record struct BuffId(uint Value)
{
    /// <summary>No buff (0).</summary>
    public static readonly BuffId None = default;

    /// <summary>True for <see cref="None"/>.</summary>
    public bool IsNone => Value == 0;

    /// <summary>The name players see for the buff, never null or empty: the game's text of its name (in the game's text
    /// language on a game client; English from a Kiln catalog on a server), else one made from its id ("Buff 5ac4f364");
    /// "No buff" for <see cref="None"/>. Any thread; never waits.</summary>
    public string DisplayName => IsNone ? "No buff" : DisplayNames.Buff(Value).Name;

    /// <summary>Where <see cref="DisplayName"/> comes from (<see cref="DisplayNameSource.Derived"/> for
    /// <see cref="None"/>).</summary>
    public DisplayNameSource DisplayNameSource => IsNone ? DisplayNameSource.Derived : DisplayNames.Buff(Value).Source;

    /// <summary>The buff's name in <paramref name="language"/> ("de-de"; null or "" for the game's text language), as
    /// <see cref="DisplayName"/>.</summary>
    public string DisplayNameIn(string? language) => IsNone ? "No buff" : DisplayNames.Buff(Value, language).Name;

    /// <summary>The id the game gives the buff with this GUID: FNV-1a-32 of its 16 bytes (the game hashes a buff
    /// reference and reads nothing else). <see cref="Guid.Empty"/> is <see cref="None"/>.</summary>
    public static BuffId Of(Guid buff)
    {
        if (buff == Guid.Empty) return None;
        Span<byte> b = stackalloc byte[16];
        buff.TryWriteBytes(b);
        return new BuffId(Fnv(b));
    }

    /// <summary>The id the game gives the buff with these 16 GUID bytes (as stored in the game's data).</summary>
    /// <exception cref="ArgumentException"><paramref name="guid"/> is not 16 bytes.</exception>
    public static BuffId FromGuidBytes(ReadOnlySpan<byte> guid)
    {
        if (guid.Length != 16) throw new ArgumentException("a GUID has 16 bytes", nameof(guid));
        var zero = true;
        foreach (var x in guid) zero &= x == 0;
        return zero ? None : new BuffId(Fnv(guid));
    }

    /// <summary>A buff named as text: <c>"0x5ac4f364"</c> (a <c>GameBuffs.X</c> constant), <c>"5ac4f364"</c>,
    /// <c>"buff_5ac4f364"</c> (kiln.gamedata's name), <c>"game:buff_5ac4f364"</c> (its registry id), or a GUID
    /// (<c>"be0e7626-e95f-4a14-844a-2af52501698e"</c>, hashed). Case does not matter.</summary>
    /// <exception cref="FormatException">None of these, or an id of 0.</exception>
    public static BuffId Parse(string text) =>
        TryParse(text, out var id) ? id : throw new FormatException($"'{text}' names no buff: 0x and 8 hex digits, buff_<id>, game:buff_<id> or a GUID");

    /// <summary><see cref="Parse"/> that answers false instead of throwing.</summary>
    public static bool TryParse(string? text, out BuffId id)
    {
        id = None;
        if (string.IsNullOrWhiteSpace(text)) return false;
        var s = text.Trim();
        if (s.StartsWith("game:", StringComparison.OrdinalIgnoreCase)) s = s[5..];
        if (s.StartsWith("buff_", StringComparison.OrdinalIgnoreCase)) s = s[5..];
        else if (s.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) s = s[2..];
        if (s.Length is >= 1 and <= 8 && uint.TryParse(s, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var v))
        {
            if (v == 0) return false;
            id = new BuffId(v);
            return true;
        }
        if (text.Trim().Length >= 32 && Guid.TryParse(text.Trim(), out var g) && g != Guid.Empty)
        {
            id = Of(g);
            return true;
        }
        return false;
    }

    /// <summary>The id as <c>0x&lt;8 hex digits&gt;</c> (<c>"0x5ac4f364"</c>, the form of a <c>GameBuffs.X</c>
    /// constant).</summary>
    public override string ToString() => $"0x{Value:x8}";

    /// <summary>A buff id (<c>GameBuffs.Ids.X</c>, <c>EntityBuff.Id</c>).</summary>
    public static implicit operator BuffId(uint id) => new(id);

    /// <summary>A buff's GUID, hashed as the game hashes it (<see cref="Of"/>).</summary>
    public static implicit operator BuffId(Guid buff) => Of(buff);

    /// <summary>The id, for every buff API that takes a <c>uint</c>.</summary>
    public static implicit operator uint(BuffId id) => id.Value;

    /// <summary>True when <paramref name="a"/> is the id <paramref name="b"/>.</summary>
    public static bool operator ==(BuffId a, uint b) => a.Value == b;

    /// <summary>True when <paramref name="a"/> is not the id <paramref name="b"/>.</summary>
    public static bool operator !=(BuffId a, uint b) => a.Value != b;

    /// <summary>True when <paramref name="b"/> is the id <paramref name="a"/>.</summary>
    public static bool operator ==(uint a, BuffId b) => a == b.Value;

    /// <summary>True when <paramref name="b"/> is not the id <paramref name="a"/>.</summary>
    public static bool operator !=(uint a, BuffId b) => a != b.Value;

    internal static uint Fnv(ReadOnlySpan<byte> bytes)
    {
        uint h = 0x811c9dc5;
        foreach (var x in bytes) h = (h ^ x) * 0x01000193;
        return h;
    }
}

/// <summary>Where buffs sit on a character, as flags (the game's BuffSlotType: a food slot, the buffs, the debuffs, the
/// rested slot, the terrain debuff slot). <c>Abilities.RemoveBuffs(target, BuffSlots.Debuff)</c> cleanses every debuff;
/// <c>EntityBuff.IsIn</c> tests one. Since 0.2.0-dev.32.37.</summary>
[Flags]
public enum BuffSlots
{
    /// <summary>No slot.</summary>
    None = 0,
    /// <summary>The food slots ("Food").</summary>
    Food = 1,
    /// <summary>The buffs ("Buff").</summary>
    Buff = 2,
    /// <summary>The debuffs ("Debuff"): poisons, burns, slows, Hemotoxin, Shroud Fatigue.</summary>
    Debuff = 4,
    /// <summary>The rested slot ("Rested").</summary>
    Rested = 8,
    /// <summary>The terrain debuff slot ("TerrainDebuff"): mud, deep water, shroud muck.</summary>
    TerrainDebuff = 16,
    /// <summary>Every slot.</summary>
    All = Food | Buff | Debuff | Rested | TerrainDebuff,
}

/// <summary>The game's BuffSlotType numbers and names as <see cref="BuffSlots"/>.</summary>
internal static class BuffSlotNames
{
    /// <summary>The flag of a slot name ("Food", "Buff", "Debuff", "Rested", "TerrainDebuff"); None for another.</summary>
    internal static BuffSlots Of(string? slot) => slot switch
    {
        "Food" => BuffSlots.Food,
        "Buff" => BuffSlots.Buff,
        "Debuff" => BuffSlots.Debuff,
        "Rested" => BuffSlots.Rested,
        "TerrainDebuff" => BuffSlots.TerrainDebuff,
        _ => BuffSlots.None,
    };

    /// <summary>The flag of the game's slot number (kiln_playerstate's buff records: 0 food ... 4 terrain).</summary>
    internal static BuffSlots Of(uint slot) => slot <= 4 ? (BuffSlots)(1 << (int)slot) : BuffSlots.None;
}
