// SPDX-License-Identifier: MIT
// An item's place in the game's crafting menus as the game heads it, "Blocks — Luminescent", "Essentials — Unassorted":
// Content.ItemGroup / Content.ItemGroups / ItemInfo.Group and ItemGroup (since 0.2.0-dev.32.37). Asked for by Archer (an NPC
// chest clean-up mod that wants to sort like the game). docs/kiln/services/content.md "Item groups"; the RE facts are
// docs/re/game-ui.md section 5 ("Headings").
//
// Where it comes from: the game client's UI configuration, keen::FbUiBundle (one resource, read once through kiln.assets),
// member `menu.crafting.recipes` (keen::FbUiCraftingRecipeCollection): per workshop (`workshops`, id 0 = the player's own menu) a
// tree of tabs (keen::FbUiCraftingRecipeGroup {groupId, label, sets}), each with its subcategories (keen::FbUiCraftingRecipeSet
// {label, recipeSetId, entries: recipe ids}). A subcategory without a label (every tab's first) is headed with
// `locatags.crafting.categories.untaggedRecipeSet` ("Unassorted"). A recipe's item is its first output (the menu's tile shows that
// one), from the game's recipe registry (Kiln.Items' GameNames). Every offset comes from the game's reflection (kiln.types) by
// member name on the running build; nothing is compiled in. The Workbench's menu (workshop 0x4da88f73) shows these headings in this
// order on client 27234833 (dev31/reports/archer-1210/category.png matches its data item for item).
//
// The game has no single group per item: each menu is a workshop's own, and a few items are listed in several (the Construction
// Hammer in the player's menu and the Workbench's, both "Essentials — Unassorted"; a Lockpick under "Supplies — Utility" and
// "Resources — Unassorted"). ItemGroups gives every place; ItemGroup the first in the configuration's own order (its workshop list,
// whose first is the player's own menu, then tabs, then subcategories): a documented, deterministic pick, not the game's.
//
// A mod's recipe placed with RecipeDefinition.MenuGroup counts too (kiln.content's definitions listing, read in the background); one
// that kiln.content places by its own rules does not (where it went is not read). A dedicated server's FbUiBundle is empty: there
// ItemGroups is empty and ItemGroup is the category fallback with the reason. Nothing here waits.
using System.Buffers.Binary;
using System.Reflection;
using System.Text.Json;

namespace Kiln;

/// <summary>
/// The heading the game's crafting menus put over an item, two levels: the tab (<see cref="Tab"/>, "Blocks") and the subcategory in
/// it (<see cref="Set"/>, "Luminescent"), shown as <c>"Blocks — Luminescent"</c> (<see cref="DisplayName"/>). Each label is the game's
/// own text in the language asked for (or Kiln's word with its reason). <see cref="Place"/> is where the menu lists the item; null for
/// Kiln's fallback (an item no crafting menu lists, a dedicated server, the menu still being read), whose <see cref="Tab"/> is the
/// item's category word (<see cref="Content.CategoryLabel"/>) and <see cref="Set"/> the game's "Unassorted", and
/// <see cref="Reason"/> says why. From <see cref="Content.ItemGroup(ItemInfo, string?)"/>, <see cref="Content.ItemGroups"/> and
/// <c>ItemInfo.Group</c>. Since 0.2.0-dev.32.37 (mod API 0.2.56).
/// </summary>
/// <param name="Tab">The tab ("Essentials", "Blocks"): the game's label of the menu's tab, or the item's category word in a fallback.</param>
/// <param name="Set">The subcategory ("Storage", "Luminescent"; "Unassorted" for a tab's first list, which the game heads so).</param>
/// <param name="Place">The menu, tab and subcategory that list the item (usable as a <see cref="RecipeDefinition.MenuGroup"/>), or null
/// for Kiln's fallback.</param>
/// <param name="Reason">Why this is Kiln's fallback ("" for a place in a menu): a dedicated server, the menu being read, no menu
/// lists the item. Whether each label is the game's text is in its own <see cref="GameLabel.Reason"/>.</param>
public sealed record ItemGroup(GameLabel Tab, GameLabel Set, CraftingGroupRef? Place, string Reason)
{
    /// <summary>The heading as the game's menu writes it, <c>"Tab — Subcategory"</c> ("Blocks — Luminescent"), never null or empty.
    /// The game draws it in capitals; the texts are as the game's tables have them.</summary>
    public string DisplayName => Tab.DisplayName + " — " + Set.DisplayName;

    /// <summary><see cref="DisplayNameSource.Game"/> when both labels are the game's texts, else <see cref="DisplayNameSource.Derived"/>.</summary>
    public DisplayNameSource DisplayNameSource =>
        Tab.DisplayNameSource == DisplayNameSource.Game && Set.DisplayNameSource == DisplayNameSource.Game ? DisplayNameSource.Game : DisplayNameSource.Derived;

    /// <summary>The <see cref="DisplayName"/>.</summary>
    public override string ToString() => DisplayName;
}

/// <summary><c>ItemInfo.Group</c>: <see cref="Content.ItemGroup(ItemInfo, string?)"/> in the player's language. Since 0.2.0-dev.32.37
/// (mod API 0.2.56).</summary>
public static class ItemGroupsApi
{
    extension(ItemInfo item)
    {
        /// <summary>The heading the game's crafting menus put over this item ("Blocks — Luminescent"), in the player's game language:
        /// <see cref="Content.ItemGroup(ItemInfo, string?)"/>. Never null, never waits; any thread. Since 0.2.0-dev.32.37 (mod API 0.2.56).</summary>
        [AnyThread]
        public ItemGroup Group => Content.ItemGroup(item);
    }
}

/// <summary>One subcategory of a crafting menu, in the configuration's order: its menu (workshop), tab, subcategory, their label tags
/// (0: none) and the recipe ids it lists.</summary>
internal readonly record struct MenuSet(uint Workshop, Guid Group, Guid Set, uint TabTag, uint SetTag, uint[] Recipes);

/// <summary>The reflected offsets of the crafting menu configuration (see the file header); -1 for the untagged label a build lacks.</summary>
internal sealed record MenuLayout(int Collection, int Workshops, int Trees, int TreeStride, int TreeGroups, int GroupStride,
    int GroupId, int GroupLabel, int GroupSets, int SetStride, int SetLabel, int SetId, int SetEntries, int Untagged);

/// <summary>The crafting menus' places of each item, read from the game's UI configuration (see the file header).</summary>
internal static class ItemGroupData
{
    public const string MenuPath = "menu.crafting.recipes", UntaggedPath = "locatags.crafting.categories.untaggedRecipeSet";

    /// <summary>Why a dedicated server answers no places.</summary>
    public const string ServerReason = "a dedicated server has no crafting menus (its game data has no UI configuration)";

    private const string Collection = "keen::FbUiCraftingRecipeCollection";
    private const int MaxWorkshops = 4096, MaxTabs = 1024, MaxSets = 1024, MaxEntries = 1 << 16;

    // A member path below a type: its type and offset, each step fitting its parent; null when one is missing or does not fit.
    private static (string Type, int Offset)? Member(string root, string path, ItemLabelData.FieldLookup field, Func<string, int> sizeOf)
    {
        var type = root;
        long at = 0;
        foreach (var name in path.Split('.'))
        {
            if (field(type, name) is not { } f || f.Offset < 0) return null;
            var size = sizeOf(f.Type);
            if (size <= 0 || (long)f.Offset + size > sizeOf(type)) return null;
            at += f.Offset;
            type = f.Type;
        }
        return at <= int.MaxValue ? (type, (int)at) : null;
    }

    // keen::BlobArray<T>: T's size (the stride), or -1 when the member is no 8-byte BlobArray of a sized type.
    private static int Stride(string type, Func<string, int> sizeOf)
    {
        const string prefix = "keen::BlobArray<";
        if (!type.StartsWith(prefix, StringComparison.Ordinal) || !type.EndsWith('>') || sizeOf(type) != 8) return -1;
        var size = sizeOf(type[prefix.Length..^1]);
        return size > 0 ? size : -1;
    }

    /// <summary>The menu configuration's layout by the reflection's member names, or null when a member is missing or its type
    /// changed (a dedicated server's empty FbUiBundle: null). Never guesses.</summary>
    public static MenuLayout? Layout(ItemLabelData.FieldLookup field, Func<string, int> sizeOf)
    {
        if (Member(ItemLabelData.Bundle, MenuPath, field, sizeOf) is not { Type: Collection } coll) return null;
        int Off(string type, string name, out string memberType)
        {
            memberType = "";
            if (Member(type, name, field, sizeOf) is not { } m) return -1;
            memberType = m.Type;
            return m.Offset;
        }
        static bool Ref16(string type, Func<string, int> sizeOf) =>
            type is "keen::LocaTagReference" or "keen::UiLocaTagReference" or "keen::Guid" && sizeOf(type) == 16;
        var workshops = Off(Collection, "workshops", out var wt);
        var trees = Off(Collection, "trees", out var tt);
        var treeStride = Stride(tt, sizeOf);
        if (workshops < 0 || Stride(wt, sizeOf) != 4 || trees < 0 || treeStride < 0) return null;
        var tree = tt["keen::BlobArray<".Length..^1];
        var groups = Off(tree, "groups", out var gt);
        var groupStride = Stride(gt, sizeOf);
        if (groups < 0 || groupStride < 0) return null;
        var group = gt["keen::BlobArray<".Length..^1];
        var groupId = Off(group, "groupId", out var git);
        var groupLabel = Off(group, "label", out var glt);
        var sets = Off(group, "sets", out var st);
        var setStride = Stride(st, sizeOf);
        if (groupId < 0 || !Ref16(git, sizeOf) || groupLabel < 0 || !Ref16(glt, sizeOf) || sets < 0 || setStride < 0) return null;
        var set = st["keen::BlobArray<".Length..^1];
        var setLabel = Off(set, "label", out var slt);
        var setId = Off(set, "recipeSetId", out var sit);
        var entries = Off(set, "entries", out var et);
        if (setLabel < 0 || !Ref16(slt, sizeOf) || setId < 0 || !Ref16(sit, sizeOf) || entries < 0 || Stride(et, sizeOf) != 4) return null;
        var untagged = ItemLabelData.Layout(ItemLabelData.Bundle, [UntaggedPath], field, sizeOf).GetValueOrDefault(UntaggedPath, -1);
        return new MenuLayout(coll.Offset, workshops, trees, treeStride, groups, groupStride, groupId, groupLabel, sets, setStride,
            setLabel, setId, entries, untagged);
    }

    /// <summary>Every subcategory of every menu in the bundle's bytes, in the configuration's order, and the untagged label's tag
    /// (0: none). A workshop without a tree, an array outside the bytes, is left out, never read as something else.</summary>
    public static List<MenuSet> Parse(ReadOnlySpan<byte> b, MenuLayout l, out uint untagged)
    {
        untagged = l.Untagged >= 0 && l.Untagged <= b.Length - 16 ? GameTextData.Fnv16(b.Slice(l.Untagged, 16)) : 0;
        var list = new List<MenuSet>();
        var c = l.Collection;
        if (!GameTextData.BlobArray(b, c + l.Workshops, 4, out var ws, out var wn)
            || !GameTextData.BlobArray(b, c + l.Trees, l.TreeStride, out var ts, out var tn))
            return list;
        for (var w = 0; w < Math.Min(Math.Min(wn, tn), MaxWorkshops); w++)
        {
            var workshop = BinaryPrimitives.ReadUInt32LittleEndian(b[(ws + w * 4)..]);
            var tree = ts + w * l.TreeStride;
            if (!GameTextData.BlobArray(b, tree + l.TreeGroups, l.GroupStride, out var gs, out var gn)) continue;
            for (var g = 0; g < Math.Min(gn, MaxTabs); g++)
            {
                var tab = gs + g * l.GroupStride;
                if (tab + Math.Max(l.GroupId, l.GroupLabel) + 16 > b.Length) break;
                var groupId = new Guid(b.Slice(tab + l.GroupId, 16));
                var tabTag = GameTextData.Fnv16(b.Slice(tab + l.GroupLabel, 16));
                if (groupId == Guid.Empty || !GameTextData.BlobArray(b, tab + l.GroupSets, l.SetStride, out var ss, out var sn)) continue;
                for (var s = 0; s < Math.Min(sn, MaxSets); s++)
                {
                    var sub = ss + s * l.SetStride;
                    if (sub + Math.Max(l.SetId, l.SetLabel) + 16 > b.Length) break;
                    if (!GameTextData.BlobArray(b, sub + l.SetEntries, 4, out var es, out var en)) continue;
                    var recipes = new uint[Math.Min(en, MaxEntries)];
                    for (var e = 0; e < recipes.Length; e++) recipes[e] = BinaryPrimitives.ReadUInt32LittleEndian(b[(es + e * 4)..]);
                    list.Add(new MenuSet(workshop, groupId, new Guid(b.Slice(sub + l.SetId, 16)), tabTag,
                        GameTextData.Fnv16(b.Slice(sub + l.SetLabel, 16)), recipes));
                }
            }
        }
        return list;
    }

    /// <summary>Each item's subcategories (indexes into <paramref name="sets"/>, in their order, each once): the item a listed recipe
    /// makes (<paramref name="firstOutput"/>; 0 for a recipe the registry lacks, which the game never shows, or one without output).</summary>
    public static Dictionary<uint, int[]> Index(IReadOnlyList<MenuSet> sets, Func<uint, uint> firstOutput)
    {
        var map = new Dictionary<uint, List<int>>();
        for (var i = 0; i < sets.Count; i++)
            foreach (var recipe in sets[i].Recipes)
            {
                if (recipe == 0 || firstOutput(recipe) is not (var item and not 0)) continue;
                if (!map.TryGetValue(item, out var at)) map[item] = at = [];
                if (at.Count == 0 || at[^1] != i) at.Add(i);
            }
        return map.ToDictionary(x => x.Key, x => x.Value.ToArray());
    }

    internal sealed record Loaded(IReadOnlyList<MenuSet> Sets, Dictionary<uint, int[]> ByItem,
        Dictionary<(uint, Guid, Guid), int> ByPlace, uint Untagged);

    internal static Loaded Make(IReadOnlyList<MenuSet> sets, uint untagged, Func<uint, uint> firstOutput)
    {
        var places = new Dictionary<(uint, Guid, Guid), int>();
        for (var i = 0; i < sets.Count; i++) places.TryAdd((sets[i].Workshop, sets[i].Group, sets[i].Set), i);
        return new Loaded(sets, Index(sets, firstOutput), places, untagged);
    }

    private static readonly object Gate = new();
    private static Loaded? _data;
    private static Task? _loading;
    private static long _failedAt;
    private static int _failures;
    private static string _why = "";
    private static Func<(Loaded? Data, string Reason)>? _testSource;

    /// <summary>Tests: answer from these subcategories and recipe outputs (null sets: refuse with <paramref name="reason"/>).</summary>
    internal static void UseForTests(IReadOnlyList<MenuSet>? sets, uint untagged, IReadOnlyDictionary<uint, uint> outputs, string reason = "")
    {
        lock (Gate)
        {
            _testSource = () => (sets is null ? null : Make(sets, untagged, r => outputs.GetValueOrDefault(r)), reason);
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
        ModMenuPlaces.ResetForTests();
    }

    /// <summary>Tests: wait until the read that <see cref="TryGet"/> started is done.</summary>
    internal static void WaitForTests()
    {
        Task? t;
        lock (Gate) t = _loading;
        t?.Wait(TimeSpan.FromSeconds(10));
    }

    /// <summary>Why there are no menus here at all (a dedicated server, no kiln.assets or kiln.types), or null.</summary>
    public static string? Unavailable
    {
        get
        {
            lock (Gate) if (_testSource != null) return null;
            if (GameTextStore.Unavailable is { } why) return why == GameTextStore.ServerReason ? ServerReason : why;
            if (!ResourceStore.Available) return "kiln.assets does not read the game's resources here (assets.resources is off)";
            if (!GameTypes.Available) return "kiln.types is not here (the game's reflection gives the crafting menus' layout)";
            return null;
        }
    }

    /// <summary>The menus' places when they are read; else null and why (this starts the read in the background; a failed read is
    /// tried again after 5 s, then twice as long each time, at most 5 minutes). Never waits.</summary>
    public static (Loaded? Data, string Reason) TryGet()
    {
        Func<(Loaded?, string)>? test;
        lock (Gate) test = _testSource;
        if (test == null && Unavailable is { } off) return (null, off);
        lock (Gate)
        {
            if (_data != null) return (_data, "");
            if (_loading == null)
            {
                if (_failedAt != 0 && Environment.TickCount64 - _failedAt < RetryDelay.Of(_failures, 5_000, 300_000)) return (null, _why);
                _loading = Task.Run(() => Load(test ?? ReadGame));
            }
            return (null, "the game's crafting menus are being read");
        }
    }

    private static void Load(Func<(Loaded? Data, string Reason)> read)
    {
        Loaded? data = null;
        string why;
        try
        {
            (data, why) = read();
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            why = $"the game's crafting menus could not be read: {e.Message}";
        }
        lock (Gate)
        {
            _loading = null;
            if (data != null)
            {
                _data = data;
                _failedAt = 0;
                _failures = 0;
                _why = "";
            }
            else
            {
                _failedAt = Environment.TickCount64;
                _failures++;
                _why = why.Length > 0 ? why : "the game's crafting menus could not be read";
            }
        }
    }

    // The game's FbUiBundle resource, laid out by kiln.types on the running build; the recipes' outputs from GameNames (a worker:
    // it may wait for that read).
    private static (Loaded? Data, string Reason) ReadGame()
    {
        if (GameTypes.Find(ItemLabelData.Bundle) is not { } bundle) return (null, $"the game's reflection has no {ItemLabelData.Bundle}");
        var layout = Layout((type, name) => GameTypes.Find(type)?.Field(name) is { } f ? (f.Type.QualifiedName, f.Offset) : null,
            type => GameTypes.Find(type)?.Size ?? -1);
        if (layout is null) return (null, $"this game build's {ItemLabelData.Bundle} has no crafting menu configuration ({MenuPath}) Kiln can read");
        byte[]? bytes = null;
        foreach (var id in ResourceStore.List(bundle.Hash))
            if (id.Part == 0 && (bytes = ResourceStore.Read(id)) is not null)
                break;
        if (bytes is null) return (null, $"the game's {ItemLabelData.Bundle} resource is not loaded yet");
        var sets = Parse(bytes, layout, out var untagged);
        if (sets.Count == 0) return (null, $"the game's {ItemLabelData.Bundle} lists no crafting menus");
        if (!GameNames.DataReady(wait: true)) return (null, "the game's recipes are not read yet");
        return (Make(sets, untagged, r => GameNames.Recipe(r) is { } x ? x.FirstOutput.Value : 0), "");
    }

    // ---- words for when the game's text is not there ----

    private static Dictionary<Guid, string>? _tabWords;

    /// <summary>Kiln's English word for a tab: its <see cref="CraftingGroups"/> constant's name ("Water Utilities"), else
    /// "Tab" and the GUID's first digits.</summary>
    public static string TabWord(Guid group)
    {
        var words = Volatile.Read(ref _tabWords);
        if (words is null)
        {
            words = new Dictionary<Guid, string>();
            foreach (var t in typeof(CraftingGroups).GetNestedTypes())
                foreach (var f in t.GetFields(BindingFlags.Public | BindingFlags.Static))
                    if (f.IsLiteral && f.GetRawConstantValue() is string s && CraftingGroupRef.TryParse(s, out var r))
                        words.TryAdd(r.Group, string.Join(' ', System.Text.RegularExpressions.Regex.Split(f.Name, "(?<=[a-z])(?=[A-Z])")));
            Volatile.Write(ref _tabWords, words);
        }
        return words.TryGetValue(group, out var w) ? w : $"Tab {group.ToString("N")[..8]}";
    }
}

/// <summary>The places mods' recipes name with <see cref="RecipeDefinition.MenuGroup"/>, by the item they make: kiln.content's
/// definitions listing, read in the background at most every 5 s while asked (an answer never waits for it).</summary>
internal static class ModMenuPlaces
{
    private static readonly object Gate = new();
    private static Dictionary<uint, CraftingGroupRef[]> _places = new();
    private static long _readAt;
    private static Task? _reading;

    /// <summary>Tests: the listing to read instead of kiln.content's (null: kiln.content's).</summary>
    internal static Func<string?>? ListingOverride;

    public static IReadOnlyList<CraftingGroupRef> Of(uint item)
    {
        lock (Gate)
        {
            if (_reading == null && (_readAt == 0 || Environment.TickCount64 - _readAt >= 5_000)
                && (ListingOverride != null || NewContent.Available))
                _reading = Task.Run(Read);
            return _places.TryGetValue(item, out var p) ? p : [];
        }
    }

    internal static void Read()
    {
        Dictionary<uint, CraftingGroupRef[]>? next = null;
        try
        {
            var json = ListingOverride is { } o ? o() : NewContent.Available ? NewContent.DefinitionsJson() : null;
            if (json != null) next = Parse(json);
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Content: mods' menu places: the listing could not be read: {e.Message}");
        }
        lock (Gate)
        {
            if (next != null) _places = next;
            _readAt = Environment.TickCount64;
            _reading = null;
        }
    }

    internal static void WaitForTests()
    {
        Task? t;
        lock (Gate) t = _reading;
        t?.Wait(TimeSpan.FromSeconds(10));
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            _places = new();
            _readAt = 0;
            _reading = null;
            ListingOverride = null;
        }
    }

    /// <summary>A definitions() listing's recipes with a "menuGroup" kiln.content keeps (not orphaned, no error, no warning that it
    /// listed the recipe elsewhere), by the item of their first output: a new item's definition name or GUID, an <c>"0x…"</c> id or
    /// an item GUID. A game item named by its debug name is not resolved here.</summary>
    internal static Dictionary<uint, CraftingGroupRef[]> Parse(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var map = new Dictionary<uint, List<CraftingGroupRef>>();
        if (doc.RootElement.ValueKind != JsonValueKind.Array) return [];
        var names = new Dictionary<string, uint>(StringComparer.Ordinal);
        foreach (var e in doc.RootElement.EnumerateArray())
            if (Str(e, "kind") == "item" && Guid.TryParse(Str(e, "guid"), out var g) && Str(e, "name") is { Length: > 0 } n)
                names.TryAdd(n, NewContent.IdOf(g));
        foreach (var e in doc.RootElement.EnumerateArray())
        {
            if (Str(e, "kind") != "recipe" || Str(e, "state") == "orphaned" || e.TryGetProperty("error", out _)) continue;
            if (e.TryGetProperty("warnings", out var ws) && ws.ValueKind == JsonValueKind.Array
                && ws.EnumerateArray().Any(w => w.GetString()?.StartsWith("menuGroup ", StringComparison.Ordinal) == true))
                continue;  // the menu has no such tab: kiln.content listed it where its own rules put it
            if (!e.TryGetProperty("definition", out var body) || body.ValueKind != JsonValueKind.Object
                || !CraftingGroupRef.TryParse(Str(body, "menuGroup"), out var place)
                || !body.TryGetProperty("outputs", out var outs) || outs.ValueKind != JsonValueKind.Array || outs.GetArrayLength() == 0
                || ItemOf(Str(outs[0], "item"), names) is not { } item)
                continue;
            if (!map.TryGetValue(item, out var list)) map[item] = list = [];
            if (!list.Contains(place)) list.Add(place);
        }
        return map.ToDictionary(x => x.Key, x => x.Value.ToArray());
    }

    private static uint? ItemOf(string? s, Dictionary<string, uint> names)
    {
        if (string.IsNullOrWhiteSpace(s)) return null;
        if (names.TryGetValue(s, out var id)) return id;
        if (s.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            && uint.TryParse(s.AsSpan(2), System.Globalization.NumberStyles.HexNumber, System.Globalization.CultureInfo.InvariantCulture, out var hex))
            return hex == 0 ? null : hex;
        return Guid.TryParse(s, out var g) ? NewContent.IdOf(g) : null;
    }

    private static string? Str(JsonElement e, string name) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
}

public static partial class Content
{
    /// <summary>
    /// Every place the game's crafting menus list <paramref name="item"/>, as the menus head it ("Blocks — Luminescent",
    /// "Essentials — Unassorted"), in <paramref name="language"/> (a key the game ships, <see cref="TextLanguages"/>; null: the
    /// player's game language): one <see cref="Kiln.ItemGroup"/> per menu (workshop), tab and subcategory that lists a recipe making it,
    /// in the menus' configuration order (the player's own menu first). A mod's recipe placed with
    /// <see cref="RecipeDefinition.MenuGroup"/> counts (after the game's places). Empty for an item no menu lists, on a dedicated
    /// server (no crafting menus there) and while the menus are read (the first call starts that in the background; ask again
    /// later): <see cref="ItemGroup(ItemInfo, string?)"/>'s <see cref="Kiln.ItemGroup.Reason"/> says which. Never waits; any thread.
    /// Capability row <see cref="ItemLabelsCapability"/>. Since 0.2.0-dev.32.37 (mod API 0.2.56).
    /// </summary>
    /// <param name="item">The item.</param>
    /// <param name="language">A language the game ships, or null for the player's game language.</param>
    [AnyThread]
    public static IReadOnlyList<ItemGroup> ItemGroups(ItemId item, string? language = null)
    {
        LookupCaps.Rows.Ensure();
        if (item.Value == 0 || ItemGroupData.TryGet().Data is not { } data) return [];
        var lang = GameTextStore.Resolve(language);
        return PlacesOf(data, item.Value).Select(i => GroupAt(data, data.Sets[i], lang)).ToList();
    }

    // The subcategories listing an item: the game's (in the configuration's order), then those mods' MenuGroup recipes name.
    private static List<int> PlacesOf(ItemGroupData.Loaded data, uint item)
    {
        var at = data.ByItem.TryGetValue(item, out var game) ? new List<int>(game) : [];
        foreach (var p in ModMenuPlaces.Of(item))
            if (data.ByPlace.TryGetValue((p.Workshop, p.Group, p.Set), out var i) && !at.Contains(i))
                at.Add(i);
        return at;
    }

    /// <summary>
    /// The heading the game's crafting menus put over <paramref name="item"/> ("Blocks — Luminescent"; <c>ItemInfo.Group</c> is this
    /// in the player's language): the first of <see cref="ItemGroups"/>, the configuration's first place (the player's own menu, then
    /// the stations' in the game's order). The game itself has no single group per item: a few items are in several menus (all are in
    /// <see cref="ItemGroups"/>). Never null and never waits: for an item no crafting menu lists (a raw material, a mod item kiln.content
    /// places by its own rules), on a dedicated server and while the menus are read it is Kiln's fallback, the item's category word
    /// (<see cref="CategoryLabel"/>) over the game's "Unassorted" ("Materials — Unassorted"), with <see cref="Kiln.ItemGroup.Place"/>
    /// null and the <see cref="Kiln.ItemGroup.Reason"/>. Any thread. Capability row <see cref="ItemLabelsCapability"/>. Since
    /// 0.2.0-dev.32.37 (mod API 0.2.56).
    /// </summary>
    /// <param name="item">The item (<c>Items.Get(id)</c>).</param>
    /// <param name="language">A language the game ships, or null for the player's game language.</param>
    /// <example><code>
    /// foreach (var slot in chest) // sort a chest's stacks under the game's headings
    ///     if (Items.Get(slot.Item) is { } info) Log.Info($"{info.DisplayName}: {info.Group}"); // "Small Chest: Essentials — Storage"
    /// </code></example>
    [AnyThread]
    public static ItemGroup ItemGroup(ItemInfo item, string? language = null)
    {
        ArgumentNullException.ThrowIfNull(item);
        LookupCaps.Rows.Ensure();
        var lang = GameTextStore.Resolve(language);
        var (data, why) = ItemGroupData.TryGet();  // once: a read that ends meanwhile never makes "being read" a "no menu"
        if (data is not null && item.Id.Value != 0 && PlacesOf(data, item.Id.Value) is [var first, ..]) return GroupAt(data, data.Sets[first], lang);
        var reason = data is null ? why : "no crafting menu lists a recipe that makes this item";
        return new ItemGroup(CategoryLabel(item.Category, language), Unassorted(data, lang, reason), null, reason);
    }

    private static ItemGroup GroupAt(ItemGroupData.Loaded data, MenuSet s, string lang) =>
        new(TagLabel(s.TabTag, ItemGroupData.TabWord(s.Group), lang, "the game's menu gives this tab no name (it shows its icon only)"),
            s.SetTag != 0 ? TagLabel(s.SetTag, $"Subcategory {s.Set.ToString("N")[..8]}", lang, "") : Unassorted(data, lang, ""),
            new CraftingGroupRef(s.Workshop, s.Group, s.Set), "");

    // The game's heading of a subcategory without a label of its own ("Unassorted").
    private static GameLabel Unassorted(ItemGroupData.Loaded? data, string lang, string why) =>
        data is null ? new GameLabel("Unassorted", DisplayNameSource.Derived, 0, lang, why)
            : TagLabel(data.Untagged, "Unassorted", lang, $"this game build's UI configuration has no text for {ItemGroupData.UntaggedPath}");
}
