// SPDX-License-Identifier: MIT
// Lab only (lane attr-gear review). Inert without kiln/data/gear-lab-test/enable. The command `gl <part>`, typed by a lab bot
// (tools/labbot, never a game client), checks gear-lab-edits' blocks and items registry edits with the bot as the player:
//   gl data     the game's own items as the registry left them: the added configs and rows, the rows that follow, attack speed
//   gl weapon   a main-hand weapon's bonus: the bot selects the Health +50 sword block, then the game's T1 sword (Health +40 added by
//               the registry), and the game's T1 wand (Mana +30 added): max health and mana before and while held
//   gl wand     wands fired at a Training Doll (PlayerStates.Diagnostics.LabUseItem, KILN_PLAYERSTATE_LAB=1): projectiles per cast
//               (their flight program's starts) and each hit's damage (Combat.OnDamageCalculated): the overcharge wand's hits
//               spread over 1..1.5x, the plain wand's do not, multishot 3 and spread x2 send 3 and 4, the game's wand with the
//               registry's overcharge 0.6 spreads over 1..1.6x
//   gl revert   gear-lab-edits unloads (Mods.UnloadAsync): the game's configs, rows and attack speed are back, and the bot's max
//               health with the game's sword in hand is the base again
// Every part ends with "gear-lab: <part> done: N PASS, M FAIL".
using System.Collections.Concurrent;
using System.Globalization;
using System.Numerics;
using System.Text.Json.Nodes;
using Kiln;

namespace GearLab;

public sealed class GearLabMod : Mod
{
    private const string Edits = "gear-lab-edits";
    private const string Doll = "Prop_Castle_TargetDummy_TrainingDoll_01";
    private const string GameSword = "Weapon_T1_1H_Sword_01", GameWand = "Weapon_T1_1H_Wand_01_Fire";
    private const uint CfgHealth = 0x9d74c0c0, RowHealth = 0xf38b388c, CfgMana = 0xcdfaf8a5, RowMana = 0xda23cb46, CfgManaRegen = 0x4e133b42,
        RowManaRegen = 0x6835c34a, CfgOvercharge = 0xbc34a504, RowOvercharge = 0x385ebd13, RowAttackSpeed = 0xce1adcb5, RowMultishot = 0xf085b678;

    private int _pass, _fail;
    private bool _running;
    private IDisposable? _cmd, _calc, _started, _seen;
    private readonly ConcurrentQueue<(uint Weapon, int Game, int Count, bool Own, bool Gated, float Spread)> _releases = new();
    private volatile uint _bot;
    private readonly ConcurrentQueue<Hit> _hits = new();
    private readonly ConcurrentQueue<uint> _starts = new();
    private readonly List<EntityId> _spawned = [];
    private EntityId _doll;

    private readonly record struct Hit(uint Attacker, uint Target, int Game, bool Crit, uint Impact, uint Program);

    private bool Enabled => File.Exists(Path.Combine(Context.DataDirectory, "enable"));

    public override void OnLoad()
    {
        if (!Enabled) { Info("inert (data/gear-lab-test/enable)"); return; }
        _cmd = Commands.Register("gl", Run, CommandPermission.Admin, usage: "data|weapon|wand|bow|revert", description: "gear-lab (lab)");
        Info("loaded");
    }

    public override void OnUnload()
    {
        _cmd?.Dispose(); _calc?.Dispose(); _started?.Dispose(); _seen?.Dispose();
        foreach (var e in _spawned) try { if (World.Exists(e)) Spawn.Destroy(e); } catch (Exception) { }
    }

    private void Info(string s) => Log.Info("gear-lab: INFO " + s);
    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"gear-lab: {(ok ? "PASS" : "FAIL")} {what}");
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
        _bot = bot.Value;
        try
        {
            Hooks();
            switch (part)
            {
                case "data": DataPart(); break;
                case "weapon": await WeaponPart(bot); break;
                case "wand": await WandPart(bot); break;
                case "bow": await BowPart(bot); break;
                case "revert": await RevertPart(bot); break;
                default: Info($"unknown part {part}"); break;
            }
        }
        catch (Exception e) { Check(false, $"{part}: {e}"); }
        finally
        {
            Log.Info($"gear-lab: {part} done: {_pass} PASS, {_fail} FAIL");
            _running = false;
        }
    }

    private void Hooks()
    {
        _calc ??= Combat.OnDamageCalculated((ref DamageCalculation h) =>
        {
            if (h.Attacker.Value == _bot) _hits.Enqueue(new Hit(h.Attacker.Value, h.Target.Value, h.GameAmount, h.Crit, h.ImpactId, h.ProgramId));
        });
        _started ??= Events.On<ImpactStartedEvent>(e => _starts.Enqueue(e.Impact.ProgramId));
    }

    private async Task Steps(int n) { for (var i = 0; i < n; i++) await Context.Scheduler.NextTick(); }

    private static uint Fnv(Guid g)
    {
        var h = 0x811c9dc5u;
        foreach (var b in g.ToByteArray()) h = (h ^ b) * 0x01000193u;
        return h;
    }

    // ---- the game's data ------------------------------------------------------------------------------------------------
    private static GameDataEntry Item(string name) => Content.ItemData.Get(name) ?? throw new InvalidOperationException($"{name}: no item data");

    private static double? Config(GameDataEntry e, uint id)
    {
        try
        {
            var v = e.Get($"impactValues.0x{id:x8}.value");
            return v.Type switch { ContentValueType.Float => v.Number, ContentValueType.Int => v.Integer, _ => null };
        }
        catch (Exception) { return null; }
    }

    private const string Logs = "Material_T1_Wood_Logs";
    private static long? Stack(string item)
    {
        try { return Item(item).Get("maxStackSize").Integer; }
        catch (Exception) { return null; }
    }

    private static int? Row(GameDataEntry e, uint loca) => e.TooltipValues().FirstOrDefault(r => r.LocaId == loca)?.Raw;
    private static string Rows(GameDataEntry e) => string.Join(" ", e.TooltipValues().Select(r => $"0x{r.LocaId:x8}={r.Raw}"));
    private static bool Near(double? a, double b, double tol = 1e-4) => a is { } x && Math.Abs(x - b) <= tol;

    private void DataPart()
    {
        var sword = Item(GameSword);
        var wand = Item(GameWand);
        Info($"{GameSword}: rows {Rows(sword)}; {GameWand}: rows {Rows(wand)}");
        Check(Near(Config(sword, CfgHealth), 40) && Row(sword, RowHealth) == 40,
              $"the game's sword: Health 40 added by the registry, config {Config(sword, CfgHealth)}, row {Row(sword, RowHealth)}");
        var rows = sword.TooltipValues().Select(r => r.LocaId).ToList();
        Check(rows.Count >= 2 && rows[^1] == RowHealth, $"the added row goes after the item's own rows: {Rows(sword)}");
        Check(Row(sword, RowAttackSpeed) == 480, $"the sword's Attack Speed row follows attackSpeed 1.25: 600 ms / 1.25 = {Row(sword, RowAttackSpeed)}");
        var item = Items.Lookup(GameSword)!.Id;
        Check(Math.Abs(ActionSpeed.GetItem(item) - 1.25) < 1e-6, $"ActionSpeed.GetItem of the game's sword: {ActionSpeed.GetItem(item)}");
        Check(Near(Config(wand, CfgOvercharge), 0.6) && Row(wand, RowOvercharge) == 60,
              $"the game's wand: overcharge 0.6 (the game's 0.12), config {Config(wand, CfgOvercharge)}, row {Row(wand, RowOvercharge)}");
        Check(Near(Config(wand, CfgManaRegen), 5) && Row(wand, RowManaRegen) == 5,
              $"the wand's own Mana Regeneration 4 -> 5, its row follows: config {Config(wand, CfgManaRegen)}, row {Row(wand, RowManaRegen)}");
        Check(Near(Config(wand, CfgMana), 30) && Row(wand, RowMana) == 30,
              $"the wand's Mana 30 added, config and row: {Config(wand, CfgMana)}, {Row(wand, RowMana)}");
        foreach (var (name, shots) in new[] { ("oc-wand", 3), ("spread-wand", 4) })
        {
            var b = Blocks.Find(name, Edits)!;
            var e = Item(b.GameName);
            Check(Row(e, RowMultishot) == shots - 1, $"{name}: the Multishot row shows the extra projectiles: {Row(e, RowMultishot)} (want {shots - 1}); rows {Rows(e)}");
            Check(Near(Config(e, CfgOvercharge), 0.5) && Row(e, RowOvercharge) == 50, $"{name}: overcharge 0.5, row {Row(e, RowOvercharge)}");
        }
        var plain = Item(Blocks.Find("plain-wand", Edits)!.GameName);
        Check((Config(plain, CfgOvercharge) ?? 0) == 0 && Row(plain, RowOvercharge) == null, $"plain-wand: no overcharge, config {Config(plain, CfgOvercharge)}, row {Row(plain, RowOvercharge)}");
        Check(Stack(Logs) == 777, $"the control edit (maxStack, a field older than this lane): {Stack(Logs)}");
        var rt = ContentSync.CheckRoundTrip();
        Info($"content sync round trip (what a joined Kiln client applies, applied here again): {rt}");
        // On a server the self-check's "vanilla server" half keeps the sword's Attack Speed row: its factor is Kiln's (kiln.combat), no
        // content sync data, and only a server world shows it in the row (a joined client's world leaves the row to its server:
        // registry_live_test item_weapon_fields). Every other change, the registry's added configs and rows included, must go.
        var onlySpeedRow = rt.Problems.Count == 1 && rt.Problems[0].Contains("left 1 change") && rt.Problems[0].Contains("\"uiValues[0].value\":480");
        Check(rt.Ok || onlySpeedRow, $"the content sync's export applies again unchanged, and a vanilla server's match puts every game-data change back (registry adds included): {rt}");
        Info($"content sync serving: {ContentSync.Serving}");
    }

    // ---- inventory and hand ----------------------------------------------------------------------------------------------
    private async Task<InventorySlot?> Ensure(EntityId bot, string name)
    {
        var info = Items.Lookup(name);
        if (info == null) { Info($"{name}: no such item"); return null; }
        var have = Items.Read(bot)?.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == info.Id);
        if (have != null) return have;
        Info($"give {name}: {await Items.Give(bot, name, 1)}");
        await Steps(12);
        return Items.Read(bot)?.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == info.Id);
    }

    private void Select(EntityId bot, int index) => Info($"select hotbar {index}: {GameTree.GameRequest(bot, 5, (uint)index)}");

    // an empty hotbar place in the same inventory as `near` (the hand empty)
    private int EmptyBeside(EntityId bot, InventorySlot near)
    {
        var used = Items.Read(bot)!.Slots.Where(s => !s.IsEmpty && s.Slot.Inventory == near.Slot.Inventory).Select(s => s.Slot.Index).ToHashSet();
        for (var i = 0; i < 8; i++) if (!used.Contains(i)) return i;
        return -1;
    }

    private async Task<(int? Health, int? Mana)> Hold(EntityId bot, int index, int steps = 60)
    {
        Select(bot, index);
        await Steps(steps);
        return (Combat.GetHealth(bot)?.Max, Abilities.Attributes.Max(bot, AbilityResource.Mana));
    }

    private async Task WeaponPart(EntityId bot)
    {
        var sword = Blocks.Find("hp-sword", Edits)!;
        // a mod attribute as a weapon's bonus (EquipBonus.Of): the wielder has it while the sword is in hand (an item bonus: data kiln.combat applies from the equipment)
        var focus = Attributes.FindMod($"{Edits}:focus");
        var fs = await Ensure(bot, Blocks.Find("focus-sword", Edits)!.GameName);
        if (Check(focus != null && fs != null, $"the focus sword and its mod attribute ({focus?.Key})") && EmptyBeside(bot, fs!) is var hole and >= 0)
        {
            Select(bot, hole); await Steps(60);
            var off = focus!.Get(bot);
            Select(bot, fs!.Slot.Index); await Steps(60);
            var on = focus.Get(bot);
            Select(bot, hole); await Steps(60);
            var after = focus.Get(bot);
            Check(on == off + 5 && after == off, $"a mod attribute bonus on a weapon: Lab Focus {off} -> {on} in hand (+5), {after} put away");
        }
        foreach (var (name, health, mana) in new[] { (sword.GameName, 50, 0), (GameSword, 40, 0), (GameWand, 0, 30) })
        {
            var w = await Ensure(bot, name);
            if (!Check(w != null, $"{name} in the bot's inventory at {w?.Slot}")) continue;
            var empty = EmptyBeside(bot, w!);
            if (!Check(empty >= 0 && w!.Slot.Index < 8, $"{name}: a hotbar place of its own ({w!.Slot.Index}) and an empty one ({empty})")) continue;
            var before = await Hold(bot, empty);
            var held = await Hold(bot, w.Slot.Index);
            var after = await Hold(bot, empty);
            Info($"{name}: empty hand {before}, in hand {held}, put away {after}");
            if (health > 0) Check(held.Health == before.Health + health && after.Health == before.Health,
                                  $"{name} in the main hand: max health {before.Health} -> {held.Health} (+{health}), put away {after.Health}");
            if (mana > 0) Check(held.Mana == before.Mana + mana && after.Mana == before.Mana,
                                $"{name} in the main hand: max mana {before.Mana} -> {held.Mana} (+{mana}), put away {after.Mana}");
        }
    }

    // ---- wands at a doll -------------------------------------------------------------------------------------------------
    private async Task<EntityId> Aim(EntityId bot, double dist = 6)
    {
        var p = World.Position(bot)!.Value;
        var info = LabBots.All().FirstOrDefault(b => b.Entity == bot);
        if (_doll.IsNone || !World.Exists(_doll))
        {
            _doll = await Spawn.Entity(Doll, new WorldPosition(p.X, p.Y, p.Z + dist), 0, new SpawnOptions { Tag = "gear-lab", Flags = SpawnFlags.Transient });
            _spawned.Add(_doll);
            await Steps(20);
        }
        var d = World.Position(_doll) ?? new WorldPosition(p.X, p.Y, p.Z + dist);
        if (info != null)
        {
            var yaw = MathF.Atan2((float)(d.X - p.X), (float)(d.Z - p.Z));
            var flat = MathF.Sqrt((float)((d.X - p.X) * (d.X - p.X) + (d.Z - p.Z) * (d.Z - p.Z)));
            var pitch = MathF.Atan2((float)(p.Y + 1.7 - (d.Y + 1.2)), flat);
            LabBots.SetCamera(info.Id, new WorldPosition(p.X, p.Y + 1.7, p.Z), Quaternion.CreateFromYawPitchRoll(yaw, pitch, 0));
            LabBots.SetReady(info.Id, true);
        }
        Info($"bot at {p}, doll {_doll} at {d}");
        return _doll;
    }

    private static Guid? PrimaryOf(string item)
    {
        var node = Content.ItemData.Get(item)?.GetJson("sequences");
        if (node is JsonObject o && o.ContainsKey("path")) node = o["value"];
        if (node is not JsonArray a) return null;
        foreach (var x in a)
            if (x is JsonObject e && e["triggeredBy"]?.ToString() == "Primary" && e["sequence"] is JsonValue v && v.TryGetValue<string>(out var s) && Guid.TryParse(s, out var g))
                return g;
        return null;
    }

    private sealed record Volley(int Casts, List<int> Projectiles, List<int> Hits, List<int> Amounts, int Crits);

    // `casts` uses of the wand's primary at the doll; projectiles counted by `flight` program starts (0: by distinct hit impacts)
    private async Task<Volley> Fire(EntityId bot, string wand, uint flight, int casts)
    {
        var w = await Ensure(bot, wand);
        var v = new Volley(0, [], [], [], 0);
        if (!Check(w != null, $"{wand} in the bot's inventory")) return v;
        Select(bot, w!.Slot.Index);
        await Steps(30);
        var doll = await Aim(bot);
        var seq = PrimaryOf(wand);
        if (!Check(seq != null, $"{wand}: its Primary sequence {seq}")) return v;
        var crits = 0;
        var all = new List<Hit>();
        for (var i = 0; i < casts; i++)
        {
            var max = Abilities.Attributes.Max(bot, AbilityResource.Mana) ?? 0;
            Abilities.Attributes.Add(bot, AbilityResource.Mana, max);
            Combat.SetHealth(doll, Combat.GetHealth(doll)?.Max ?? 10000);
            while (_hits.TryDequeue(out _)) { }
            while (_starts.TryDequeue(out _)) { }
            var used = Items.Read(bot)!.Slots.First(s => !s.IsEmpty && s.Item == w.Item);
            var ok = PlayerStates.Diagnostics.LabUseItem(bot, Fnv(seq!.Value), PlayerStateId.ActionPrimary, used.Slot.Value, used.Item.Value);
            if (!ok) { Check(false, $"{wand}: lab_use_item refused"); return v; }
            await Steps(90);
            var hits = new List<Hit>();
            while (_hits.TryDequeue(out var h)) hits.Add(h);
            var onDoll = hits.Where(h => h.Target == doll.Value).ToList();
            var starts = 0;
            while (_starts.TryDequeue(out var p)) if (p == flight) starts++;
            v.Projectiles.Add(flight != 0 ? starts : onDoll.Select(h => h.Impact).Distinct().Count());
            v.Hits.Add(onDoll.Count);
            all.AddRange(onDoll);
        }
        // the attack's own hits: the program that hit most (a burning status's ticks, if any, are another program's)
        var main = all.GroupBy(h => h.Program).OrderByDescending(g => g.Count()).FirstOrDefault()?.Key;
        foreach (var h in all.Where(h => h.Program == main)) { if (h.Crit) crits++; else v.Amounts.Add(h.Game); }
        var others = all.Where(h => h.Program != main).GroupBy(h => h.Program).Select(g => $"0x{g.Key:x8} x{g.Count()}");
        v = v with { Casts = casts, Crits = crits };
        Info($"{wand}: hits by program: main 0x{main ?? 0:x8}, others [{string.Join(", ", others)}]");
        Info($"{wand}: projectiles per cast [{string.Join(",", v.Projectiles)}], hits on the doll per cast [{string.Join(",", v.Hits)}], " +
             $"amounts (no crits) [{string.Join(",", v.Amounts.Order())}], crits {crits}");
        return v;
    }

    private uint FlightOf(string block)
    {
        var t = Content.Templates.Get($"{Edits}.{block}.primary.projectile");
        return t == null ? 0 : Fnv(t.Get("Impact.program").Guid);
    }

    private async Task WandPart(EntityId bot)
    {
        var plain = await Fire(bot, Blocks.Find("plain-wand", Edits)!.GameName, FlightOf("plain-wand"), 6);
        var oc = await Fire(bot, Blocks.Find("oc-wand", Edits)!.GameName, FlightOf("oc-wand"), 6);
        var spread = await Fire(bot, Blocks.Find("spread-wand", Edits)!.GameName, FlightOf("spread-wand"), 6);
        var game = await Fire(bot, GameWand, 0, 10);
        Check(plain.Projectiles.Count > 0 && plain.Projectiles.All(n => n == 1), $"plain-wand: one projectile a cast: [{string.Join(",", plain.Projectiles)}]");
        Check(oc.Projectiles.Count > 0 && oc.Projectiles.All(n => n == 3), $"oc-wand: multishot 3, three projectiles a cast: [{string.Join(",", oc.Projectiles)}]");
        Check(spread.Projectiles.Count > 0 && spread.Projectiles.All(n => n == 4), $"spread-wand: spread x multishot 2, four projectiles a cast: [{string.Join(",", spread.Projectiles)}]");
        if (Check(plain.Amounts.Count >= 3, $"plain-wand: hits on the doll {plain.Amounts.Count}"))
            Check(plain.Amounts.Max() - plain.Amounts.Min() <= 1, $"plain-wand: no overcharge, every hit the same: {plain.Amounts.Min()}..{plain.Amounts.Max()}");
        var unit = plain.Amounts.Count > 0 ? plain.Amounts.Min() : 0;
        if (Check(oc.Amounts.Count >= 6, $"oc-wand: hits on the doll {oc.Amounts.Count}") && unit > 0)
        {
            // Fire(90) over three projectiles = Fire(30) each, the plain wand's; overcharge 0.5: each hit 1..1.5 times that, a new roll every hit
            Check(oc.Amounts.Min() >= unit - 1 && oc.Amounts.Max() <= Math.Ceiling(unit * 1.5) + 1,
                  $"oc-wand: each projectile a third of the attack, up to 50% more: {oc.Amounts.Min()}..{oc.Amounts.Max()} within {unit}..{unit * 1.5:0.#}");
            Check(oc.Amounts.Distinct().Count() >= 3 && oc.Amounts.Max() > unit * 1.1,
                  $"oc-wand: the overcharge rolls on every hit: {oc.Amounts.Distinct().Count()} different amounts, the highest {oc.Amounts.Max()} over {unit}");
        }
        if (Check(spread.Amounts.Count >= 6, $"spread-wand: hits on the doll {spread.Amounts.Count}") && unit > 0)
        {
            var quarter = unit * 80.0 / 30 / 4;   // Fire(80) over four projectiles
            Check(spread.Amounts.Min() >= quarter - 1 && spread.Amounts.Max() <= Math.Ceiling(quarter * 1.5) + 1,
                  $"spread-wand: each projectile a quarter of the attack, up to 50% more: {spread.Amounts.Min()}..{spread.Amounts.Max()} within {quarter:0.#}..{quarter * 1.5:0.#}");
        }
        if (Check(game.Amounts.Count >= 6, $"{GameWand}: hits on the doll {game.Amounts.Count}"))
        {
            var lo = game.Amounts.Min();
            Check(game.Amounts.Max() <= Math.Ceiling(lo * 1.6) + 1 && game.Amounts.Max() > lo * 1.14 && game.Amounts.Distinct().Count() >= 3,
                  $"{GameWand} with the registry's overcharge 0.6: hits {lo}..{game.Amounts.Max()} ({game.Amounts.Distinct().Count()} different; the game's 0.12 stays under x1.12)");
        }
    }

    // ---- a bow block's extra arrows (Combat.OnRelease) ---------------------------------------------------------------------
    private async Task BowPart(EntityId bot)
    {
        const string Arrows = "Ammo_T1_Arrow_Flint_lvl5";
        // an observer after Kiln's own handler (lower priority runs later): what the shot ends with
        _seen ??= Combat.OnRelease((ref ReleaseEvent e) =>
        {
            if (e.Shooter.Value == _bot) _releases.Enqueue((e.Weapon.Value, e.GameCount, e.Count, e.IsOwnProjectile, e.IsSkillGated, e.Spread));
        }, priority: -100);
        var arrows = Items.Lookup(Arrows)!.Id;
        var have = Items.Read(bot)!.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == arrows);
        if (have == null) { Info($"give {Arrows}: {await Items.Give(bot, Arrows, 40)}"); await Steps(12); have = Items.Read(bot)!.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == arrows); }
        if (!Check(have != null, $"{Arrows} in the bot's inventory")) return;
        var eq = await Items.Equip(bot, have!.Slot, EquipmentSlot.Arrow);
        Info($"{Arrows} equipped: {eq.Ok} {eq.Reason}");
        await Steps(10);
        var shot = PrimaryOf(Arrows);
        if (!Check(shot != null, $"{Arrows}: its Primary sequence (the shot) {shot}")) return;
        int ArrowCount() => Items.Read(bot)!.Slots.Where(s => !s.IsEmpty && s.Item == arrows).Sum(s => s.Count);
        // the game's bow first: a lab bot's bow shot needs held draw input the bot does not give (attr-custom's lab: the sequence stops after
        // ~200 ms), so when the game's own bow releases nothing the part is inconclusive, not failed (GearStatsTests covers the handler)
        var fired = true;
        foreach (var (bow, extra) in new[] { ("Weapon_T1_2H_Bow_01", 0), (Blocks.Find("x-bow", Edits)!.GameName, 2) })
        {
            var w = await Ensure(bot, bow);
            if (!Check(w != null, $"{bow} in the bot's inventory")) continue;
            Select(bot, w!.Slot.Index);
            await Steps(30);
            var doll = await Aim(bot);
            var before = ArrowCount();
            var counts = new List<string>();
            var hitsPer = new List<int>();
            var ok = true;
            for (var i = 0; i < 4; i++)
            {
                while (_releases.TryDequeue(out _)) { }
                while (_hits.TryDequeue(out _)) { }
                Combat.SetHealth(doll, Combat.GetHealth(doll)?.Max ?? 10000);
                var used = Items.Read(bot)!.Slots.First(s => !s.IsEmpty && s.Item == w.Item);
                if (!PlayerStates.Diagnostics.LabUseItem(bot, Fnv(shot!.Value), PlayerStateId.ActionPrimary, used.Slot.Value, used.Item.Value)) { Check(false, $"{bow}: lab_use_item refused"); ok = false; break; }
                await Steps(90);
                var rel = new List<(uint Weapon, int Game, int Count, bool Own, bool Gated, float Spread)>();
                while (_releases.TryDequeue(out var r)) rel.Add(r);
                var own = rel.Where(r => r.Own && !r.Gated).ToList();
                counts.Add(string.Join("/", own.Select(r => $"{r.Game}->{r.Count} spread {r.Spread:0.#}")));
                ok &= own.Count > 0 && own.All(r => r.Count == r.Game + extra && r.Weapon == w.Item.Value);
                var hits = new List<Hit>();
                while (_hits.TryDequeue(out var h)) hits.Add(h);
                hitsPer.Add(hits.Where(h => h.Target == doll.Value).Select(h => h.Impact).Distinct().Count());
            }
            var spent = before - ArrowCount();
            Info($"{bow}: the shots' own arrows [{string.Join("; ", counts)}], arrows on the doll per shot [{string.Join(",", hitsPer)}], arrows spent {spent}");
            if (extra == 0 && counts.All(c => c.Length == 0) && spent == 0) fired = false;
            if (!fired) { Info($"INCONCLUSIVE {bow}: the game's own bow released nothing under the bot (held draw input), so no bow shot is judged here"); continue; }
            Check(ok, $"{bow}: each shot's own arrow fires {1 + extra} ({(extra > 0 ? "the bow's extra arrows through Combat.OnRelease" : "the game's own, untouched")}): [{string.Join("; ", counts)}]");
            Check(spent == 4, $"{bow}: four shots spend four arrows (the extras are free): {spent}");
            if (extra > 0) Check(hitsPer.Sum() > 4, $"{bow}: more arrows than shots reach the doll: [{string.Join(",", hitsPer)}]");
        }
    }

    // ---- the edits mod unloads ---------------------------------------------------------------------------------------------
    private async Task RevertPart(EntityId bot)
    {
        var sword = await Ensure(bot, GameSword);
        if (!Check(sword != null, $"{GameSword} in the bot's inventory")) return;
        var empty = EmptyBeside(bot, sword!);
        var bare = await Hold(bot, empty);
        var held = await Hold(bot, sword!.Slot.Index);
        var serving0 = ContentSync.Serving;
        Info($"before: empty hand {bare}, the game's sword in hand {held}; content sync serving {serving0}");
        var r = await Mods.UnloadAsync(Edits);
        Check(r.Ok, $"{Edits} unloads: {r.Message}");
        await Steps(120);
        var s = Item(GameSword);
        var w = Item(GameWand);
        Info($"after: {GameSword} rows {Rows(s)}; {GameWand} rows {Rows(w)}; content sync serving {ContentSync.Serving}");
        Check(Config(s, CfgHealth) == null && Row(s, RowHealth) == null, $"the sword's added Health config and row are gone: {Config(s, CfgHealth)}, {Row(s, RowHealth)}");
        Check(Row(s, RowAttackSpeed) == 600, $"the sword's Attack Speed row is the game's 600 again: {Row(s, RowAttackSpeed)}");
        var id = Items.Lookup(GameSword)!.Id;
        await Steps(10);
        Check(ActionSpeed.GetItem(id) == 1.0, $"its attack speed factor is gone: {ActionSpeed.GetItem(id)}");
        Check(Near(Config(w, CfgOvercharge), 0.12, 1e-3) && Row(w, RowOvercharge) == 12, $"the wand's overcharge is the game's 0.12 again: {Config(w, CfgOvercharge)}, row {Row(w, RowOvercharge)}");
        Check(Near(Config(w, CfgManaRegen), 4) && Row(w, RowManaRegen) == 4, $"the wand's Mana Regeneration is the game's 4 again: {Config(w, CfgManaRegen)}, row {Row(w, RowManaRegen)}");
        Check(Config(w, CfgMana) == null && Row(w, RowMana) == null, $"the wand's added Mana config and row are gone: {Config(w, CfgMana)}, {Row(w, RowMana)}");
        Check(Stack(Logs) is { } st && st != 777, $"the control edit is gone too: maxStack {Stack(Logs)}");
        if (serving0 is { } a && ContentSync.Serving is { } b)
            Check(b.Fields < a.Fields, $"the content sync serves fewer changes without the edits: {a.Fields} -> {b.Fields}");
        var away = await Hold(bot, empty);
        var again = await Hold(bot, sword.Slot.Index);
        Check(again.Health == away.Health && again.Health == bare.Health, $"the game's sword in hand adds no health any more: {away.Health} -> {again.Health} (before the unload {bare.Health} -> {held.Health})");
    }
}
