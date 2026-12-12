// SPDX-License-Identifier: MIT
// Players.SetInvisible (since 0.2.0-dev.32.37, More Spells' Greater Invisibility, K14): a player nobody sees, through the
// game's own path, so every client sees it, one without Kiln too. RE: docs/re/player-state.md "Invisible players".
//
// The game's path: Actor.defaultVisibleState false makes actor_simulation_start OR the Invisible state flag
// (keen::actor::StateFlag.Invisible, 47) into Actor.currentState every step. actor_hide (server and every client's
// prediction) sets Hide.isHidden from that flag, and Hide is a replicated component (a server program writes it and the
// client world's render programs read it), so every client hides the body, head, hair and armour
// (render_equipment_models_ag2 draws all 24 visual slots from RenderEquipment), the VFX (update_vfx) and the entity's
// sounds (play_audio_component) of that player. The held weapons and the items on the back or hip are entities of
// their own (Equipment.equipmentVisuals: VisualEquipment, a DespawnLink to the player, drawn by dynamic_render_model)
// without an Actor, so actor_hide leaves them drawn: Kiln hides them with a tracked write of their Hide.isHidden
// (replicated, so every client), under kiln.players' own declared name (native/services/players/players.cpp), every
// step while held (a weapon drawn or swapped is a new entity), and shows the ones it hid again at the end.
// NetworkActor carries currentState, so clients also see the flag in ClientActor. actor_collider_from_state picks
// ColliderMode.Invisible, whose colliders are the player's Default ones on the 1_Player template (Combat, Solid +
// BlockCamera, Steering): nothing about hits or movement changes. The game never clears the flag itself for a player
// (its template's defaultVisibleState is true): Kiln clears it when it lets go. No AI program reads the flag: enemies
// still see an invisible player (Combat.Shelter is the enemy side).
//
// Kiln writes defaultVisibleState raw (the game neither saves nor sends it; it reads it in the coming step) from the
// service tick at the start of a step, and again every 30 steps in case something put it back.
using System.Buffers.Binary;

namespace Kiln;

public static partial class Players
{
    /// <summary>Kiln.Players' row: <see cref="SetInvisible"/> works on this build (kiln.world is here and the game's
    /// reflection has Actor.defaultVisibleState, Actor.currentState and StateFlag.Invisible). Since 0.2.0-dev.32.37.</summary>
    internal const string InvisibleCapability = "players.invisible";

    private static readonly object InvisibleGate = new();
    // who holds each player invisible (a loaded mod "mod:<owner>", a status "status:<tag>"), and who they were when it started:
    // an entity id names another player after a leave and a join
    private static readonly Dictionary<uint, InvisibleHold> InvisibleHolds = new();
    // players whose hold ended: made visible again at the next step (if they are still the same player), with the weapon
    // and back-item entities Kiln hid
    private static readonly Dictionary<uint, (ulong SteamId, string Name, uint[] Visuals)> InvisibleEnding = new();
    // kiln.players' declared name for its tracked writes (native/services/players/players.cpp declare_invisible_writes)
    private const string InvisibleWho = "kiln.players";
    private static bool _visualsSaid, _visualsOff;
    private static readonly HashSet<ModContext> InvisibleMods = new(ReferenceEqualityComparer.Instance);
    private static IDisposable? _invisibleTick;
    private static InvisibleLayout? _invisibleLayout;
    private static string _invisibleWhy = "";
    private static bool _invisibleResolved, _invisibleLowered;

    private sealed class InvisibleHold(ulong steamId, string name)
    {
        public readonly HashSet<string> Keys = new(StringComparer.Ordinal);
        public readonly ulong SteamId = steamId;
        public readonly string Name = name;
        public bool Applied;
        public ulong LastWrite;
        // the weapon and back-item entities Kiln hid, and the step of the last write asked for each
        public readonly Dictionary<uint, ulong> Visuals = new();
    }

    /// <summary>Where the game keeps what Kiln writes, from the running build's reflection (never a fixed offset).</summary>
    internal sealed record InvisibleLayout(int DefaultVisible, int CurrentState, int InvisibleBit)
    {
        /// <summary>The weapon and back-item entities: Equipment.equipmentVisuals (Count entries of Stride bytes from
        /// Offset, the entity id at Entity in each) and Hide.isHidden; null when this build's reflection differs (the body
        /// alone is hidden then).</summary>
        internal VisualsLayout? Visuals { get; init; }

        internal static InvisibleLayout? Resolve(Func<string, GameType?> find, out string why)
        {
            if (find("keen::ecs::Actor") is not { Kind: GameTypeKind.Struct } actor)
            {
                why = "the game's reflection has no keen::ecs::Actor";
                return null;
            }
            if (actor.Field("defaultVisibleState") is not { } visible || visible.Type.Size != 1)
            {
                why = "keen::ecs::Actor has no one-byte defaultVisibleState on this build";
                return null;
            }
            if (actor.Field("currentState") is not { } state || state.Type.Size != 8)
            {
                why = "keen::ecs::Actor has no 8-byte currentState on this build";
                return null;
            }
            var bit = find("keen::actor::StateFlag")?.EnumValues.Where(v => v.Name == "Invisible").Select(v => (long?)v.Value).FirstOrDefault();
            if (bit is not (>= 0 and < 64))
            {
                why = "keen::actor::StateFlag has no Invisible flag on this build";
                return null;
            }
            why = "";
            VisualsLayout? visuals = null;
            if (find("keen::ecs::Equipment") is { Kind: GameTypeKind.Struct } equipment && equipment.Field("equipmentVisuals") is { } list &&
                list.Type.Resolved is { Kind: GameTypeKind.StaticArray, ArrayLength: > 0 } array && array.Inner?.Resolved is { Size: > 0 } item &&
                item.Field("entityId") is { } id && id.Type.Size == 4 &&
                find("keen::ecs::Hide") is { Kind: GameTypeKind.Struct } hide && hide.Field("isHidden") is { } hidden && hidden.Type.Size == 1)
                visuals = new VisualsLayout(list.Offset, array.ArrayLength, item.Size, id.Offset, hidden.Offset);
            return new InvisibleLayout(visible.Offset, state.Offset, (int)bit.Value) { Visuals = visuals };
        }
    }

    internal sealed record VisualsLayout(int Offset, int Count, int Stride, int Entity, int Hidden);

    private static InvisibleLayout? LayoutForInvisible()
    {
        lock (InvisibleGate)
        {
            if (_invisibleResolved) return _invisibleLayout;
            if (!GameTypes.Available)
            {
                _invisibleWhy = "kiln.types has not read the game's reflection yet";
                return null;
            }
            _invisibleLayout = InvisibleLayout.Resolve(GameTypes.Find, out _invisibleWhy);
            _invisibleResolved = true;
            return _invisibleLayout;
        }
    }

    /// <summary>players.invisible in the capability registry (from PlayersCaps.Report).</summary>
    internal static void ReportInvisibleCapability()
    {
        if (!World.Available)
        {
            ServiceCaps.Static(InvisibleCapability, false, CapabilityReason.ServiceMissing, "kiln.world is not loaded", "kiln.world");
            _invisibleLowered = true;
            return;
        }
        if (LayoutForInvisible() is null)
        {
            if (!GameTypes.Available) ServiceCaps.Session(InvisibleCapability, false, "waits for kiln.types (the game's reflection)", "kiln.world");
            else ServiceCaps.Report(InvisibleCapability, CapabilityState.Unavailable, CapabilityReason.SymbolMissing, _invisibleWhy);
            _invisibleLowered = true;
            return;
        }
        if (_invisibleLowered || !Capabilities.Is(InvisibleCapability))
        {
            ServiceCaps.Static(InvisibleCapability, true, CapabilityReason.None, "");
            _invisibleLowered = false;
        }
    }

    /// <summary>Makes <paramref name="player"/> invisible to everyone, or visible again (since 0.2.0-dev.32.37): the
    /// game's own invisibility, so every client sees it, a game without Kiln included. The body, head, hair, armour,
    /// held weapons, shield and the items on the back or hip, the VFX on the player and their sounds are not drawn or
    /// played; the player's own Kiln client still draws all of them faintly (the game's dissolve, evenly over every part)
    /// so they can play, and a client without Kiln shows them nothing of themselves either.</summary>
    /// <remarks>
    /// <para>Each mod has its own say: the player is invisible while any mod (or a status with <c>"invisible": true</c>)
    /// holds them so. <c>SetInvisible(player, true)</c> twice is one hold; <c>false</c> lets go of the calling mod's.
    /// Every hold of a mod ends when it unloads, and every hold on a player when they leave; nothing ends at death:
    /// that is the mod's choice.</para>
    /// <para>Only the look: enemies still see, chase and hit an invisible player (the game's AI does not read the
    /// state). For "enemies can't see you" add <c>Combat.Shelter</c>, or in a status <c>"shelter": true</c>.
    /// Hitting, walking into and pushing the player work as before. The player's name plate still shows above their
    /// head (the game draws it from its player list, not the body).</para>
    /// <para>Takes effect at the next server step; clients see it with the game's next update of that player. Server
    /// world only (a dedicated server or the host of a local game). Capability <c>players.invisible</c>.</para>
    /// </remarks>
    /// <param name="player">A player entity (1 to 1023) in the server world.</param>
    /// <param name="invisible">True: invisible; false: let go of this mod's hold.</param>
    /// <exception cref="ArgumentException">Not a player entity.</exception>
    /// <exception cref="KilnUnavailableException"><c>players.invisible</c> is off here.</exception>
    /// <exception cref="InvalidOperationException">No server world runs here (a joined client: the server decides).</exception>
    /// <example><code>
    /// Players.SetInvisible(player, true);   // gone from sight
    /// Players.SetInvisible(player, false);  // back
    /// </code></example>
    [ServerOnly]
    [AnyThread]
    [RequiresCapability(InvisibleCapability)]
    public static void SetInvisible(EntityId player, bool invisible)
    {
        if (!player.IsPlayer)
            throw new ArgumentException($"Players.SetInvisible: {player} is not a player entity (1 to 1023)", nameof(player));
        var mod = ModContext.CurrentMod;
        // one key per loaded mod (its owner: a reload of the mod is another owner), "kiln" for Kiln's own callers
        var key = mod is null ? "kiln" : $"mod:{mod.Owner:x}";
        if (invisible)
        {
            RequireInvisible("Players.SetInvisible");
            if (mod is not null)
                lock (InvisibleGate)
                    if (InvisibleMods.Add(mod))
                        mod.Retiring += () => ReleaseInvisibleKey(key, mod);
        }
        SetInvisibleBy(key, player, invisible);
    }

    /// <summary>The player is held invisible now (<see cref="SetInvisible"/> of any mod, or a status). False for any
    /// entity that is not a player. Since 0.2.0-dev.32.37.</summary>
    [ServerOnly]
    [AnyThread]
    public static bool IsInvisible(EntityId player)
    {
        if (!player.IsPlayer) return false;
        lock (InvisibleGate) return InvisibleHolds.TryGetValue(player.Value, out var h) && h.Keys.Count > 0;
    }

    /// <summary>Kiln.Blocks' statuses: one hold per key (a status's tag), as <see cref="SetInvisible"/> keeps one per mod.
    /// A start throws as SetInvisible does; an end never throws.</summary>
    internal static void SetInvisibleBy(string key, EntityId player, bool invisible)
    {
        if (!player.IsPlayer) return;
        if (invisible)
        {
            RequireInvisible("Players.SetInvisible");
            var who = Find(player);
            if (who is not { InGame: true })
                throw new InvalidOperationException($"Players.SetInvisible: {player} is not a player in game");
            lock (InvisibleGate)
            {
                if (!InvisibleHolds.TryGetValue(player.Value, out var h) || h.SteamId != who.SteamId || h.Name != who.Name)
                    InvisibleHolds[player.Value] = h = new InvisibleHold(who.SteamId, who.Name);
                h.Keys.Add(key);
                // held again before the end was applied: the weapons and back items Kiln hid are this hold's to show again
                if (InvisibleEnding.Remove(player.Value, out var ending))
                    foreach (var visual in ending.Visuals) h.Visuals.TryAdd(visual, 0);
                _invisibleTick ??= ServiceTick.Add("kiln.players invisible", InvisibleTick);
            }
            return;
        }
        lock (InvisibleGate)
        {
            if (!InvisibleHolds.TryGetValue(player.Value, out var h) || !h.Keys.Remove(key) || h.Keys.Count > 0) return;
            InvisibleHolds.Remove(player.Value);
            if (h.Applied) InvisibleEnding[player.Value] = (h.SteamId, h.Name, [.. h.Visuals.Keys]);
        }
    }

    /// <summary>Every hold of one key ends (a mod unloads, a status block goes).</summary>
    internal static void ReleaseInvisibleKey(string key, ModContext? mod = null)
    {
        lock (InvisibleGate)
        {
            if (mod is not null) InvisibleMods.Remove(mod);
            foreach (var (entity, h) in InvisibleHolds.ToList())
            {
                if (!h.Keys.Remove(key) || h.Keys.Count > 0) continue;
                InvisibleHolds.Remove(entity);
                if (h.Applied) InvisibleEnding[entity] = (h.SteamId, h.Name, [.. h.Visuals.Keys]);
            }
        }
    }

    private static void RequireInvisible(string api)
    {
        if (!World.Available || LayoutForInvisible() is null)
            throw PlayersCaps.Off(InvisibleCapability, $"{api}: " + (World.Available ? _invisibleWhy : "kiln.world is not loaded"));
        if (!World.Status.WorldLive)
            throw new InvalidOperationException($"{api}: no server world runs here (on a joined client the server decides)");
    }

    // The start of each step while anything is held or ending (the tick thread): write what the game reads this step.
    private static void InvisibleTick(in TickInfo tick)
    {
        List<uint> hide = [];
        List<uint> show = [];
        List<uint> showVisuals = [];
        lock (InvisibleGate)
        {
            if (InvisibleHolds.Count == 0 && InvisibleEnding.Count == 0)
            {
                _invisibleTick?.Dispose();
                _invisibleTick = null;
                return;
            }
            if (!World.Available || !World.Status.WorldLive) return;
            foreach (var (entity, h) in InvisibleHolds.ToList())
            {
                // gone, or the id is another player's now: nothing of theirs to put back
                if (Find(new EntityId(entity)) is not { InGame: true } p || p.SteamId != h.SteamId || p.Name != h.Name)
                {
                    InvisibleHolds.Remove(entity);
                    continue;
                }
                var due = !h.Applied || tick.Step - h.LastWrite >= 30;
                if (!due) continue;
                h.Applied = true;
                h.LastWrite = tick.Step;
                hide.Add(entity);
            }
            foreach (var (entity, was) in InvisibleEnding.ToList())
            {
                InvisibleEnding.Remove(entity);
                if (Find(new EntityId(entity)) is { InGame: true } p && p.SteamId == was.SteamId && p.Name == was.Name)
                {
                    show.Add(entity);
                    showVisuals.AddRange(was.Visuals);
                }
            }
        }
        if (LayoutForInvisible() is not { } l) return;
        if (l.Visuals is { } v && !_visualsOff)
        {
            // every step: a weapon drawn, sheathed or swapped is a new entity; the write is asked only for one still shown
            lock (InvisibleGate)
                foreach (var (entity, h) in InvisibleHolds)
                    if (h.Applied) HideVisuals(new EntityId(entity), h, v, tick.Step);
            foreach (var visual in showVisuals) WriteHidden(new EntityId(visual), v, 0, onlyIf: 1);
        }
        else if (l.Visuals is null && !_visualsSaid)
        {
            _visualsSaid = true;
            Backend.Current.Log(0, LogLevel.Info, "kiln.players: an invisible player's weapons and back items stay drawn: this build's " +
                                                  "reflection has no Equipment.equipmentVisuals[].entityId or Hide.isHidden as Kiln knows them");
        }
        var bit = 1UL << l.InvisibleBit;
        foreach (var entity in hide)
        {
            var e = new EntityId(entity);
            if (World.ReadBytes(e, "Actor") is { } actor && actor.Length > l.DefaultVisible && actor[l.DefaultVisible] != 0)
                World.WriteRaw(e, "Actor", l.DefaultVisible, (byte)0);
        }
        foreach (var entity in show)
        {
            var e = new EntityId(entity);
            World.WriteRaw(e, "Actor", l.DefaultVisible, (byte)1);
            if (World.ReadBytes(e, "Actor") is { } actor && actor.Length >= l.CurrentState + sizeof(ulong) &&
                System.Buffers.Binary.BinaryPrimitives.ReadUInt64LittleEndian(actor.AsSpan(l.CurrentState)) is var state && (state & bit) != 0)
                World.WriteRaw(e, "Actor", l.CurrentState, state & ~bit);
        }
    }

    // The tick thread, under InvisibleGate: the player's weapon and back-item entities still shown get Hide.isHidden 1.
    private static void HideVisuals(EntityId player, InvisibleHold h, VisualsLayout v, ulong step)
    {
        if (World.ReadBytes(player, "Equipment") is not { } equipment) return;
        for (var i = 0; i < v.Count; i++)
        {
            var at = v.Offset + i * v.Stride + v.Entity;
            if (at + sizeof(uint) > equipment.Length) break;
            var id = BinaryPrimitives.ReadUInt32LittleEndian(equipment.AsSpan(at));
            if (id == 0 || id == player.Value) continue;
            // asked within the last steps: the write lands one step later (two when the game writes Hide too)
            if (h.Visuals.TryGetValue(id, out var last) && step - last < 4) continue;
            if (WriteHidden(new EntityId(id), v, 1, onlyIf: 0)) h.Visuals[id] = step;
        }
    }

    // A tracked write of one entity's Hide.isHidden, when it holds onlyIf now. True when a write was asked for.
    private static unsafe bool WriteHidden(EntityId entity, VisualsLayout v, byte value, byte onlyIf)
    {
        Span<byte> now = stackalloc byte[1];
        if (!World.TryReadAt(entity, "Hide", v.Hidden, now) || now[0] != onlyIf) return false;
        try
        {
            var t = WorldWrites.Use("Players.SetInvisible", entity);
            ReadOnlySpan<byte> bytes = [value];
            var answer = WorldWrites.Submit(t, entity, "Hide", v.Hidden, bytes, whole: false, change: null, who: InvisibleWho);
            if (!_visualsSaid)
            {
                _visualsSaid = true;
                answer.ContinueWith(r =>
                {
                    var why = r.IsCompletedSuccessfully ? r.Result.Ok ? null : $"{r.Result.Status}: {r.Result.Reason}" : r.Exception?.GetBaseException().Message;
                    Backend.Current.Log(0, why is null ? LogLevel.Info : LogLevel.Warn, why is null
                        ? "kiln.players: an invisible player's weapons and back items are hidden for everyone (tracked writes of Hide)"
                        : $"kiln.players: an invisible player's weapons and back items could not be hidden ({why})");
                }, TaskScheduler.Default);
            }
            return true;
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
        {
            _visualsOff = true;
            Backend.Current.Log(0, LogLevel.Warn, $"kiln.players: an invisible player's weapons and back items stay drawn: {e.Message}");
            return false;
        }
    }
}
