// SPDX-License-Identifier: MIT
// Lab only (lane modattr-equip). Inert without kiln/data/modattr-equip-test/enable. The command `me <part>`, typed by a lab bot
// (tools/labbot, never a game client), checks modattr-equip-edits' and modattr-equip-more's mod attribute bonuses with the bot
// as the player:
//   me data     the table: the game's sword Focus 5 (two mods' adds: 3 + 2), the greataxe 10, the shield 1, the chest Echo 10% and
//               Focus Base 2, the focus blade (a gear block) 4
//   me hand     Focus with the hand empty, the game's sword in hand (5), put away (0), the focus blade (4), swap spam, empty again
//   me shield   the shield worn and the sword in hand (5 + 1); the greataxe (two-handed) in hand: the game leaves the shield out (10)
//   me armor    the chest worn: Echo 10% and Focus Base 2 (with the sword: 2 + 5 = 7); taken off: 0
//   me cycles   100 rounds of wearing and taking off the chest and swapping the hand: every value exactly as before
//   me ammo     (review) modattr-equip-pack's data pack names the bonuses by key: the game's bow 1, flint arrows 20, staff 2, fire bolt
//               spell 30 and Echo 30%. The arrows and the spell in their slots count only while the weapon in hand takes them (the bow:
//               21; the staff: 32; the sword or an empty hand: none of them), though the game runs no impact entity for them
//   me unload   the chest worn and the sword in hand (Focus 7, Echo 10%); modattr-equip-more unloads (Focus 5), then modattr-equip-edits
//               (its registry edits and its gear block's bonus gone: Focus 0, Echo 0, the items' tables empty)
// Every part ends with "modattr-equip: <part> done: N PASS, M FAIL".
using System.Globalization;
using Kiln;

namespace ModAttrEquipTest;

public sealed class ModAttrEquipTestMod : Mod
{
    private const string Edits = "modattr-equip-edits", More = "modattr-equip-more";
    private const string Sword = "Weapon_T1_1H_Sword_01", Axe = "Weapon_T1_2H_GreatAxe_01", Shield = "Shield_T1_DPS", Chest = "Armor_T2_Warrior_Tank_Chest";
    private const string Bow = "Weapon_T1_2H_Bow_01", Arrows = "Ammo_T1_Arrow_Flint_lvl5", Staff = "Weapon_T1_2H_Staff_01", Spell = "Ammo_T1_Spell_Fire_Bolt_lvl5";

    private int _pass, _fail;
    private bool _running;
    private IDisposable? _cmd;

    private bool Enabled => File.Exists(Path.Combine(Context.DataDirectory, "enable"));

    public override void OnLoad()
    {
        if (!Enabled) { Info("inert (data/modattr-equip-test/enable)"); return; }
        _cmd = Commands.Register("me", Run, CommandPermission.Admin, usage: "data|hand|shield|armor|cycles|ammo|unload", description: "modattr-equip (lab)");
        Info("loaded");
    }

    public override void OnUnload() => _cmd?.Dispose();

    private void Info(string s) => Log.Info("modattr-equip: INFO " + s);
    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"modattr-equip: {(ok ? "PASS" : "FAIL")} {what}");
        return ok;
    }

    private void Run(CommandContext c)
    {
        if (!Enabled) { c.Reply("inert"); return; }
        var part = c.Args.FirstOrDefault() ?? "";
        if (_running) { c.Reply("running"); return; }
        _running = true;
        _ = Part(part, c.Source.Player);
        c.Reply("started " + part);
    }

    private async Task Part(string part, EntityId bot)
    {
        _pass = _fail = 0;
        try
        {
            switch (part)
            {
                case "data": Data(); break;
                case "hand": await Hand(bot); break;
                case "shield": await ShieldPart(bot); break;
                case "armor": await Armor(bot); break;
                case "cycles": await Cycles(bot); break;
                case "ammo": await Ammo(bot); break;
                case "unload": await Unload(bot); break;
                default: Info($"unknown part {part}"); break;
            }
        }
        catch (Exception e) { Check(false, $"{part}: {e}"); }
        finally
        {
            Log.Info($"modattr-equip: {part} done: {_pass} PASS, {_fail} FAIL");
            _running = false;
        }
    }

    private async Task Steps(int n) { for (var i = 0; i < n; i++) await Context.Scheduler.NextTick(); }

    private static ModAttribute Focus => Attributes.FindMod($"{Edits}:focus") ?? throw new InvalidOperationException("no focus attribute");
    private static ModAttribute Echo => Attributes.FindMod($"{Edits}:echo") ?? throw new InvalidOperationException("no echo attribute");
    private static ItemId Id(string name) => Items.Lookup(name)?.Id ?? throw new InvalidOperationException($"{name}: no such item");
    private static string Blade => Blocks.Find("focus-blade", Edits)!.GameName;
    private static double BonusOf(string item, AttributeId attr) =>
        Attributes.ItemBonuses(Id(item)).Where(b => b.Attribute == attr).Sum(b => b.Value);
    private static string Show(double v) => v.ToString("R", CultureInfo.InvariantCulture);
    private static string Active(EntityId bot) =>
        string.Join(",", Attributes.BonusItems(bot).Select(i => i.Value == 0 ? "-" : $"0x{i.Value:x8}"));

    // ---- the table ----
    private void Data()
    {
        var focus = Focus;
        var echo = Echo;
        Check(BonusOf(Sword, focus.Id) == 5, $"the game's sword: Focus {Show(BonusOf(Sword, focus.Id))} (two mods' adds, 3 + 2: 5)");
        Check(BonusOf(Axe, focus.Id) == 10, $"the game's greataxe: Focus {Show(BonusOf(Axe, focus.Id))} (10)");
        Check(BonusOf(Shield, focus.Id) == 1, $"the game's shield: Focus {Show(BonusOf(Shield, focus.Id))} (1)");
        // review: kiln.combat's fixed point (2^-28) reads back as the decimal written: 0.1 is 0.1, not 0.10000000149
        Check(BonusOf(Chest, echo.Id) == 0.1 && BonusOf(Chest, focus.IdOf(ModAttributeSlot.Base)) == 2,
              $"the game's chest: Echo {Show(BonusOf(Chest, echo.Id))}, Focus Base {Show(BonusOf(Chest, focus.IdOf(ModAttributeSlot.Base)))}");
        // review: modattr-equip-pack names them by key in a data pack, composed before this mod defined the attributes
        Check(BonusOf(Bow, focus.Id) == 1 && BonusOf(Arrows, focus.Id) == 20 && BonusOf(Staff, focus.Id) == 2 && BonusOf(Spell, focus.Id) == 30 &&
                  BonusOf(Spell, echo.Id) == 0.3,
              $"the data pack's named keys: bow {Show(BonusOf(Bow, focus.Id))}, arrows {Show(BonusOf(Arrows, focus.Id))}, staff " +
              $"{Show(BonusOf(Staff, focus.Id))}, spell {Show(BonusOf(Spell, focus.Id))} Focus and {Show(BonusOf(Spell, echo.Id))} Echo");
        Check(BonusOf(Blade, focus.Id) == 4, $"the focus blade (a gear block): Focus {Show(BonusOf(Blade, focus.Id))} (4)");
        foreach (var b in Attributes.ItemBonuses(Id(Chest))) Info($"chest bonus: {b} ({b.DisplayName}, slot {b.Slot})");
    }

    // ---- inventory and hand ----
    private async Task<InventorySlot?> Ensure(EntityId bot, string name)
    {
        var id = Id(name);
        var have = Items.Read(bot)?.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == id);
        if (have != null) return have;
        Info($"give {name}: {await Items.Give(bot, name, 1)}");
        await Steps(12);
        return Items.Read(bot)?.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == id);
    }

    private static void Select(EntityId bot, int index) => GameTree.GameRequest(bot, 5, (uint)index);

    private static int EmptyBeside(EntityId bot, InventorySlot near)
    {
        var used = Items.Read(bot)!.Slots.Where(s => !s.IsEmpty && s.Slot.Inventory == near.Slot.Inventory).Select(s => s.Slot.Index).ToHashSet();
        for (var i = 0; i < 8; i++) if (!used.Contains(i)) return i;
        return -1;
    }

    private async Task<double> Hold(EntityId bot, int index, int steps = 30)
    {
        Select(bot, index);
        await Steps(steps);
        return Focus.Get(bot);
    }

    private async Task Hand(EntityId bot)
    {
        var sword = await Ensure(bot, Sword);
        var blade = await Ensure(bot, Blade);
        if (!Check(sword != null && blade != null && sword.Slot.Index < 8 && blade.Slot.Index < 8, $"the sword ({sword?.Slot}) and the blade ({blade?.Slot}) on the hotbar")) return;
        var empty = EmptyBeside(bot, sword!);
        if (!Check(empty >= 0, $"an empty hotbar place ({empty})")) return;
        var off = await Hold(bot, empty);
        Check(off == 0, $"empty hand: Focus {Show(off)}; active [{Active(bot)}]");
        var on = await Hold(bot, sword!.Slot.Index);
        Check(on == 5 && Attributes.BonusItems(bot).ElementAtOrDefault(0) == Id(Sword), $"the game's sword in hand: Focus {Show(on)} (5); active [{Active(bot)}]");
        var away = await Hold(bot, empty);
        Check(away == 0, $"put away: Focus {Show(away)}");
        var b = await Hold(bot, blade!.Slot.Index);
        Check(b == 4, $"the focus blade (a gear block, the same data path) in hand: Focus {Show(b)} (4)");
        // swap spam: a change every 2 steps, 60 times, then each state settled
        for (var i = 0; i < 60; i++)
        {
            Select(bot, i % 3 == 0 ? sword.Slot.Index : i % 3 == 1 ? blade.Slot.Index : empty);
            await Steps(2);
        }
        Check(await Hold(bot, sword.Slot.Index) == 5, $"after 60 swaps, the sword: Focus {Show(Focus.Get(bot))}");
        Check(await Hold(bot, empty) == 0, $"after 60 swaps, empty: Focus {Show(Focus.Get(bot))}");
    }

    private async Task<bool> Wear(EntityId bot, string name, EquipmentSlot slot)
    {
        var have = await Ensure(bot, name);
        if (have == null) return false;
        var r = await Items.Equip(bot, have.Slot, slot);
        await Steps(20);
        Info($"equip {name} in {slot}: {r}");
        return r.Ok;
    }

    private async Task<bool> TakeOff(EntityId bot, EquipmentSlot slot)
    {
        var r = await Items.Unequip(bot, slot);
        await Steps(20);
        Info($"unequip {slot}: {r}");
        return r.Ok;
    }

    private async Task ShieldPart(EntityId bot)
    {
        var sword = await Ensure(bot, Sword);
        var axe = await Ensure(bot, Axe);
        if (!Check(sword != null && axe != null, "the sword and the greataxe")) return;
        var empty = EmptyBeside(bot, sword!);
        if (!Check(await Wear(bot, Shield, EquipmentSlot.Shield), "the shield worn")) return;
        var s = await Hold(bot, sword!.Slot.Index);
        Check(s == 6 && Attributes.BonusItems(bot).ElementAtOrDefault(1) == Id(Shield), $"the sword in hand and the shield: Focus {Show(s)} (5 + 1); active [{Active(bot)}]");
        var a = await Hold(bot, axe!.Slot.Index);
        Check(a == 10 && Attributes.BonusItems(bot).ElementAtOrDefault(1).Value == 0,
              $"the greataxe (two-handed) in hand: the game leaves the shield out, Focus {Show(a)} (10); active [{Active(bot)}]");
        var e = await Hold(bot, empty);
        Check(e == 1, $"empty hand, the shield on: Focus {Show(e)} (1)");
        await TakeOff(bot, EquipmentSlot.Shield);
        Check(Focus.Get(bot) == 0, $"the shield off: Focus {Show(Focus.Get(bot))}");
    }

    private async Task Armor(EntityId bot)
    {
        var sword = await Ensure(bot, Sword);
        if (sword == null) return;
        var empty = EmptyBeside(bot, sword);
        await Hold(bot, empty);
        if (!Check(await Wear(bot, Chest, EquipmentSlot.ArmourUpperBody), "the chest worn")) return;
        var echo = Echo.Get(bot);
        Check(Math.Abs(echo - 0.1) < 1e-6 && Focus.Get(bot) == 2, $"the chest worn: Echo {Show(echo)} (0.1), Focus {Show(Focus.Get(bot))} (Base 2); active [{Active(bot)}]");
        var both = await Hold(bot, sword.Slot.Index);
        Check(both == 7, $"the chest and the sword: Focus {Show(both)} (Base 2 + 5)");
        await Hold(bot, empty);
        await TakeOff(bot, EquipmentSlot.ArmourUpperBody);
        Check(Echo.Get(bot) == 0 && Focus.Get(bot) == 0, $"taken off: Echo {Show(Echo.Get(bot))}, Focus {Show(Focus.Get(bot))}");
    }

    private async Task Cycles(EntityId bot)
    {
        var sword = await Ensure(bot, Sword);
        var chest = await Ensure(bot, Chest);
        if (sword == null || chest == null) return;
        var empty = EmptyBeside(bot, sword);
        await Hold(bot, empty);
        float e0 = (float)Echo.Get(bot), f0 = (float)Focus.Get(bot);
        float? worn = null;
        var rounds = 0;
        for (var i = 0; i < 100; i++)
        {
            if (!await Wear(bot, Chest, EquipmentSlot.ArmourUpperBody)) break;
            Select(bot, sword.Slot.Index);
            await Steps(3);
            var w = (float)Focus.Get(bot);
            if (worn is null) worn = w;
            else if (w != worn) { Check(false, $"round {i}: Focus {w} with the chest and the sword, {worn} the first time"); break; }
            Select(bot, empty);
            await Steps(3);
            if (!await TakeOff(bot, EquipmentSlot.ArmourUpperBody)) break;
            rounds++;
        }
        await Steps(10);
        Check(rounds == 100 && worn == 7, $"100 rounds of the chest on and off and the sword in and out: {rounds} done, Focus {worn} every time it was all on");
        Check((float)Echo.Get(bot) == e0 && (float)Focus.Get(bot) == f0, $"after 100 rounds: Echo {Echo.Get(bot)} (was {e0}), Focus {Focus.Get(bot)} (was {f0}), bit for bit");
    }

    // review of lane modattr-equip: the Arrow and Spell slots, whose items run no impact entity in the game
    private async Task Ammo(EntityId bot)
    {
        var sword = await Ensure(bot, Sword);
        var bow = await Ensure(bot, Bow);
        var staff = await Ensure(bot, Staff);
        if (!Check(sword != null && bow != null && staff != null && sword.Slot.Index < 8 && bow.Slot.Index < 8 && staff.Slot.Index < 8,
                   $"the sword ({sword?.Slot}), the bow ({bow?.Slot}) and the staff ({staff?.Slot}) on the hotbar")) return;
        var empty = EmptyBeside(bot, sword!);
        if (!Check(empty >= 0, $"an empty hotbar place ({empty})")) return;
        await Hold(bot, empty);
        if (!Check(await Wear(bot, Arrows, EquipmentSlot.Arrow), "the arrows in the arrow slot")) return;
        if (!Check(await Wear(bot, Spell, EquipmentSlot.Spell), "the spell in the spell slot")) return;
        var e = await Hold(bot, empty);
        Check(e == 0 && Attributes.BonusItems(bot).ElementAtOrDefault(9).Value == 0 && Attributes.BonusItems(bot).ElementAtOrDefault(10).Value == 0,
              $"empty hand: neither the arrows nor the spell count, Focus {Show(e)}; active [{Active(bot)}]");
        var b = await Hold(bot, bow!.Slot.Index);
        Check(b == 21 && Attributes.BonusItems(bot).ElementAtOrDefault(9) == Id(Arrows) && Attributes.BonusItems(bot).ElementAtOrDefault(10).Value == 0,
              $"the bow in hand: bow 1 + its arrows 20 = Focus {Show(b)}; active [{Active(bot)}]");
        var st = await Hold(bot, staff!.Slot.Index);
        Check(st == 32 && Attributes.BonusItems(bot).ElementAtOrDefault(10) == Id(Spell) && Attributes.BonusItems(bot).ElementAtOrDefault(9).Value == 0 &&
                  Math.Abs(Echo.Get(bot) - 0.3) < 1e-6,
              $"the staff in hand: staff 2 + its spell 30 = Focus {Show(st)}, Echo {Show(Echo.Get(bot))}; active [{Active(bot)}]");
        var sw = await Hold(bot, sword.Slot.Index);
        Check(sw == 5 && Echo.Get(bot) == 0, $"the sword in hand: no ammunition counts, Focus {Show(sw)} (the sword's 5), Echo {Show(Echo.Get(bot))}");
        await Hold(bot, empty);
        await TakeOff(bot, EquipmentSlot.Arrow);
        await TakeOff(bot, EquipmentSlot.Spell);
        Check(await Hold(bot, bow.Slot.Index) == 1, $"the bow without arrows: Focus {Show(Focus.Get(bot))} (1)");
        Check(await Hold(bot, empty) == 0, $"empty: Focus {Show(Focus.Get(bot))}");
    }

    private async Task Unload(EntityId bot)
    {
        var sword = await Ensure(bot, Sword);
        if (sword == null) return;
        var focus = Focus;
        var echo = Echo;
        var blade = Id(Blade);
        if (!Check(await Wear(bot, Chest, EquipmentSlot.ArmourUpperBody), "the chest worn")) return;
        var held = await Hold(bot, sword.Slot.Index);
        Check(held == 7 && Math.Abs(echo.Get(bot) - 0.1) < 1e-6, $"before: the chest and the sword, Focus {Show(held)} (7), Echo {Show(echo.Get(bot))}");
        Info($"unload {More}: {await Mods.UnloadAsync(More)}");
        await Steps(40);
        Check(focus.Get(bot) == 5 && BonusOf(Sword, focus.Id) == 3, $"{More} unloaded: Focus {Show(focus.Get(bot))} (Base 2 + 3), the sword's table {Show(BonusOf(Sword, focus.Id))}");
        Info($"unload {Edits}: {await Mods.UnloadAsync(Edits)}");
        await Steps(60);
        Check(focus.Get(bot) == 0 && echo.Get(bot) == 0, $"{Edits} unloaded with the chest worn and the sword in hand: Focus {Show(focus.Get(bot))}, Echo {Show(echo.Get(bot))}; active [{Active(bot)}]");
        Check(Attributes.ItemBonuses(Id(Sword)).Count == 0 && Attributes.ItemBonuses(Id(Chest)).Count == 0 && Attributes.ItemBonuses(blade).Count == 0,
              $"the tables: the sword {Attributes.ItemBonuses(Id(Sword)).Count}, the chest {Attributes.ItemBonuses(Id(Chest)).Count}, the blade (its gear block's) {Attributes.ItemBonuses(blade).Count}");
        await TakeOff(bot, EquipmentSlot.ArmourUpperBody);
    }
}
