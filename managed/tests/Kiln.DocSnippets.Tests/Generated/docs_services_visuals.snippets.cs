// Made by tools/docs-site/snippets.py from docs/kiln/services/visuals.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_services_visuals_1
{
    using static DocSnippets.docs_services_visuals_1.Stubs;
    internal static class Stubs
    {
        public static EntityId player => default!;
        public static ItemId helmItem => default!;
        public static ItemId dyeItem => default!;
        public static ItemId swordItem => default!;
        public static ItemId gliderItem => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 17 "docs/kiln/services/visuals.md"
if (Visuals.Available)
{
    Visuals.Set(player, [
        VisualOverride.Show(VisualSlot.Head, helmItem, dye: dyeItem),
        VisualOverride.Hide(VisualSlot.Shield),
        VisualOverride.Show(VisualSlot.MainHand, swordItem, priority: 10),
    ]);

    if (Visuals.GliderAvailable)
        Visuals.Set(player, VisualOverride.Show(VisualSlot.Glider, gliderItem));

    var headLook = Visuals.Effective(player, VisualSlot.Head);
    Visuals.Clear(player, VisualSlot.MainHand);
    Visuals.ClearAll(player);
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_visuals_2
{
    using static DocSnippets.docs_services_visuals_2.Stubs;
    internal static class Stubs
    {
        public static Villager villager => default!;
        public static ItemId dragonSword => default!;
        public static ItemId buckler => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 44 "docs/kiln/services/visuals.md"
if (Visuals.Available)
{
    Visuals.Set(villager.Entity, [
        VisualOverride.Show(VisualSlot.MainHand, dragonSword, flags: VisualOverrideFlags.ApplyWhenEmpty),
        VisualOverride.Show(VisualSlot.Shield, buckler, flags: VisualOverrideFlags.ApplyWhenEmpty),
    ]);
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_visuals_3
{
    using static DocSnippets.docs_services_visuals_3.Stubs;
    internal static class Stubs
    {
        public static ItemId chestItem => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 63 "docs/kiln/services/visuals.md"
if (Visuals.Available)
{
    Visuals.SetLocalPreview(VisualOverride.Show(VisualSlot.UpperBody, chestItem, flags: VisualOverrideFlags.ApplyWhenEmpty));
    Visuals.ClearLocalPreview(VisualSlot.UpperBody);
    Visuals.ClearAllLocalPreview();
}
#line default
        }
    }
}
