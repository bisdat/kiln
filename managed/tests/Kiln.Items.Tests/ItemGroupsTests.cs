// SPDX-License-Identifier: MIT
// An item's heading in the game's crafting menus (0.2.0-dev.32.37, Archer): ItemGroupData's layout of the menu configuration by the
// reflection's member names, its reader of a synthetic FbUiBundle (the byte layout of keen::FbUiCraftingRecipeCollection on client
// 27234833: tools/kfc type dump), the item index, mods' MenuGroup places, and Content.ItemGroup / ItemGroups / ItemInfo.Group over a
// scripted text store. GUIDs of the Workbench's tabs and subcategories are the game's; tag ids, recipe ids and texts are invented.
using Xunit;

namespace Kiln;

[Collection("game names")]
public sealed class ItemGroupsTests : IDisposable
{
    public ItemGroupsTests()
    {
        ItemGroupData.ResetForTests();
        ItemLabelData.ResetForTests();
        GameTextStore.ResetForTests();
        GameLanguageSource.Override = () => "en-us";
    }

    public void Dispose()
    {
        ItemGroupData.ResetForTests();
        ItemLabelData.ResetForTests();
        GameTextStore.ResetForTests();
        GameLanguageSource.ResetForTests();
    }

    // The reflection of the members Kiln reads, as client 27234833's dump has them (menu at +61416, crafting +1600, recipes +72);
    // `menu` moved on other builds, the names stay.
    private static ItemLabelData.FieldLookup Reflection(int menu = 61416, string entries = "keen::BlobArray<keen::RecipeId>") =>
        (type, field) => (type, field) switch
        {
            ("keen::FbUiBundle", "menu") => ("keen::FbUiMenu", menu),
            ("keen::FbUiMenu", "crafting") => ("keen::FbUiCrafting", 1600),
            ("keen::FbUiCrafting", "recipes") => ("keen::FbUiCraftingRecipeCollection", 72),
            ("keen::FbUiCraftingRecipeCollection", "workshops") => ("keen::BlobArray<keen::WorkshopId>", 0),
            ("keen::FbUiCraftingRecipeCollection", "trees") => ("keen::BlobArray<keen::FbUiCraftingRecipeTree>", 8),
            ("keen::FbUiCraftingRecipeTree", "groups") => ("keen::BlobArray<keen::FbUiCraftingRecipeGroup>", 0),
            ("keen::FbUiCraftingRecipeGroup", "groupId") => ("keen::Guid", 0),
            ("keen::FbUiCraftingRecipeGroup", "label") => ("keen::LocaTagReference", 32),
            ("keen::FbUiCraftingRecipeGroup", "sets") => ("keen::BlobArray<keen::FbUiCraftingRecipeSet>", 48),
            ("keen::FbUiCraftingRecipeSet", "label") => ("keen::LocaTagReference", 0),
            ("keen::FbUiCraftingRecipeSet", "recipeSetId") => ("keen::Guid", 16),
            ("keen::FbUiCraftingRecipeSet", "entries") => (entries, 32),
            ("keen::FbUiBundle", "locatags") => ("keen::FbUiLocaLinks", 0x10),
            ("keen::FbUiLocaLinks", "crafting") => ("keen::FbUiLocaCrafting", 0xb610),
            ("keen::FbUiLocaCrafting", "categories") => ("keen::FbUiLocaCraftingCategories", 0xe0),
            ("keen::FbUiLocaCraftingCategories", "untaggedRecipeSet") => ("keen::UiLocaTagReference", 0),
            _ => null,
        };

    private static int Size(string type) => type switch
    {
        "keen::FbUiBundle" => 83600,
        "keen::FbUiMenu" => 6008,
        "keen::FbUiCrafting" => 120,
        "keen::FbUiCraftingRecipeCollection" => 24,
        "keen::FbUiCraftingRecipeTree" => 8,
        "keen::FbUiCraftingRecipeGroup" => 56,
        "keen::FbUiCraftingRecipeSet" => 40,
        "keen::FbUiLocaLinks" => 83000,
        "keen::FbUiLocaCrafting" => 0x400,
        "keen::FbUiLocaCraftingCategories" => 368,
        "keen::Guid" or "keen::LocaTagReference" or "keen::UiLocaTagReference" => 16,
        "keen::WorkshopId" or "keen::RecipeId" or "keen::uint32" => 4,
        _ when type.StartsWith("keen::BlobArray<", StringComparison.Ordinal) => 8,
        _ => 1,
    };

    // the game's GUIDs: the Workbench (0x4da88f73) and the player's own menu (0) share the Essentials tab
    private const uint Workbench = 0x4da88f73;
    private static readonly Guid Essentials = Guid.Parse("8c91ca52-be38-468c-ae74-bc6a5ffab28e"),
        Blocks = Guid.Parse("d66069c5-80f8-4e6d-9d73-30b3b145cd79"),
        Storage = Guid.Parse("51be23a7-616d-4158-96ed-815a47e1d507"),
        Luminescent = Guid.Parse("9301ea07-beb6-4d38-a708-ea1541295c37");

    // invented label GUIDs (their tag ids are FNV-1a of the bytes, as the game hashes a LocaTagReference)
    private static readonly Guid EssentialsText = Guid.Parse("7e57c0de-0000-4000-8000-000000000001"),
        BlocksText = Guid.Parse("7e57c0de-0000-4000-8000-000000000002"),
        StorageText = Guid.Parse("7e57c0de-0000-4000-8000-000000000003"),
        LuminescentText = Guid.Parse("7e57c0de-0000-4000-8000-000000000004"),
        UnassortedText = Guid.Parse("7e57c0de-0000-4000-8000-000000000005");

    private static uint Tag(Guid g) => GameTextData.Fnv16(g.ToByteArray());

    // recipes -> items: hammer (player's menu and Workbench), chest, lamp block, a recipe without output, one the registry lacks
    private const uint HammerHand = 0x1001, HammerBench = 0x1002, Chest = 0x1003, Lamp = 0x1004, NoOutput = 0x1005, Unknown = 0x1006;
    private const uint HammerItem = 0xa001, ChestItem = 0xa002, LampItem = 0xa003, LogsItem = 0xa004;
    private static readonly Dictionary<uint, uint> Outputs = new() { [HammerHand] = HammerItem, [HammerBench] = HammerItem, [Chest] = ChestItem, [Lamp] = LampItem, [NoOutput] = 0 };

    private static (uint Id, (Guid Id, Guid Label, (Guid Id, Guid Label, uint[] Recipes)[] Sets)[] Tabs)[] Menus() =>
    [
        (0, [(Essentials, EssentialsText, [(Guid.Empty, Guid.Empty, [HammerHand, NoOutput])])]),
        (Workbench, [
            (Essentials, EssentialsText, [(Guid.Empty, Guid.Empty, [HammerBench, Unknown]), (Storage, StorageText, [Chest])]),
            (Blocks, BlocksText, [(Guid.Empty, Guid.Empty, []), (Luminescent, LuminescentText, [Lamp, Lamp])]),
        ]),
    ];

    // A FbUiBundle's bytes with the menus laid out as `l` says (BlobArrays after the fixed head, as in the game's resource).
    private static byte[] Bundle(MenuLayout l, bool untagged = true)
    {
        var menus = Menus();
        var b = new TestBlob(83600);
        var c = l.Collection;
        var ws = b.Array(c + l.Workshops, menus.Length, 4);
        var ts = b.Array(c + l.Trees, menus.Length, l.TreeStride);
        for (var w = 0; w < menus.Length; w++)
        {
            b.U32(ws + w * 4, menus[w].Id);
            var gs = b.Array(ts + w * l.TreeStride + l.TreeGroups, menus[w].Tabs.Length, l.GroupStride);
            for (var g = 0; g < menus[w].Tabs.Length; g++)
            {
                var (id, label, sets) = menus[w].Tabs[g];
                var tab = gs + g * l.GroupStride;
                b.Bytes(tab + l.GroupId, id.ToByteArray());
                b.Bytes(tab + l.GroupLabel, label.ToByteArray());
                var ss = b.Array(tab + l.GroupSets, sets.Length, l.SetStride);
                for (var s = 0; s < sets.Length; s++)
                {
                    var sub = ss + s * l.SetStride;
                    b.Bytes(sub + l.SetId, sets[s].Id.ToByteArray());
                    b.Bytes(sub + l.SetLabel, sets[s].Label.ToByteArray());
                    var es = b.Array(sub + l.SetEntries, sets[s].Recipes.Length, 4);
                    for (var e = 0; e < sets[s].Recipes.Length; e++) b.U32(es + e * 4, sets[s].Recipes[e]);
                }
            }
        }
        if (untagged) b.Bytes(l.Untagged, UnassortedText.ToByteArray());
        return b.Done;
    }

    private static List<MenuSet> Parsed(out uint untagged)
    {
        var l = ItemGroupData.Layout(Reflection(), Size)!;
        return ItemGroupData.Parse(Bundle(l), l, out untagged);
    }

    [Fact]
    public void The_layout_follows_the_members_by_name_and_refuses_a_changed_one()
    {
        var l = ItemGroupData.Layout(Reflection(), Size);
        Assert.NotNull(l);
        Assert.Equal(61416 + 1600 + 72, l.Collection);
        Assert.Equal((0, 8, 8, 0, 56), (l.Workshops, l.Trees, l.TreeStride, l.TreeGroups, l.GroupStride));
        Assert.Equal((0, 32, 48, 40, 0, 16, 32), (l.GroupId, l.GroupLabel, l.GroupSets, l.SetStride, l.SetLabel, l.SetId, l.SetEntries));
        Assert.Equal(0x10 + 0xb610 + 0xe0, l.Untagged);
        // another build moved `menu`: the same names, another offset
        Assert.Equal(60000 + 1600 + 72, ItemGroupData.Layout(Reflection(60000), Size)!.Collection);
        // entries that are no longer 4-byte recipe ids: refused, never read as ids
        Assert.Null(ItemGroupData.Layout(Reflection(entries: "keen::BlobArray<keen::Guid>"), Size));
        // a dedicated server's empty FbUiBundle: no layout
        Assert.Null(ItemGroupData.Layout((_, _) => null, _ => 1));
        // `menu` past the bundle's end: no layout
        Assert.Null(ItemGroupData.Layout(Reflection(83000), Size));
    }

    [Fact]
    public void The_reader_lists_every_subcategory_in_the_configurations_order()
    {
        var sets = Parsed(out var untagged);
        Assert.Equal(Tag(UnassortedText), untagged);
        Assert.Equal(5, sets.Count);
        Assert.Equal((0u, Essentials, Guid.Empty, Tag(EssentialsText), 0u), (sets[0].Workshop, sets[0].Group, sets[0].Set, sets[0].TabTag, sets[0].SetTag));
        Assert.Equal([HammerHand, NoOutput], sets[0].Recipes);
        Assert.Equal((Workbench, Storage, Tag(StorageText)), (sets[2].Workshop, sets[2].Set, sets[2].SetTag));
        Assert.Equal((Blocks, Luminescent, Tag(BlocksText), Tag(LuminescentText)), (sets[4].Group, sets[4].Set, sets[4].TabTag, sets[4].SetTag));
        // bytes cut short: what is outside is left out, nothing throws
        var l = ItemGroupData.Layout(Reflection(), Size)!;
        Assert.Empty(ItemGroupData.Parse(Bundle(l).AsSpan(0, 1000), l, out var none));
        Assert.Equal(0u, none);
    }

    [Fact]
    public void The_index_gives_each_item_its_places_once_in_order()
    {
        var index = ItemGroupData.Index(Parsed(out _), r => Outputs.GetValueOrDefault(r));
        Assert.Equal([0, 1], index[HammerItem]);   // the player's menu first, then the Workbench
        Assert.Equal([2], index[ChestItem]);
        Assert.Equal([4], index[LampItem]);         // listed twice in one subcategory: one place
        Assert.False(index.ContainsKey(0));         // a recipe without output, one the registry lacks
        Assert.Equal(3, index.Count);
    }

    private static ScriptedTexts Texts()
    {
        var s = new ScriptedTexts();
        s.Tables["en-us"] = new()
        {
            [Tag(EssentialsText)] = "Essentials", [Tag(BlocksText)] = "Blocks", [Tag(StorageText)] = "Storage",
            [Tag(LuminescentText)] = "<b>Luminescent</b>", [Tag(UnassortedText)] = "Unassorted",
        };
        s.Tables["de-de"] = new()
        {
            [Tag(EssentialsText)] = "Grundlagen", [Tag(BlocksText)] = "Blöcke", [Tag(StorageText)] = "Lagerung",
            [Tag(LuminescentText)] = "Leuchtend", [Tag(UnassortedText)] = "Unsortiert",
        };
        GameTextStore.UseSource(s);
        return s;
    }

    private static void UseMenus()
    {
        var sets = Parsed(out var untagged);
        ItemGroupData.UseForTests(sets, untagged, Outputs);
    }

    private static T Settled<T>(Func<T> ask, Func<T, bool> done)
    {
        var until = DateTime.UtcNow.AddSeconds(10);
        T v;
        while (!done(v = ask()) && DateTime.UtcNow < until) Thread.Sleep(5);
        return v;
    }

    private static ItemInfo Info(uint id, ItemCategory category) =>
        new(new ItemId(id), $"Item_{id:x}", null, 1, category, ItemRarity.Common, false, 1, 1, 0, 0, Guid.Empty);

    private static bool Game(ItemGroup g) => g.DisplayNameSource == DisplayNameSource.Game;

    [Fact]
    public void An_item_gets_the_menus_heading_in_the_language_asked_for_and_every_place()
    {
        Texts();
        UseMenus();
        var first = Content.ItemGroup(Info(LampItem, ItemCategory.BuildTools));    // starts the read, never waits
        Assert.Null(first.Place);
        Assert.Contains("being read", first.Reason);
        var lamp = Settled(() => Content.ItemGroup(Info(LampItem, ItemCategory.BuildTools)), Game);
        Assert.Equal("Blocks — Luminescent", lamp.DisplayName);                    // the game's markup taken out
        Assert.Equal(new CraftingGroupRef(Workbench, Blocks, Luminescent), lamp.Place);
        Assert.Equal("", lamp.Reason);
        Assert.Equal(Tag(LuminescentText), lamp.Set.LocaId);
        Assert.Equal("Blocks — Luminescent", lamp.ToString());

        // the hammer is in two menus: both, the player's own first; ItemGroup is that first one
        var hammer = Content.ItemGroups(new ItemId(HammerItem));
        Assert.Equal([new CraftingGroupRef(0, Essentials), new CraftingGroupRef(Workbench, Essentials)], hammer.Select(g => g.Place!.Value));
        Assert.All(hammer, g => Assert.Equal("Essentials — Unassorted", g.DisplayName));
        Assert.Equal(hammer[0], Content.ItemGroup(Info(HammerItem, ItemCategory.BuildTools)));
        // ItemInfo.Group is Content.ItemGroup in the player's language
        Assert.Equal("Essentials — Storage", Info(ChestItem, ItemCategory.BuildTools).Group.DisplayName);

        var de = Settled(() => Content.ItemGroup(Info(ChestItem, ItemCategory.BuildTools), "de"), Game);
        Assert.Equal(("Grundlagen — Lagerung", "de-de"), (de.DisplayName, de.Tab.Language));
        GameLanguageSource.Override = () => "de-de";
        Assert.Equal("Blöcke — Leuchtend", Settled(() => Info(LampItem, ItemCategory.BuildTools).Group, Game).DisplayName);
    }

    [Fact]
    public void An_item_no_menu_lists_gets_its_category_over_Unassorted_with_the_reason()
    {
        Texts();
        UseMenus();
        _ = Content.ItemGroups(new ItemId(LogsItem));
        ItemGroupData.WaitForTests();
        Assert.Empty(Content.ItemGroups(new ItemId(LogsItem)));
        var logs = Settled(() => Content.ItemGroup(Info(LogsItem, ItemCategory.Materials)), g => g.Set.DisplayNameSource == DisplayNameSource.Game);
        Assert.Null(logs.Place);
        Assert.Equal("no crafting menu lists a recipe that makes this item", logs.Reason);
        Assert.Equal("Unassorted", logs.Set.DisplayName);                           // the game's word
        Assert.Equal("Materials", logs.Tab.DisplayName);                            // the category's (Kiln's word: no label data here)
        Assert.Equal("Materials — Unassorted", logs.DisplayName);
        Assert.Empty(Content.ItemGroups(ItemId.None));
    }

    [Fact]
    public void Without_texts_the_labels_are_Kilns_words_and_a_tab_without_a_name_says_so()
    {
        GameTextStore.UseSource(new ScriptedTexts());                               // ships no language
        UseMenus();
        _ = Content.ItemGroups(new ItemId(HammerItem));
        ItemGroupData.WaitForTests();
        var chest = Settled(() => Content.ItemGroup(Info(ChestItem, ItemCategory.BuildTools)), g => !g.Tab.Reason.Contains("being read"));
        Assert.Equal(new CraftingGroupRef(Workbench, Essentials, Storage), chest.Place);
        Assert.Equal(DisplayNameSource.Derived, chest.DisplayNameSource);
        Assert.Equal("Essentials", chest.Tab.DisplayName);                          // the CraftingGroups constant's name
        Assert.Equal("Subcategory 51be23a7", chest.Set.DisplayName);
        Assert.NotEqual("", chest.Set.Reason);
        Assert.Equal("Tab 00000000", ItemGroupData.TabWord(Guid.Empty));
        Assert.Equal("Water Utilities", ItemGroupData.TabWord(Guid.Parse("1924563b-8056-4b8e-9317-9d848d084b3b")));
    }

    [Fact]
    public void A_dedicated_server_answers_no_places_and_the_category_fallback()
    {
        GameTextStore.UseSource(new ScriptedTexts { Why = GameTextStore.ServerReason });
        Assert.Equal(ItemGroupData.ServerReason, ItemGroupData.Unavailable);
        Assert.Empty(Content.ItemGroups(new ItemId(HammerItem)));
        var g = Content.ItemGroup(Info(HammerItem, ItemCategory.BuildTools));
        Assert.Equal((null, ItemGroupData.ServerReason), (g.Place, g.Reason));
        Assert.Equal("Build Tools — Unassorted", g.DisplayName);
        Assert.Equal(DisplayNameSource.Derived, g.DisplayNameSource);
    }

    [Fact]
    public void A_failed_read_is_the_reason_and_is_tried_again_later()
    {
        Texts();
        ItemGroupData.UseForTests(null, 0, Outputs, "the game's keen::FbUiBundle resource is not loaded yet");
        _ = Content.ItemGroups(new ItemId(HammerItem));
        ItemGroupData.WaitForTests();
        var g = Content.ItemGroup(Info(HammerItem, ItemCategory.BuildTools));
        Assert.Equal("the game's keen::FbUiBundle resource is not loaded yet", g.Reason);
        Assert.Null(g.Place);
    }

    private const string Listing = """
        [
          {"kind":"item","guid":"0c0ffee0-0000-4000-8000-000000000001","id":"0x0","name":"MyMod_Lamp","state":"registered"},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000002","id":"0x0","name":"MyMod_Lamp_Recipe","state":"registered",
           "definition":{"menuGroup":"0x4da88f73/d66069c5-80f8-4e6d-9d73-30b3b145cd79/9301ea07-beb6-4d38-a708-ea1541295c37",
                         "outputs":[{"item":"MyMod_Lamp","count":10}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000003","id":"0x0","name":"MyMod_Hammer_Storage","state":"registered",
           "definition":{"menuGroup":"0x4da88f73/8c91ca52-be38-468c-ae74-bc6a5ffab28e/51be23a7-616d-4158-96ed-815a47e1d507",
                         "outputs":[{"item":"0x0000a001","count":1}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000004","id":"0x0","name":"MyMod_Elsewhere","state":"registered",
           "warnings":["menuGroup 0x4da88f73/...: the menu has no such tab; listed where Kiln's own rules put it"],
           "definition":{"menuGroup":"0x4da88f73/8c91ca52-be38-468c-ae74-bc6a5ffab28e","outputs":[{"item":"0x0000a004","count":1}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000005","id":"0x0","name":"MyMod_Gone","state":"orphaned",
           "definition":{"menuGroup":"0x4da88f73/8c91ca52-be38-468c-ae74-bc6a5ffab28e","outputs":[{"item":"0x0000a004","count":1}]}}
        ]
        """;

    [Fact]
    public void A_mods_recipe_placed_with_MenuGroup_gives_its_item_that_place()
    {
        var lamp = NewContent.IdOf(Guid.Parse("0c0ffee0-0000-4000-8000-000000000001"));
        var parsed = ModMenuPlaces.Parse(Listing).Named;
        Assert.Equal([new CraftingGroupRef(Workbench, Blocks, Luminescent)], parsed[lamp]);
        Assert.Equal([new CraftingGroupRef(Workbench, Essentials, Storage)], parsed[HammerItem]);
        Assert.False(parsed.ContainsKey(LogsItem));                                 // listed elsewhere, or orphaned: not counted

        Texts();
        UseMenus();
        ModMenuPlaces.ListingOverride = () => Listing;
        _ = Content.ItemGroups(new ItemId(lamp));
        ItemGroupData.WaitForTests();
        ModMenuPlaces.WaitForTests();
        var mod = Settled(() => Content.ItemGroups(new ItemId(lamp)), l => l.Count == 1 && Game(l[0]));
        Assert.Equal("Blocks — Luminescent", Assert.Single(mod).DisplayName);
        // a game item a mod's recipe also places: the game's places first, the mod's after
        Assert.Equal([new CraftingGroupRef(0, Essentials), new CraftingGroupRef(Workbench, Essentials), new CraftingGroupRef(Workbench, Essentials, Storage)],
            Content.ItemGroups(new ItemId(HammerItem)).Select(g => g.Place!.Value));
    }

    // Mods' recipes without a MenuGroup: kiln.content lists each in the subcategory of the recipe it copies, else in that of the item
    // its output was cloned from (newcontent.cpp's menu placement); Kiln follows the same rules when the item has no other place.
    private static readonly Guid ChestRecipeGuid = Guid.Parse("0c0ffee0-0000-4000-8000-0000000000c1");
    private static readonly Guid LampGuid = Guid.Parse("0c0ffee0-0000-4000-8000-0000000000a3");

    private static string RulesListing(uint chestRecipe) => $$$"""
        [
          {"kind":"item","guid":"0c0ffee0-0000-4000-8000-000000000011","id":"0x0","name":"MyMod_BigChest","state":"registered",
           "baseGuid":"00000000-0000-0000-0000-000000000000"},
          {"kind":"item","guid":"0c0ffee0-0000-4000-8000-000000000012","id":"0x0","name":"MyMod_Lamp2","state":"registered",
           "baseGuid":"{{{LampGuid}}}","rootBase":"0x{{{LampItem:x8}}}"},
          {"kind":"item","guid":"0c0ffee0-0000-4000-8000-000000000013","id":"0x0","name":"MyMod_Lamp3","state":"registered",
           "baseGuid":"0c0ffee0-0000-4000-8000-000000000012","rootBase":"0x{{{LampItem:x8}}}"},
          {"kind":"item","guid":"0c0ffee0-0000-4000-8000-000000000014","id":"0x0","name":"MyMod_Odd","state":"registered"},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000021","id":"0x0","name":"MyMod_BigChest_Recipe","state":"registered",
           "base":"0x{{{chestRecipe:x8}}}","definition":{"base":"0x{{{chestRecipe:x8}}}","outputs":[{"item":"MyMod_BigChest","count":1}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000022","id":"0x0","name":"MyMod_Lamp2_Recipe","state":"registered",
           "base":"","definition":{"station":"0x4da88f73","outputs":[{"item":"MyMod_Lamp2","count":1}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000023","id":"0x0","name":"MyMod_Lamp3_Recipe","state":"registered",
           "base":"","definition":{"station":"0x4da88f73","outputs":[{"item":"MyMod_Lamp3","count":1}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000024","id":"0x0","name":"MyMod_Odd_Recipe","state":"registered",
           "base":"","definition":{"station":"0x4da88f73","outputs":[{"item":"MyMod_Odd","count":1}]}},
          {"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000025","id":"0x0","name":"MyMod_Odd_Recipe2","state":"error","error":"x",
           "base":"0x{{{chestRecipe:x8}}}","definition":{"base":"0x{{{chestRecipe:x8}}}","outputs":[{"item":"MyMod_Odd","count":1}]}}
        ]
        """;

    [Fact]
    public void A_mods_recipe_without_MenuGroup_gets_the_place_kiln_contents_rules_give_it()
    {
        uint Id(string g) => NewContent.IdOf(Guid.Parse(g));
        var bigChest = Id("0c0ffee0-0000-4000-8000-000000000011");
        var lamp2 = Id("0c0ffee0-0000-4000-8000-000000000012");
        var lamp3 = Id("0c0ffee0-0000-4000-8000-000000000013");
        var odd = Id("0c0ffee0-0000-4000-8000-000000000014");
        var listing = RulesListing(Chest);
        var parsed = ModMenuPlaces.Parse(listing);
        Assert.Empty(parsed.Named);
        Assert.Equal([new ModPlaceHint(Chest, 0, 0)], parsed.Hints[bigChest]);                    // copies the chest's recipe
        Assert.Equal([new ModPlaceHint(0, NewContent.IdOf(LampGuid), LampItem)], parsed.Hints[lamp2]); // a clone of a game item
        Assert.Equal([new ModPlaceHint(0, lamp2, LampItem)], parsed.Hints[lamp3]);                // a clone of a clone
        Assert.False(parsed.Hints.ContainsKey(odd));                 // nothing to go by (and the errored recipe does not count)

        Texts();
        UseMenus();
        ModMenuPlaces.ListingOverride = () => listing;
        _ = Content.ItemGroups(new ItemId(bigChest));
        ItemGroupData.WaitForTests();
        ModMenuPlaces.WaitForTests();
        // the base recipe's subcategory
        var chest = Settled(() => Content.ItemGroups(new ItemId(bigChest)), l => l.Count == 1 && Game(l[0]));
        Assert.Equal(new CraftingGroupRef(Workbench, Essentials, Storage), Assert.Single(chest).Place);
        Assert.Equal("Essentials — Storage", Content.ItemGroup(Info(bigChest, ItemCategory.BuildTools)).DisplayName);
        // the clone chain's game item's (the direct base is no game item here: its GUID is not the lamp's recipe registry id)
        Assert.Equal(new CraftingGroupRef(Workbench, Blocks, Luminescent), Assert.Single(Content.ItemGroups(new ItemId(lamp2))).Place);
        Assert.Equal(new CraftingGroupRef(Workbench, Blocks, Luminescent), Assert.Single(Content.ItemGroups(new ItemId(lamp3))).Place);
        // nothing to go by: the category fallback with its reason
        Assert.Empty(Content.ItemGroups(new ItemId(odd)));
        var g = Content.ItemGroup(Info(odd, ItemCategory.Materials));
        Assert.Null(g.Place);
        Assert.Equal("no crafting menu lists a recipe that makes this item", g.Reason);
    }

    [Fact]
    public void A_place_the_game_or_a_MenuGroup_gives_wins_over_kiln_contents_rules()
    {
        // a mod recipe copying the chest's recipe but making the hammer: the hammer keeps its own places only
        var listing = $$$"""
            [{"kind":"recipe","guid":"0c0ffee0-0000-4000-8000-000000000031","id":"0x0","name":"R","state":"registered",
              "base":"0x{{{Chest:x8}}}","definition":{"base":"0x{{{Chest:x8}}}","outputs":[{"item":"0x{{{HammerItem:x8}}}","count":1}]}}]
            """;
        Assert.Equal([new ModPlaceHint(Chest, 0, 0)], ModMenuPlaces.Parse(listing).Hints[HammerItem]);
        Texts();
        UseMenus();
        ModMenuPlaces.ListingOverride = () => listing;
        _ = Content.ItemGroups(new ItemId(HammerItem));
        ItemGroupData.WaitForTests();
        ModMenuPlaces.WaitForTests();
        var places = Settled(() => Content.ItemGroups(new ItemId(HammerItem)), l => l.Count == 2 && Game(l[0]));
        Assert.Equal([new CraftingGroupRef(0, Essentials), new CraftingGroupRef(Workbench, Essentials)], places.Select(p => p.Place!.Value));
    }
}
