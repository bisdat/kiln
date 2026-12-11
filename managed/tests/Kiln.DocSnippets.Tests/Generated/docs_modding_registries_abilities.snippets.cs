// Made by tools/docs-site/snippets.py from docs/kiln/modding/registries/abilities.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_modding_registries_abilities_1
{
    [RegistryEntryPoints(RegistryEntryPoint.GameStart | RegistryEntryPoint.WorldLoad)]
    public sealed partial class Snippet : Mod
    {
        public override void OnRegistry(RegistryContext context)
        {
            if (!Kiln.Registry.Registries.Available) return;
#line 209 "docs/kiln/modding/registries/abilities.md"
Kiln.Registry.Registries.For(context).Alter(stage =>
{
    var cast = stage.Abilities["game:attack_player_staff_fixedanim_fireball_fast"];
    cast.Timing.Release = TimeSpan.FromSeconds(0.45);      // the projectile leaves earlier...
    cast.Timing.Cost = TimeSpan.FromSeconds(0.45);         // ...and the mana is paid at the same moment
    if (cast.Releases.Count > 1)                         // an ability with a second release
        cast.Releases[1].Time = TimeSpan.FromSeconds(0.8);

    var updraft = stage.Abilities["game:movement_tool_hangglider_updraft_skill"];
    if (updraft.Impulses.Count > 0)
    {
        updraft.Impulses[0].Upright.Y = 30.0;             // a stronger upward push, in metres
        updraft.Impulses[0].Duration = TimeSpan.FromSeconds(2.25);
    }
    if (updraft.Costs.Count > 0)
        updraft.Costs[0].Ignore = Kiln.Registry.RegistryAbilityCostKinds.Mana;

    var shot = stage.Abilities["game:attack_player_ranged_bow_shoot"];  // the arrow's shot: every bow, every player
    if (shot.Releases.Count > 3)
    {
        shot.Releases[3].Chance = 1.0;     // the first extra regular arrow always flies...
        shot.Releases[3].Skill = null;     // ...with or without Multi Shot...
        shot.Releases[3].Consume = false;  // ...and uses no arrow up
    }
});
#line default
        }
    }
}
