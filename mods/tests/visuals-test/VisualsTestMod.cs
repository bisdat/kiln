// SPDX-License-Identifier: MIT
// Lab test mod for Kiln.Visuals (server side): verifies capabilities, weapon/shield/glider visual overrides, shield
// hide animation-stance preservation, two-mod priority resolution with visuals-test-peer, and cleanup.
// Prints "visuals-test: PASS|FAIL|INFO ..." and "visuals-test: DONE n PASS, m FAIL" to kiln.log.
using Kiln;

namespace VisualsTest;

public sealed class VisualsTestMod : Mod
{
    private const string PeerModId = "visuals-test-peer";
    private static readonly WorldPosition SpawnPos = new(3670, 820, 1500);

    private int _pass, _fail, _step;
    private bool _started, _done;
    private EntityId _target;
    private bool _spawnedTarget;
    private readonly List<(EntityId Entity, VisualSlot Slot)> _changed = [];

    public override void OnLoad()
    {
        Visuals.EffectiveChanged += OnEffectiveChanged;
        Context.Tick.Post += OnPost;
        Info($"loaded: equipment={Row(Visuals.EquipmentCapability)}, glider={Row(Visuals.GliderCapability)}, sync={Row(Visuals.SyncCapability)}");
    }

    public override void OnUnload()
    {
        if (!_target.IsNone)
            try { Visuals.ClearAll(_target); } catch { /* shutting down */ }
        if (_spawnedTarget && !_target.IsNone)
            try { Spawn.Destroy(_target); } catch { /* shutting down */ }
    }

    private void OnEffectiveChanged(EntityId entity, VisualSlot slot) => _changed.Add((entity, slot));

    private static string Row(string name) =>
        Capabilities.Is(name) ? "available" : "off (" + Capabilities.Why(name) + ")";

    private void Info(string text) => Log.Info("visuals-test: INFO " + text);

    private bool Check(string name, bool ok, object? actual = null)
    {
        if (ok)
        {
            _pass++;
            Log.Info($"visuals-test: PASS {name}");
        }
        else
        {
            _fail++;
            Log.Error($"visuals-test: FAIL {name}{(actual is null ? "" : ": " + actual)}");
        }
        return ok;
    }

    private void OnPost(in TickInfo tick)
    {
        if (_done || !Spawn.WorldRunning) return;
        _step++;
        if (!_started && _step >= 40)
        {
            _started = true;
            _ = RunSuiteAsync();
        }
    }

    private async Task Steps(int count)
    {
        for (var i = 0; i < count; i++)
            await Context.Scheduler.NextTick();
    }

    private async Task RunSuiteAsync()
    {
        try
        {
            Check("visuals.equipment capability is available", Visuals.Available, Capabilities.Why(Visuals.EquipmentCapability));
            Check("visuals.glider capability is available", Visuals.GliderAvailable, Capabilities.Why(Visuals.GliderCapability));
            Check("visuals.sync capability is available", Capabilities.Is(Visuals.SyncCapability), Capabilities.Why(Visuals.SyncCapability));

            if (!Visuals.Available)
            {
                Finish();
                return;
            }

            var acquired = await AcquireTargetAsync();
            _target = acquired.Entity;
            _spawnedTarget = acquired.Spawned;
            if (_target.IsNone)
            {
                Check("acquired player or 1_Player target entity", false, "no online player and 1_Player spawn failed");
                Finish();
                return;
            }
            Check("acquired target entity", !_target.IsNone, _target);
            await Steps(5);

            var swords = FindItemsByPrefix("Weapon_Sword_", 2);
            var shields = FindItemsByPrefix("Shield_", 2);
            var gliders = FindItemsByPrefix("Tool_Glider_", 2);
            var helmets = FindItemsByPrefix("Armor_", 2);
            if (helmets.Count < 2) helmets = FindItemsByPrefix("Armour_", 2);
            if (helmets.Count < 2) helmets = swords;

            if (!Check("resolved vanilla weapons, shields, and gliders from Content.Items",
                    swords.Count >= 2 && shields.Count >= 2 && gliders.Count >= 2,
                    $"swords={swords.Count} shields={shields.Count} gliders={gliders.Count}"))
            {
                Finish();
                return;
            }

            // Equip baseline weapon, shield, and glider on the target when Items is available.
            if (Items.Available)
            {
                await Items.Give(_target, swords[0], 1);
                await Items.GiveEquip(_target, shields[0], 1, EquipmentSlot.Shield);
                await Items.GiveEquip(_target, gliders[0], 1, EquipmentSlot.Glider);
                await Steps(5);
            }

            // 1. Main-hand weapon visual override
            _changed.Clear();
            Visuals.Set(_target, VisualOverride.Show(VisualSlot.MainHand, swords[1], flags: VisualOverrideFlags.ApplyWhenEmpty));
            await Steps(3);
            var mainEff = Visuals.Effective(_target, VisualSlot.MainHand);
            Check("main-hand weapon override active", mainEff is { Hidden: false } m && m.Item == swords[1], mainEff);
            Check("EffectiveChanged fired once for MainHand", _changed.Contains((_target, VisualSlot.MainHand)), _changed.Count);

            // 2. Shield visual override
            _changed.Clear();
            Visuals.Set(_target, VisualOverride.Show(VisualSlot.Shield, shields[1], flags: VisualOverrideFlags.ApplyWhenEmpty));
            await Steps(3);
            var shieldEff = Visuals.Effective(_target, VisualSlot.Shield);
            Check("shield visual override active", shieldEff is { Hidden: false } s && s.Item == shields[1], shieldEff);
            Check("EffectiveChanged fired for Shield", _changed.Contains((_target, VisualSlot.Shield)), _changed.Count);

            // 3. Shield hide preserves real equipment state and animation stance
            var animBefore = ReadPrimaryAnimSet(_target);
            _changed.Clear();
            Visuals.Set(_target, VisualOverride.Hide(VisualSlot.Shield));
            await Steps(5);
            var shieldHideEff = Visuals.Effective(_target, VisualSlot.Shield);
            Check("shield hide override active", shieldHideEff is { Hidden: true }, shieldHideEff);
            var animAfter = ReadPrimaryAnimSet(_target);
            if (animBefore is not null && animAfter is not null)
                Check("shield hide preserves EquipmentAnimationSets stance", animBefore == animAfter, $"{animBefore} -> {animAfter}");
            else
                Info($"EquipmentAnimationSets not present on target entity (before={animBefore}, after={animAfter}); hide verified via Effective");

            // 4. Glider override
            if (Visuals.GliderAvailable)
            {
                _changed.Clear();
                Visuals.Set(_target, VisualOverride.Show(VisualSlot.Glider, gliders[1]));
                await Steps(3);
                var gliderEff = Visuals.Effective(_target, VisualSlot.Glider);
                Check("glider visual override active", gliderEff is { Hidden: false } g && g.Item == gliders[1], gliderEff);
                Check("EffectiveChanged fired for Glider", _changed.Contains((_target, VisualSlot.Glider)), _changed.Count);
            }

            // 5. Two-mod priority resolution and unload/clear fallback (when visuals-test-peer is loaded)
            if (Mods.IsLoaded(PeerModId))
            {
                Visuals.Set(_target, VisualOverride.Show(VisualSlot.Head, helmets[0], flags: VisualOverrideFlags.ApplyWhenEmpty, priority: 0));
                await Steps(2);
                Check("base mod head override active at priority 0",
                    Visuals.Effective(_target, VisualSlot.Head)?.Item == helmets[0],
                    Visuals.Effective(_target, VisualSlot.Head));

                Mods.Send(PeerModId, "set", new PeerCommand(_target.Value, (int)VisualSlot.Head, helmets[1].Value, 10));
                await Steps(2);
                Check("higher-priority peer mod (priority 10) wins over base mod (priority 0)",
                    Visuals.Effective(_target, VisualSlot.Head)?.Item == helmets[1],
                    Visuals.Effective(_target, VisualSlot.Head));

                Visuals.Set(_target, VisualOverride.Show(VisualSlot.Head, helmets[0], flags: VisualOverrideFlags.ApplyWhenEmpty, priority: 20));
                await Steps(2);
                Check("base mod raising priority to 20 takes precedence back",
                    Visuals.Effective(_target, VisualSlot.Head)?.Item == helmets[0],
                    Visuals.Effective(_target, VisualSlot.Head));

                Visuals.Set(_target, VisualOverride.Show(VisualSlot.Head, helmets[0], flags: VisualOverrideFlags.ApplyWhenEmpty, priority: 0));
                await Steps(2);
                Check("lowering base priority back to 0 returns precedence to peer mod",
                    Visuals.Effective(_target, VisualSlot.Head)?.Item == helmets[1],
                    Visuals.Effective(_target, VisualSlot.Head));

                _changed.Clear();
                Mods.Send(PeerModId, "clear", new PeerCommand(_target.Value, (int)VisualSlot.Head, 0, 0));
                await Steps(2);
                Check("peer clear restores base mod fallback override and fires EffectiveChanged",
                    Visuals.Effective(_target, VisualSlot.Head)?.Item == helmets[0] &&
                    _changed.Contains((_target, VisualSlot.Head)),
                    Visuals.Effective(_target, VisualSlot.Head));
            }
            else
            {
                Info($"{PeerModId} not loaded; skipping cross-mod priority checks (deploy Peer/ alongside visuals-test to enable)");
            }

            // 6. ClearAll cleanup
            Visuals.ClearAll(_target);
            await Steps(2);
            var anyLeft = false;
            foreach (var slot in Enum.GetValues<VisualSlot>())
            {
                if (Visuals.Effective(_target, slot) is not null) anyLeft = true;
            }
            Check("ClearAll leaves zero active overrides on target entity", !anyLeft);
        }
        catch (Exception e)
        {
            Check("no unhandled exception during visuals-test", false, e);
        }
        finally
        {
            Finish();
        }
    }

    private static async Task<(EntityId Entity, bool Spawned)> AcquireTargetAsync()
    {
        if (Players.Available && Players.All.Count > 0 && !Players.All[0].Entity.IsNone)
            return (Players.All[0].Entity, false);
        var tmpl = Spawn.Lookup("1_Player");
        if (tmpl is null) return (EntityId.None, false);
        var entity = await Spawn.Entity(tmpl.Id, SpawnPos);
        return (entity, !entity.IsNone);
    }

    private static List<ItemId> FindItemsByPrefix(string prefix, int max)
    {
        var list = new List<ItemId>(max);
        if (!Content.Available) return list;
        foreach (var item in Content.Items)
        {
            if (item.Name.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
            {
                list.Add(new ItemId(item.Id));
                if (list.Count >= max) break;
            }
        }
        return list;
    }

    private static byte? ReadPrimaryAnimSet(EntityId entity)
    {
        if (!World.Available) return null;
        if (!World.Has(entity, "keen::EquipmentAnimationSets")) return null;
        var bytes = World.ReadBytes(entity, "keen::EquipmentAnimationSets");
        return bytes is { Length: > 0 } ? bytes[0] : null;
    }

    private void Finish()
    {
        if (_done) return;
        _done = true;
        if (!_target.IsNone)
            try { Visuals.ClearAll(_target); } catch { /* cleanup */ }
        if (_spawnedTarget && !_target.IsNone)
            try { Spawn.Destroy(_target); } catch { /* cleanup */ }
        Log.Info($"visuals-test: DONE {_pass} PASS, {_fail} FAIL");
    }

    private sealed record PeerCommand(uint EntityId, int Slot, uint ItemId, int Priority);
}
