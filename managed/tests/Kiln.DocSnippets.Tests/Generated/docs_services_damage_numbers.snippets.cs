// Made by tools/docs-site/snippets.py from docs/kiln/services/damage-numbers.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_services_damage_numbers_1
{
    public sealed partial class Snippet : Mod
    {
        public override void OnLoad()
        {
#line 22 "docs/kiln/services/damage-numbers.md"
if (!Ui.DamageNumbers.Available)
{
    Log.Info($"DamageNumbers unavailable: {Ui.DamageNumbers.UnavailableReason}");
}
else
{
    using var sub = Ui.DamageNumbers.Subscribe(ev =>
    {
        if (ev.IsResourceChange)
        {
            ev.Hide = true;
            return;
        }
        if (ev.IsCritical)
        {
            ev.Text = $"{ev.OriginalText}!";
            ev.Color = Color.Yellow;
        }
        else if (ev.HasDamageType(DamageType.Fire))
        {
            ev.Color = new Color(255, 140, 40, 255);
        }
    });
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_damage_numbers_2
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 66 "docs/kiln/services/damage-numbers.md"
if (Ui.DamageNumbers.Available)
{
    Ui.DamageNumbers.Hidden = true;
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_damage_numbers_3
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 80 "docs/kiln/services/damage-numbers.md"
foreach (var n in Ui.DamageNumbers.Live)
{
    // Draw custom overlay UI near n.ScreenPosition using n.AgeSeconds, n.Alpha, n.Scale, n.Text
    _ = (n.Id, n.ScreenPosition, n.AgeSeconds, n.DurationSeconds, n.Alpha, n.Text);
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_damage_numbers_4
{
    using Kiln.TestKit;
    using Xunit;
    public sealed partial class SnippetTest
    {
        public void Run()
        {
#pragma warning disable KILN121
#line 93 "docs/kiln/services/damage-numbers.md"
using var h = new KilnHarness();
h.Step();

using var sub = h.Run(() => Ui.DamageNumbers.Subscribe(ev =>
{
    if (ev.IsCritical)
    {
        ev.Text = $"{ev.OriginalText}!";
        ev.Color = Color.Yellow;
    }
}));

var drawn = h.UiDamageNumbers.Frame(new FakeDamageNumber
{
    GameInstanceId = 1,
    HealthChange = -250,
    Flags = HitFlags.Crit,
});
#line default
#pragma warning restore KILN121
        }
    }
}
