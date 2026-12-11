// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37): the spell builder and the items registry's spell links in a running server. A lab bot joins (this
// mod calls LabBots.Join), and the mod prints "spells-test: PASS|FAIL|INFO ..." and "spells-test: done":
//  - the block spell "zap" (released at 0.1 s, before the staff cast's keep-alive gate, so an item use plays its cast to the
//    release) and its eternal twin as game data: the twin's stack of one, its rarity, its item of its own, the spell's projectile;
//  - "lance", like the game's Ice Bolt with its own delivery: the game spell's cast kept, the block's charge time;
//  - the registry-built spell (content/registry.json): items.placedTemplate, ability and debuff read back as written;
//  - casts: the bot uses each spell (Abilities.UseItem: the item's own sequence with it as the used item): zap launches its
//    projectile, which hits a Vukah in front of the bot for the spell; the eternal twin does the same and is not used up; the
//    cloned item launches the cloned projectile its placedTemplate names and its hit applies its debuff;
//  - the eternal twin's item: its perk slots, an affix added to it, a rarity step on it.
using System.Diagnostics;
using System.Numerics;
using System.Text.Json.Nodes;
using Kiln;
using Kiln.Registry;

namespace SpellsTest;

public sealed class SpellsTestMod : Mod
{
    private const string Poisoned = "game:buff_5f425faf";
    private const uint PoisonedId = 0x5f425faf;
    private int _pass, _fail;
    private readonly List<string> _templates = [];
    private readonly List<(EntityId Target, int Amount, ItemId Item)> _hits = [];

    public override void OnLoad()
    {
        Events.On<ImpactStartedEvent>(e =>
        {
            lock (_templates) _templates.Add(e.TemplateName ?? "?");
        });
        Events.On<EntityDamagedEvent>(e =>
        {
            var item = default(ItemId);
            try { item = Abilities.CauseOf(e).Item; } catch (Exception) { }
            lock (_hits) _hits.Add((e.Target, e.Amount, item));
        });
        _ = Run();
    }

    private void Info(string s) => Log.Info("spells-test: INFO " + s);
    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"spells-test: {(ok ? "PASS" : "FAIL")} {what}");
        return ok;
    }
    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }
    private static string? Value(GameDataEntry? e, string path) => e?.GetJson(path)?["value"]?.ToJsonString();

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            await Steps(50);
            Data();
            await Casts();
        }
        catch (Exception e) { Check(false, "threw: " + e); }
        finally { Log.Info($"spells-test: done pass={_pass} fail={_fail}"); }
    }

    // ---- what the builder and the registry made, as the game holds it --------------------------------------------------

    private void Data()
    {
        var zap = Blocks.Find("zap") as SpellHandle;
        Check(zap?.Eternal != null, $"zap is a spell with its eternal twin: {zap?.Eternal}");
        if (zap?.Eternal == null) return;
        var plain = Content.ItemData.Get(zap.GameName);
        var twin = Content.ItemData.Get(zap.Eternal.GameName);
        Check(plain != null && twin != null, $"both items are game data: {plain?.Name}, {twin?.Name}");
        Check(Value(twin, "maxStackSize") == "1" && Value(plain, "maxStackSize") == "10", $"the twin's stack is one, the spell's ten: {Value(twin, "maxStackSize")}, {Value(plain, "maxStackSize")}");
        Check(Value(twin, "itemLevelRange.minLevel") == "45" && Value(twin, "itemLevelRange.maxLevel") == "45", $"the twin's one level: {Value(twin, "itemLevelRange.minLevel")}..{Value(twin, "itemLevelRange.maxLevel")}");
        Check(Value(twin, "rarity")?.Contains("Common", StringComparison.OrdinalIgnoreCase) == true, $"the twin's rarity: {Value(twin, "rarity")}");
        Check(Value(twin, "flags")?.Contains("HasPIDE", StringComparison.Ordinal) == true, $"the twin has an item of its own (HasPIDE): {Value(twin, "flags")}");
        Check(Value(twin, "equipment.placedEntity") is { } tp && tp == Value(plain, "equipment.placedEntity"), $"the twin launches the spell's projectile: {Value(twin, "equipment.placedEntity")}");
        Check(Value(twin, "sequences[0].sequence") is { } ts && ts == Value(plain, "sequences[0].sequence"), $"and casts its cast: {Value(twin, "sequences[0].sequence")}");
        Check(Value(twin, "perkReferences[0]") is { } p0 && !p0.Contains("00000000-0000", StringComparison.Ordinal), $"the twin's first enhancement: {p0Of(twin)}");
        Info($"twin perks: {string.Join(", ", Enumerable.Range(0, 5).Select(i => Value(twin, $"perkReferences[{i}]")))}; mana {Value(twin, "impactValues.ManaCost")}");

        var lance = Content.ItemData.Get("spells-test.lance");
        var ice = Content.ItemData.Get("Ammo_T1_Spell_Ice_Bolt_lvl5");
        Check(lance != null && Value(lance, "sequences[0].sequence") == Value(ice, "sequences[0].sequence") && Value(lance, "equipment.placedEntity") == Value(ice, "equipment.placedEntity"),
            $"lance keeps the Ice Bolt's cast and projectile: {Value(lance, "sequences[0].sequence")}, {Value(lance, "equipment.placedEntity")}");
        Check(Value(lance, "impactValues.0x579b2657") is { } ct && Math.Abs(double.Parse(ct, System.Globalization.CultureInfo.InvariantCulture) - 0.7) < 1e-4, $"and takes the block's charge time: {Value(lance, "impactValues.0x579b2657")}");

        string? placed = null, ability = null, debuff = null;
        Registries.Read(view =>
        {
            var it = view.Items["spells-test:clone"];
            placed = it.PlacedTemplate?.ToString();
            ability = it.Ability?.ToString();
            debuff = it.Debuff?.ToString();
        });
        Check(placed == "spells-test:bolt", $"items.placedTemplate of the clone reads the cloned projectile: {placed}");
        Check(ability == "spells-test:quick-cast", $"items.ability of the clone reads the cloned cast: {ability}");
        Check(debuff == Poisoned, $"items.debuff of the clone reads Poisoned: {debuff}");
    }

    private static string? p0Of(GameDataEntry? e) => Value(e, "perkReferences[0]");

    // ---- casts by a lab bot ---------------------------------------------------------------------------------------------

    private async Task Casts()
    {
        // a bot that joins while the world still settles can fail its loading: wait, and join again if it does
        await Steps(25 * 60);
        var sw = Stopwatch.StartNew();
        LabBotInfo? info = null;
        var id = 0;
        for (var attempt = 0; attempt < 3 && info is not { InGame: true }; attempt++)
        {
            if (id != 0) try { LabBots.Leave(id, drop: true); } catch (ArgumentException) { }  // a failed bot is gone already
            id = LabBots.Join("Spell Bot " + attempt);
            var start = sw.Elapsed.TotalSeconds;
            while (sw.Elapsed.TotalSeconds - start < 120 && (info = LabBots.Info(id)) is not ({ InGame: true } or { Ended: true })) await Steps(10);
            Info($"bot join {attempt}: {info}");
        }
        if (!Check(info is { InGame: true }, $"the lab bot is in game: {info}")) return;
        LabBots.SetReady(id);
        var bot = info!.Entity;
        WorldPosition? at = null;
        while (sw.Elapsed.TotalSeconds < 300 && (at = World.Position(bot)) == null) await Steps(10);
        if (!Check(at != null, $"the bot has a place: {at}")) return;
        var p = at!.Value;
        var vukah = await Spawn.Entity("Enemy_Vukah_Melee", new WorldPosition(p.X, p.Y, p.Z + 7), 180);
        await Steps(25);
        LabBots.SetCamera(id, new WorldPosition(p.X, p.Y + 1.7, p.Z), Quaternion.CreateFromYawPitchRoll(0, 0.1f, 0));

        var zap = (SpellHandle)Blocks.Find("zap")!;
        var (r1, before1, after1, t1, h1) = await Cast(id, bot, new ItemId(zap.Id), 3, vukah);
        Check(r1 == ItemUseResult.Started, $"zap is used: {r1}");
        Check(t1.Any(t => t.Contains("zap.projectile", StringComparison.Ordinal)), $"zap's cast launches its projectile: {string.Join(", ", t1)}");
        Check(h1.Any(h => h.Target == vukah && h.Item.Value == zap.Id && h.Amount > 0), $"and it hits the Vukah for the spell: {string.Join(", ", h1.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
        Info($"zap charges {before1} -> {after1} (an item use passes the spell as the used item, not as the cost item: its consume may not take one)");

        var eternal = new ItemId(zap.Eternal!.Id);
        var give = await Items.Give(bot, eternal, 1);
        var instance = give.Changes.FirstOrDefault(c => !c.Ref.IsNone).Ref;
        var (r2, before2, after2, t2, h2) = await Cast(id, bot, eternal, 0, vukah);
        Check(r2 == ItemUseResult.Started, $"the eternal twin is used: {r2}");
        Check(t2.Any(t => t.Contains("zap.projectile", StringComparison.Ordinal)) && h2.Any(h => h.Target == vukah && h.Item == eternal && h.Amount > 0),
            $"it launches the spell's projectile and hits for the twin: {string.Join(", ", t2)}; {string.Join(", ", h2.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
        Check(before2 == 1 && after2 == 1, $"and it is not used up: {before2} -> {after2}");

        // the twin's item of its own: perks, an affix, a rarity step
        if (Check(!instance.IsNone, $"the twin given has an item of its own: {instance}"))
        {
            var gear = Items.GearOf(instance);
            Check(gear != null && gear.Perks.Count >= 1, $"its perk slots: {gear?.Rarity}, {gear?.Perks.Count} slots ({string.Join(", ", gear?.Perks.Select(s => s.ToString()) ?? [])})");
            var affix = Affixes.Add(instance, "spell-wit");
            Check(affix.Ok, $"an affix is added to it: {affix.Reason} {string.Join(", ", Affixes.Of(instance).Select(a => a.ToString()))}");
            var rule = new RarityUpgradeRule { Max = ItemRarity.Uncommon, Steps = new Dictionary<ItemRarity, UpgradeStep> { [ItemRarity.Common] = new UpgradeStep { Chance = 1 } } };
            var up = await Items.UpgradeRarity(bot, instance, rule, new UpgradeOptions { Free = true });
            Check(up.Ok && Items.RarityOf(instance) == ItemRarity.Uncommon, $"and a rarity step: {up.Ok} {up.Message}, now {Items.RarityOf(instance)}");
        }

        var clone = Items.Lookup("spells-test.clone");  // a registry add's game item: its id with '.' for ':' (kiln.content native_name)
        if (Check(clone != null, $"the registry's cloned spell is an item: {clone?.Id}"))
        {
            var (r3, _, _, t3, h3) = await Cast(id, bot, clone!.Id, 3, vukah);
            Check(r3 == ItemUseResult.Started, $"the clone is used: {r3}");
            Check(t3.Any(t => t.Contains("Fireball", StringComparison.OrdinalIgnoreCase) || t.Contains("spells-test", StringComparison.Ordinal)) &&
                  !t3.Contains("Projectile_Player_Staff_IceBolt_1"),
                $"its cast (the cloned one) launches the cloned projectile its placedTemplate names, not the Ice Bolt's: {string.Join(", ", t3)}");
            Check(h3.Any(h => h.Target == vukah && h.Amount > 0), $"which hits the Vukah: {string.Join(", ", h3.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
            var buffs = Abilities.BuffsOf(vukah);
            Check(buffs.Any(b => b.Id == PoisonedId), $"and its hit applies the item's debuff (Poisoned): {string.Join(", ", buffs.Select(b => $"{b.Id:x8} {b.DisplayName}"))}");
        }
        Spawn.Destroy(vukah);
        LabBots.Leave(id);
    }

    /// <summary>Gives the bot <paramref name="give"/> of the item (none: it has it), uses it once (waiting while the game answers
    /// NotReady or Busy: the first spawn's intro), and gathers the impacts that started and the hits for 3 s.</summary>
    private async Task<(ItemUseResult Result, int Before, int After, List<string> Templates, List<(EntityId Target, int Amount, ItemId Item)> Hits)> Cast(
        int bot, EntityId player, ItemId item, int give, EntityId target)
    {
        if (give > 0) await Items.Give(player, item, give);
        await Steps(5);
        var slot = Items.Read(player)?.Slots.FirstOrDefault(s => s.Item == item);
        var before = Items.Read(player)?.Count(item) ?? -1;
        if (slot == null) return (ItemUseResult.EmptySlot, before, before, [], []);
        lock (_templates) _templates.Clear();
        lock (_hits) _hits.Clear();
        var result = ItemUseResult.NotReady;
        var sw = Stopwatch.StartNew();
        while (sw.Elapsed.TotalSeconds < 40)
        {
            result = Abilities.UseItem(player, slot.Slot);
            if (result is not (ItemUseResult.NotReady or ItemUseResult.Busy)) break;
            await Steps(10);
        }
        await Steps(75);
        var after = Items.Read(player)?.Count(item) ?? -1;
        List<string> templates;
        lock (_templates) templates = [.. _templates.Distinct()];
        List<(EntityId, int, ItemId)> hits;
        lock (_hits) hits = [.. _hits];
        Info($"cast {item}: {result}, {before} -> {after}; impacts {string.Join(", ", templates)}; hits {hits.Count}");
        return (result, before, after, templates, hits);
    }
}
