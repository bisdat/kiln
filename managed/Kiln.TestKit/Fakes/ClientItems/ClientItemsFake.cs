// SPDX-License-Identifier: MIT
// The fake kiln.items.client (native/core/abi/services/kiln_items_client.h, v2, since 0.2.0-dev.32.33) under the real
// Kiln.Items ClientItems: reads the client inventories scripted on KilnHarness.ClientItems, records submitted transfers
// and equips, respects per-feature capability overrides (items.client_reads, items.client_moves, items.client_equip) and
// advances queued requests as Sent/TimedOut/Dropped/Cancelled.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln.TestKit;

internal sealed class ClientItemsFakeState
{
    internal sealed class InventoryEntry
    {
        public InventoryKinds Kinds;
        public string? Name;
        public WorldPosition? Position;
        public readonly List<(int Index, ItemId Item, int Count)> Slots = [];
    }

    internal sealed class RequestEntry
    {
        public uint Id;
        public ulong Owner;
        public ulong Step;
        public ClientMoveState State = ClientMoveState.Queued;
        public bool IsEquip;
        public ClientItemsNative.Move Move;
        public ClientItemsNative.Equip Equip;
    }

    internal readonly object Gate = new();
    internal EntityId LocalPlayer = new(1);
    internal readonly Dictionary<uint, InventoryEntry> Inventories = [];
    internal readonly List<RequestEntry> Requests = [];
    internal uint NextId = 1;
    internal ulong MovesSent, EquipsSent;
}

internal sealed unsafe class ClientItemsFake : IKitFake
{
    public string Service => ClientItemsNative.Service;
    private static ClientItemsNative.TableV2* _table;
    private static KilnHarness? Harness => FakeTables.Active(ClientItemsNative.Service);
    private static ClientItemsFakeState? StateOf => Harness is { } h ? KitFakes.State<ClientItemsFakeState>(h) : null;

    public void Register()
    {
        if (_table == null)
        {
            _table = (ClientItemsNative.TableV2*)NativeMemory.AllocZeroed((nuint)sizeof(ClientItemsNative.TableV2)); // process lifetime
            _table->V1.Header = new ServiceHeader { Size = (uint)sizeof(ClientItemsNative.TableV2), Version = ClientItemsNative.Version2 };
            _table->V1.GetStatus = &GetStatus;
            _table->V1.Read = &Read;
            _table->V1.FindInventories = &FindInventories;
            _table->V1.ContainerName = &ContainerName;
            _table->V1.Position = &Position;
            _table->V1.Submit = &Submit;
            _table->V1.GetMoveStatus = &GetMoveStatus;
            _table->V1.CancelFn = &CancelFn;
            _table->GetStatus2 = &GetStatus2;
            _table->SubmitEquip = &SubmitEquip;
            _table->GetEquipStatus = &GetEquipStatus;
        }
        KitBackend.Instance.RegisterTable(Service, (nint)_table);
        FakeTables.Features([ClientItems.ReadCapability, ClientItems.MoveCapability, ClientItems.EquipCapability]);
    }

    public void Start(KilnHarness harness) { }

    public void BeforeStep(KilnHarness harness, ulong step)
    {
        var s = KitFakes.State<ClientItemsFakeState>(harness);
        lock (s.Gate)
        {
            var next = s.Requests.FirstOrDefault(r => r.State == ClientMoveState.Queued);
            if (next is null) return;
            var pathReady = next.IsEquip ? !EquipsOff : !MovesOff;
            if (!pathReady || s.LocalPlayer.IsNone)
            {
                next.State = ClientMoveState.Dropped;
                return;
            }
            next.State = ClientMoveState.Sent;
            next.Step = step;
            if (next.IsEquip) s.EquipsSent++;
            else s.MovesSent++;
        }
    }

    public void End(KilnHarness harness)
    {
        var s = KitFakes.State<ClientItemsFakeState>(harness);
        lock (s.Gate)
        {
            s.Inventories.Clear();
            s.Requests.Clear();
            s.LocalPlayer = new(1);
            s.NextId = 1;
            s.MovesSent = 0;
            s.EquipsSent = 0;
        }
    }

    public void AddCoverage(List<CoverageRow> rows) => rows.Add(new CoverageRow(
        "Client item reads, moves and equips (Kiln.Items, since 0.2.0-dev.32.13, equips since 0.2.0-dev.32.33)",
        CoverageKind.RecordingFake,
        [ClientItemsNative.Service, ClientItems.ReadCapability, ClientItems.MoveCapability, ClientItems.EquipCapability],
        "Kiln.Items' ClientItems on the kit's kiln.items.client: the client inventories a test sets up " +
        "(KilnHarness.ClientItems), queued moves and equips recorded as RecordedMoves and RecordedEquips and advanced " +
        "through State (Sent, TimedOut, Dropped, Cancelled). Read, FindInventories, ContainerName, Position, Move, " +
        "QuickStack, MoveAll, Transfer and Equip run on the fake; server-side effects of queued moves and equips are offline"));

    private static void WriteText(byte* dst, int cap, string text)
    {
        var bytes = System.Text.Encoding.UTF8.GetBytes(text);
        var n = Math.Min(bytes.Length, cap - 1);
        for (var i = 0; i < n; i++) dst[i] = bytes[i];
        dst[n] = 0;
    }

    private static bool ReadsOff => StateOf is null || FakeTables.Off(ClientItems.ReadCapability);
    private static bool MovesOff => StateOf is null || FakeTables.Off(ClientItems.MoveCapability);
    private static bool EquipsOff => StateOf is null || FakeTables.Off(ClientItems.EquipCapability);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetStatus(ClientItemsNative.Status* o)
    {
        if (o == null || o->Size != sizeof(ClientItemsNative.Status)) return ClientItemsNative.InvalidArgument;
        *o = default;
        o->Size = (uint)sizeof(ClientItemsNative.Status);
        var s = StateOf;
        if (s is null) return ClientItemsNative.Ok;
        var moves = !MovesOff;
        lock (s.Gate)
        {
            o->Reads = ReadsOff ? (byte)0 : (byte)1;
            o->Moves = moves ? (byte)1 : (byte)0;
            o->World = s.LocalPlayer.IsNone ? (byte)0 : (byte)1;
            o->Hooked = s.Requests.Count > 0 && (!MovesOff || !EquipsOff) ? (byte)1 : (byte)0;
            o->Queued = (uint)s.Requests.Count(r => r.State == ClientMoveState.Queued);
            o->Command = moves ? 0x30u : 0u;
            o->Sent = s.MovesSent;
            if (!moves) WriteText(o->Detail, 160, "switched off by the test");
        }
        return ClientItemsNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetStatus2(ClientItemsNative.Status2* o)
    {
        if (o == null || o->Size != sizeof(ClientItemsNative.Status2)) return ClientItemsNative.InvalidArgument;
        *o = default;
        o->Size = (uint)sizeof(ClientItemsNative.Status2);
        var s = StateOf;
        if (s is null) return ClientItemsNative.Ok;
        var equips = !EquipsOff;
        lock (s.Gate)
        {
            o->Equips = equips ? (byte)1 : (byte)0;
            o->EquipCommand = equips ? 0x33u : 0u;
            o->EquipQueued = (uint)s.Requests.Count(r => r.IsEquip && r.State == ClientMoveState.Queued);
            o->EquipsSent = s.EquipsSent;
            if (!equips) WriteText(o->Detail, 160, "switched off by the test");
        }
        return ClientItemsNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Read(uint entity, ItemsNative.Inventory* info, ItemsNative.Slot* slots, uint cap, uint* outCount)
    {
        if (outCount != null) *outCount = 0;
        if (entity == 0 || (cap != 0 && slots == null) || (info != null && info->Size < (uint)sizeof(ItemsNative.Inventory)))
            return ClientItemsNative.InvalidArgument;
        if (ReadsOff) return ClientItemsNative.Unavailable;
        var s = StateOf!;
        lock (s.Gate)
        {
            if (s.LocalPlayer.IsNone) return ClientItemsNative.Unavailable;
            if (!s.Inventories.TryGetValue(entity, out var inv)) return ClientItemsNative.NotFound;
            if (info != null)
            {
                *info = default;
                info->Size = (uint)sizeof(ItemsNative.Inventory);
                info->Entity = entity;
                info->Initialized = 1;
                info->SetupFlags = (byte)(
                    (inv.Kinds.HasFlag(InventoryKinds.Players) ? 0x01 : 0) |
                    (inv.Kinds.HasFlag(InventoryKinds.Npcs) ? 0x02 : 0));
                info->GenericSlots = 8;
                info->AvailableSlots = 8;
                info->InventoryCount = 1;
                info->SlotTotal = 8;
                info->UsedSlots = (uint)inv.Slots.Count(x => !x.Item.IsNone && x.Count > 0);
                info->Inventories[0] = entity;
                info->Categories[0] = 4;
            }
            var byIndex = new (ItemId Item, int Count)[8];
            foreach (var slot in inv.Slots)
                if (slot.Index is >= 0 and < 8) byIndex[slot.Index] = (slot.Item, slot.Count);
            var n = Math.Min(cap, 8u);
            for (var i = 0; i < n; i++)
            {
                slots[i] = new ItemsNative.Slot
                {
                    Id = SlotId.Of(new EntityId(entity), i).Value,
                    Item = byIndex[i].Item.Value,
                    Count = (uint)Math.Max(0, byIndex[i].Count),
                    Category = 4,
                };
            }
            if (outCount != null) *outCount = n;
            return n < 8u ? ClientItemsNative.BufferTooSmall : ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FindInventories(uint flags, uint* outIds, uint cap, uint* outCount)
    {
        if (outCount != null) *outCount = 0;
        if (cap != 0 && outIds == null) return ClientItemsNative.InvalidArgument;
        if (ReadsOff) return ClientItemsNative.Unavailable;
        var s = StateOf!;
        lock (s.Gate)
        {
            if (s.LocalPlayer.IsNone) return ClientItemsNative.Unavailable;
            var wantNonEmpty = (flags & (uint)InventoryKinds.NonEmpty) != 0;
            var kindBits = flags & (uint)(InventoryKinds.Containers | InventoryKinds.Players | InventoryKinds.Npcs);
            if (kindBits == 0) kindBits = (uint)(InventoryKinds.Containers | InventoryKinds.Players | InventoryKinds.Npcs);
            var list = new List<uint>();
            foreach (var (id, inv) in s.Inventories)
            {
                if (((uint)inv.Kinds & kindBits) == 0) continue;
                if (wantNonEmpty && !inv.Slots.Any(x => !x.Item.IsNone && x.Count > 0)) continue;
                list.Add(id);
            }
            if (outCount != null) *outCount = (uint)list.Count;
            var n = Math.Min(cap, (uint)list.Count);
            for (var i = 0; i < n; i++) outIds[i] = list[i];
            return list.Count > cap ? ClientItemsNative.BufferTooSmall : ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ContainerName(uint entity, byte* buf, uint cap, uint* outLen)
    {
        if (outLen != null) *outLen = 0;
        if (entity == 0 || buf == null || cap == 0) return ClientItemsNative.InvalidArgument;
        buf[0] = 0;
        if (ReadsOff) return ClientItemsNative.Unavailable;
        var s = StateOf!;
        lock (s.Gate)
        {
            if (s.LocalPlayer.IsNone) return ClientItemsNative.Unavailable;
            if (!s.Inventories.TryGetValue(entity, out var inv) || inv.Name is null) return ClientItemsNative.NotFound;
            var bytes = System.Text.Encoding.UTF8.GetBytes(inv.Name);
            if (outLen != null) *outLen = (uint)bytes.Length;
            var n = Math.Min(bytes.Length, (int)cap - 1);
            for (var i = 0; i < n; i++) buf[i] = bytes[i];
            buf[n] = 0;
            return bytes.Length >= cap ? ClientItemsNative.BufferTooSmall : ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Position(uint entity, ClientItemsNative.Vec3* outPos)
    {
        if (entity == 0 || outPos == null) return ClientItemsNative.InvalidArgument;
        if (ReadsOff) return ClientItemsNative.Unavailable;
        var s = StateOf!;
        lock (s.Gate)
        {
            if (s.LocalPlayer.IsNone) return ClientItemsNative.Unavailable;
            if (!s.Inventories.TryGetValue(entity, out var inv) || inv.Position is not { } p) return ClientItemsNative.NotFound;
            *outPos = new ClientItemsNative.Vec3 { X = p.X, Y = p.Y, Z = p.Z };
            return ClientItemsNative.Ok;
        }
    }

    private static bool SlotOk(ulong slot) =>
        slot != 0 && (slot & ~0xFFFFFFFFFFul) == 0 && (slot & 0xFFFFFFFFul) != 0 && ((slot >> 32) & 0xFFu) <= 7u;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Submit(ulong owner, ulong expectedSession, ClientItemsNative.Move* move, uint* id)
    {
        if (id != null) *id = 0;
        if (move == null || id == null || owner == 0 || move->Size != (uint)sizeof(ClientItemsNative.Move))
            return ClientItemsNative.InvalidArgument;
        if (MovesOff) return ClientItemsNative.Unavailable;
        if (move->Amount > 4 || move->Flag > 5 ||
            (move->Amount == 3 ? (move->Count == 0 || move->Count > 0xFFFFu) : move->Count != 0) ||
            (move->Source == 0 && move->SourceSlot == 0) || (move->Target == 0 && move->TargetSlot == 0) ||
            (move->SourceSlot != 0 && !SlotOk(move->SourceSlot)) || (move->TargetSlot != 0 && !SlotOk(move->TargetSlot)))
            return ClientItemsNative.InvalidArgument;
        var s = StateOf!;
        lock (s.Gate)
        {
            if (s.LocalPlayer.IsNone) return ClientItemsNative.ErrStale;
            if (s.Requests.Count(r => r.State == ClientMoveState.Queued) >= ClientItems.MaxQueuedMoves)
                return ClientItemsNative.ErrBusy;
            var req = new ClientItemsFakeState.RequestEntry
            {
                Id = s.NextId++,
                Owner = owner,
                IsEquip = false,
                Move = *move,
            };
            if (s.NextId == 0) s.NextId = 1;
            s.Requests.Add(req);
            *id = req.Id;
            return ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SubmitEquip(ulong owner, ulong expectedSession, ClientItemsNative.Equip* equip, uint* id)
    {
        if (id != null) *id = 0;
        if (equip == null || id == null || owner == 0 || equip->Size != (uint)sizeof(ClientItemsNative.Equip))
            return ClientItemsNative.InvalidArgument;
        if (EquipsOff) return ClientItemsNative.Unavailable;
        if (equip->Reserved != 0 || equip->Reserved2 != 0 || equip->Slot >= 20u || !SlotOk(equip->From))
            return ClientItemsNative.InvalidArgument;
        var s = StateOf!;
        lock (s.Gate)
        {
            if (s.LocalPlayer.IsNone) return ClientItemsNative.ErrStale;
            if (s.Requests.Count(r => r.State == ClientMoveState.Queued) >= ClientItems.MaxQueuedMoves)
                return ClientItemsNative.ErrBusy;
            var req = new ClientItemsFakeState.RequestEntry
            {
                Id = s.NextId++,
                Owner = owner,
                IsEquip = true,
                Equip = *equip,
            };
            if (s.NextId == 0) s.NextId = 1;
            s.Requests.Add(req);
            *id = req.Id;
            return ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetMoveStatus(ulong owner, uint id, ClientItemsNative.MoveStatus* outStatus)
    {
        if (outStatus == null || outStatus->Size != sizeof(ClientItemsNative.MoveStatus) || owner == 0)
            return ClientItemsNative.InvalidArgument;
        *outStatus = default;
        outStatus->Size = (uint)sizeof(ClientItemsNative.MoveStatus);
        var s = StateOf;
        if (s is null) return ClientItemsNative.Unavailable;
        lock (s.Gate)
        {
            var r = s.Requests.FirstOrDefault(x => x.Id == id && x.Owner == owner && !x.IsEquip);
            if (r is null) return ClientItemsNative.Ok;
            outStatus->State = (uint)r.State;
            outStatus->Step = r.Step;
            outStatus->Move = r.Move;
            return ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetEquipStatus(ulong owner, uint id, ClientItemsNative.EquipStatus* outStatus)
    {
        if (outStatus == null || outStatus->Size != sizeof(ClientItemsNative.EquipStatus) || owner == 0)
            return ClientItemsNative.InvalidArgument;
        *outStatus = default;
        outStatus->Size = (uint)sizeof(ClientItemsNative.EquipStatus);
        var s = StateOf;
        if (s is null) return ClientItemsNative.Unavailable;
        lock (s.Gate)
        {
            var r = s.Requests.FirstOrDefault(x => x.Id == id && x.Owner == owner && x.IsEquip);
            if (r is null) return ClientItemsNative.Ok;
            outStatus->State = (uint)r.State;
            outStatus->Step = r.Step;
            outStatus->Equip = r.Equip;
            return ClientItemsNative.Ok;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CancelFn(ulong owner, uint id, uint* cancelled)
    {
        if (cancelled != null) *cancelled = 0;
        if (cancelled == null || owner == 0) return ClientItemsNative.InvalidArgument;
        var s = StateOf;
        if (s is null) return ClientItemsNative.Unavailable;
        lock (s.Gate)
        {
            var r = s.Requests.FirstOrDefault(x => x.Id == id && x.Owner == owner && x.State == ClientMoveState.Queued);
            if (r is null) return ClientItemsNative.Ok;
            r.State = ClientMoveState.Cancelled;
            *cancelled = 1;
            return ClientItemsNative.Ok;
        }
    }
}
