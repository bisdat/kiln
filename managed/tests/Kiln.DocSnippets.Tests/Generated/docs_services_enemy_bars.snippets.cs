// Made by tools/docs-site/snippets.py from docs/kiln/services/enemy-bars.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_services_enemy_bars_1
{
    public sealed partial class Snippet : Mod
    {
        public override void OnLoad()
        {
#line 27 "docs/kiln/services/enemy-bars.md"
if (!Ui.EnemyBars.Available)
{
    Log.Info($"EnemyBars unavailable: {Ui.EnemyBars.UnavailableReason}");
    return;
}

Ui.EnemyBars.Hidden = true;
#line default
        }
    }
}

namespace DocSnippets.docs_services_enemy_bars_2
{
    using static DocSnippets.docs_services_enemy_bars_2.Stubs;
    internal static class Stubs
    {
        public static EntityId target => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 48 "docs/kiln/services/enemy-bars.md"
if (Ui.EnemyBars.Available)
{
    Ui.EnemyBars.Hide(target);
    if (Ui.EnemyBars.IsHidden(target))
        Ui.EnemyBars.Show(target);
    Ui.EnemyBars.ClearHidden();
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_enemy_bars_3
{
    using static DocSnippets.docs_services_enemy_bars_3.Stubs;
    internal static class Stubs
    {
        public static EntityId target => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 68 "docs/kiln/services/enemy-bars.md"
var bars = new List<EnemyBarSnapshot>();
ulong frame = Ui.EnemyBars.CopyLive(bars);
if (Ui.EnemyBars.TryGetAnchor(target, out var snap))
{
    var pos = snap.ScreenPosition;
    Log.Info($"frame {frame}: {snap.DisplayName} at {pos.X},{pos.Y}");
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_enemy_bars_4
{
    using Kiln.TestKit;
    using Xunit;
    public sealed partial class SnippetTest
    {
        public void Run()
        {
#pragma warning disable KILN121
#line 86 "docs/kiln/services/enemy-bars.md"
using var h = new KilnHarness();
h.Step();
h.Run(() => Ui.EnemyBars.Hidden = true);
var drawn = h.UiEnemyBars.Frame(new FakeEnemyBar
{
    Entity = new EntityId(42),
    Kind = EnemyBarKind.Hostile,
    Health = 80,
    MaxHealth = 100,
    Level = 12,
    CanvasPosition = new System.Numerics.Vector2(400, 300),
    ScreenPosition = new System.Numerics.Vector2(600, 450),
});
Assert.True(drawn[0].Hidden);
var found = h.Run(() => Ui.EnemyBars.TryGetAnchor(new EntityId(42), out var s) ? s : null);
Assert.NotNull(found);
#line default
#pragma warning restore KILN121
        }
    }
}
