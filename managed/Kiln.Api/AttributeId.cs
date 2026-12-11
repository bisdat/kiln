// SPDX-License-Identifier: MIT
// INTEGRATION NOTE (attr-custom): lane attr-core owns this file (AttributeId, AttributeFormat, AttributeFormats, the
// generated GameAttributes catalog). This is the subset lane attr-custom builds on, copied from attr-core's work in
// progress so the branch compiles alone. At the merge take attr-core's file whole, and keep one line from here: ids the
// catalog does not know ask ModAttributeNames (mods' own attributes, Kiln.Combat) for a name before the "Attribute
// <hex>" fallback, in Name, DisplayName, DisplayNameSource and DisplayNameIn.
using System.Globalization;

namespace Kiln;

/// <summary>One of the game's attributes, or a mod's own (<c>Attributes.Define</c>): its id, FNV-1a-32 of the
/// attribute's 16 GUID bytes (the number the game's attribute natives work with). It converts from a <see cref="uint"/>
/// id, from a <see cref="Guid"/> (hashed as the game hashes it) and to a <see cref="uint"/>. <c>default</c> is
/// <see cref="None"/>. Since 0.2.0-dev.32.37.</summary>
/// <param name="Value">The id; 0 is none.</param>
public readonly record struct AttributeId(uint Value)
{
    /// <summary>No attribute (0).</summary>
    public static readonly AttributeId None = default;

    /// <summary>True for <see cref="None"/>.</summary>
    public bool IsNone => Value == 0;

    /// <summary>The name players see, never null or empty: a mod attribute's display name, else "Attribute 1a2b3c4d";
    /// "No attribute" for <see cref="None"/>. Any thread; never waits.</summary>
    public string DisplayName => IsNone ? "No attribute" : ModAttributeNames.Find(Value, null)?.Name ?? $"Attribute {Value:x8}";

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource =>
        IsNone ? DisplayNameSource.Derived : ModAttributeNames.Find(Value, null)?.Source ?? DisplayNameSource.Derived;

    /// <summary>The id the game gives the attribute with this GUID: FNV-1a-32 of its 16 bytes. <see cref="Guid.Empty"/> is
    /// <see cref="None"/>.</summary>
    public static AttributeId Of(Guid attribute)
    {
        if (attribute == Guid.Empty) return None;
        Span<byte> b = stackalloc byte[16];
        attribute.TryWriteBytes(b);
        return new AttributeId(Fnv(b));
    }

    /// <summary>The id as <c>0x&lt;8 hex digits&gt;</c>.</summary>
    public override string ToString() => $"0x{Value:x8}";

    /// <summary>An attribute id.</summary>
    public static implicit operator AttributeId(uint id) => new(id);

    /// <summary>An attribute's GUID, hashed as the game hashes it (<see cref="Of"/>).</summary>
    public static implicit operator AttributeId(Guid attribute) => Of(attribute);

    /// <summary>The id, for every API that takes a <c>uint</c> attribute id.</summary>
    public static implicit operator uint(AttributeId id) => id.Value;

    internal static uint Fnv(ReadOnlySpan<byte> bytes)
    {
        uint h = 0x811c9dc5;
        foreach (var x in bytes) h = (h ^ x) * 0x01000193;
        return h;
    }
}

/// <summary>What an attribute's number means, and so how it shows (<see cref="AttributeFormats.Display"/>, the way the
/// game's Attributes screen shows it). Since 0.2.0-dev.32.37.</summary>
public enum AttributeFormat
{
    /// <summary>A plain number, shown as it is.</summary>
    Number = 0,
    /// <summary>Whole points (health, strength, armour): 120 shows "120".</summary>
    Points = 1,
    /// <summary>A share added to a multiplier (an <c>_Adder</c>): 0.1 shows "+10%".</summary>
    Share = 2,
    /// <summary>A factor around 1 (damage and speed modifiers): 1.25 shows "+25%", 0.9 "-10%".</summary>
    Multiplier = 3,
    /// <summary>A share shown as a percentage (chances, blowthrough, revive healing): 0.05 shows "5%".</summary>
    Percent = 4,
    /// <summary>Damage taken as a factor (the game's DamageSusceptibility): 0.8 shows "20%", the resistance.</summary>
    Susceptibility = 5,
    /// <summary>A time in milliseconds (the regeneration delays): 500 shows "0.5 s".</summary>
    Milliseconds = 6,
    /// <summary>A time in seconds (time in the Shroud, oxygen, revive duration): 45 shows "45 s", 240 "4:00 min".</summary>
    Seconds = 7,
    /// <summary>A speed in metres per second (the player sprints at 8): 8 shows "8 m/s".</summary>
    MetersPerSecond = 8,
}

/// <summary>Values as the game's Attributes screen shows them. Since 0.2.0-dev.32.37.</summary>
public static class AttributeFormats
{
    /// <summary><paramref name="value"/> in <paramref name="format"/>: "120", "+10%", "+25%", "5%", "20%", "0.5 s",
    /// "4:00 min", "8 m/s". Invariant culture; never null.</summary>
    public static string Display(AttributeFormat format, double value)
    {
        var c = CultureInfo.InvariantCulture;
        if (double.IsNaN(value)) return "?";
        return format switch
        {
            AttributeFormat.Points => Math.Round(value).ToString("0", c),
            AttributeFormat.Share => Signed(value * 100) + "%",
            AttributeFormat.Multiplier => Signed((value - 1) * 100) + "%",
            AttributeFormat.Percent => (value * 100).ToString("0.##", c) + "%",
            AttributeFormat.Susceptibility => ((1 - value) * 100).ToString("0.##", c) + "%",
            AttributeFormat.Milliseconds => Time(value / 1000),
            AttributeFormat.Seconds => Time(value),
            AttributeFormat.MetersPerSecond => value.ToString("0.##", c) + " m/s",
            _ => value.ToString("0.####", c),
        };

        static string Signed(double v) => (v >= 0 ? "+" : "") + Math.Round(v, 2).ToString("0.##", CultureInfo.InvariantCulture);

        static string Time(double seconds)
        {
            if (Math.Abs(seconds) < 60) return seconds.ToString("0.##", CultureInfo.InvariantCulture) + " s";
            var t = TimeSpan.FromSeconds(Math.Round(Math.Abs(seconds)));
            var text = t.TotalHours >= 1 ? $"{(int)t.TotalHours}:{t.Minutes:00}:{t.Seconds:00} h" : $"{(int)t.TotalMinutes}:{t.Seconds:00} min";
            return seconds < 0 ? "-" + text : text;
        }
    }
}
