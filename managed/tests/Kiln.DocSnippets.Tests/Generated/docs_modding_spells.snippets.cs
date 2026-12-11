// Made by tools/docs-site/snippets.py from docs/kiln/modding/spells.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_modding_spells_1
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 53 "docs/kiln/modding/spells.md"
var ember = Spells.Define("ember", new SpellBlock
{
    Name = "Ember", Level = 10,
    Cast = new CastBlock { ManaCost = 12, Animation = CastAnimation.Lob, ChargeSeconds = 1.5 },
    Delivery = new ProjectileBlock
    {
        Look = ProjectileLook.Fireball, Gravity = 0.5f,
        OnImpact = [new EffectBlock { Area = new AreaBlock { Radius = 3, Effects = [new EffectBlock { Damage = Damage.Fire(30) }] } }],
    },
    Perks = ["Perk_Mana_Cost_Mod_5"],
    Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.MagicDamage] = 0.05 },
    Recipe = new RecipeBlock { Makes = 20, Needs = { ["Material_T1_Twigs"] = 2 } },
    Eternal = new EternalSpell { Level = 45, ManaCost = 20 },  // the starter eternal's five perks, legendary
});
// ember.Id: the spell's item id; ember.Eternal.Id: its twin's (ember.Eternal.RegistryId is "<mod>:ember-eternal")
#line default
        }
    }
}
