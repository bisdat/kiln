// SPDX-License-Identifier: MIT
// The game's own words for an item category and a rarity ("Consumables", "Legendary"), in the player's language or any the game
// ships: Content.CategoryLabel, Content.RarityLabel and GameLabel (since 0.2.0-dev.32.12). Asked for by the GreeneyeDS ports
// (Find searches a base's chests by category and rarity in the player's language; out/greeneye-kiln-gaps row 18).
// docs/kiln/services/content.md "Category and rarity labels".
//
// Where they come from: the game client's UI configuration, keen::FbUiBundle (one resource, read once through kiln.assets),
// member `locatags` (keen::FbUiLocaLinks): its crafting texts' item categories (`crafting.categories`,
// keen::FbUiLocaCraftingCategories: one keen::UiLocaTagReference per category) and its RPG terms' rarities
// (`rpgTerms.rarityCommon` .. `rarityLegendary`). A reference is a LocaTag GUID; its tag id is FNV-1a-32 of the 16 bytes, and
// GameTextStore gives the text in a language. Every offset comes from the game's reflection (kiln.types) by these member names on
// the running build (crafting sits at +0xb1b0 on client 26430625 and +0xb610 on 27054636 / 27063612), nothing is compiled in.
// Which UI member names a category is Kiln's translation (CategoryFields): a category the game's UI has no word for (Instrument,
// FishingRod, AnimalFood, WeaponGem, ColorPalette) gets Kiln's English word with a reason, never another category's text. The
// member paths were found in GreeneyeDS' find-enshrouded (MIT, Copyright (c) 2026 Greeneye0), strings.cpp / find.cpp.
// The copyright and permission notice is kept in licenses/GreeneyeLoader-LICENSE.txt (the same MIT notice).
//
// A dedicated server's reflection has an empty FbUiBundle and its data no texts: there every label is Kiln's word with the
// reason. Nothing here waits: the first question starts the read in the background and is answered with Kiln's word meanwhile.
using System.Text.RegularExpressions;

namespace Kiln;

/// <summary>
/// A word of the game's own UI for players (an item category, a rarity), in one language. <see cref="DisplayName"/> is never null
/// or empty: the game's text when <see cref="DisplayNameSource"/> is <see cref="Kiln.DisplayNameSource.Game"/>, else Kiln's English
/// word (<see cref="Kiln.DisplayNameSource.Derived"/>) and <see cref="Reason"/> says why the game's could not be used. Since
/// 0.2.0-dev.32.12.
/// </summary>
/// <param name="DisplayName">The word for players, without the game's markup: the game's text in <see cref="Language"/>, or Kiln's
/// English word ("Consumables", "Fishing Rod").</param>
/// <param name="DisplayNameSource"><see cref="Kiln.DisplayNameSource.Game"/> for the game's text, <see cref="Kiln.DisplayNameSource.Derived"/>
/// for Kiln's word.</param>
/// <param name="LocaId">The loca tag id of the game's text (look it up in another language with <see cref="Content.TextIn(uint, string?)"/>),
/// 0 when the game's UI has none for this (or it is not read yet).</param>
/// <param name="Language">The language asked for, as the game keys it (<c>"de-de"</c>; the player's game language when none was
/// given, <c>"en-us"</c> on a server).</param>
/// <param name="Reason">Why <see cref="DisplayName"/> is Kiln's word and not the game's ("" for the game's): a dedicated server, the
/// texts still being read, a category the game's UI has no word for, a language the game does not ship.</param>
public sealed record GameLabel(string DisplayName, DisplayNameSource DisplayNameSource, uint LocaId, string Language, string Reason)
{
    private readonly string _displayName = RequireName(DisplayName);

    /// <summary>The word for players, never null, empty or whitespace. An empty name is refused on construction or init.</summary>
    /// <exception cref="ArgumentException">The name is null, empty or whitespace.</exception>
    public string DisplayName
    {
        get => _displayName;
        init => _displayName = RequireName(value);
    }

    private static string RequireName(string name)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(name, nameof(DisplayName));
        return name;
    }

    /// <summary>The <see cref="DisplayName"/>.</summary>
    public override string ToString() => DisplayName;
}

/// <summary>The tag ids of the game's category and rarity labels, read from its UI configuration (see the file header).</summary>
internal static class ItemLabelData
{
    /// <summary>The game's UI configuration type and the member that holds its texts.</summary>
    public const string Bundle = "keen::FbUiBundle";

    private const string Categories = "locatags.crafting.categories.", Rarities = "locatags.rpgTerms.";

    /// <summary>Kiln's category -> the member of keen::FbUiLocaCraftingCategories that holds the game's word for it; null where the
    /// game's UI has none (its own UI shows no such group). Kiln's translation layer, by reflected member name.</summary>
    public static string? CategoryField(ItemCategory category) => category switch
    {
        ItemCategory.Customization => Categories + "customization",
        ItemCategory.Equipment => Categories + "equipment",
        ItemCategory.Weapons => Categories + "weapons",
        ItemCategory.Tools => Categories + "tools",
        ItemCategory.BuildTools => Categories + "buildTools",
        ItemCategory.Consumables => Categories + "consumables",
        ItemCategory.Ammunition => Categories + "ammunition",
        ItemCategory.Materials => Categories + "materials",
        ItemCategory.Blueprints => Categories + "blueprints",
        ItemCategory.Currency => Categories + "currency",
        ItemCategory.Collectibles => Categories + "collectible",
        _ => null,  // Instrument, FishingRod, AnimalFood, WeaponGem, ColorPalette, and a value this Kiln does not name
    };

    /// <summary>Kiln's rarity -> the member of keen::FbUiLocaRpgTerms that holds the game's word for it.</summary>
    public static string? RarityField(ItemRarity rarity) => rarity switch
    {
        ItemRarity.Common => Rarities + "rarityCommon",
        ItemRarity.Uncommon => Rarities + "rarityUncommon",
        ItemRarity.Rare => Rarities + "rarityRare",
        ItemRarity.Epic => Rarities + "rarityEpic",
        ItemRarity.Legendary => Rarities + "rarityLegendary",
        _ => null,
    };

    /// <summary>Every member path Kiln reads.</summary>
    public static IReadOnlyList<string> Paths { get; } =
        Enum.GetValues<ItemCategory>().Select(CategoryField).Concat(Enum.GetValues<ItemRarity>().Select(RarityField))
            .OfType<string>().Distinct().ToArray();

    /// <summary>A member of a reflected type: its type's name and its offset in the type, or null when the type has no such member.</summary>
    internal delegate (string Type, int Offset)? FieldLookup(string type, string field);

    /// <summary>The offset of each path below <paramref name="root"/> whose last member is a 16-byte UiLocaTagReference, by
    /// the reflection <paramref name="field"/> and <paramref name="sizeOf"/> give. Each member must fit its parent type: a missing
    /// path, a changed leaf type or an invalid nested layout is left out, never read as something else.</summary>
    public static Dictionary<string, int> Layout(string root, IEnumerable<string> paths, FieldLookup field, Func<string, int> sizeOf)
    {
        var rootSize = sizeOf(root);
        var map = new Dictionary<string, int>(StringComparer.Ordinal);
        foreach (var path in paths)
        {
            var type = root;
            long at = 0;
            var ok = true;
            foreach (var name in path.Split('.'))
            {
                if (field(type, name) is not { } f || f.Offset < 0) { ok = false; break; }
                var size = sizeOf(f.Type);
                if (size <= 0 || (long)f.Offset + size > sizeOf(type)) { ok = false; break; }
                at += f.Offset;
                type = f.Type;
            }
            // kiln-game-value: not a game value: System.Guid's 16-byte representation, not a game enum or build-specific layout.
            if (ok && type == "keen::UiLocaTagReference" && sizeOf(type) == 16 && at >= 0 && at + 16 <= rootSize) map[path] = (int)at;
        }
        return map;
    }

    /// <summary>The tag id of each laid out path in the bundle's bytes (FNV-1a-32 of its GUID); an all-zero reference (the game
    /// gives that member no text) or one outside the bytes is left out.</summary>
    public static Dictionary<string, uint> Parse(ReadOnlySpan<byte> bundle, IReadOnlyDictionary<string, int> layout)
    {
        var tags = new Dictionary<string, uint>(StringComparer.Ordinal);
        foreach (var (path, at) in layout)
            if (at >= 0 && at <= bundle.Length - 16 && GameTextData.Fnv16(bundle.Slice(at, 16)) is var tag and not 0)
                tags[path] = tag;
        return tags;
    }

    private sealed record Loaded(Dictionary<string, uint> Tags, string Missing);

    private static readonly object Gate = new();
    private static Loaded? _data;
    private static Task? _loading;
    private static long _failedAt;
    private static int _failures;
    private static string _why = "";
    private static Func<(Dictionary<string, uint>? Tags, string Reason)>? _testSource;

    /// <summary>Tests: answer from <paramref name="tags"/> (or, null, refuse with <paramref name="reason"/>) instead of the game.</summary>
    internal static void UseForTests(Dictionary<string, uint>? tags, string reason = "")
    {
        lock (Gate)
        {
            _testSource = () => (tags, reason);
            _data = null;
            _loading = null;
            _failedAt = 0;
            _failures = 0;
            _why = "";
        }
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            _testSource = null;
            _data = null;
            _loading = null;
            _failedAt = 0;
            _failures = 0;
            _why = "";
        }
    }

    /// <summary>Why there are no game labels here at all (a dedicated server, no kiln.assets or kiln.types), or null when there may
    /// be. A test source never has such a reason.</summary>
    public static string? Unavailable
    {
        get
        {
            lock (Gate) if (_testSource != null) return null;
            if (GameTextStore.Unavailable is { } why) return why;
            if (!ResourceStore.Available) return "kiln.assets does not read the game's resources here (assets.resources is off)";
            if (!GameTypes.Available) return "kiln.types is not here (the game's reflection gives the UI configuration's layout)";
            return null;
        }
    }

    /// <summary>The tag ids by member path when they are read; else null and why (this starts the read in the background, and a
    /// failed read is tried again after 5 s, then twice as long each time, at most 5 minutes). Never waits.</summary>
    public static (IReadOnlyDictionary<string, uint>? Tags, string Reason) TryGet()
    {
        Func<(Dictionary<string, uint>?, string)>? test;
        lock (Gate) test = _testSource;
        if (test == null && Unavailable is { } off) return (null, off);
        lock (Gate)
        {
            if (_data != null) return (_data.Tags, _data.Missing);
            if (_loading == null)
            {
                if (_failedAt != 0 && Environment.TickCount64 - _failedAt < RetryDelay.Of(_failures, 5_000, 300_000)) return (null, _why);
                _loading = test != null ? Task.Run(() => Load(test)) : Task.Run(() => Load(ReadGame));
            }
            return (null, "the game's UI configuration is being read");
        }
    }

    /// <summary>Tests: wait until the read that <see cref="TryGet"/> started is done.</summary>
    internal static void WaitForTests()
    {
        Task? t;
        lock (Gate) t = _loading;
        t?.Wait(TimeSpan.FromSeconds(10));
    }

    private static void Load(Func<(Dictionary<string, uint>? Tags, string Reason)> read)
    {
        Dictionary<string, uint>? tags = null;
        string why;
        try
        {
            (tags, why) = read();
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            why = $"the game's UI configuration could not be read: {e.Message}";
        }
        lock (Gate)
        {
            _loading = null;
            if (tags != null)
            {
                var missing = Paths.Where(p => !tags.ContainsKey(p)).ToArray();
                _data = new Loaded(tags, missing.Length == 0 ? "" : $"this game build's UI configuration has no text for {string.Join(", ", missing)}");
                _failedAt = 0;
                _failures = 0;
                _why = "";
            }
            else
            {
                _failedAt = Environment.TickCount64;
                _failures++;
                _why = why.Length > 0 ? why : "the game's UI configuration could not be read";
            }
        }
    }

    // The game's FbUiBundle resource, laid out by kiln.types on the running build.
    private static (Dictionary<string, uint>? Tags, string Reason) ReadGame()
    {
        if (GameTypes.Find(Bundle) is not { } bundle) return (null, $"the game's reflection has no {Bundle}");
        var layout = Layout(Bundle, Paths,
            (type, name) => GameTypes.Find(type)?.Field(name) is { } f ? (f.Type.QualifiedName, f.Offset) : null,
            type => GameTypes.Find(type)?.Size ?? -1);
        if (layout.Count == 0)
            return (null, $"this game build's {Bundle} has none of the category and rarity texts (a dedicated server's is empty)");
        foreach (var id in ResourceStore.List(bundle.Hash))
            if (id.Part == 0 && ResourceStore.Read(id) is { } bytes)
                return (Parse(bytes, layout), "");
        return (null, $"the game's {Bundle} resource is not loaded yet");
    }
}

public static partial class Content
{
    /// <summary>The capability row of <see cref="CategoryLabel"/> and <see cref="RarityLabel"/>: available on a game client whose
    /// kiln.assets reads resources (<c>assets.resources</c>) and whose kiln.types is here; unavailable with <c>wrong-side</c> on a
    /// dedicated server (its data has no texts). The members answer everywhere: where the row is off, with Kiln's English word
    /// and the reason. Since 0.2.0-dev.32.12.</summary>
    public const string ItemLabelsCapability = "content.item_labels";

    private static readonly Regex WordStart = new("(?<=[a-z])(?=[A-Z])", RegexOptions.Compiled | RegexOptions.CultureInvariant);

    /// <summary>
    /// The game's own word for an item category, as its crafting menus name the group ("Consumables", "Verbrauchsgüter"), in
    /// <paramref name="language"/>: a key the game ships (<see cref="TextLanguages"/>; <c>"de"</c> works too), null for the player's
    /// game language. Never null and never waits: while the game's UI configuration or that language's texts are read (the first
    /// call starts the configuration read; a later call starts the language read once its tag is known), on a dedicated server,
    /// and for a category the game's UI has no word for
    /// (<see cref="ItemCategory.Instrument"/>, <see cref="ItemCategory.FishingRod"/>, <see cref="ItemCategory.AnimalFood"/>,
    /// <see cref="ItemCategory.WeaponGem"/>, <see cref="ItemCategory.ColorPalette"/>) it is Kiln's English word, with
    /// <see cref="GameLabel.DisplayNameSource"/> <see cref="DisplayNameSource.Derived"/> and the <see cref="GameLabel.Reason"/>: show
    /// your own translation there if you have one. Any thread. Since 0.2.0-dev.32.12.
    /// </summary>
    /// <param name="category">The category (<c>Items.Get(id).Category</c>).</param>
    /// <param name="language">A language the game ships, or null for the player's game language.</param>
    [AnyThread]
    public static GameLabel CategoryLabel(ItemCategory category, string? language = null)
    {
        LookupCaps.Rows.Ensure();
        var name = Enum.IsDefined(category) ? WordStart.Replace(category.ToString(), " ") : $"Category {(int)category}";
        return Label(ItemLabelData.CategoryField(category), name, language,
            Enum.IsDefined(category) ? "the game's UI has no word of its own for this category" : "not a category this Kiln knows");
    }

    /// <summary>
    /// The game's own word for a rarity, as its item tooltips name it ("Legendary", "Legendär"), in <paramref name="language"/> (see
    /// <see cref="CategoryLabel"/>). Never null and never waits: Kiln's English word with the reason where the game's is not there.
    /// Any thread. Since 0.2.0-dev.32.12.
    /// </summary>
    /// <param name="rarity">The rarity (<c>InventorySlot.Rarity</c>, <c>VisibleSlot.Rarity</c>).</param>
    /// <param name="language">A language the game ships, or null for the player's game language.</param>
    [AnyThread]
    public static GameLabel RarityLabel(ItemRarity rarity, string? language = null)
    {
        LookupCaps.Rows.Ensure();
        var name = Enum.IsDefined(rarity) ? rarity.ToString() : $"Rarity {(int)rarity}";
        return Label(ItemLabelData.RarityField(rarity), name, language, "not a rarity this Kiln knows");
    }

    private static GameLabel Label(string? path, string fallback, string? language, string noField)
    {
        var lang = GameTextStore.Resolve(language);
        if (path is null) return new GameLabel(fallback, DisplayNameSource.Derived, 0, lang, noField);
        var (tags, why) = ItemLabelData.TryGet();
        if (tags is null) return new GameLabel(fallback, DisplayNameSource.Derived, 0, lang, why);
        if (!tags.TryGetValue(path, out var tag))
            return new GameLabel(fallback, DisplayNameSource.Derived, 0, lang, $"this game build's UI configuration has no text for {path}");
        return TagLabel(tag, fallback, lang, "");
    }

    // The game's text of a loca tag in `lang` (a key from GameTextStore.Resolve) as a label, else `fallback` with the reason
    // (`noTag` for tag 0). Shared with the item groups (ContentItemGroups.cs, since 0.2.0-dev.32.37).
    internal static GameLabel TagLabel(uint tag, string fallback, string lang, string noTag)
    {
        if (tag == 0) return new GameLabel(fallback, DisplayNameSource.Derived, 0, lang, noTag);
        if (GameTextStore.TryGet(lang) is not { } table)
            return new GameLabel(fallback, DisplayNameSource.Derived, tag, lang, $"the game's {lang} texts are being read");
        if (table.Texts is null) return new GameLabel(fallback, DisplayNameSource.Derived, tag, lang, table.Reason);
        return table.Texts.TryGetValue(tag, out var s) && GameTextData.Plain(s) is { Length: > 0 } text
            ? new GameLabel(text, DisplayNameSource.Game, tag, lang, "")
            : new GameLabel(fallback, DisplayNameSource.Derived, tag, lang, $"the game's {lang} texts have none for tag 0x{tag:x8}");
    }
}
