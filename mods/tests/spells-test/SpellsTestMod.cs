// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37): the spell builder and the items registry's spell links in a running server. A lab bot joins (this
// mod calls LabBots.Join), and the mod prints "spells-test: PASS|FAIL|INFO ..." and "spells-test: done":
//  - the block spell "zap" (released at 0.1 s, before the staff cast's keep-alive gate, so an item use plays its cast to the
//    release) and its eternal twin as game data: the twin's stack of one, its rarity, its item of its own, the spell's projectile;
//  - "lance", like the game's Ice Bolt with its own delivery: the game spell's cast kept, the block's charge time;
//  - the registry-built spell (content/registry.json): items.placedTemplate, ability and debuff read back as written;
//  - casts: the bot uses each spell. Abilities.UseItem refuses a spell (ammunition: NotConsumable), and a bot has no held input to
//    charge a staff (attr-custom's review), so the lab starts the spell's own cast sequence through the same native item use with the
//    spell as the used item and the cost item (Kiln.Abilities' internal UseResolved, by reflection: lab only), falling back to
//    PlayerStates.Diagnostics.LabUseItem (KILN_PLAYERSTATE_LAB=1, no cost item): the game's cast, spawn, hit and consume, without
//    the staff's state machine. zap launches its projectile, which hits a training doll in front of the bot; the eternal twin does
//    the same at its own level; the cloned item launches the cloned projectile its placedTemplate names, and its hit applies its
//    debuff to a Vukah; a cloned Fireball (ember) applies Burning for the item's debuffDuration (debuff-perkhits, 32.37). A charge is not taken this way (the consume takes the staff's ammunition, which a lab use has none of), so
//    the twin's "never used up" is reported, not proven;
//  - the eternal twin's item: its perk slots, an affix added to it, a rarity step on it;
//  - eternal overrides: "burst" (a zone at the hand, 3 m) and its twin (damage x1.5, radius x2, an onCast mark): the twin places a
//    delivery of its own, hits a near target harder, reaches a far one the spell does not, marks its caster; the spell is unchanged after;
//    "fan" (a volley of 3) and its twin fire 3 each, "fan5"'s twin its own count of 5; "surge" (3 charges) takes its other 2 charges in
//    its delivery and its twin none, and the twin's extra onStart damage does not take the spell's main hit;
//  - "ward"'s Bonus (Health 40): the item names the game's equipment impact (the staff's), and with a staff in hand (the hotbar
//    slot selected through kiln.skills' lab request 5: <kiln>/data/skills/lab-ops) and the spell in the spell slot the game's
//    equipment_impacts runs it for the spell slot (impact slot 10): the bot's max health.
// The mod states clients "kiln", so kiln.net would refuse the bot (it sends no Kiln frame) and hold its Gameplay Ready: the
// mod lets a live bot's machine in, as labbot-test does (NetVanillaClientEvent).
using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using System.Text.Json.Nodes;
using Kiln;
using Kiln.Registry;

namespace SpellsTest;

public sealed class SpellsTestMod : Mod
{
    private const string Poisoned = "game:buff_5f425faf", Burning = "game:buff_25e2886a";
    private const uint PoisonedId = 0x5f425faf, BurningId = 0x25e2886a;
    // keen::ImpactEquippedItems: 0 the held item, 10 the spell (filled only while a staff is the ranged weapon in use)
    private const int HeldImpact = 0, SpellImpact = 10;
    private const string Staff = "Weapon_T1_2H_Staff_01";
    private const string Doll = "Prop_Castle_TargetDummy_TrainingDoll_01";
    private int _pass, _fail;
    private readonly List<string> _templates = [];
    private readonly List<string> _starts = [];
    // each applyDamage of a program: its target, its damage setup's total (the main hit's: the used item's power) and its attack modifier
    private readonly List<(EntityId Target, float Damage, float AttackMod)> _applied = [];
    private readonly List<(EntityId Target, int Amount, ItemId Item)> _hits = [];
    private readonly List<string> _buffCalls = [];
    private List<string> _lastBuffCalls = [];
    // the game's generic explosion program (80a2448f-945c-45f6-8fce-9b09ed61620c): Fireball's blast, which applies DebuffType for DebuffDuration
    private const uint Explosion = 0x7a120ee8;

    /// <summary>The buff on the entity the first time it is seen with its time left within <paramref name="steps"/> steps (read every
    /// 2; a buff just applied can read without a time for a step or two), else the last sighting without one, or null.</summary>
    private async Task<EntityBuff?> FirstSeen(EntityId who, uint buff, int steps)
    {
        EntityBuff? seen = null;
        for (var i = 0; i < steps; i += 2)
        {
            if (Abilities.BuffsOf(who).FirstOrDefault(b => b.Id == buff) is { } b)
            {
                if (b.Remaining != null) return b;
                seen = b;
            }
            await Steps(2);
        }
        return seen;
    }

    public override void OnLoad()
    {
        Events.On<ImpactStartedEvent>(e =>
        {
            var name = e.TemplateName ?? "?";
            lock (_templates) _templates.Add(name);
            lock (_starts) _starts.Add(name);
        });
        Events.On<EntityDamagedEvent>(e =>
        {
            var item = default(ItemId);
            try { item = Abilities.CauseOf(e).Item; } catch (Exception) { }
            lock (_hits) _hits.Add((e.Target, e.Amount, item));
        });
        Events.On<ImpactNativeEvent>(e =>
        {
            if (e is ImpactDamageEvent h) lock (_applied) _applied.Add((h.Target, h.Damage.Total, h.AttackMod));
        });
        Events.On<NetVanillaClientEvent>(LetBotsIn);
        // every applyBuff a program calls (the debuff checks: which buff, on whom, for how long, from which program)
        Events.On<ImpactNativeEvent>(n =>
        {
            if (n is ImpactBuffEvent e)
                lock (_buffCalls) _buffCalls.Add($"{Abilities.IdOf(e.Buff):x8}->{e.Target}/{e.Duration.TotalSeconds:0.##}s@{e.Impact.ProgramId:x8}");
        });
        _ = Run();
    }

    // kiln.net judges a bot a client without Kiln (it sends no Kiln frame) and refuses it where a mod states clients "kiln":
    // a bot has no client a Kiln-only template could crash, so a live bot's machine goes in (labbot-test's BotPeers)
    private void LetBotsIn(NetVanillaClientEvent e)
    {
        if (!e.Kick) return;
        IReadOnlyList<LabBotInfo> bots;
        try { bots = LabBots.All(); }
        catch (KilnUnavailableException) { return; }
        if (!bots.Any(b => !b.Ended && b.Machine == e.Peer.Id)) return;
        e.Kick = false;
        Info($"bot '{e.Peer.Name}' (0x{e.Peer.Id:x}) let in: kiln.net would refuse it as a client without Kiln");
    }

    private static uint EquippedItem(EntityId player, int impact) =>
        World.ReadBytes(player, "Equipment") is { Length: > 0 } e && 8 + impact * 0x48 + 12 <= e.Length ? BitConverter.ToUInt32(e, 8 + impact * 0x48 + 8) : 0;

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
    // the ember is a Fireball (fire damage); the clone an Ice Bolt
    private static bool IsFire(GameDataEntry? e) => Value(e, "damageSetup.distribution.magicalFireDamage") is { } f &&
        double.TryParse(f, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var x) && x > 0;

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

        string? placed = null, ability = null, debuff = null, emberDebuff = null;
        double? emberSeconds = null;
        Registries.Read(view =>
        {
            var it = view.Items["spells-test:clone"];
            placed = it.PlacedTemplate?.ToString();
            ability = it.Ability?.ToString();
            debuff = it.Debuff?.ToString();
            var ember = view.Items["spells-test:ember"];
            emberDebuff = ember.Debuff?.ToString();
            emberSeconds = ember.DebuffDuration.TotalSeconds;
        });
        Check(placed == "spells-test:bolt", $"items.placedTemplate of the clone reads the cloned projectile: {placed}");
        Check(ability == "spells-test:quick-cast", $"items.ability of the clone reads the cloned cast: {ability}");
        Check(debuff == Poisoned, $"items.debuff of the clone reads Poisoned: {debuff}");
        Check(emberDebuff == Burning && emberSeconds is { } es && Math.Abs(es - 7) < 1e-6, $"the ember (a cloned Fireball) reads Burning for 7 s: {emberDebuff}, {emberSeconds}");
        // debuff-perkhits (32.37): the live edit lands in the game's item (the lab's r5/r6 read the model, while the live write was refused
        // as "no entry of buffs in this world": a game buff has no GUID, so Kiln writes 16 bytes whose FNV-1a is its id)
        foreach (var (name, want) in new[] { ("spells-test:clone", PoisonedId), ("spells-test:ember", BurningId) })
        {
            // told, not judged: kiln.gamedata's read of a config the registry added to an item (its own list) is not the game's live list
            var item = Items.Search("Kiln_Registry_items_", 8).Select(i => Content.ItemData.Get(i.Name)).FirstOrDefault(e => e != null && IsFire(e) == (name == "spells-test:ember"));
            var json = item?.GetJson("impactValues.0x5adb2644")?.ToJsonString();
            var text = Value(item, "impactValues.0x5adb2644")?.Trim('"');
            Info($"{name}'s game item, config 0x5adb2644 as kiln.gamedata reads it: {json ?? "none"} (want a reference hashing to 0x{want:x8}: " +
                 $"{(Guid.TryParse(text, out var g) ? $"0x{Abilities.IdOf(g):x8}" : "not read")})");
        }

        // which items name an equipment impact (equipment_impacts spawns it for the item's impact slot: slot 10 for the spell)
        foreach (var n in new[] { "Ammo_T5_Spell_Fog_Beam_Channel_lvl30", "Ammo_T4_Spell_Fog_Meteor_lvl27", "Ammo_T1_Spell_Ice_Bolt_lvl5",
                                  "Ammo_T7_Spell_Fire_Ball_lvl45_Eternal", Staff, "Ring_T2_Ring_of_The_Flame", "spells-test.zap", "spells-test.ward" })
        {
            var e = Content.ItemData.Get(n);
            Info($"{n}: impactEntity {Value(e, "equipment.impactEntity")}, program {Value(e, "equipment.program")}, shroud time {Value(e, "impactValues.0xbc3567e0")}");
        }
        var ward = Content.ItemData.Get("spells-test.ward");
        var staff = Content.ItemData.Get(Staff);
        Check(Value(ward, "equipment.impactEntity") is { } wi && wi == Value(staff, "equipment.impactEntity") && !wi.Contains("00000000-0000", StringComparison.Ordinal),
            $"a spell with a bonus names the game's equipment impact (the staff's): {Value(ward, "equipment.impactEntity")}");
        Check(Value(ward, "impactValues.0x9d74c0c0") == "40", $"and carries the bonus config (Health 40): {Value(ward, "impactValues.0x9d74c0c0")}");
        Check(Value(Content.ItemData.Get("spells-test.zap"), "equipment.impactEntity") is null or "\"none\"",
            $"a spell without one names none, as the game's spells: {Value(Content.ItemData.Get("spells-test.zap"), "equipment.impactEntity")}");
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
        // a bot that just became ready plays the game's first-time spawn intro (Player_Spawn_Initial_FirstTime_PodWakeup, 17.7 s,
        // StateFlag Spawning), which a sequence started meanwhile does not survive: wait it out
        var ready = Stopwatch.StartNew();
        while (ready.Elapsed.TotalSeconds < 25) await Steps(10);
        Info($"after the intro: sequence {Abilities.SequenceOf(bot)}");
        // a staff as the ranged weapon, as a player casting a spell has
        if (Items.Lookup(Staff) is { } staffItem) Info($"staff: {(await Items.GiveEquip(bot, staffItem.Id, 1, EquipmentSlot.RangedWeapon)).Status}");
        WorldPosition? at = null;
        while (sw.Elapsed.TotalSeconds < 300 && (at = World.Position(bot)) == null) await Steps(10);
        if (!Check(at != null, $"the bot has a place: {at}")) return;
        var p = at!.Value;
        // a training doll: a target that takes hits and does not hit back (a Vukah's attacks on the bot aborted its casts: run r3)
        var vukah = await Spawn.Entity(Doll, new WorldPosition(p.X, p.Y, p.Z + 6), 0, new SpawnOptions { Tag = "spells-test", Flags = SpawnFlags.Transient });
        await Steps(25);
        var d = World.Position(vukah) ?? new WorldPosition(p.X, p.Y, p.Z + 6);
        var flat = MathF.Sqrt((float)((d.X - p.X) * (d.X - p.X) + (d.Z - p.Z) * (d.Z - p.Z)));
        LabBots.SetCamera(id, new WorldPosition(p.X, p.Y + 1.7, p.Z),
            Quaternion.CreateFromYawPitchRoll(MathF.Atan2((float)(d.X - p.X), (float)(d.Z - p.Z)), MathF.Atan2((float)(p.Y + 1.7 - (d.Y + 1.2)), flat), 0));
        Info($"bot at {p}, doll {vukah} at {d}");

        var zap = (SpellHandle)Blocks.Find("zap")!;
        var (r1, before1, after1, t1, h1) = await Cast(id, bot, new ItemId(zap.Id), 3, vukah);
        Check(r1 == ItemUseResult.Started, $"zap is used: {r1}");
        Check(t1.Any(t => t.Contains("zap.projectile", StringComparison.Ordinal)), $"zap's cast launches its projectile: {string.Join(", ", t1)}");
        Check(h1.Any(h => h.Target == vukah && h.Amount > 0), $"and it hits the doll: {string.Join(", ", h1.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
        Info($"the hit's cause names the spell: {h1.Any(h => h.Item.Value == zap.Id)} (a Kiln delivery's hit is its program's)");
        // the staff passes a spell as its ammunition, which the cast's consume takes from; the lab's use names the spell as the used and
        // the cost item only, so no charge goes (run r4: 3 -> 3 with the cost item set): the twin's "not used up" is not proven here
        Info($"zap's charges after a lab cast: {before1} -> {after1} (the consume takes the staff's ammunition, which a lab use has none of)");

        var eternal = new ItemId(zap.Eternal!.Id);
        var give = await Items.Give(bot, eternal, 1);
        var instance = give.Changes.FirstOrDefault(c => !c.Ref.IsNone).Ref;
        var (r2, before2, after2, t2, h2) = await Cast(id, bot, eternal, 0, vukah);
        Check(r2 == ItemUseResult.Started, $"the eternal twin is used: {r2}");
        Check(t2.Any(t => t.Contains("zap.projectile", StringComparison.Ordinal)) && h2.Any(h => h.Target == vukah && h.Item == eternal && h.Amount > 0),
            $"it launches the spell's projectile and hits for the twin: {string.Join(", ", t2)}; {string.Join(", ", h2.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
        Info($"the twin after a lab cast: {before2} -> {after2} (not a proof: the plain spell kept its charges too)");

        // the twin's item of its own: perks, an affix, a rarity step
        if (Check(!instance.IsNone, $"the twin given has an item of its own: {instance}"))
        {
            var gear = Items.GearOf(instance);
            Check(gear != null && gear.Perks.Count >= 1, $"its perk slots: {gear?.Rarity}, {gear?.Perks.Count} slots ({string.Join(", ", gear?.Perks.Select(s => s.ToString()) ?? [])})");
            var affix = Affixes.Add(instance, "spell-wit");
            Check(affix.Ok, $"an affix is added to it: {affix.Reason} {string.Join(", ", Affixes.Of(instance).Select(a => a.ToString()))}");
            var rule = new RarityUpgradeRule { Max = ItemRarity.Uncommon, Steps = new Dictionary<ItemRarity, UpgradeStep> { [ItemRarity.Uncommon] = new UpgradeStep { Chance = 1 } } };
            var up = await Items.UpgradeRarity(bot, instance, rule, new UpgradeOptions { Free = true });
            Check(up.Ok && Items.RarityOf(instance) == ItemRarity.Uncommon, $"and a rarity step: {up.Ok} {up.Message}, now {Items.RarityOf(instance)}");
        }

        await Overrides(id, bot, p);
        await Surge(id, bot, p);
        await Fans(id, bot, vukah);

        // a registry add's game item is named Kiln_Registry_items_<its GUID> (kiln.content); the lab adds two: the clone (an Ice Bolt) and
        // the ember (a Fireball)
        var clone = Items.Search("Kiln_Registry_items_", 8).FirstOrDefault(i => i.Name.StartsWith("Kiln_Registry_items_", StringComparison.Ordinal) && !IsFire(Content.ItemData.Get(i.Name)));
        if (Check(clone != null, $"the registry's cloned spell is an item: {clone?.Id}"))
        {
            var (r3, _, _, t3, h3) = await Cast(id, bot, clone!.Id, 3, vukah);
            Check(r3 == ItemUseResult.Started, $"the clone is used: {r3}");
            Check(t3.Any(t => t.Contains("Fireball", StringComparison.OrdinalIgnoreCase) || t.Contains("spells-test", StringComparison.Ordinal)) &&
                  !t3.Contains("Projectile_Player_Staff_IceBolt_1"),
                $"its cast (the cloned one) launches the cloned projectile its placedTemplate names, not the Ice Bolt's: {string.Join(", ", t3)}");
            Check(h3.Any(h => h.Target == vukah && h.Amount > 0), $"which hits the doll: {string.Join(", ", h3.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
            // a status needs a creature (a doll holds none): a Vukah where the doll stands, cast at before it closes in (its attacks
            // abort a cast)
            var doll = World.Position(vukah);
            Spawn.Destroy(vukah);
            await Steps(5);
            var creature = await Spawn.Entity("Enemy_Vukah_Melee", doll ?? new WorldPosition(p.X, p.Y, p.Z + 6), 180, new SpawnOptions { Tag = "spells-test", Flags = SpawnFlags.Transient });
            await Steps(3);
            var watchPoison = FirstSeen(creature, PoisonedId, 100);
            var (r4, _, _, _, h4) = await Cast(id, bot, clone.Id, 0, creature);
            var poisoned = await watchPoison;
            Info($"the clone at a Vukah: {r4}; hits {string.Join(", ", h4.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
            Check(_lastBuffCalls.Contains($"{PoisonedId:x8}->{creature}/4s@{Explosion:x8}"),
                $"and the game's explosion (80a2448f) applies the item's debuff (Poisoned) for its debuffDuration (4 s): {string.Join(", ", _lastBuffCalls)}");
            Check(poisoned is { Remaining: { } pl } && pl.TotalSeconds is > 2 and <= 4.05, $"Poisoned is on the creature for the item's 4 s: {poisoned}");
            vukah = creature;
            // the ember: a cloned Fireball whose explosion (the game's 80a2448f) takes the item's Burning and its 7 s over the program's own
            // (none, 12 s). Read about 2.5 s after the cast: 7 s leaves 4..5 s; 12 s would leave about 9.5, Burning's own 3 s under 1
            var ember = Items.Search("Kiln_Registry_items_", 8).FirstOrDefault(i => i.Name.StartsWith("Kiln_Registry_items_", StringComparison.Ordinal) && IsFire(Content.ItemData.Get(i.Name)));
            if (Check(ember != null, $"the registry's ember is an item: {ember?.Id}"))
            {
                var where = World.Position(vukah);
                Spawn.Destroy(vukah);
                await Steps(5);
                var foe = await Spawn.Entity("Enemy_Vukah_Melee", where ?? new WorldPosition(p.X, p.Y, p.Z + 6), 180, new SpawnOptions { Tag = "spells-test", Flags = SpawnFlags.Transient });
                await Steps(3);
                var watchBurn = FirstSeen(foe, BurningId, 100);
                var (r5, _, _, t5, h5) = await Cast(id, bot, ember!.Id, 3, foe);
                var burning = await watchBurn;
                Info($"the ember at a Vukah: {r5}; impacts {string.Join(", ", t5)}; hits {string.Join(", ", h5.Select(h => $"{h.Target}:{h.Amount}:{h.Item}"))}");
                Check(_lastBuffCalls.Contains($"{BurningId:x8}->{foe}/7s@{Explosion:x8}"),
                    $"the ember's hit applies Burning through the game's explosion (80a2448f), for the item's 7 s (items.debuff, items.debuffDuration): {string.Join(", ", _lastBuffCalls)}");
                Check(burning != null, $"Burning is on the Vukah: {burning}");
                Check(burning is { Remaining: { } left } && left.TotalSeconds is > 4 and <= 7.05,
                    $"for the item's 7 s, not the program's 12 s or Burning's own 3 s: {burning?.Remaining}");
                vukah = foe;
            }
        }
        Spawn.Destroy(vukah);
        await Bonus(bot);
        LabBots.Leave(id);
    }

    // ---- eternal overrides ----------------------------------------------------------------------------------------------

    // "burst" and its twin: two invulnerable player characters beside the bot (the zone reaches friends), one within the spell's 3 m, one
    // beyond it and within the twin's 6 m. What a hit deals: each applyDamage's damage (the main hit's is the used item's power) times its
    // attack modifier (the twin's factor on its flat hit)
    private async Task Overrides(int id, EntityId bot, WorldPosition p)
    {
        var burst = (SpellHandle)Blocks.Find("burst")!;
        var mark = Blocks.Find("eternal-mark")!;
        var plain = Content.ItemData.Get(burst.GameName);
        var twinData = Content.ItemData.Get(burst.Eternal!.GameName);
        Check(Value(twinData, "equipment.placedEntity") is { } tp && tp != Value(plain, "equipment.placedEntity"),
            $"burst's twin places a delivery of its own: {Value(twinData, "equipment.placedEntity")} (the spell's {Value(plain, "equipment.placedEntity")})");
        Info($"burst's items: dmgMod {Value(plain, "damageSetup.dmgMod")} (spell), {Value(twinData, "damageSetup.dmgMod")} (twin)");
        async Task<EntityId> Target(double dx)
        {
            var e = await Spawn.Entity("1_Player", new WorldPosition(p.X + dx, p.Y, p.Z), 0, new SpawnOptions { Tag = "spells-test", Flags = SpawnFlags.Transient });
            await Steps(5);
            Combat.SetInvulnerable(e, true);
            return e;
        }
        var near = await Target(1.5);
        var far = await Target(-4.6);
        Combat.SetInvulnerable(bot, true);
        await Steps(20);
        Info($"burst targets: near {near} at {World.Position(near)}, far {far} at {World.Position(far)}; bot at {World.Position(bot)}");
        bool Marked() => Abilities.BuffsOf(bot).Any(b => b.Id == mark.Id || b.DisplayName == "Eternal Mark");
        async Task<(List<string> Templates, List<(EntityId Target, float Damage, float AttackMod)> Hits)> Burst(ItemId item, int give)
        {
            lock (_applied) _applied.Clear();
            var (r, _, _, t, _) = await Cast(id, bot, item, give, near);
            List<(EntityId, float, float)> hits;
            lock (_applied) hits = [.. _applied];
            Info($"burst cast {item}: {r}; {string.Join(", ", hits.Select(h => $"{(h.Item1 == near ? "near" : h.Item1 == far ? "far" : h.Item1 == bot ? "bot" : h.Item1.ToString())}:{h.Item2:0.##}x{h.Item3:0.##}"))}");
            return (t, hits);
        }
        static float Dealt(List<(EntityId Target, float Damage, float AttackMod)> hits, EntityId e) => hits.Where(h => h.Target == e).Sum(h => h.Damage * h.AttackMod);
        static int Count(List<(EntityId Target, float Damage, float AttackMod)> hits, EntityId e) => hits.Count(h => h.Target == e);

        var (t1, h1) = await Burst(new ItemId(burst.Id), 3);
        Check(t1.Any(t => t.EndsWith("spells-test.burst.delivery", StringComparison.Ordinal)), $"burst places its zone: {string.Join(", ", t1)}");
        var baseNear = Dealt(h1, near) / Math.Max(1, Count(h1, near));
        Check(Count(h1, near) > 0 && Count(h1, far) == 0, $"burst (3 m) reaches the near target and not the far one: near {Count(h1, near)} hits, far {Count(h1, far)}");
        Check(!Marked(), "the spell's cast puts no mark on its caster");

        var twin = new ItemId(burst.Eternal.Id);
        await Items.Give(bot, twin, 1);
        var (t2, h2) = await Burst(twin, 0);
        Check(t2.Any(t => t.EndsWith("spells-test.burst-eternal.delivery", StringComparison.Ordinal)) && !t2.Any(t => t.EndsWith("spells-test.burst.delivery", StringComparison.Ordinal)),
            $"the twin places its own zone, not the spell's: {string.Join(", ", t2)}");
        var twinNear = Dealt(h2, near) / Math.Max(1, Count(h2, near));
        Check(twinNear > baseNear * 1.3, $"the twin (damage x1.5) hits the near target harder: {twinNear:0.##} a hit against {baseNear:0.##} (x{(baseNear > 0 ? twinNear / baseNear : 0):0.00})");
        Check(Count(h2, far) > 0, $"and wider (radius x2): it reaches the far target: {Count(h2, far)} hits");
        Check(Marked(), $"its extra onCast marks its caster: {string.Join(", ", Abilities.BuffsOf(bot).Select(b => $"{b.Id:x8} {b.DisplayName}"))}");

        var (t3, h3) = await Burst(new ItemId(burst.Id), 0);
        var again = Dealt(h3, near) / Math.Max(1, Count(h3, near));
        Check(t3.Any(t => t.EndsWith("spells-test.burst.delivery", StringComparison.Ordinal)) && Count(h3, near) > 0 && Math.Abs(again - baseNear) < 0.01 && Count(h3, far) == 0,
            $"the spell is unchanged after its twin: {again:0.##} a hit (first cast {baseNear:0.##}), far {Count(h3, far)}");
        Combat.SetInvulnerable(bot, false);
        Spawn.Destroy(near);
        Spawn.Destroy(far);
    }

    // "surge" (3 charges, its main hit in its effects) and its twin (damage x2, an extra onStart damage before the main hit): the spell's
    // delivery takes its other 2 charges of the spell's stack; the twin's takes none, and its main hit is the spell's
    private async Task Surge(int id, EntityId bot, WorldPosition p)
    {
        var surge = (SpellHandle)Blocks.Find("surge")!;
        var near = await Spawn.Entity("1_Player", new WorldPosition(p.X + 1.5, p.Y, p.Z), 0, new SpawnOptions { Tag = "spells-test", Flags = SpawnFlags.Transient });
        await Steps(5);
        Combat.SetInvulnerable(near, true);
        Combat.SetInvulnerable(bot, true);
        await Steps(20);
        var spell = new ItemId(surge.Id);
        lock (_applied) _applied.Clear();
        var (r1, before1, after1, _, _) = await Cast(id, bot, spell, 5, near);
        Check(r1 == ItemUseResult.Started && after1 == before1 - 2, $"surge's cast takes its other 2 charges in its delivery: {before1} -> {after1}");
        var twin = new ItemId(surge.Eternal!.Id);
        await Items.Give(bot, twin, 1);
        lock (_applied) _applied.Clear();
        var stack = Items.Read(bot)?.Count(spell) ?? -1;
        var (r2, _, _, t2, _) = await Cast(id, bot, twin, 0, near);
        var left = Items.Read(bot)?.Count(spell) ?? -1;
        List<(EntityId Target, float Damage, float AttackMod)> hits;
        lock (_applied) hits = [.. _applied.Where(h => h.Target == near)];
        Info($"surge's twin: {r2}; {string.Join(", ", t2)}; near {string.Join(", ", hits.Select(h => $"{h.Damage:0.##}x{h.AttackMod:0.##}"))}");
        Check(r2 == ItemUseResult.Started && stack > 0 && left == stack, $"its twin takes none of the spell's charges: the spell's stack {stack} -> {left}");
        // the main hit: the twin item's power (the spell's 30 x2) at attack modifier 1; the extra onStart: its 7 at the factor 2
        Check(hits.Any(h => Math.Abs(h.Damage - 60) < 1.5 && Math.Abs(h.AttackMod - 1) < 0.01) && hits.Any(h => Math.Abs(h.Damage - 7) < 0.01 && Math.Abs(h.AttackMod - 2) < 0.01),
            $"its main hit is the spell's (60x1), the extra onStart is its own 7 (7x2): {string.Join(", ", hits.Select(h => $"{h.Damage:0.##}x{h.AttackMod:0.##}"))}");
        Combat.SetInvulnerable(bot, false);
        Spawn.Destroy(near);
    }

    // "fan" (3) and its twin (the spell's 3), "fan5"'s twin (its own 5): projectiles started per cast
    private async Task Fans(int id, EntityId bot, EntityId target)
    {
        foreach (var (name, twinProjectile, twinCount) in new[] { ("fan", "spells-test.fan.projectile", 3), ("fan5", "spells-test.fan5-eternal.projectile", 5) })
        {
            var fan = (SpellHandle)Blocks.Find(name)!;
            int Started(string template)
            {
                lock (_starts) return _starts.Count(t => t == template);
            }
            lock (_starts) _starts.Clear();
            var (r1, _, _, _, _) = await Cast(id, bot, new ItemId(fan.Id), 3, target);
            var spellShots = Started($"spells-test.{name}.projectile");
            var twin = new ItemId(fan.Eternal!.Id);
            await Items.Give(bot, twin, 1);
            lock (_starts) _starts.Clear();
            var (r2, _, _, _, _) = await Cast(id, bot, twin, 0, target);
            var twinShots = Started(twinProjectile);
            // ImpactStartedEvent reads the template's name a step after the start: a projectile gone by then (one of a wide volley
            // that hits at once) has none ("?"). Only the twin's cast runs in this window, so an unnamed start is one of its own
            var unnamed = Started("?");
            Check(r1 == ItemUseResult.Started && spellShots == 3, $"{name} fires its volley of 3: {spellShots}");
            Check(r2 == ItemUseResult.Started && (twinShots == twinCount || (twinShots < twinCount && twinShots + unnamed == twinCount)),
                $"{name}'s twin fires {twinCount}: {twinShots} {twinProjectile}{(unnamed > 0 ? $" and {unnamed} gone before its name was read" : "")}");
        }
    }

    // "ward"'s Bonus: a staff as the ranged weapon and the spell in the spell slot, then the game's own equipment_impacts
    private async Task Bonus(EntityId bot)
    {
        var ward = Blocks.Find("ward")!;
        var before = Combat.GetHealth(bot)?.Max;
        var heldBefore = EquippedItem(bot, HeldImpact);
        var s2 = await Items.GiveEquip(bot, new ItemId(ward.Id), 5, EquipmentSlot.Spell);
        // the staff in hand: a hotbar slot holding it, selected (kiln.skills' lab request 5)
        var labOps = Path.GetFullPath(Path.Combine(Context.DataDirectory, "..", "skills", "lab-ops"));
        Directory.CreateDirectory(Path.GetDirectoryName(labOps)!);
        File.WriteAllText(labOps, "");
        // a hotbar place (a Generic slot below 8), not the equipment's ranged weapon slot the casts gave it
        var staffId = Items.Lookup(Staff)?.Id.Value;
        InventorySlot? Hotbar() => Items.Read(bot)?.Slots.FirstOrDefault(x => !x.IsEmpty && x.Item.Value == staffId && x.Category == InventoryCategory.Generic && x.Slot.Index < 8);
        if (Hotbar() is null) Info($"give a staff for the hotbar: {await Items.Give(bot, Staff, 1)}");
        await Steps(12);
        var staffSlot = Hotbar();
        var selected = staffSlot != null && GameTree.GameRequest(bot, 5, (uint)staffSlot.Slot.Index);
        Info($"staff in hotbar slot {staffSlot?.Slot}: selected {selected}");
        await Steps(60);
        var held = EquippedItem(bot, HeldImpact);
        var spell = EquippedItem(bot, SpellImpact);
        var after = Combat.GetHealth(bot)?.Max;
        Info($"bonus: ward {s2.Status} {s2.Slot}; impact slots held 0x{heldBefore:x8} -> 0x{held:x8}, spell 0x{spell:x8} (ward 0x{ward.Id:x8}); max health {before} -> {after}");
        if (spell != ward.Id)
        {
            // equipment_impacts fills the spell slot only while a staff is the weapon in use: a bot that never draws it has none
            Info($"bonus: NOT LAB-PROVABLE with this bot: the game's spell impact slot holds 0x{spell:x8}, not the ward (the staff is not the weapon in use)");
            return;
        }
        Check(after >= before + 40, $"ward's Health 40 reaches the player through the game's equipment program in the spell slot: max health {before} -> {after}");
        // the staff put away (hotbar slot 7, empty or not the staff): the spell slot empties and the bonus goes
        GameTree.GameRequest(bot, 5, (uint)(staffSlot!.Slot.Index == 7 ? 6 : 7));
        await Steps(60);
        Check(Combat.GetHealth(bot)?.Max == before && EquippedItem(bot, SpellImpact) != ward.Id,
            $"and leaves with the staff: spell slot 0x{EquippedItem(bot, SpellImpact):x8}, max health {Combat.GetHealth(bot)?.Max}");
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
        lock (_buffCalls) _buffCalls.Clear();
        var result = ItemUseResult.NotReady;
        var how = "UseItem";
        var sw = Stopwatch.StartNew();
        while (sw.Elapsed.TotalSeconds < 40)
        {
            result = Abilities.UseItem(player, slot.Slot);
            if (result is not (ItemUseResult.NotReady or ItemUseResult.Busy)) break;
            await Steps(10);
        }
        // a spell is ammunition: the staff casts it. The lab plays the spell's own cast sequence with the spell as the used item, and as
        // the cost item where it can (the native item use Abilities.UseItem makes, by reflection), so its consume takes from the slot
        if (result == ItemUseResult.NotConsumable &&
            Value(Content.ItemData.Get(item.Value), "sequences[0].sequence") is { } seqText && Guid.TryParse(seqText.Trim('"'), out var seq))
        {
            try
            {
                var use = typeof(Abilities).GetMethod("UseResolved", BindingFlags.NonPublic | BindingFlags.Static)!;
                var table = typeof(Abilities).GetMethod("ItemUseTable", BindingFlags.NonPublic | BindingFlags.Static)!.Invoke(null, ["spells-test"]);
                var tries = Stopwatch.StartNew();
                do
                {
                    result = (ItemUseResult)use.Invoke(null, [table, player, slot.Slot, item, seq, true, true])!;
                    if (result is not (ItemUseResult.NotReady or ItemUseResult.Busy)) break;
                    await Steps(10);
                } while (tries.Elapsed.TotalSeconds < 40);
                how = "item use with the spell as cost item";
            }
            catch (Exception e)
            {
                how = $"reflection failed ({e.GetBaseException().Message}); ";
                how += PlayerStates.Diagnostics.LabUseItem(player, Abilities.IdOf(seq), PlayerStateId.ActionPrimary, slot.Slot.Value, item.Value)
                    ? "LabUseItem" : "LabUseItem refused (KILN_PLAYERSTATE_LAB off?)";
                result = how.EndsWith("LabUseItem", StringComparison.Ordinal) ? ItemUseResult.Started : result;
            }
            await Steps(2);
            how += $", sequence 0x{Abilities.IdOf(seq):x8} -> actor {Abilities.SequenceOf(player)}";
        }
        await Steps(75);
        var after = Items.Read(player)?.Count(item) ?? -1;
        List<string> templates;
        lock (_templates) templates = [.. _templates.Distinct()];
        List<(EntityId, int, ItemId)> hits;
        lock (_hits) hits = [.. _hits];
        List<string> buffCalls;
        lock (_buffCalls) buffCalls = [.. _buffCalls.Distinct()];
        _lastBuffCalls = buffCalls;
        Info($"cast {item} ({how}): {result}, {before} -> {after}; impacts {string.Join(", ", templates)}; hits {hits.Count}; applyBuff {string.Join(", ", buffCalls.Take(12))}");
        return (result, before, after, templates, hits);
    }
}
