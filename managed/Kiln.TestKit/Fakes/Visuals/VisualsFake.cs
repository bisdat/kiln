// SPDX-License-Identifier: MIT
// Offline TestKit fake of kiln.visuals v1 (native/core/abi/services/kiln_visuals.h) mirroring
// native/services/visuals/visuals_core.cpp priority, layer, owner-retire, and status semantics.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace Kiln.TestKit;

internal sealed class VisualsFakeState
{
    public readonly record struct RawKey(ulong Owner, uint EntityId, uint Slot, bool LocalPreview);

    public readonly object Gate = new();
    public readonly Dictionary<RawKey, VisualsNative.OverrideEntry> Entries = new();
    public readonly List<FakeVisualsCall> Calls = [];
    public bool EquipmentHookInstalled = true;
    public bool GliderHookInstalled = true;
    public string Detail = "equipment and glider hooks active (fake)";
}

internal sealed unsafe class VisualsFake : IKitFake
{
    public string Service => VisualsNative.Service;
    private static VisualsNative.Table* _table;

    public void Register()
    {
        if (_table == null)
        {
            var t = (VisualsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(VisualsNative.Table));
            t->Header = new ServiceHeader { Size = (uint)sizeof(VisualsNative.Table), Version = VisualsNative.Version };
            t->Set = &Set;
            t->SetBatch = &SetBatch;
            t->ClearSlot = &ClearSlot;
            t->ClearEntity = &ClearEntity;
            t->ClearOwner = &ClearOwner;
            t->GetEffective = &GetEffective;
            t->Status = &Status;
            _table = t;
        }
        KitBackend.Instance.RegisterTable(Service, (nint)_table);
        FakeTables.Features([Visuals.EquipmentCapability, Visuals.GliderCapability]);
    }

    public void Start(KilnHarness harness)
    {
        VisualsRuntime.Reset();
        VisualsNative.Reset();
        _ = KitFakes.State<VisualsFakeState>(harness);
    }

    public void BeforeStep(KilnHarness harness, ulong step)
    {
        var state = KitFakes.State<VisualsFakeState>(harness);
        lock (state.Gate) PruneRevokedLocked(harness, state);
    }

    public void End(KilnHarness harness)
    {
        var state = KitFakes.State<VisualsFakeState>(harness);
        lock (state.Gate)
        {
            state.Entries.Clear();
            state.Calls.Clear();
        }
        VisualsRuntime.Reset();
        VisualsNative.Reset();
    }

    public void AddCoverage(List<CoverageRow> rows) => rows.Add(new CoverageRow(
        "Visuals",
        CoverageKind.RecordingFake,
        [VisualsNative.Service, Visuals.EquipmentCapability, Visuals.GliderCapability, Visuals.SyncCapability],
        "Kiln.Visuals' own code on the kit's kiln.visuals v1 table. Models per-owner priority layering, deterministic " +
        "owner tie-breaking, client local preview precedence over normal overrides, Show/Hide/Clear/ClearAll, dye and " +
        "behaviour flags, Effective queries, EffectiveChanged events, and automatic mod-unload cleanup. Capabilities " +
        "visuals.equipment and visuals.glider can be toggled off per test. Not modelled: game binary hooks " +
        "(ResolveEquipmentVisuals, ResolveSpawnEntityRequest), rendered 3D meshes, hide/blend masks, or remote client " +
        "transport frames."));

    internal static void PruneRevokedLocked(KilnHarness harness, VisualsFakeState state)
    {
        List<VisualsFakeState.RawKey>? dead = null;
        foreach (var key in state.Entries.Keys)
        {
            if (key.Owner != 0 && harness.VisualsOwnerRevoked(key.Owner))
            {
                dead ??= [];
                dead.Add(key);
            }
        }
        if (dead is not null)
        {
            for (var i = 0; i < dead.Count; i++)
                state.Entries.Remove(dead[i]);
        }
    }

    private static bool TryState(out KilnHarness harness, out VisualsFakeState state)
    {
        if (FakeTables.Active(VisualsNative.Service) is { } h)
        {
            harness = h;
            state = KitFakes.State<VisualsFakeState>(h);
            return true;
        }
        harness = null!;
        state = null!;
        return false;
    }

    private static bool ValidateEntry(VisualsNative.OverrideEntry* entry)
    {
        if (entry == null || entry->Size < (uint)sizeof(VisualsNative.OverrideEntry)) return false;
        if (entry->EntityId == 0 || entry->Slot >= VisualsNative.SlotCount) return false;
        if (entry->Mode > VisualsNative.ModeHide) return false;
        if ((entry->Flags & ~VisualsNative.AllFlagsMask) != 0) return false;
        if (entry->Mode == VisualsNative.ModeItem && entry->ItemId == 0) return false;
        return true;
    }

    private static VisualsNative.OverrideEntry Normalize(in VisualsNative.OverrideEntry entry) =>
        new()
        {
            Size = (uint)sizeof(VisualsNative.OverrideEntry),
            EntityId = entry.EntityId,
            Slot = entry.Slot,
            Mode = entry.Mode,
            ItemId = entry.Mode == VisualsNative.ModeHide ? 0u : entry.ItemId,
            DyeItemId = entry.Mode == VisualsNative.ModeItem && (entry.Flags & VisualsNative.FlagOverrideDye) != 0 ? entry.DyeItemId : 0u,
            Flags = entry.Flags,
            Priority = entry.Priority,
        };

    private static bool WinsOver(ulong ownerA, in VisualsNative.OverrideEntry a, ulong ownerB, in VisualsNative.OverrideEntry b)
    {
        var aPreview = (a.Flags & VisualsNative.FlagLocalPreview) != 0;
        var bPreview = (b.Flags & VisualsNative.FlagLocalPreview) != 0;
        if (aPreview != bPreview) return aPreview;
        if (a.Priority != b.Priority) return a.Priority > b.Priority;
        return ownerA > ownerB;
    }

    internal static bool TryFindEffectiveLocked(VisualsFakeState state, uint entityId, uint slot, out VisualsNative.OverrideEntry winner)
    {
        winner = default;
        var hasBest = false;
        ulong bestOwner = 0;
        foreach (var (k, v) in state.Entries)
        {
            if (k.EntityId != entityId || k.Slot != slot) continue;
            if (!hasBest || WinsOver(k.Owner, in v, bestOwner, in winner))
            {
                hasBest = true;
                bestOwner = k.Owner;
                winner = v;
            }
        }
        return hasBest;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Set(ulong owner, VisualsNative.OverrideEntry* entry)
    {
        if (owner == 0 || !ValidateEntry(entry)) return VisualsNative.ErrInvalidArgument;
        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            if (harness.VisualsOwnerRevoked(owner)) return VisualsNative.ErrRevoked;

            var localPreview = (entry->Flags & VisualsNative.FlagLocalPreview) != 0;
            var key = new VisualsFakeState.RawKey(owner, entry->EntityId, entry->Slot, localPreview);
            if (entry->Mode == VisualsNative.ModeNone)
            {
                state.Entries.Remove(key);
            }
            else
            {
                state.Entries[key] = Normalize(in *entry);
            }
            state.Calls.Add(new FakeVisualsCall(
                harness.CurrentStep,
                FakeVisualsCallKind.Set,
                owner,
                new EntityId(entry->EntityId),
                (VisualSlot)entry->Slot,
                entry->Mode == VisualsNative.ModeNone ? VisualOverride.Clear((VisualSlot)entry->Slot) : VisualsNative.FromNative(in *entry),
                localPreview));
            return VisualsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetBatch(ulong owner, VisualsNative.OverrideEntry* entries, uint count)
    {
        if (owner == 0 || (count > 0 && entries == null)) return VisualsNative.ErrInvalidArgument;
        for (uint i = 0; i < count; i++)
        {
            if (!ValidateEntry(&entries[i])) return VisualsNative.ErrInvalidArgument;
        }
        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            if (harness.VisualsOwnerRevoked(owner)) return VisualsNative.ErrRevoked;

            for (uint i = 0; i < count; i++)
            {
                var e = entries[i];
                var localPreview = (e.Flags & VisualsNative.FlagLocalPreview) != 0;
                var key = new VisualsFakeState.RawKey(owner, e.EntityId, e.Slot, localPreview);
                if (e.Mode == VisualsNative.ModeNone) state.Entries.Remove(key);
                else state.Entries[key] = Normalize(in e);

                state.Calls.Add(new FakeVisualsCall(
                    harness.CurrentStep,
                    FakeVisualsCallKind.SetBatch,
                    owner,
                    new EntityId(e.EntityId),
                    (VisualSlot)e.Slot,
                    e.Mode == VisualsNative.ModeNone ? VisualOverride.Clear((VisualSlot)e.Slot) : VisualsNative.FromNative(in e),
                    localPreview));
            }
            return VisualsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ClearSlot(ulong owner, uint entityId, uint slot, uint flags)
    {
        if (owner == 0 || entityId == 0 || slot >= VisualsNative.SlotCount || (flags & ~VisualsNative.AllFlagsMask) != 0)
            return VisualsNative.ErrInvalidArgument;
        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            if (harness.VisualsOwnerRevoked(owner)) return VisualsNative.ErrRevoked;

            var localPreview = (flags & VisualsNative.FlagLocalPreview) != 0;
            state.Entries.Remove(new VisualsFakeState.RawKey(owner, entityId, slot, localPreview));
            state.Calls.Add(new FakeVisualsCall(
                harness.CurrentStep,
                FakeVisualsCallKind.ClearSlot,
                owner,
                new EntityId(entityId),
                (VisualSlot)slot,
                null,
                localPreview));
            return VisualsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ClearEntity(ulong owner, uint entityId, uint flags)
    {
        if (owner == 0 || entityId == 0 || (flags & ~VisualsNative.AllFlagsMask) != 0)
            return VisualsNative.ErrInvalidArgument;
        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            if (harness.VisualsOwnerRevoked(owner)) return VisualsNative.ErrRevoked;

            var localPreview = (flags & VisualsNative.FlagLocalPreview) != 0;
            List<VisualsFakeState.RawKey>? toRemove = null;
            foreach (var k in state.Entries.Keys)
            {
                if (k.Owner == owner && k.EntityId == entityId && k.LocalPreview == localPreview)
                {
                    toRemove ??= [];
                    toRemove.Add(k);
                }
            }
            if (toRemove is not null)
            {
                for (var i = 0; i < toRemove.Count; i++) state.Entries.Remove(toRemove[i]);
            }
            state.Calls.Add(new FakeVisualsCall(
                harness.CurrentStep,
                FakeVisualsCallKind.ClearEntity,
                owner,
                new EntityId(entityId),
                null,
                null,
                localPreview));
            return VisualsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ClearOwner(ulong owner)
    {
        if (owner == 0) return VisualsNative.ErrInvalidArgument;
        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            if (harness.VisualsOwnerRevoked(owner)) return VisualsNative.ErrRevoked;

            List<VisualsFakeState.RawKey>? toRemove = null;
            foreach (var k in state.Entries.Keys)
            {
                if (k.Owner == owner)
                {
                    toRemove ??= [];
                    toRemove.Add(k);
                }
            }
            if (toRemove is not null)
            {
                for (var i = 0; i < toRemove.Count; i++) state.Entries.Remove(toRemove[i]);
            }
            state.Calls.Add(new FakeVisualsCall(
                harness.CurrentStep,
                FakeVisualsCallKind.ClearOwner,
                owner,
                EntityId.None,
                null,
                null,
                false));
            return VisualsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetEffective(uint entityId, uint slot, VisualsNative.OverrideEntry* outEntry)
    {
        if (outEntry == null || outEntry->Size < (uint)sizeof(VisualsNative.OverrideEntry) || entityId == 0 || slot >= VisualsNative.SlotCount)
            return VisualsNative.ErrInvalidArgument;
        var callerSize = outEntry->Size;
        *outEntry = new VisualsNative.OverrideEntry { Size = callerSize, EntityId = entityId, Slot = slot };

        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            if (!TryFindEffectiveLocked(state, entityId, slot, out var winner))
                return VisualsNative.ErrNotFound;
            winner.Size = callerSize;
            *outEntry = winner;
            return VisualsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Status(VisualsNative.StatusData* outStatus)
    {
        if (outStatus == null || outStatus->Size < (uint)sizeof(VisualsNative.StatusData))
            return VisualsNative.ErrInvalidArgument;
        var callerSize = outStatus->Size;
        *outStatus = new VisualsNative.StatusData { Size = callerSize };

        if (!TryState(out var harness, out var state)) return VisualsNative.ErrUnavailable;

        lock (state.Gate)
        {
            PruneRevokedLocked(harness, state);
            var entities = new HashSet<uint>();
            foreach (var k in state.Entries.Keys) entities.Add(k.EntityId);
            outStatus->EquipmentHookInstalled = state.EquipmentHookInstalled && !FakeTables.Off(Visuals.EquipmentCapability) ? 1u : 0u;
            outStatus->GliderHookInstalled = state.GliderHookInstalled && !FakeTables.Off(Visuals.GliderCapability) ? 1u : 0u;
            outStatus->ActiveEntities = (uint)entities.Count;
            outStatus->ActiveEntries = (uint)state.Entries.Count;
            var bytes = Encoding.UTF8.GetBytes(state.Detail);
            var copy = Math.Min(bytes.Length, 127);
            for (var i = 0; i < copy; i++) outStatus->Detail[i] = bytes[i];
            outStatus->Detail[copy] = 0;
            return VisualsNative.Ok;
        }
    }
}
