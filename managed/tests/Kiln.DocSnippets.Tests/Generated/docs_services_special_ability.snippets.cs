// Made by tools/docs-site/snippets.py from docs/kiln/services/special-ability.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_services_special_ability_1
{
    public sealed partial class Snippet : Mod
    {
        public override void OnLoad()
        {
#line 37 "docs/kiln/services/special-ability.md"
Events.On<SpecialAbilityFullEvent>(e =>
    Log.Info($"{e.Full.DisplayName} in {e.Full.World}"));
#line default
        }
    }
}

namespace DocSnippets.docs_services_special_ability_2
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 45 "docs/kiln/services/special-ability.md"
ulong cursor = 0;
Span<SpecialAbilityFull> got = stackalloc SpecialAbilityFull[8];
int n = Abilities.SpecialAbility.CopyRecent(got, ref cursor);
#line default
        }
    }
}

namespace DocSnippets.docs_services_special_ability_3
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 58 "docs/kiln/services/special-ability.md"
// focus just crossed what a special costs with this mod: play the game's own "ready" glow and sound
if (Abilities.SpecialAbility.Available)
    Abilities.SpecialAbility.FireLocal();
#line default
        }
    }
}
