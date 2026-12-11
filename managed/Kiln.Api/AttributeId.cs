// SPDX-License-Identifier: MIT
// The game's attributes (since 0.2.0-dev.32.37, docs/kiln/services/attributes.md): AttributeId names one, AttributeInfo is
// its catalog record (GameAttributes.g.cs, generated from the game by tools/typegen/attributes.py), AttributeFormat says
// what its number means and how the game's Attributes screen shows it.
using System.Collections.Concurrent;
using System.Globalization;

namespace Kiln;

/// <summary>One of the game's attributes: its id, FNV-1a-32 of the attribute's 16 GUID bytes (the number the game's
/// attribute registry, its programs and <see cref="GameAttributes"/> carry). One handle for every way an attribute is
/// named: it converts from a <see cref="uint"/> id (<c>GameAttributes.Ids.X</c>), from a <see cref="Guid"/> (hashed as the
/// game hashes it) and to a <see cref="uint"/>; <c>GameAttributes.X</c> are <see cref="AttributeId"/>s already.
/// <c>default</c> is <see cref="None"/>. Since 0.2.0-dev.32.37.</summary>
/// <remarks>All 307 of the game's attributes have an id, but only 165 have a GUID anywhere in the game's data. The game
/// never reads a GUID's bytes beyond hashing them (its attribute natives hash the reference and go on with the id), so
/// <see cref="Guid"/> gives a stand-in for the others: 16 bytes with the same FNV-1a, which works the same in a status,
/// a perk, a talent or an affix (<c>Stat.Of(GameAttributes.Movement_Walk)</c>).</remarks>
/// <example><code>
/// AttributeId melee = GameAttributes.CritChance_Adder_Melee;          // from the generated catalog
/// AttributeId heal = new Guid("a45270b3-b791-4dd7-906c-d75ca03f3689"); // from a GUID: HealingMod_Adder
/// var cost = AttributeId.Parse("ManaCostMod");                         // debug name, "0x8d19048a" or a GUID
/// Log.Info($"{melee.DisplayName} {melee}");                            // "Melee Critical Strike Chance 0xaca624c1"
/// </code></example>
/// <param name="Value">The id; 0 is none.</param>
public readonly record struct AttributeId(uint Value)
{
    /// <summary>No attribute (0).</summary>
    public static readonly AttributeId None = default;

    /// <summary>True for <see cref="None"/>.</summary>
    public bool IsNone => Value == 0;

    /// <summary>The catalog record of this attribute (<see cref="GameAttributes"/>): its name, group, value type, format,
    /// GUID and where the Attributes screen shows it. Null for <see cref="None"/> and for an id this Kiln's catalog does not
    /// know (an attribute a newer game build added: it still works by id).</summary>
    public AttributeInfo? Info => GameAttributes.Lookup(Value);

    /// <summary>True when <see cref="Info"/> is known.</summary>
    public bool IsKnown => Info is not null;

    /// <summary>The game's debug name ("CritChance_Adder_Melee"), the <c>GameAttributes</c> member's name; "0x&lt;id&gt;"
    /// for an id the catalog does not know, "" for <see cref="None"/>.</summary>
    public string Name => IsNone ? "" : Info?.Name ?? ModAttributeNames.FindIdentity(Value)?.Key ?? ToString();

    /// <summary>The name players see, never null or empty: the Attributes screen's label where the game has one (in the
    /// game's text language on a game client, else English), else a name Kiln gives it ("Maximum Stamina Bonus"); "Attribute
    /// 1a2b3c4d" for an id the catalog does not know, "No attribute" for <see cref="None"/>. Any thread; never waits.</summary>
    public string DisplayName => IsNone ? "No attribute" : Info?.DisplayName ?? ModAttributeNames.Find(Value, null)?.Name ?? $"Attribute {Value:x8}";

    /// <summary>Where <see cref="DisplayName"/> comes from: <see cref="DisplayNameSource.Game"/> for the game's text of a
    /// screen label, <see cref="DisplayNameSource.Catalog"/> for the English names Kiln ships, else
    /// <see cref="DisplayNameSource.Derived"/>.</summary>
    public DisplayNameSource DisplayNameSource =>
        IsNone ? DisplayNameSource.Derived : Info?.DisplayNameSource ?? ModAttributeNames.Find(Value, null)?.Source ?? DisplayNameSource.Derived;

    /// <summary>The name in <paramref name="language"/> ("de-de"; null or "" for the game's text language), as
    /// <see cref="DisplayName"/>.</summary>
    public string DisplayNameIn(string? language) =>
        IsNone ? "No attribute" : Info?.DisplayNameIn(language) ?? ModAttributeNames.Find(Value, language)?.Name ?? $"Attribute {Value:x8}";

    /// <summary>The GUID that refers to this attribute in game data and in blocks: the game's own where its data names one,
    /// else a stand-in with the same FNV-1a (<see cref="AttributeInfo.GuidIsStandIn"/>; computed once for an id the
    /// catalog does not know). <see cref="Guid.Empty"/> for <see cref="None"/>.</summary>
    public Guid Guid => IsNone ? Guid.Empty : Info?.Guid ?? ModAttributeNames.FindIdentity(Value)?.Guid ?? AttributeGuids.StandIn(Value);

    /// <summary>A value of this attribute as the game's Attributes screen shows it ("+25%", "0.5 s", "8 m/s"), by its
    /// <see cref="AttributeFormat"/> (<see cref="AttributeFormat.Number"/> for an id the catalog does not know).</summary>
    public string DisplayValue(double value) =>
        AttributeFormats.Display(Info?.Format ?? ModAttributeNames.FindIdentity(Value)?.Format ?? AttributeFormat.Number, value);

    /// <summary>The id the game gives the attribute with this GUID: FNV-1a-32 of its 16 bytes. <see cref="Guid.Empty"/> is
    /// <see cref="None"/>.</summary>
    public static AttributeId Of(Guid attribute)
    {
        if (attribute == Guid.Empty) return None;
        Span<byte> b = stackalloc byte[16];
        attribute.TryWriteBytes(b);
        return new AttributeId(AttributeGuids.Fnv(b));
    }

    /// <summary>The id the game gives the attribute with these 16 GUID bytes (as stored in the game's data).</summary>
    /// <exception cref="ArgumentException"><paramref name="guid"/> is not 16 bytes.</exception>
    public static AttributeId FromGuidBytes(ReadOnlySpan<byte> guid)
    {
        if (guid.Length != 16) throw new ArgumentException("a GUID has 16 bytes", nameof(guid));
        var zero = true;
        foreach (var x in guid) zero &= x == 0;
        return zero ? None : new AttributeId(AttributeGuids.Fnv(guid));
    }

    /// <summary>An attribute named as text: its debug name (<c>"CritChance_Adder_Melee"</c>, any case),
    /// <c>"0xaca624c1"</c>, <c>"aca624c1"</c>, <c>"game:attr_aca624c1"</c> or a GUID (hashed). An id need not be in the
    /// catalog.</summary>
    /// <exception cref="FormatException">None of these, or an id of 0.</exception>
    public static AttributeId Parse(string text) =>
        TryParse(text, out var id) ? id : throw new FormatException($"'{text}' names no attribute: a GameAttributes name, 0x and 8 hex digits, or a GUID");

    /// <summary><see cref="Parse"/> that answers false instead of throwing.</summary>
    public static bool TryParse(string? text, out AttributeId id)
    {
        id = None;
        if (string.IsNullOrWhiteSpace(text)) return false;
        var s = text.Trim();
        if (GameAttributes.Lookup(s) is { } named)
        {
            id = named.Id;
            return true;
        }
        if (s.StartsWith("game:", StringComparison.OrdinalIgnoreCase)) s = s[5..];
        if (s.StartsWith("attr_", StringComparison.OrdinalIgnoreCase)) s = s[5..];
        else if (s.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) s = s[2..];
        if (s.Length is >= 1 and <= 8 && uint.TryParse(s, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var v))
        {
            if (v == 0) return false;
            id = new AttributeId(v);
            return true;
        }
        if (text.Trim().Length >= 32 && Guid.TryParse(text.Trim(), out var g) && g != Guid.Empty)
        {
            id = Of(g);
            return true;
        }
        return false;
    }

    /// <summary>The id as <c>0x&lt;8 hex digits&gt;</c> (<c>"0xaca624c1"</c>).</summary>
    public override string ToString() => $"0x{Value:x8}";

    /// <summary>An attribute id (<c>GameAttributes.Ids.X</c>).</summary>
    public static implicit operator AttributeId(uint id) => new(id);

    /// <summary>An attribute's GUID, hashed as the game hashes it (<see cref="Of"/>).</summary>
    public static implicit operator AttributeId(Guid attribute) => Of(attribute);

    /// <summary>The id, for every API that takes a <c>uint</c> attribute id.</summary>
    public static implicit operator uint(AttributeId id) => id.Value;

    /// <summary>True when <paramref name="a"/> is the id <paramref name="b"/>.</summary>
    public static bool operator ==(AttributeId a, uint b) => a.Value == b;

    /// <summary>True when <paramref name="a"/> is not the id <paramref name="b"/>.</summary>
    public static bool operator !=(AttributeId a, uint b) => a.Value != b;

    /// <summary>True when <paramref name="b"/> is the id <paramref name="a"/>.</summary>
    public static bool operator ==(uint a, AttributeId b) => a == b.Value;

    /// <summary>True when <paramref name="b"/> is not the id <paramref name="a"/>.</summary>
    public static bool operator !=(uint a, AttributeId b) => a != b.Value;
}

/// <summary>How the game stores an attribute's value: its group's value type (every attribute of a group has the same).
/// Since 0.2.0-dev.32.37.</summary>
public enum AttributeValueType
{
    /// <summary>A signed 32-bit integer (the game's <c>sint32</c>): health, stamina, mana, the primary attributes.</summary>
    Int32 = 0,
    /// <summary>An unsigned 32-bit integer (<c>uint32</c>): level, experience, armour points, frost resistance.</summary>
    UInt32 = 1,
    /// <summary>A 32-bit float (<c>float32</c>): damage and speed multipliers, chances, resistances.</summary>
    Float32 = 2,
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
    /// "4:00 min", "8 m/s". Zero has its number too ("0", "+0%", "0%", "0 s", "0 m/s"), never "-0"; NaN is "?". Invariant culture;
    /// never null or empty.</summary>
    public static string Display(AttributeFormat format, double value)
    {
        if (double.IsNaN(value)) return "?";
        return format switch
        {
            AttributeFormat.Points => Number(Math.Round(value), "0"),
            AttributeFormat.Share => Signed(value * 100) + "%",
            AttributeFormat.Multiplier => Signed((value - 1) * 100) + "%",
            AttributeFormat.Percent => Number(value * 100, "0.##") + "%",
            AttributeFormat.Susceptibility => Number((1 - value) * 100, "0.##") + "%",
            AttributeFormat.Milliseconds => Time(value / 1000),
            AttributeFormat.Seconds => Time(value),
            AttributeFormat.MetersPerSecond => Number(value, "0.##") + " m/s",
            _ => Number(value, "0.####"),
        };

        // a value that rounds to zero is "0", not "-0" (a tiny negative left by a sum of shares)
        static string Number(double v, string pattern)
        {
            var text = v.ToString(pattern, CultureInfo.InvariantCulture);
            return text == "-0" ? "0" : text;
        }

        static string Signed(double v)
        {
            var text = Number(Math.Round(v, 2), "0.##");
            return text[0] == '-' ? text : "+" + text;
        }

        static string Time(double seconds)
        {
            if (Math.Abs(seconds) < 60) return Number(seconds, "0.##") + " s";
            var t = TimeSpan.FromSeconds(Math.Round(Math.Abs(seconds)));
            var text = t.TotalHours >= 1 ? $"{(int)t.TotalHours}:{t.Minutes:00}:{t.Seconds:00} h" : $"{(int)t.TotalMinutes}:{t.Seconds:00} min";
            return seconds < 0 ? "-" + text : text;
        }
    }
}

/// <summary>One of the game's attributes as Kiln's catalog knows it (<see cref="GameAttributes"/>, generated from the game
/// by tools/typegen/attributes.py). Since 0.2.0-dev.32.37.</summary>
public sealed class AttributeInfo
{
    private readonly string _english;
    private readonly DisplayNameSource _englishSource;
    private readonly uint _labelTag;

    internal AttributeInfo(uint id, string name, string english, DisplayNameSource englishSource, uint labelTag, string group, int slot,
        AttributeValueType valueType, AttributeFormat format, Guid guid, bool guidIsStandIn, double? playerDefault, bool onPlayer,
        string? formula, string? screenField)
    {
        Id = new AttributeId(id);
        Name = name;
        _english = english;
        _englishSource = englishSource == DisplayNameSource.Game ? DisplayNameSource.Catalog : englishSource;
        _labelTag = labelTag;
        Group = group;
        Slot = slot;
        ValueType = valueType;
        Format = format;
        Guid = guid;
        GuidIsStandIn = guidIsStandIn;
        PlayerDefault = playerDefault;
        OnPlayer = onPlayer;
        Formula = formula;
        ScreenField = screenField;
    }

    /// <summary>The attribute's id.</summary>
    public AttributeId Id { get; }

    /// <summary>The game's debug name ("CritChance_Adder_Melee"), also the <c>GameAttributes</c> member's name.</summary>
    public string Name { get; }

    /// <summary>The name players see, never null or empty: the Attributes screen's label (the game's text, in its text
    /// language on a game client; else English) or a name Kiln gives it.</summary>
    public string DisplayName => DisplayNameIn(null);

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource =>
        _labelTag != 0 && DisplayNames.GameText(_labelTag) is not null ? DisplayNameSource.Game : _englishSource;

    /// <summary>The name in <paramref name="language"/> ("de-de"; null or "" for the game's text language): the game's text
    /// of the screen label in that language when the game has one, else Kiln's English name.</summary>
    public string DisplayNameIn(string? language) =>
        _labelTag != 0 && DisplayNames.GameText(_labelTag, string.IsNullOrEmpty(language) ? null : language) is { } game ? game : _english;

    /// <summary>The group: the ECS component the attribute lives in (<c>keen::ecs::&lt;Group&gt;</c>), named after its first
    /// attribute ("CritChance" holds CritChance, CritChance_Base, CritChance_Adder_Melee...).</summary>
    public string Group { get; }

    /// <summary>The attribute's slot in its group's component (0 is the group's own attribute, often computed from the
    /// others by <see cref="Formula"/>).</summary>
    public int Slot { get; }

    /// <summary>How the game stores the value.</summary>
    public AttributeValueType ValueType { get; }

    /// <summary>True for whole-number attributes (<see cref="AttributeValueType.Int32"/> and
    /// <see cref="AttributeValueType.UInt32"/>): a modifier of one takes whole numbers.</summary>
    public bool IsWhole => ValueType != AttributeValueType.Float32;

    /// <summary>What the number means and how it shows (<see cref="DisplayValue"/>).</summary>
    public AttributeFormat Format { get; }

    /// <summary>The GUID that refers to the attribute in game data and blocks (a stand-in when <see cref="GuidIsStandIn"/>).</summary>
    public Guid Guid { get; }

    /// <summary>True when no game data names the attribute by GUID and <see cref="Guid"/> is Kiln's stand-in: 16 bytes with
    /// the attribute's FNV-1a, which the game reads the same (it only ever hashes the reference). A stand-in is made from the
    /// id alone (the same on every build and machine) and is never a game GUID (version nibble 0, where the game's are version
    /// 4). Should a later build name the attribute by a GUID of its own, the catalog takes it and the stand-in keeps working.</summary>
    public bool GuidIsStandIn { get; }

    /// <summary>The value on a fresh player (the game's player template, 1_Player) before gear, skills, buffs and the Flame
    /// level; null when players do not carry the attribute's group (<see cref="OnPlayer"/>).</summary>
    public double? PlayerDefault { get; }

    /// <summary>True when players carry the attribute's group. Four groups are not on the player template:
    /// ThreatBonus, Durability, Fuel and ManaRechargeMod, so a modifier of those does nothing on a player (the game's mana
    /// regeneration reads ManaRechargeMod as optional: a "% mana regeneration" modifier has no effect on players).</summary>
    public bool OnPlayer { get; }

    /// <summary>The game's formula of the slot, as text ("Clamp(((CritChance_Base * CritChance_Multiplier) + ...)"); null
    /// when the slot has none (modifiers write it directly). The game re-runs a group's formulas after every change, so the
    /// slot a formula writes is the effective value.</summary>
    public string? Formula { get; }

    /// <summary>The field of the game's Attributes screen component (keen::ecs::NetworkPlayerAttributes) that shows this
    /// attribute; null when the screen does not show it. A joined client can read only these (<see cref="OnClient"/>).</summary>
    public string? ScreenField { get; }

    /// <summary>True when a joined client can see the value: the game sends it in NetworkPlayerAttributes (the Attributes
    /// screen). The attribute components themselves stay on the server.</summary>
    public bool OnClient => ScreenField is not null;

    /// <summary>A value of this attribute as the Attributes screen shows it (<see cref="AttributeFormats.Display"/>).</summary>
    public string DisplayValue(double value) => AttributeFormats.Display(Format, value);

    /// <summary>"Melee Critical Strike Chance (CritChance_Adder_Melee, 0xaca624c1)".</summary>
    public override string ToString() => $"{_english} ({Name}, {Id})";
}

public static partial class GameAttributes
{
    // A holder of its own: the table is a field of the generated half of this class, and C# leaves the order of static
    // initialisers across the halves of a partial class open, so nothing here may read Table while the class initialises.
    private static class Index
    {
        internal static readonly Dictionary<uint, AttributeInfo> ById = Make(out ByName);
        internal static readonly Dictionary<string, AttributeInfo> ByName;

        private static Dictionary<uint, AttributeInfo> Make(out Dictionary<string, AttributeInfo> byName)
        {
            var byId = new Dictionary<uint, AttributeInfo>(Table.Length);
            byName = new Dictionary<string, AttributeInfo>(Table.Length, StringComparer.OrdinalIgnoreCase);
            foreach (var a in Table)
            {
                byId[a.Id.Value] = a;
                byName[a.Name] = a;
            }
            return byId;
        }
    }

    /// <summary>Every attribute of the catalog, in the game's order (group by group, slot by slot).</summary>
    public static IReadOnlyList<AttributeInfo> All => Table;

    /// <summary>The game build the catalog was made from ("client 27234833 (data 1321983)").</summary>
    public static string GameBuild => Build;

    /// <summary>The catalog record of an attribute; null for an id the catalog does not know.</summary>
    public static AttributeInfo? Find(AttributeId attribute) => Lookup(attribute.Value);

    /// <summary>The catalog record of an attribute named as <see cref="AttributeId.Parse"/> takes it (a debug name, any
    /// case; "0x..." or a GUID); null when it names none the catalog knows.</summary>
    public static AttributeInfo? Find(string? name) =>
        string.IsNullOrWhiteSpace(name) ? null : Lookup(name.Trim()) ?? (AttributeId.TryParse(name, out var id) ? Lookup(id.Value) : null);

    /// <summary>The attributes of one group (<see cref="AttributeInfo.Group"/>, "CritChance"), in slot order; empty for an
    /// unknown group.</summary>
    public static IReadOnlyList<AttributeInfo> InGroup(string group) =>
        [.. Table.Where(a => string.Equals(a.Group, group, StringComparison.OrdinalIgnoreCase))];

    internal static AttributeInfo? Lookup(uint id) => Index.ById.GetValueOrDefault(id);

    internal static AttributeInfo? Lookup(string name) => Index.ByName.GetValueOrDefault(name);
}

/// <summary>FNV-1a and stand-in GUIDs (tools/typegen/attributes.py makes the same ones for the catalog).</summary>
internal static class AttributeGuids
{
    private const uint Prime = 0x01000193, Inverse = 0x359c449b;
    private static readonly ConcurrentDictionary<uint, Guid> Made = new();

    internal static uint Fnv(ReadOnlySpan<byte> bytes)
    {
        uint h = 0x811c9dc5;
        foreach (var x in bytes) h = (h ^ x) * Prime;
        return h;
    }

    /// <summary>16 bytes whose FNV-1a-32 is <paramref name="id"/>: twelve fixed bytes (version nibble and variant bits
    /// cleared, so never one of the game's v4 GUIDs), then the last four found by meeting in the middle (each FNV-1a step
    /// can be undone with the prime's inverse). Deterministic: the same as the generator's. Computed once per id.</summary>
    internal static Guid StandIn(uint id) => Made.GetOrAdd(id, Compute);

    internal static Guid Compute(uint id)
    {
        Span<byte> b = stackalloc byte[16];
        var forward = new Dictionary<uint, ushort>(65536);
        for (var salt = 0; salt < 255; salt++)
        {
            for (var i = 0; i < 12; i++) b[i] = (byte)(0x4b + i * 7 + salt);
            b[7] &= 0x0f;
            b[8] &= 0x3f;
            var a = Fnv(b[..12]);
            forward.Clear();
            for (var x = 0; x < 65536; x++)
                forward[(((a ^ (uint)(x & 0xff)) * Prime) ^ (uint)(x >> 8)) * Prime] = (ushort)x;
            for (var y = 0; y < 65536; y++)
            {
                var back = (((id * Inverse) ^ (uint)(y >> 8)) * Inverse) ^ (uint)(y & 0xff);
                if (!forward.TryGetValue(back, out var x)) continue;
                b[12] = (byte)x; b[13] = (byte)(x >> 8); b[14] = (byte)y; b[15] = (byte)(y >> 8);
                if (Fnv(b) == id) return new Guid(b);
            }
        }
        throw new InvalidOperationException($"no 16 bytes with the hash 0x{id:x8}");
    }
}
