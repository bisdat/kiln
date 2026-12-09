// SPDX-License-Identifier: MIT
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace Kiln;

/// <summary>An entity spawned by a game actor sequence, projectile, or Impact (such as a thrown Fire/Ice Totem,
/// gem skull, or buff entity) whose spawner/owner chain was captured at creation time. Observe only; posted on the
/// tick thread in Pre (server only: dedicated server or hosted client world). Since 0.2.0-dev.32.30.</summary>
[ServerOnly]
public sealed class EntitySpawnedByOwnerEvent : KilnEvent, IEntityEvent
{
    static EntitySpawnedByOwnerEvent() => Spawn.EnsureOwnerListener();

    internal EntitySpawnedByOwnerEvent(EntityId ownerPlayer, EntityId spawner, EntityId spawned, Guid template,
        string? templateName, ItemId item, uint impactId, uint programId, uint skillId, uint sourceKind, uint flags, ulong step)
    {
        OwnerPlayer = ownerPlayer;
        Spawner = spawner;
        Spawned = spawned;
        Template = template;
        TemplateName = templateName;
        Item = item;
        ImpactId = impactId;
        ProgramId = programId;
        SkillId = skillId;
        SourceKind = sourceKind;
        Flags = flags;
        Step = step;
    }

    /// <summary>Transitive owning player resolved up the spawn and impact chain (<see cref="EntityId.None"/> when spawned
    /// by a non-player actor such as an enemy).</summary>
    public EntityId OwnerPlayer { get; }

    /// <summary>Immediate entity that triggered the spawn (e.g., player, thrown projectile, totem, or gem impact).</summary>
    public EntityId Spawner { get; }

    /// <summary>Newly created entity.</summary>
    public EntityId Spawned { get; }

    /// <summary>Spawned entity's template GUID (<see cref="Guid.Empty"/> if unavailable).</summary>
    public Guid Template { get; }

    /// <summary>Template debug name if known; null otherwise.</summary>
    public string? TemplateName { get; }

    /// <summary>Triggering item id (thrown consumable, staff spell, arrow, weapon, or socketed gem) when known;
    /// <see cref="ItemId.None"/> otherwise.</summary>
    public ItemId Item { get; }

    /// <summary>Triggering ImpactInstance id when spawned from an Impact (<c>0</c> for actor sequence spawns).</summary>
    public uint ImpactId { get; }

    /// <summary>FNV-1a of the triggering Impact program GUID when known (<c>0</c> otherwise).</summary>
    public uint ProgramId { get; }

    /// <summary>Skill node id from <c>SkillIdComponent</c> when known (<c>0</c> otherwise).</summary>
    public uint SkillId { get; }

    /// <summary>Server step counter when the spawn ran.</summary>
    public ulong Step { get; }

    internal uint SourceKind { get; }
    internal uint Flags { get; }

    /// <summary>True when <paramref name="entity"/> is the spawned entity, its spawner, or its owner player.</summary>
    public bool Involves(EntityId entity) =>
        !entity.IsNone && (entity == Spawned || entity == Spawner || entity == OwnerPlayer);
}

internal readonly record struct SpawnOwnerRecord(
    EntityId Entity,
    EntityId Spawner,
    EntityId OwnerPlayer,
    uint SourceKind,
    uint Flags,
    ItemId Item,
    uint ImpactId,
    uint ProgramId,
    uint SkillId,
    uint HopCount,
    Guid Template,
    string? TemplateName,
    ulong Step);

public static unsafe partial class Spawn
{
    private const ulong OwnerListenerSentinel = 0x4B53_5057_4E4F_574EUL;  // "KSPWNOWN"

    internal const uint OwnerFlagBrokenHierarchy = 1u << 0;
    internal const uint OwnerFlagUnboundOut = 1u << 1;
    internal const uint OwnerFlagAmmoItem = 1u << 2;

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeOwnerInfo
    {
        public uint Size;
        public uint State;
        public uint SourceKind;
        public uint Flags;
        public uint Entity;
        public uint Spawner;
        public uint OwnerPlayer;
        public uint ItemId;
        public uint ImpactId;
        public uint ProgramId;
        public uint SkillId;
        public uint HopCount;
        public GuidBytes Tmpl;
        public long Step;
        public fixed byte TemplateName[128];
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeOwnerEvent
    {
        public uint Size;
        public uint SourceKind;
        public uint Flags;
        public uint HopCount;
        public uint OwnerPlayer;
        public uint Spawner;
        public uint Spawned;
        public uint ItemId;
        public uint ImpactId;
        public uint ProgramId;
        public uint SkillId;
        public uint Reserved;
        public GuidBytes Tmpl;
        public long Step;
        public fixed byte TemplateName[128];
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeSpawnOrigin
    {
        public uint Size;
        public uint State;
        public ulong Owner;
        public ulong Stamp;
        public uint Flags;
        public uint Reserved;
        public fixed byte Mod[64];
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct TableOwner
    {
        public TableBy Base;
        public delegate* unmanaged[Cdecl]<uint, NativeSpawnOrigin*, int> Origin;
        public nint SpawnItemEx;
        public delegate* unmanaged[Cdecl]<uint, uint*, int> OwnerPlayerOf;
        public delegate* unmanaged[Cdecl]<uint, uint*, int> SpawnerOf;
        public delegate* unmanaged[Cdecl]<uint, NativeOwnerInfo*, int> OwnerInfo;
        public delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<NativeOwnerEvent*, void*, void>, void*, int> SetOwnerListener;
    }

    private static int _ownerListenerSet;
    internal static event Action<EntitySpawnedByOwnerEvent>? InternalOwnerObserved;

    // Test seams (used offline when no native kiln.spawn table is loaded).
    internal delegate bool TryOwnerInfoDelegate(EntityId entity, out SpawnOwnerRecord record);
    private static Func<EntityId, EntityId>? _testOwnerResolver;
    private static Func<EntityId, EntityId>? _testSpawnerResolver;
    private static TryOwnerInfoDelegate? _testOwnerInfoProvider;
    private static Func<EntityId, bool>? _testModOriginResolver;

    internal static void SetOwnerTestSeams(
        Func<EntityId, EntityId>? ownerPlayerOf,
        Func<EntityId, EntityId>? spawnerOf,
        TryOwnerInfoDelegate? ownerInfo,
        Func<EntityId, bool>? modOrigin = null)
    {
        _testOwnerResolver = ownerPlayerOf;
        _testSpawnerResolver = spawnerOf;
        _testOwnerInfoProvider = ownerInfo;
        _testModOriginResolver = modOrigin;
    }

    internal static void EmitOwnerEventForTest(EntitySpawnedByOwnerEvent ev)
    {
        InternalOwnerObserved?.Invoke(ev);
        if (Events.HasSubscribers<EntitySpawnedByOwnerEvent>()) Events.Post(ev);
    }

    /// <summary>Resolves the transitive owning player of a game-spawned entity (totem, summon, skull, projectile,
    /// buff, or impact) up its captured spawn and ECS parent chain. Returns <see cref="EntityId.None"/> when the
    /// entity has no player owner, on joined clients (server-side tracking only), or when ownership tracking is
    /// unavailable. Safe on any thread for hook-recorded entities; also traverses live ECS chains on the tick thread.
    /// Since 0.2.0-dev.32.30.</summary>
    [ServerOnly]
    [AnyThread]
    public static EntityId OwnerPlayerOf(EntityId entity)
    {
        if (entity.IsNone) return EntityId.None;
        if (entity.IsPlayer) return entity;
        if (_testOwnerResolver is { } seam) return seam(entity);
        var t = T;
        if (t == null || t->Header.Size < (uint)sizeof(TableOwner)) return EntityId.None;
        var to = (TableOwner*)t;
        if (to->OwnerPlayerOf == null) return EntityId.None;
        uint player = 0;
        return to->OwnerPlayerOf(entity.Value, &player) == Ok && player != 0 ? new EntityId(player) : EntityId.None;
    }

    /// <summary>Returns the immediate entity that spawned <paramref name="entity"/> (for example, a player, thrown
    /// projectile, totem, or gem impact) when known, or <see cref="EntityId.None"/> otherwise. Safe on any thread for
    /// hook-recorded entities; also inspects live ECS links on the tick thread. Since 0.2.0-dev.32.30.</summary>
    [ServerOnly]
    [AnyThread]
    public static EntityId SpawnerOf(EntityId entity)
    {
        if (entity.IsNone) return EntityId.None;
        if (_testSpawnerResolver is { } seam) return seam(entity);
        var t = T;
        if (t == null || t->Header.Size < (uint)sizeof(TableOwner)) return EntityId.None;
        var to = (TableOwner*)t;
        if (to->SpawnerOf == null) return EntityId.None;
        uint spawner = 0;
        return to->SpawnerOf(entity.Value, &spawner) == Ok && spawner != 0 ? new EntityId(spawner) : EntityId.None;
    }

    internal static bool TryGetOwnerInfo(EntityId entity, out SpawnOwnerRecord record)
    {
        if (entity.IsNone)
        {
            record = default;
            return false;
        }
        if (_testOwnerInfoProvider is { } seam) return seam(entity, out record);
        var t = T;
        if (t == null || t->Header.Size < (uint)sizeof(TableOwner))
        {
            record = default;
            return false;
        }
        var to = (TableOwner*)t;
        if (to->OwnerInfo == null)
        {
            record = default;
            return false;
        }
        NativeOwnerInfo info = default;
        info.Size = (uint)sizeof(NativeOwnerInfo);
        if (to->OwnerInfo(entity.Value, &info) != Ok || info.State == 0)
        {
            record = default;
            return false;
        }
        var tmpl = ReadGuid(&info.Tmpl);
        var name = ReadFixedUtf8(info.TemplateName, 128);
        if (string.IsNullOrEmpty(name) && tmpl != Guid.Empty) name = TryLookupTemplateName(tmpl);
        record = new SpawnOwnerRecord(
            new EntityId(info.Entity),
            new EntityId(info.Spawner),
            new EntityId(info.OwnerPlayer),
            info.SourceKind,
            info.Flags,
            new ItemId(info.ItemId),
            info.ImpactId,
            info.ProgramId,
            info.SkillId,
            info.HopCount,
            tmpl,
            string.IsNullOrEmpty(name) ? null : name,
            (ulong)info.Step);
        return true;
    }

    internal static bool WasSpawnedByMod(EntityId entity)
    {
        if (entity.IsNone) return false;
        if (_testModOriginResolver is { } seam) return seam(entity);
        var t = T;
        if (t == null || t->Header.Size < (uint)(sizeof(TableBy) + sizeof(nint))) return false;
        var to = (TableOwner*)t;
        if (to->Origin == null) return false;
        NativeSpawnOrigin origin = default;
        origin.Size = (uint)sizeof(NativeSpawnOrigin);
        return to->Origin(entity.Value, &origin) == Ok && origin.State == 1;
    }

    internal static void EnsureOwnerListener()
    {
        if (Volatile.Read(ref _ownerListenerSet) == 1) return;
        var t = T;
        if (t == null || t->Header.Size < (uint)sizeof(TableOwner)) return;
        var to = (TableOwner*)t;
        if (to->SetOwnerListener == null) return;
        if (Interlocked.Exchange(ref _ownerListenerSet, 1) == 1) return;
        to->SetOwnerListener(OwnerListenerSentinel, &OnNativeOwnerEvent, null);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnNativeOwnerEvent(NativeOwnerEvent* ev, void* _)
    {
        if (ev == null) return;
        if (InternalOwnerObserved is null && !Events.HasSubscribers<EntitySpawnedByOwnerEvent>()) return;
        try
        {
            var tmpl = ReadGuid(&ev->Tmpl);
            var name = ReadFixedUtf8(ev->TemplateName, 128);
            if (string.IsNullOrEmpty(name) && tmpl != Guid.Empty) name = TryLookupTemplateName(tmpl);
            var managed = new EntitySpawnedByOwnerEvent(
                new EntityId(ev->OwnerPlayer),
                new EntityId(ev->Spawner),
                new EntityId(ev->Spawned),
                tmpl,
                string.IsNullOrEmpty(name) ? null : name,
                new ItemId(ev->ItemId),
                ev->ImpactId,
                ev->ProgramId,
                ev->SkillId,
                ev->SourceKind,
                ev->Flags,
                (ulong)ev->Step);
            InternalOwnerObserved?.Invoke(managed);
            if (Events.HasSubscribers<EntitySpawnedByOwnerEvent>()) Events.Post(managed);
        }
        catch (Exception ex)
        {
            Backend.Current.Log(0, LogLevel.Warn, $"kiln.spawn: owner event dispatch failed: {ex.Message}");
        }
    }

    private static string? TryLookupTemplateName(Guid guid)
    {
        try
        {
            return Template(guid)?.Name;
        }
        catch (Exception e) when (e is KilnUnavailableException or ArgumentException)
        {
            return null;
        }
    }

    private static string? ReadFixedUtf8(byte* buf, int capacity)
    {
        if (buf == null) return null;
        var len = 0;
        while (len < capacity && buf[len] != 0) len++;
        return len == 0 ? null : Encoding.UTF8.GetString(buf, len);
    }
}
