// SPDX-License-Identifier: MIT
// Lab only (lane attr-custom). Inert without kiln/data/modattr-lab/enable. The command `mal <part>`, typed by a lab bot
// (tools/labbot, never a game client), checks the lane's features on the running server with the bot as the player:
//   mal attr     a mod attribute granted by a perk (a Kiln sword's enhancement, selected in the hotbar), a status
//                (StatusBlock, Abilities.ApplyBuff) and a ring (ArmorBlock with EquipBonus.Of): Get before, while, after,
//                twice each (no drift); ModAttributeChangedEvent seen
//   mal regen    Combat.OnRegen x2 on the bot's stamina and mana: refill over a fixed time with and without
//   mal cost     Combat.OnCost halving mana: a Kiln scroll's use (Abilities.UseItem, the game's PayUsageCost) and a Kiln
//                ability cast, mana before/after with and without
//   mal weapons  sword, wand, staff and bow: each in the bot's hand, its sequences started with the weapon as the used item
//                (PlayerStates.Diagnostics.LabUseItem, KILN_PLAYERSTATE_LAB=1), at a Training Doll: OnRelease events,
//                extra projectiles (count +2) and their hits, DamageCalculation Weapon/Ammunition/Source, ammo spent,
//                OnCost on the staff's mana, and the cast's sequence time with ActionSpeed Staff/Wand 1 and 2
//   mal creature a ranged creature shooting at the bot (OnRelease count +2 on its shots) and a melee creature's hit on the
//                bot (DamageCalculation Weapon/Ammunition 0)
//   mal info     capabilities, the weapons' sequences, ranged creature templates
// Every part ends with "modattr-lab: <part> done: N PASS, M FAIL".
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using System.Text.Json.Nodes;
using Kiln;

namespace ModAttrLab;

public sealed class ModAttrLabMod : Mod
{
    private const string Me = "modattr-lab";
    private const string Doll = "Prop_Castle_TargetDummy_TrainingDoll_01";

    private int _pass, _fail;
    private IDisposable? _cmd, _release, _cost, _regen, _calc, _changed;
    private bool _running;
    private ModAttribute _echo = null!;
    private BlockHandle<StatusBlock> _status = null!;
    private BlockHandle<WeaponBlock> _sword = null!;
    private BlockHandle<ArmorBlock> _ring = null!;
    private BlockHandle<AbilityBlock> _scroll = null!, _spell = null!;

    // hook state (the handlers run on the game's job workers)
    private volatile uint _bot;
    private volatile int _extra;            // OnRelease: added to Count for the bot's own, non-gated projectiles
    private volatile bool _extraAny;        // ... for any shooter's (a creature's)
    private volatile bool _consume;
    private volatile bool _halfMana;        // OnCost
    private volatile float _regenMul = 1f;  // OnRegen (the bot's mana and stamina)
    private readonly ConcurrentQueue<string> _releases = new();
    private readonly ConcurrentQueue<Rel> _rel = new();
    private readonly ConcurrentQueue<Hit> _hits = new();
    private readonly ConcurrentQueue<string> _costs = new();
    private readonly ConcurrentDictionary<string, (int N, float Game, float Rate)> _regenSeen = new();
    private readonly ConcurrentDictionary<string, (double Dt, double GamePts, double Pts)> _regenSum = new();
    private readonly ConcurrentQueue<string> _changes = new();
    private readonly List<EntityId> _spawned = [];

    private readonly record struct Rel(uint Shooter, uint Weapon, uint Ammo, uint Seq, int Index, int Game, int Count, bool Own, bool Gated, bool Consumes, long Ms);
    private readonly record struct Hit(uint Attacker, uint Target, uint Source, uint Weapon, uint Ammo, int Amount, int Game, uint Program, long Ms, uint Impact);

    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private bool Enabled => File.Exists(Path.Combine(Context.DataDirectory, "enable"));

    public override void OnLoad()
    {
        if (!Enabled) { Info("control file is absent; inert (data/modattr-lab/enable)"); return; }
        _echo = Attributes.Define("echo", new() { DisplayName = "Lab Echo", Description = "lab probe", Format = AttributeFormat.Percent });
        _status = Blocks.Define("echo-status", new StatusBlock { Name = "Echo Focus", Seconds = 4, Kind = StatusKind.Buff, Modifies = { [Stat.Of(_echo)] = 0.25 } });
        var perk = Blocks.Define("echo-perk", new PerkBlock { Name = "Echoing", Value = "10%", Modifies = { [Stat.Of(_echo)] = 0.1 } });
        _sword = Blocks.Define("echo-sword", new WeaponBlock { Name = "Echo Sword", Class = WeaponClass.Sword, Stats = new WeaponStats { Level = 5, Power = 20, Rarity = Rarity.Uncommon }, Perks = [perk] });
        _ring = Blocks.Define("echo-ring", new ArmorBlock
        {
            Name = "Echo Ring", Slot = ArmorSlot.Ring,
            Stats = new ArmorStats { Bonus = new Dictionary<EquipBonus, double> { [EquipBonus.Of(_echo)] = 0.15 } },
        });
        _scroll = Blocks.Define("scroll", new AbilityBlock { Name = "Lab Scroll", Cast = new CastBlock { ManaCost = 8, Charges = 1 }, Item = new ItemBlock { Name = "Lab Scroll", Stack = 20 }, OnCast = [new EffectBlock { Heal = 1 }] });
        _spell = Blocks.Define("mana-cast", new AbilityBlock { Name = "Lab Mana Cast", Cast = new CastBlock { ManaCost = 8 }, OnCast = [new EffectBlock { Heal = 1 }], Command = "labmana" });
        _cmd = Commands.Register("mal", Run, CommandPermission.Admin, usage: "attr|regen|cost|weapons|creature|info", description: "modattr-lab (lab)");
        _changed = Events.On<ModAttributeChangedEvent>(e => { if (e.Attribute == _echo) _changes.Enqueue($"{e.Entity}={e.Value:0.###}"); });
        Info($"loaded; caps: {Cap("combat.mod_attributes")} | {Cap("combat.release")} | {Cap("combat.cost")} | {Cap("combat.regen_rate")}; echo id {_echo.Id} guid {_echo.Guid}");
    }

    public override void OnUnload()
    {
        _cmd?.Dispose(); _release?.Dispose(); _cost?.Dispose(); _regen?.Dispose(); _calc?.Dispose(); _changed?.Dispose();
        foreach (var e in _spawned) try { if (World.Exists(e)) Spawn.Destroy(e); } catch (Exception) { }
    }

    // kiln.combat's native status (internal types, read by reflection: lab only): every counter
    private static string NativeStatus(string type)
    {
        try
        {
            var t = typeof(Combat).Assembly.GetType("Kiln." + type);
            var read = t?.GetMethod("Read", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
            var st = read?.Invoke(null, null);
            if (st == null) return $"{type}: none";
            var parts = st.GetType().GetFields(BindingFlags.Public | BindingFlags.Instance)
                .Where(f => f.FieldType == typeof(ulong) || f.FieldType == typeof(uint)).Select(f => $"{f.Name}={f.GetValue(st)}");
            var detail = t!.GetMethod("Detail", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static)?.Invoke(null, [st]);
            return $"{type}: {string.Join(" ", parts)} detail '{detail}'";
        }
        catch (Exception e) { return $"{type}: {e.GetType().Name} {e.Message}"; }
    }

    // the real item use (kiln.abilities item_use, Abilities.UseItem's own path) of any item's sequence, with the item as
    // the used item and, with payWithItem, the cost item: a weapon's attack pays its own costs through the game's reader
    private static string RealUse(EntityId bot, SlotId slot, ItemId item, Guid seq, bool payWithItem)
    {
        try
        {
            var ab = typeof(Abilities);
            var table = ab.GetMethod("ItemUseTable", BindingFlags.NonPublic | BindingFlags.Static)!.Invoke(null, ["modattr-lab"]);
            var use = ab.GetMethod("UseResolved", BindingFlags.NonPublic | BindingFlags.Static)!;
            return use.Invoke(null, [table, bot, slot, item, seq, payWithItem, false])?.ToString() ?? "null";
        }
        catch (Exception e) { return $"{e.GetType().Name} {(e.InnerException ?? e).Message}"; }
    }

    private static string Cap(string row) { var c = Capabilities.Get(row); return $"{row}={(c.IsAvailable ? "on" : $"OFF:{c.State}")} {c.ReasonText}"; }
    private void Info(string s) => Log.Info("modattr-lab: INFO " + s);
    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"modattr-lab: {(ok ? "PASS" : "FAIL")} {what}");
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
                case "info": await InfoPart(bot); break;
                case "attr": await AttrPart(bot); break;
                case "regen": await RegenPart(bot); break;
                case "cost": await CostPart(bot); break;
                case "weapons": await WeaponsPart(bot); break;
                case "creature": await CreaturePart(bot); break;
                case "repl": await ReplPart(bot); break;
                default: Info("unknown part " + part); break;
            }
        }
        catch (Exception e) { Check(false, $"{part}: threw {e.GetType().Name}: {e.Message} {e.StackTrace?.Split('\n').FirstOrDefault()}"); }
        finally
        {
            _extra = 0; _extraAny = false; _consume = false; _halfMana = false; _regenMul = 1f;
            foreach (var e in _spawned) try { if (World.Exists(e)) Spawn.Destroy(e); } catch (Exception) { }
            _spawned.Clear();
            Log.Info($"modattr-lab: {part} done: {_pass} PASS, {_fail} FAIL");
            _running = false;
        }
    }

    private void Hooks()
    {
        if (_release != null) return;
        try
        {
            _release = Combat.OnRelease((ref ReleaseEvent e) =>
            {
                var mine = e.Shooter.Value == _bot;
                var game = e.GameCount;
                if ((mine || _extraAny) && e.IsOwnProjectile && !e.IsSkillGated && _extra != 0)
                {
                    e.Count += _extra;
                    e.Spread = 10f;
                    e.Consume = _consume;
                }
                _rel.Enqueue(new Rel(e.Shooter.Value, e.Weapon.Value, e.Ammo.Value, e.SequenceId, e.EventIndex, game, e.Count, e.IsOwnProjectile, e.IsSkillGated, e.EventConsumes, _clock.ElapsedMilliseconds));
            });
        }
        catch (Exception x) { Info("OnRelease: " + x.Message); }
        try
        {
            _cost = Combat.OnCost((ref CostEvent e) =>
            {
                var game = e.GameAmount;
                if (_halfMana && e.Resource == CostResource.Mana && (e.Entity.Value == _bot || e.Entity.IsNone)) e.Amount = game / 2;
                if (e.Resource is CostResource.Mana or CostResource.Stamina)
                    _costs.Enqueue($"{e.Resource} entity {e.Entity} payment {e.IsPayment} item {(e.HasItem ? e.Item.Value.ToString("x8") : "-")} game {game} -> {e.Amount}");
            });
        }
        catch (Exception x) { Info("OnCost: " + x.Message); }
        try
        {
            _regen = Combat.OnRegen((ref RegenEvent e) =>
            {
                if (e.Entity.Value != _bot) return;
                var game = e.GameRate;
                if (e.Pool is RegenPool.Mana or RegenPool.Stamina) e.Rate = game * _regenMul;
                var k = e.Pool.ToString();
                var rate = e.Rate;
                var dt = e.DeltaSeconds;
                _regenSeen.AddOrUpdate(k, (1, game, rate), (_, v) => (v.N + 1, game, rate));
                _regenSum.AddOrUpdate(k, (dt, game * dt, rate * dt), (_, v) => (v.Dt + dt, v.GamePts + game * dt, v.Pts + rate * dt));
            });
        }
        catch (Exception x) { Info("OnRegen: " + x.Message); }
        _calc = Combat.OnDamageCalculated((ref DamageCalculation h) =>
        {
            _hits.Enqueue(new Hit(h.Attacker.Value, h.Target.Value, h.Source.Value, h.Weapon.Value, h.Ammunition.Value, h.Amount, h.GameAmount, h.ProgramId, _clock.ElapsedMilliseconds, h.ImpactId));
        });
    }

    private async Task Steps(int n) { for (var i = 0; i < n; i++) await Context.Scheduler.NextTick(); }
    private async Task Seconds(double s) { var t = _clock.Elapsed.TotalSeconds + s; while (_clock.Elapsed.TotalSeconds < t) await Context.Scheduler.NextTick(); }

    private static string ItemName(uint id) => id == 0 ? "0" : $"{Items.Lookup("0x" + id.ToString("x8"))?.Name ?? "?"}(0x{id:x8})";

    private async Task<EntityId> Make(string template, WorldPosition at, int settle = 10)
    {
        var e = await Spawn.Entity(template, at, 0, new SpawnOptions { Tag = Me, Flags = SpawnFlags.Transient });
        _spawned.Add(e);
        await Steps(settle);
        return e;
    }

    // ---------------------------------------------------------------------------------------------------- info -----
    private async Task InfoPart(EntityId bot)
    {
        Info($"bot {bot} at {World.Position(bot)}; {Cap("combat.mod_attributes")}; {Cap("combat.release")}; {Cap("combat.cost")}; {Cap("combat.regen_rate")}");
        var st = ActionSpeed.Status;
        Info($"ActionSpeed.Available {ActionSpeed.Available} status {st}");
        foreach (var n in new[] { "Weapon_T1_1H_Sword_01", "Weapon_T1_2H_Bow_01", "Weapon_T1_1H_Wand_01_Fire", "Weapon_T1_1H_Wand_02_Ice", "Weapon_T1_2H_Staff_01",
                     "Ammo_T1_Arrow_Flint_lvl5", "Ammo_T1_Arrow_Scrap_lvl10", "Ammo_T1_Spell_Fire_Bolt_lvl5", "Ammo_T1_Spell_Fire_Ball_lvl10", "Ammo_T0_Spell_Fire_Bolt_lvl3", _scroll.GameName })
        {
            var info = Items.Lookup(n);
            var seq = info == null ? null : Content.ItemData.Get(info.Id.Value)?.GetJson("sequences");
            Info($"item {n}: {(info == null ? "not found" : $"0x{info.Id.Value:x8}")} sequences {Short(seq?.ToJsonString(), 900)}");
        }
        var ranged = Spawn.Templates.Where(t => t.Name.StartsWith("Enemy", StringComparison.Ordinal) &&
            (t.Name.Contains("Ranged") || t.Name.Contains("Archer") || t.Name.Contains("Bow") || t.Name.Contains("Range") || t.Name.Contains("Caster") || t.Name.Contains("Mage") || t.Name.Contains("Shaman")))
            .Select(t => t.Name).Take(60);
        Info("ranged enemy templates: " + string.Join(", ", ranged));
        await Steps(1);
        Check(true, "info");
    }

    private static string Short(string? s, int n) => s == null ? "null" : s.Length <= n ? s : s[..n] + "...";

    // ---------------------------------------------------------------------------------------------------- attr -----
    private async Task<InventorySlot?> GiveFind(EntityId bot, string item, uint id, int count = 1)
    {
        var r = await Items.Give(bot, item, count);
        Info($"give {item} x{count}: {r}");
        await Steps(12);
        return Items.Read(bot)?.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item.Value == id);
    }

    private void Select(EntityId bot, int index) => Info($"select hotbar {index}: {GameTree.GameRequest(bot, 5, (uint)index)}");

    private async Task AttrPart(EntityId bot)
    {
        double V() => _echo.Get(bot);
        var v0 = V();
        Info($"echo start {v0} values {_echo.GetValues(bot)}");
        while (_changes.TryDequeue(out _)) { }

        // a status, twice
        for (var round = 1; round <= 2; round++)
        {
            await Abilities.ApplyBuff(bot, _status.Guid, TimeSpan.FromSeconds(4));
            await Steps(20);
            var on = V();
            Check(Math.Abs(on - (v0 + 0.25)) < 1e-6, $"status round {round}: applied, echo {v0} -> {on} (want +0.25)");
            await Seconds(6);
            var off = V();
            Check(off == v0, $"status round {round}: expired, echo {off} (want exactly {v0}); buff left {Abilities.BuffsOf(bot).Count(b => b.ToString().Contains(_status.Id.ToString("x")))}");
        }
        // a status removed early
        await Abilities.ApplyBuff(bot, _status.Guid, TimeSpan.FromSeconds(30));
        await Steps(20);
        var early = V();
        var rm = await Abilities.RemoveBuff(bot, _status.Guid);
        await Steps(20);
        Check(Math.Abs(early - (v0 + 0.25)) < 1e-6 && V() == v0, $"status removed early ({rm}): {early} -> {V()}");

        // a perk on a Kiln sword: unlock its enhancement, select it in the hotbar (equip), select another (unequip)
        var slot = await GiveFind(bot, _sword.GameName, _sword.Id);
        if (Check(slot is { ItemEntity.IsNone: false }, $"the perk sword is in the bot's inventory: slot {slot?.Slot.Inventory}/{slot?.Slot.Index}"))
        {
            var index = slot!.Slot.Index;
            Info($"unlock enhancement: {GameTree.GameRequest(slot.ItemEntity, 4, 1)}");
            Select(bot, index == 0 ? 1 : 0);
            await Steps(24);
            var before = V();
            for (var round = 1; round <= 2; round++)
            {
                Select(bot, index);
                await Steps(30);
                var on = V();
                Check(Math.Abs(on - (before + 0.1)) < 1e-6, $"perk round {round}: sword in hand, echo {before} -> {on} (want +0.1)");
                Select(bot, index == 0 ? 1 : 0);
                await Steps(30);
                var off = V();
                Check(off == before, $"perk round {round}: sword away, echo {off} (want exactly {before})");
            }
        }

        // a ring with EquipBonus.Of(echo)
        var ring = await GiveFind(bot, _ring.GameName, _ring.Id);
        if (Check(ring != null, $"the ring is in the bot's inventory: {ring?.Slot.Inventory}/{ring?.Slot.Index}"))
        {
            var before = V();
            for (var round = 1; round <= 2; round++)
            {
                var r = Items.Read(bot)!.Slots.First(s => !s.IsEmpty && s.Item.Value == _ring.Id);
                var eq = await Items.Equip(bot, r.Slot, EquipmentSlot.Ring0);
                await Steps(30);
                var on = V();
                Check(eq.Ok && Math.Abs(on - (before + 0.15)) < 1e-6, $"ring round {round}: worn ({eq.Ok} {eq.Reason}), echo {before} -> {on} (want +0.15)");
                var un = await Items.Unequip(bot, EquipmentSlot.Ring0);
                await Steps(30);
                var off = V();
                Check(un.Ok && off == before, $"ring round {round}: taken off ({un.Ok} {un.Reason}), echo {off} (want exactly {before})");
            }
        }

        // code: Add and Set, and the changed event
        var a = _echo.Add(bot, 0.5);
        await Steps(4);
        _echo.Add(bot, -0.5);
        await Steps(4);
        Check(V() == v0, $"Add +0.5 then -0.5: {a} then {V()}");
        var changes = new List<string>();
        while (_changes.TryDequeue(out var c)) changes.Add(c);
        Check(changes.Count > 0, $"ModAttributeChangedEvent seen {changes.Count}x: {Short(string.Join(" ", changes), 600)}");
        Info($"echo end {V()} values {_echo.GetValues(bot)}");
    }

    // --------------------------------------------------------------------------------------------------- regen -----
    private int? Res(EntityId e, AbilityResource r) => Abilities.Attributes.Get(e, r);

    // drops the pool to 2, then counts the points it regains over a fixed number of server steps
    private async Task<int> Refill(EntityId bot, AbilityResource r, float mul, int steps)
    {
        _regenMul = mul;
        var cur = Res(bot, r) ?? 0;
        Abilities.Attributes.Add(bot, r, 2 - cur);
        await Steps(1);
        _regenSum.Clear();
        var start = Res(bot, r) ?? 0;
        var t0 = _clock.ElapsedMilliseconds;
        await Steps(steps);
        var end = Res(bot, r) ?? 0;
        _regenMul = 1f;
        var sum = string.Join(" ", _regenSum.Select(k => $"{k.Key}: {k.Value.Dt:0.##} game-s, game {k.Value.GamePts:0.#} pts, hook {k.Value.Pts:0.#} pts"));
        Info($"{r} x{mul}: {start} -> {end} in {steps} steps ({_clock.ElapsedMilliseconds - t0} ms; max {Abilities.Attributes.Max(bot, r)}); integrated [{sum}]");
        return end - start;
    }

    private async Task RegenPart(EntityId bot)
    {
        Info($"stamina {Res(bot, AbilityResource.Stamina)}/{Abilities.Attributes.Max(bot, AbilityResource.Stamina)} mana {Res(bot, AbilityResource.Mana)}/{Abilities.Attributes.Max(bot, AbilityResource.Mana)}");
        foreach (var (r, secs) in new[] { (AbilityResource.Stamina, 120), (AbilityResource.Mana, 450) })
        {
            _regenSeen.Clear();
            var g1 = await Refill(bot, r, 1f, secs);
            var seen1 = string.Join(" ", _regenSeen.Select(k => $"{k.Key}:{k.Value.N}x {k.Value.Game:0.##}->{k.Value.Rate:0.##}"));
            await Steps(30);
            _regenSeen.Clear();
            var g2 = await Refill(bot, r, 2f, secs);
            var seen2 = string.Join(" ", _regenSeen.Select(k => $"{k.Key}:{k.Value.N}x {k.Value.Game:0.##}->{k.Value.Rate:0.##}"));
            var ratio = g1 > 0 ? (double)g2 / g1 : double.NaN;
            Check(g1 > 0 && ratio is > 1.6 and < 2.5, $"OnRegen x2 on {r}: {g1} points without, {g2} with in {secs} steps (ratio {ratio:0.##}); events without [{seen1}] with [{seen2}]");
            await Steps(30);
        }
    }

    // ---------------------------------------------------------------------------------------------------- cost -----
    private async Task CostPart(EntityId bot)
    {
        var max = Abilities.Attributes.Max(bot, AbilityResource.Mana) ?? 0;
        Info($"mana {Res(bot, AbilityResource.Mana)}/{max}");
        var item = Blocks.Find("scroll.item", Me);
        Info($"scroll item block: {item?.GameName} 0x{item?.Id:x8}");
        _scrollItem = item?.Id ?? 0;
        var slot = item == null ? null : await GiveFind(bot, item.GameName, item.Id, 10);
        Check(slot != null, $"scrolls in the bag: {slot?.Count}");
        foreach (var half in new[] { false, true, false })
        {
            _halfMana = half;
            foreach (var how in new[] { "scroll", "cast" })
            {
                Abilities.Attributes.Add(bot, AbilityResource.Mana, max - (Res(bot, AbilityResource.Mana) ?? 0));
                Abilities.ResetCooldown(bot, $"{Me}:scroll");
                Abilities.ResetCooldown(bot, $"{Me}:mana-cast");
                await Steps(20);
                while (_costs.TryDequeue(out _)) { }
                var m0 = Res(bot, AbilityResource.Mana) ?? 0;
                string result;
                if (how == "scroll")
                {
                    var s = Items.Read(bot)?.Slots.FirstOrDefault(x => !x.IsEmpty && x.Item.Value == _scrollItem);
                    result = s == null ? "no scroll" : Abilities.UseItem(bot, s.Slot).ToString();
                }
                else result = Abilities.Cast(bot, $"{Me}:mana-cast") is var cr && cr.Ok ? "Ok" : "refused";
                await Steps(60);
                var m1 = Res(bot, AbilityResource.Mana) ?? 0;
                var seen = new List<string>();
                while (_costs.TryDequeue(out var c)) seen.Add(c);
                var paid = m0 - m1;
                var want = half ? 4 : 8;
                Check(paid == want, $"{how} with OnCost {(half ? "half" : "off")}: {result}, mana {m0} -> {m1} paid {paid} (want {want}); cost reads {seen.Count}: {Short(string.Join(" | ", seen.Distinct()), 500)}");
            }
        }
        _halfMana = false;
        Info(NativeStatus("ResourcesNative"));
    }

    // ------------------------------------------------------------------------------------------------- weapons -----
    private static Guid? GuidOf(JsonNode? n) => n is JsonValue v && v.TryGetValue<string>(out var s) && Guid.TryParse(s, out var g) && g != Guid.Empty ? g : null;

    private static List<(string Trigger, Guid Seq)> Sequences(uint item)
    {
        var r = new List<(string, Guid)>();
        var node = Content.ItemData.Get(item)?.GetJson("sequences");
        if (node is JsonObject o && o.ContainsKey("path")) node = o["value"];
        if (node is not JsonArray a) return r;
        foreach (var x in a)
            if (x is JsonObject e && GuidOf(e["sequence"]) is { } g) r.Add((e["triggeredBy"]?.ToString() ?? "?", g));
        return r;
    }

    private EntityId _doll;
    private uint _scrollItem;

    private double _dollDist;

    private async Task<WorldPosition> Aim(EntityId bot, double dist = 7)
    {
        var p = World.Position(bot)!.Value;
        var botInfo = LabBots.All().FirstOrDefault(b => b.Entity == bot);
        var dollAt = new WorldPosition(p.X, p.Y, p.Z + dist);
        if (!_doll.IsNone && World.Exists(_doll) && _dollDist != dist) { Spawn.Destroy(_doll); _spawned.Remove(_doll); _doll = default; await Steps(5); }
        if (_doll.IsNone || !World.Exists(_doll)) { _doll = await Make(Doll, dollAt, 20); _dollDist = dist; }
        var d = World.Position(_doll) ?? dollAt;
        if (botInfo != null)
        {
            var yaw = MathF.Atan2((float)(d.X - p.X), (float)(d.Z - p.Z));
            var flat = MathF.Sqrt((float)((d.X - p.X) * (d.X - p.X) + (d.Z - p.Z) * (d.Z - p.Z)));
            var pitch = MathF.Atan2((float)(p.Y + 1.7 - (d.Y + 1.2)), flat);
            LabBots.SetCamera(botInfo.Id, new WorldPosition(p.X, p.Y + 1.7, p.Z), Quaternion.CreateFromYawPitchRoll(yaw, pitch, 0));
            LabBots.SetReady(botInfo.Id, true);
        }
        Info($"bot at {p}, doll {_doll} at {d}");
        return d;
    }

    private sealed record Shot(int Releases, int Extras, int Hits, int HitsOnDoll, long SeqMs, string Seqs, string HitText, string RelText, int Sources, int Impacts = 0, string Projectiles = "", int DollDamage = 0, string Use = "", string Costs = "");

    // one use of a sequence with the item as the used item; watches `steps` steps
    private async Task<Shot> Use(EntityId bot, Guid seq, InventorySlot slot, int steps, bool real = false)
    {
        while (_rel.TryDequeue(out _)) { }
        while (_hits.TryDequeue(out _)) { }
        while (_costs.TryDequeue(out _)) { }
        if (!_doll.IsNone) Combat.SetHealth(_doll, Combat.GetHealth(_doll)?.Max ?? 1000);
        await Steps(2);
        var hp0 = _doll.IsNone ? 0 : Combat.GetHealth(_doll)?.Current ?? 0;
        string how;
        if (real) how = "item_use: " + RealUse(bot, slot.Slot, slot.Item, seq, true);
        else how = PlayerStates.Diagnostics.LabUseItem(bot, Abilities.IdOf(seq), PlayerStateId.ActionPrimary, slot.Slot.Value, slot.Item.Value) ? "lab_use_item: ok" : "lab_use_item: refused";
        if (how.EndsWith("refused") || (real && !how.EndsWith("Started"))) return new Shot(-1, 0, 0, 0, 0, how, "", "", 0, Use: how);
        var seqs = new List<string>();
        var proj = new Dictionary<uint, string>();
        var origin = World.Position(bot) ?? default;
        uint last = 0;
        long t0 = _clock.ElapsedMilliseconds, busyUntil = 0;
        for (var i = 0; i < steps; i++)
        {
            await Steps(1);
            var s = Abilities.SequenceOf(bot);
            var id = s?.Sequence ?? 0;
            if (id != last) { seqs.Add($"{id:x8}@{_clock.ElapsedMilliseconds - t0}"); last = id; }
            if (id != 0) busyUntil = _clock.ElapsedMilliseconds - t0;
            if (i < 60)
                foreach (var f in new[] { "Arrow", "Projectile", "Bolt", "Fireball", "Missile" })
                    foreach (var pe in Spawn.FindByName(f, origin, 25, 32))
                        if (pe != _doll && Spawn.Inspect(pe) is { } pi && (pi.TemplateName?.StartsWith("Weapon") != true))
                        {
                            var dx = pi.Position.X - origin.X; var dz = pi.Position.Z - origin.Z;
                            proj[pe.Value] = $"{pi.TemplateName}@{Math.Atan2(dx, dz) * 180 / Math.PI:0.#}deg/{Math.Sqrt(dx * dx + dz * dz):0.#}m";
                        }
        }
        var rels = new List<Rel>();
        while (_rel.TryDequeue(out var r)) rels.Add(r);
        var hits = new List<Hit>();
        while (_hits.TryDequeue(out var h)) hits.Add(h);
        var mine = rels.Where(r => r.Shooter == bot.Value).ToList();
        var hp1 = _doll.IsNone ? 0 : Combat.GetHealth(_doll)?.Current ?? 0;
        var costList = new List<string>();
        while (_costs.TryDequeue(out var cc)) costList.Add(cc);
        var relText = string.Join("; ", mine.Take(6).Select(r => $"w {ItemName(r.Weapon)} a {ItemName(r.Ammo)} seq {r.Seq:x8} ev {r.Index} game {r.Game} -> {r.Count} own {r.Own} gated {r.Gated} consumes {r.Consumes} @{r.Ms - t0}"));
        var mineHits = hits.Where(h => h.Attacker == bot.Value).ToList();
        var hitText = string.Join("; ", mineHits.Take(8).Select(h => $"target {h.Target}{(h.Target == _doll.Value ? "(doll)" : "")} src {h.Source} imp {h.Impact} w {ItemName(h.Weapon)} a {ItemName(h.Ammo)} amt {h.Amount}/{h.Game} prog {h.Program:x8} @{h.Ms - t0}"));
        return new Shot(mine.Count, mine.Sum(r => Math.Max(0, r.Count - r.Game)), mineHits.Count, mineHits.Count(h => h.Target == _doll.Value), busyUntil,
            string.Join(" ", seqs), hitText, relText, mineHits.Select(h => h.Source).Distinct().Count(),
            mineHits.Select(h => (h.Impact, h.Source)).Distinct().Count(), string.Join(" ", proj.Select(kv => $"{kv.Key}:{kv.Value}")),
            hp0 - hp1, how, string.Join(" | ", costList.Distinct()));
    }

    private async Task<InventorySlot?> Ensure(EntityId bot, string name, int count)
    {
        var info = Items.Lookup(name);
        if (info == null) { Info($"{name}: no such item"); return null; }
        var have = Items.Read(bot)?.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == info.Id);
        return have ?? await GiveFind(bot, name, info.Id.Value, count);
    }

    private static Guid? PrimaryOf(string name) =>
        Items.Lookup(name) is { } i ? Sequences(i.Id.Value).Where(s => s.Trigger == "Primary").Select(s => (Guid?)s.Seq).FirstOrDefault() : null;

    // one weapon: in hand (and its ammo equipped), its attack started with `used` as the used item, at the doll
    private async Task Attack(EntityId bot, string kind, string weapon, string? ammo, EquipmentSlot? ammoSlot, ActionKind? speedKind,
        string seqFrom, bool usedIsAmmo, (int Extra, double Speed, bool Consume, bool Real, bool Half)[] runs)
    {
        var w = await Ensure(bot, weapon, 1);
        if (!Check(w != null, $"{kind}: {weapon} in the bot's inventory {w?.Slot.Inventory}/{w?.Slot.Index}")) return;
        Select(bot, w!.Slot.Index);
        InventorySlot? a = null;
        if (ammo != null)
        {
            a = await Ensure(bot, ammo, 40);
            if (a != null && ammoSlot is { } es)
            {
                var eq = await Items.Equip(bot, a.Slot, es);
                Info($"{kind}: {ammo} equipped in {es}: {eq.Ok} {eq.Reason}");
            }
        }
        await Steps(20);
        await Aim(bot, kind == "sword" ? 1.8 : 6);
        if (PrimaryOf(seqFrom) is not { } seq) { Check(false, $"{kind}: {seqFrom} has no Primary sequence"); return; }
        var ammoId = ammo == null ? 0u : Items.Lookup(ammo)?.Id.Value ?? 0;
        foreach (var (extra, speed, consume, real, half) in runs)
        {
            if (speedKind is { } k) { if (speed == 1.0) ActionSpeed.Clear(bot, k); else ActionSpeed.Set(bot, k, speed); }
            _extra = extra;
            _consume = consume;
            await Steps(10);
            var used = usedIsAmmo ? Items.Read(bot)!.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item.Value == ammoId)
                                  : Items.Read(bot)!.Slots.FirstOrDefault(s => !s.IsEmpty && s.Item == w.Item);
            if (used == null) { Check(false, $"{kind}: the used item is gone"); continue; }
            _halfMana = half;
            var maxMana = Abilities.Attributes.Max(bot, AbilityResource.Mana) ?? 0;
            Abilities.Attributes.Add(bot, AbilityResource.Mana, maxMana - (Res(bot, AbilityResource.Mana) ?? 0));
            await Steps(3);
            var mana0 = Res(bot, AbilityResource.Mana) ?? 0;
            var ammo0 = ammoId == 0 ? 0 : Items.Read(bot)?.Count(new ItemId(ammoId)) ?? 0;
            var shot = await Use(bot, seq, used, 150, real);
            var mana1 = Res(bot, AbilityResource.Mana) ?? 0;
            _halfMana = false;
            var ammo1 = ammoId == 0 ? 0 : Items.Read(bot)?.Count(new ItemId(ammoId)) ?? 0;
            var tag = $"{kind} (seq {seq} of {seqFrom}, used {(usedIsAmmo ? "ammo" : "weapon")}, {shot.Use}) extra {extra} consume {consume} half {half} speed {speed} (ActionSpeed.Get {(speedKind is { } kk ? ActionSpeed.Get(bot, kk) : 1)})";
            Info($"{tag}: releases {shot.Releases} extras {shot.Extras} hits {shot.Hits} on doll {shot.HitsOnDoll} impacts {shot.Impacts} sources {shot.Sources} busy {shot.SeqMs} ms seqs [{shot.Seqs}] ammo {ammo0}->{ammo1} doll damage {shot.DollDamage} mana {mana0}->{mana1} projectiles {shot.Projectiles}");
            Info($"{kind}   costs: {Short(shot.Costs, 600)}");
            Info($"{kind}   releases: {shot.RelText}");
            Info($"{kind}   hits: {shot.HitText}");
            _results.Add((kind + (real ? "/real" : "") + (half ? "/half" : ""), extra, speed, consume, shot, ammo0 - ammo1, mana0 - mana1));
            await Steps(20);
        }
        _extra = 0; _consume = false;
        if (speedKind is { } c) ActionSpeed.Clear(bot, c);
    }

    private readonly List<(string Kind, int Extra, double Speed, bool Consume, Shot Shot, int Spent, int Mana)> _results = [];

    private async Task WeaponsPart(EntityId bot)
    {
        _results.Clear();
        var one = new[] { (0, 1.0, false, false, false), (0, 1.0, false, true, false) };
        var ranged = new[] { (0, 1.0, false, false, false), (2, 1.0, false, false, false), (2, 1.0, true, false, false), (0, 2.0, false, false, false),
                             (0, 1.0, false, true, false), (2, 1.0, false, true, false), (0, 2.0, false, true, false), (0, 1.0, false, true, true), (0, 1.0, false, true, false) };
        await Attack(bot, "sword", "Weapon_T1_1H_Sword_01", null, null, ActionKind.Melee, "Weapon_T1_1H_Sword_01", false, one);
        await Attack(bot, "wand", "Weapon_T1_1H_Wand_01_Fire", null, null, ActionKind.Wand, "Weapon_T1_1H_Wand_01_Fire", false, ranged);
        await Attack(bot, "staff", "Weapon_T1_2H_Staff_01", "Ammo_T1_Spell_Fire_Bolt_lvl5", EquipmentSlot.Spell, ActionKind.Staff, "Ammo_T1_Spell_Fire_Bolt_lvl5", false, ranged);
        await Attack(bot, "staff-ammo", "Weapon_T1_2H_Staff_01", "Ammo_T1_Spell_Fire_Bolt_lvl5", EquipmentSlot.Spell, ActionKind.Staff, "Ammo_T1_Spell_Fire_Bolt_lvl5", true, one);
        await Attack(bot, "bow", "Weapon_T1_2H_Bow_01", "Ammo_T1_Arrow_Flint_lvl5", EquipmentSlot.Arrow, ActionKind.Bow, "Ammo_T1_Arrow_Flint_lvl5", false, ranged);
        await Attack(bot, "bow-ammo", "Weapon_T1_2H_Bow_01", "Ammo_T1_Arrow_Flint_lvl5", EquipmentSlot.Arrow, ActionKind.Bow, "Ammo_T1_Arrow_Flint_lvl5", true, one);
        foreach (var g in _results.GroupBy(r => r.Kind))
        {
            var b = g.FirstOrDefault(r => r.Extra == 0 && r.Speed == 1.0);
            Info($"summary {g.Key}: " + string.Join(" | ", g.Select(r => $"extra {r.Extra}{(r.Consume ? " consume" : "")} speed {r.Speed}: rel {r.Shot.Releases} +{r.Shot.Extras} hits {r.Shot.HitsOnDoll}/{r.Shot.Impacts} imp dmg {r.Shot.DollDamage} spent {r.Spent} mana {r.Mana} busy {r.Shot.SeqMs}")));
        }
        Info(NativeStatus("ResourcesNative"));
        Info(NativeStatus("ReleaseNative"));
    }

    // ---------------------------------------------------------------------------------------------------- repl -----
    // values the server sends over kiln:attributes: the lab script's stand-in peer decodes them; this logs what it must see
    private async Task ReplPart(EntityId bot)
    {
        Info($"repl: entity {bot.Value} id 0x{_echo.Id.Value:x8} start {_echo.Get(bot)}");
        await Seconds(2);
        _echo.Add(bot, 0.5);
        await Steps(10);
        Info($"repl: expect {_echo.Get(bot)}");
        await Seconds(2);
        _echo.Add(bot, -0.5);
        await Steps(10);
        Info($"repl: expect {_echo.Get(bot)}");
        await Seconds(2);
        await Abilities.ApplyBuff(bot, _status.Guid, TimeSpan.FromSeconds(3));
        await Steps(20);
        Info($"repl: expect {_echo.Get(bot)} (status)");
        await Seconds(5);
        Info($"repl: expect {_echo.Get(bot)} (expired)");
        Check(true, "repl values logged");
    }

    // ------------------------------------------------------------------------------------------------ creature -----
    private async Task CreaturePart(EntityId bot)
    {
        var p = World.Position(bot)!.Value;
        var all = Spawn.Templates.Where(t => t.Kind == TemplateKind.Creature &&
            (t.Name.Contains("Ranged", StringComparison.OrdinalIgnoreCase) || t.Name.Contains("Archer", StringComparison.OrdinalIgnoreCase) ||
             t.Name.Contains("Bow", StringComparison.OrdinalIgnoreCase) || t.Name.Contains("Range", StringComparison.OrdinalIgnoreCase))).Select(t => t.Name).ToList();
        Info($"creature templates ({all.Count}): {Short(string.Join(", ", all), 1200)}");
        var names = all.Where(n => !n.Contains("Boss") && !n.Contains("Dummy")).OrderBy(n => n.Contains("Scavenger") ? 0 : 1).Take(2).ToList();
        Info("ranged candidates: " + string.Join(", ", names));
        var maxHp = Combat.GetHealth(bot)?.Max ?? 100;
        foreach (var extra in new[] { 0, 2 })
        {
            foreach (var name in names.Take(2))
            {
                _extra = extra;
                _extraAny = true;
                while (_rel.TryDequeue(out _)) { }
                while (_hits.TryDequeue(out _)) { }
                var e = await Make(name, new WorldPosition(p.X + 12, p.Y, p.Z), 5);
                for (var i = 0; i < 20; i++) { Combat.SetHealth(bot, maxHp); await Seconds(1); }
                Spawn.Destroy(e);
                _spawned.Remove(e);
                var rels = new List<Rel>();
                while (_rel.TryDequeue(out var r)) rels.Add(r);
                var hits = new List<Hit>();
                while (_hits.TryDequeue(out var h)) hits.Add(h);
                var his = rels.Where(r => r.Shooter == e.Value).ToList();
                var onBot = hits.Where(h => h.Target == bot.Value && h.Attacker == e.Value).ToList();
                Info($"creature {name} extra {extra}: releases {his.Count} (game {his.Sum(r => r.Game)} -> {his.Sum(r => r.Count)}) hits on bot {onBot.Count} sum {onBot.Sum(h => h.Amount)} sources {onBot.Select(h => h.Source).Distinct().Count()}");
                Info($"creature   releases: {string.Join("; ", his.Take(4).Select(r => $"w {ItemName(r.Weapon)} a {ItemName(r.Ammo)} seq {r.Seq:x8} ev {r.Index} {r.Game}->{r.Count} own {r.Own}"))}");
                Info($"creature   hits: {string.Join("; ", onBot.Take(6).Select(h => $"src {h.Source} w {h.Weapon} a {h.Ammo} amt {h.Amount}"))}");
                if (onBot.Count > 0) Check(onBot.All(h => h.Weapon == 0 && h.Ammo == 0), $"creature {name}'s hits on the bot: Weapon and Ammunition 0 ({onBot.Count} hits)");
            }
        }
        _extra = 0; _extraAny = false;
        // a melee creature's hit
        while (_hits.TryDequeue(out _)) { }
        var v = await Make("Enemy_Vukah_Melee", new WorldPosition(p.X + 3, p.Y, p.Z), 5);
        for (var i = 0; i < 15; i++) { Combat.SetHealth(bot, maxHp); await Seconds(1); }
        var vh = new List<Hit>();
        while (_hits.TryDequeue(out var h)) if (h.Target == bot.Value && h.Attacker == v.Value) vh.Add(h);
        Info($"vukah hits on bot: {string.Join("; ", vh.Take(6).Select(h => $"src {h.Source} w {h.Weapon} a {h.Ammo} amt {h.Amount}"))}");
        Check(vh.Count > 0 && vh.All(h => h.Weapon == 0 && h.Ammo == 0), $"a Vukah's melee hits on the bot ({vh.Count}): Weapon 0 and Ammunition 0");
    }
}
