// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>Where a config applies (Forge's <c>ModConfig.Type</c>). The kind picks the file name:
/// Common <c>&lt;configDir&gt;/&lt;modid&gt;.json</c> (configDir: kiln/config or the profile's), Server <c>&lt;modid&gt;-server.json</c>, Client
/// <c>&lt;modid&gt;-client.json</c>.</summary>
public enum ConfigKind
{
    /// <summary>Read by the mod wherever it runs.</summary>
    Common = 0,
    /// <summary>Server rules; entries marked <see cref="SyncedAttribute"/> are meant to be sent to clients.</summary>
    Server = 1,
    /// <summary>A player's own preferences (written on a server too, unused there).</summary>
    Client = 2,
}

/// <summary>Text written above a config entry or section (several lines: use \n). Also the description of a
/// command argument.</summary>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field | AttributeTargets.Class | AttributeTargets.Parameter)]
public sealed class CommentAttribute(string text) : Attribute
{
    /// <summary>The text; several lines separated by <c>\n</c>.</summary>
    public string Text { get; } = text;
}

/// <summary>Allowed range of a number (config entry, command argument). Config values outside are clamped with a
/// warning; command arguments outside are refused. For <see cref="TimeSpan"/> the bounds are seconds. A side marked
/// soft (<see cref="SoftMin"/>, <see cref="SoftMax"/>) only ends the config slider: values past it are allowed.</summary>
/// <example>A cost multiplier whose slider runs from 0 to 1 in steps of 0.1, where a player may still type 2 or 3 (or
/// write it in the file); below 0 stays refused:
/// <code>
/// [Range(0, 1, 0.1, SoftMax = true)] public double CostMultiplier { get; set; } = 1;
/// </code></example>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field | AttributeTargets.Parameter)]
public sealed class RangeAttribute(double min, double max) : Attribute
{
    /// <summary>A range whose config slider moves in steps of <paramref name="step"/> from <paramref name="min"/>
    /// (<c>min</c>, <c>min + step</c>, <c>min + 2 * step</c>, ... up to <c>max</c>). The step is editor metadata only:
    /// typed values, values in the file, server values and command arguments keep the plain bounds check, and a saved
    /// value off the grid is never rounded. A step that is not a positive finite number, is larger than
    /// <c>max - min</c>, or is not whole for a whole-number entry is ignored (the slider moves as without one).</summary>
    public RangeAttribute(double min, double max, double step) : this(min, max) => Step = step;

    /// <summary>The lowest allowed value (for a <see cref="TimeSpan"/>, in seconds).</summary>
    public double Min { get; } = min;
    /// <summary>The highest allowed value (for a <see cref="TimeSpan"/>, in seconds).</summary>
    public double Max { get; } = max;
    /// <summary>The slider step given to the three-argument constructor, as given; null for <c>[Range(min, max)]</c>.
    /// Config entries carry it on as <see cref="ConfigEntry.Step"/> only when it suits the entry.</summary>
    public double? Step { get; }

    /// <summary>The low end is soft (mod API 0.2.26): the config slider stops at <see cref="Min"/>, but a value below
    /// it, typed into the number field, read from the file, set with <see cref="ConfigFile.TrySet"/> or sent by a
    /// server, is kept as it is (no refusal, no clamp, no warning). Only the number's own type still bounds it (an
    /// <c>int</c> entry stays an int). A command argument has no low bound then. Default false: the bound is
    /// enforced.</summary>
    public bool SoftMin { get; set; }

    /// <summary>The high end is soft (mod API 0.2.26): the config slider stops at <see cref="Max"/>, but a value above
    /// it is kept as it is, wherever it comes from; see <see cref="SoftMin"/>. <c>[Range(0, 1, 0.1, SoftMax = true)]</c>:
    /// a slider from 0 to 1 in steps of 0.1, a typed 2 or 3 allowed, a typed -1 still refused.</summary>
    public bool SoftMax { get; set; }

    /// <summary>The unit of a number entry, written after its value wherever Kiln's settings form shows it ("m" shows
    /// 180 m, "%" shows 85%): the slider, the value, the default, the range and the step (<see cref="ConfigEntry.Unit"/>).
    /// Display only: the file keeps the plain number and its comment lines do not change. Only "int" and "float" config
    /// entries carry it; a blank unit, one longer than 12 characters or one with a control character is ignored (a warning
    /// in the mod's log names the entry). Command arguments ignore it. Since 0.2.0-dev.32.2 (mod API 0.2.35).</summary>
    /// <example><c>[Range(40, 240, 10, Unit = "m")] public int TrackingRadius { get; set; } = 160;</c></example>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public string? Unit { get; set; }
}

/// <summary>Kiln's settings form shows this option of an enum config entry as a colour swatch. When every option of the
/// enum has one, the setting is a row of swatches (the chosen option's name under the setting's name) instead of a
/// drop-down. Display only: the file keeps the option's name. A colour that is not <c>#RRGGBB</c> is ignored (a warning in
/// the mod's log names the entry and the option), and the setting stays a drop-down. Since 0.2.0-dev.32.2 (mod API
/// 0.2.35).</summary>
/// <example><code>
/// public enum CompassColour { [Swatch("#F5C558")] Gold, [Swatch("#93CDDB")] Frost, [Swatch("#BE9CDB")] Heather }
/// </code></example>
/// <param name="color">The colour, <c>#RRGGBB</c> (hex digits in either case).</param>
[AttributeUsage(AttributeTargets.Field)]
[System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed class SwatchAttribute(string color) : Attribute
{
    /// <summary>The colour as given (<c>#RRGGBB</c>).</summary>
    public string Color { get; } = color;
}

/// <summary>Kiln's settings form shows this option of an enum config entry as a game item in an item slot (the game's
/// icon, tinted by the item's rarity when Kiln knows it). When every option of the enum names an item Kiln knows, the
/// setting is a row of item slots (the chosen option's name under the setting's name) instead of a drop-down. Display only:
/// the file keeps the option's name. The form names such an option by its item, in the player's language (an item without a
/// known name: the option's name in words). An item Kiln does not know keeps the setting a drop-down (a warning in the log
/// names the mod, the entry and the item). Since 0.2.0-dev.32.2 (mod API 0.2.35).</summary>
/// <example><code>
/// public enum Offering { [ItemIcon("Material_T1_Flame_Essence_Spark")] Spark, [ItemIcon(GameItems.Material_T1_Resin)] Resin }
/// </code></example>
/// <param name="item">The item: its debug name in any case (<c>"Material_T1_Resin"</c>, or the <c>Kiln.GameIds</c> constant
/// <c>GameItems.Material_T1_Resin</c>) or its id (<c>"0xf4f57bb1"</c>). A display name ("Resin") is not an item here. An item a
/// mod adds is known by its debug name only where the world's item list is loaded; name it by its id (known wherever Kiln
/// knows the item's name).</param>
[AttributeUsage(AttributeTargets.Field)]
[System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed class ItemIconAttribute(string item) : Attribute
{
    /// <summary>The item as given: a debug name or an id.</summary>
    public string Item { get; } = item;
}

/// <summary>A change of this entry only applies after the mod reloads (or the server restarts): a live edit is
/// written to the file and reported as pending, and the running value stays.</summary>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field)]
public sealed class RequiresRestartAttribute : Attribute;

/// <summary>Marks an entry (or a whole section) of a server or common config that clients must know (Forge: a server
/// config synced at login). Kiln.Network's config sync sends these values to Kiln clients when they join and whenever
/// they change; on the client they replace the mod's local values while connected (read-only there) and the local
/// values come back on leave (<see cref="ConfigFile.ServerValues"/>, <see cref="ConfigChangeSource.Server"/>).
/// <see cref="ConfigFile.SyncedValuesJson"/> is what is sent. Entries of client configs are never synced.</summary>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field | AttributeTargets.Class)]
public sealed class SyncedAttribute : Attribute;

/// <summary>The author's hint that an entry (or a whole section or config class) is the player's own choice, such as
/// something that only changes what that player sees. Kiln shows it to a server's admin beside the entry in the
/// locked-settings pickers; it is a hint only: a server that locks settings (<c>kiln/config/locked-settings.json</c>,
/// docs/kiln/server-locked-settings.md) can still send and lock the entry. <see cref="ConfigEntry.Personal"/> and the
/// schemas' <c>personal</c> carry it. Mod API 0.2.56.</summary>
/// <param name="why">Why the entry is the player's own, in a few plain words ("only changes what you see"); null or
/// empty for none.</param>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field | AttributeTargets.Class)]
public sealed class PersonalAttribute(string? why = null) : Attribute
{
    /// <summary>The reason as given, trimmed; "" when there is none.</summary>
    public string Why { get; } = why?.Trim() ?? "";
}

/// <summary>Not part of the config file.</summary>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field)]
public sealed class ConfigIgnoreAttribute : Attribute;

/// <summary>The JSON key of an entry (default: the member name in camelCase).</summary>
[AttributeUsage(AttributeTargets.Property | AttributeTargets.Field)]
public sealed class ConfigKeyAttribute(string key) : Attribute
{
    /// <summary>The JSON key.</summary>
    public string Key { get; } = key;
}
