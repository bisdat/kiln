// SPDX-License-Identifier: MIT
// Durable cost receipts (kiln#248, since 0.2.0-dev.32.35). ItemCosts' receipts and request ids are part of the world's
// save generation: Kiln.Saves asks for them at every staging (Stage: one JSON document, kept in the Kiln-owned bundle
// service/kiln.item_costs/world beside every mod's data) and hands them back when it loads a generation (Restore), or lets
// them go when the world closes (Forget). The snapshot staging runs after the simulation step, so what is read there matches
// the inventories the game writes in the same world file. After a restart the same request id with the same cost (read
// again in the new session: kind, item, amount, allow_break) gives the same receipt and never debits again; another cost
// under it is RequestConflict; a cost that waited at the save becomes what the save proves (never ran, or uncertain); a
// restored paid take or wear refunds once while it was paid from a world holder and the load is exact. kiln.item_costs gets
// the request ids back too (import_settled), so a submit that skips this memory is refused natively. Tick thread.
using System.Buffers.Binary;
using System.Runtime.CompilerServices;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln;

public static unsafe partial class ItemCosts
{
    /// <summary>The receipts' side of the world's save (Kiln.Saves calls it; kiln#248).</summary>
    internal static class Durable
    {
        internal const int Format = 1;

        /// <summary>Receipts kept whole in a save, as in a process (the newest; restored ones go first).</summary>
        internal const int ReceiptsKept = SettledKept;

        /// <summary>Kiln.Saves: opens the world's data (its first use reads the loaded generation, and with it these
        /// receipts), so a request id is never looked up before the save's receipts are back.</summary>
        internal static Action? Open;

        /// <summary>Kiln.Saves: true while the world's data is not read yet (its writer is busy with the folder): a cost
        /// is refused (Busy) rather than looked up without the save's request ids.</summary>
        internal static Func<bool>? Waiting;

        private static bool _savesTried, _opening;

        /// <summary>Request ids a load restored before kiln.item_costs was found: imported when it is.</summary>
        private static ItemCostsNative.CostSettled[]? _pendingImport;

        /// <summary>The native table was found (Runtime.Table): a restore that came first is imported now.</summary>
        internal static void Found(ITable t)
        {
            if (_pendingImport is not { } ids) return;
            _pendingImport = null;
            if (!t.Durable) return;
            var rc = t.ImportSettled(ids);
            if (rc != ItemCostsNative.Ok) Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs refused the world's saved request ids ({rc})");
        }

        /// <summary>The load that restored the entries vouches for the world that came back (Exact or Staged): only then
        /// does a restored committed receipt prove its debit is in that world.</summary>
        private static bool _exact = true;

        /// <summary>What Kiln knows of a request id: its receipt, whether it came back with the world's save, whether a
        /// player paid it, and whether the load proves it (an in-process receipt always does).</summary>
        internal sealed record Saved(CostReceipt Receipt, bool Restored, bool Player, bool Exact);

        internal static void ResetForTests()
        {
            _savesTried = true;  // tests never start Kiln.Saves from here
            _opening = false;
            _exact = true;
            Open = null;
            Waiting = null;
            _pendingImport = null;
        }

        /// <summary>Starts Kiln.Saves once (an ItemCosts user may never touch it otherwise; WorldConfig does the same) and
        /// opens the world's data.</summary>
        internal static void EnsureOpen()
        {
            if (!_savesTried)
            {
                _savesTried = true;
                try
                {
                    if (Type.GetType("Kiln.SavesRuntime, Kiln.Saves") is { } t) RuntimeHelpers.RunModuleConstructor(t.Module.ModuleHandle);
                }
                catch (Exception e)
                {
                    Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs: Kiln.Saves could not be started; receipts are kept for this process only: {e.Message}");
                }
            }
            if (_opening || Open is not { } open) return;
            _opening = true;
            try
            {
                open();
            }
            catch (Exception e)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs: the world's saved receipts could not be opened: {e.Message}");
            }
            finally
            {
                _opening = false;
            }
        }

        /// <summary>ItemCosts holds this request id now (running or settled, restored included).</summary>
        internal static bool Knows(Guid id)
        {
            lock (Gate) return ByRequest.ContainsKey(id) || Settled.ContainsKey(id);
        }

        internal static Saved? Lookup(Guid id)
        {
            lock (Gate)
                return Settled.TryGetValue(id, out var d) ? new Saved(d.Receipt, d.Restored, d.Cost.CharacterSession != 0, !d.Restored || _exact) : null;
        }

        internal static int RestoredCount
        {
            get
            {
                lock (Gate) return Settled.Values.Count(d => d.Restored);
            }
        }

        // ------------------------------------------------------------------------------------------------ stage ----

        /// <summary>A staging of the world's save: receipts that settled in the last simulation step are taken in first
        /// (their events wait for the tick: no mod handler runs inside a staging), then this world's receipts, restored ones
        /// included, and the request ids kiln.item_costs keeps for it. Null when there is nothing to keep.
        /// <paramref name="settled"/>: nothing simulates between this read and the game's snapshot (the snapshot staging,
        /// a shutdown save); a cost still waiting then never ran in that world file.</summary>
        internal static string? Stage(bool settled)
        {
            var t = Runtime.Current;
            if (t != null) Runtime.Pump(quiet: true);
            ulong epoch = 0;
            if (t != null && t.Status(out var st)) epoch = st.WorldEpoch;
            var receipts = new JsonArray();
            var fallback = new List<ItemCostsNative.CostSettled>();
            lock (Gate)
            {
                var written = new HashSet<Guid>();
                foreach (var id in SettledOrder)
                {
                    if (!Settled.TryGetValue(id, out var d) || (!d.Restored && (epoch == 0 || d.Cost.WorldEpoch != epoch)) || !written.Add(id)) continue;
                    receipts.Add(Write(d.Cost, d.Receipt, StateOf(d.Receipt), Ledger.GetValueOrDefault(id)));
                    fallback.Add(Id(d.Cost, StateCode(d.Receipt)));
                }
                foreach (var p in InFlight.Values.OrderBy(p => p.Ticket))
                {
                    if (epoch == 0 || p.Cost.WorldEpoch != epoch || !written.Add(p.Ask.RequestId)) continue;
                    var waiting = new CostReceipt(p.Ask.Item, p.Ask.Amount, 0, false)
                    {
                        RequestId = p.Ask.RequestId, NativeTicket = p.Ticket, Kind = p.Ask.Kind, Selection = p.Ask.Selection, RefundOf = p.Ask.RefundOf,
                        WorldEpoch = p.Cost.WorldEpoch,
                    };
                    receipts.Add(Write(p.Cost, waiting, "queued", null));
                    fallback.Add(Id(p.Cost, ItemCostsNative.Queued));
                }
            }
            var ids = t is { Durable: true } && t.ExportSettled(epoch, out var exported) == ItemCostsNative.Ok ? exported.ToList() : fallback;
            if (receipts.Count == 0 && ids.Count == 0) return null;
            var doc = new JsonObject
            {
                ["format"] = Format,
                ["kiln"] = Game.KilnVersion,
                ["settled"] = settled,
                ["ids"] = Convert.ToBase64String(PackIds(ids)),
                ["receipts"] = receipts,
            };
            return doc.ToJsonString();
        }

        private static ItemCostsNative.CostSettled Id(in ItemCostsNative.SelectedCost c, uint state) => new()
        {
            Size = (uint)sizeof(ItemCostsNative.CostSettled), State = state, Kind = c.Kind, RequestLo = c.RequestLo, RequestHi = c.RequestHi,
            Fingerprint = ItemCostsNative.Fingerprint(c.Kind, c.Item, c.Amount, c.AllowBreak),
        };

        private static string StateOf(CostReceipt r) => r.State switch
        {
            CostState.Committed => "committed",
            CostState.Uncertain => "uncertain",
            _ => "refused",
        };

        private static uint StateCode(CostReceipt r) => r.State switch
        {
            CostState.Committed => ItemCostsNative.Committed,
            CostState.Uncertain => ItemCostsNative.Uncertain,
            _ => ItemCostsNative.Refused,
        };

        private static JsonObject Write(in ItemCostsNative.SelectedCost c, CostReceipt r, string state, PaidCost? paid)
        {
            var o = new JsonObject
            {
                ["request"] = r.RequestId.ToString(),
                ["state"] = state,
                ["kind"] = (int)r.Kind,
                ["item"] = r.Item.Value,
                ["requested"] = r.Requested,
                ["taken"] = r.Taken,
                ["disposition"] = (int)r.Disposition,
                ["refusal"] = (int)r.Refusal,
                ["reason"] = r.Reason,
                ["ticket"] = r.NativeTicket,
                ["world"] = r.WorldEpoch,
                ["step"] = r.Step,
                ["cost"] = new JsonObject
                {
                    ["kind"] = c.Kind, ["holder"] = c.Holder, ["slot"] = c.Slot, ["item"] = c.Item, ["expected"] = c.ExpectedCount,
                    ["itemEntity"] = c.ItemEntity, ["itemStamp"] = c.ItemStamp, ["amount"] = c.Amount, ["allowBreak"] = c.AllowBreak,
                    ["session"] = c.CharacterSession, ["world"] = c.WorldEpoch,
                },
            };
            if (r.DurabilityBefore is { } b) o["durabilityBefore"] = b;
            if (r.DurabilityAfter is { } a) o["durabilityAfter"] = a;
            if (r.RefundOf is { } of) o["refundOf"] = of.ToString();
            if (r.Selection is { } s)
            {
                var sel = new JsonObject
                {
                    ["owner"] = s.InventoryOwner.Id.Value, ["ownerSerial"] = s.InventoryOwner.Serial, ["slot"] = s.Slot.Value,
                    ["item"] = s.ExpectedItem.Value, ["count"] = s.ExpectedCount,
                };
                if (!s.Instance.IsNone) sel["instance"] = new JsonArray(s.Instance.Entity.Id.Value, s.Instance.Entity.Serial, s.Instance.Item.Value);
                o["selection"] = sel;
            }
            if (paid != null)
            {
                var p = new JsonObject { ["returned"] = paid.Returned, ["closed"] = paid.Closed };
                // a receipt a load could not prove stays unprovable in every later save (its `returned` may be stale)
                if (paid.NoRefund is { } why) p["noRefund"] = why;
                o["paid"] = p;
            }
            return o;
        }

        // ---------------------------------------------------------------------------------------------- restore ----

        /// <summary>A generation of the world was loaded: its receipts replace the ones the load before restored (null:
        /// none). <paramref name="exact"/>: the generation is the world file's own (Exact or Staged); else the world file is
        /// newer than the data and nothing in it proves what happened after the save.</summary>
        internal static void Restore(string? json, bool exact)
        {
            Forget();
            if (json is null) return;
            JsonObject doc;
            try
            {
                doc = JsonNode.Parse(json)?.AsObject() ?? throw new JsonException("empty");
            }
            catch (Exception e) when (e is JsonException or InvalidOperationException)
            {
                Backend.Current.Log(0, LogLevel.Error, $"kiln.item_costs: the world's saved receipts do not read ({e.Message}); none restored");
                return;
            }
            var format = doc["format"]?.GetValue<int>() ?? 0;
            if (format != Format)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs: the world's saved receipts are of format {format}, this Kiln reads {Format}; none restored");
                return;
            }
            _exact = exact;
            var settledStaging = doc["settled"]?.GetValue<bool>() ?? false;
            var restored = new List<(Guid Id, Done Done, JsonObject? Paid, bool Converted)>();
            foreach (var node in doc["receipts"] as JsonArray ?? [])
            {
                if (node is not JsonObject o) continue;
                try
                {
                    var (cost, receipt, converted) = Read(o, settledStaging, exact);
                    restored.Add((receipt.RequestId, new Done(cost, receipt, true), o["paid"] as JsonObject, converted));
                }
                catch (Exception e) when (e is JsonException or InvalidOperationException or FormatException or NullReferenceException or ArgumentException)
                {
                    Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs: a saved receipt does not read ({e.Message}); skipped");
                }
            }
            if (restored.Count > ReceiptsKept) restored = restored.Skip(restored.Count - ReceiptsKept).ToList();
            var ids = new Dictionary<Guid, ItemCostsNative.CostSettled>();
            try
            {
                if (doc["ids"]?.GetValue<string>() is { Length: > 0 } packed)
                    foreach (var e in UnpackIds(Convert.FromBase64String(packed)))
                        ids[RequestIdOf(e.RequestLo, e.RequestHi)] = e with { State = e.State == ItemCostsNative.Queued ? Converted(settledStaging, exact) : e.State };
            }
            catch (Exception e) when (e is FormatException or InvalidOperationException)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs: the world's saved request ids do not read ({e.Message}); the receipts' own are restored");
            }
            lock (Gate)
            {
                var fresh = new List<Guid>();
                var freshPaid = new List<Guid>();
                foreach (var (id, done, paid, _) in restored)
                {
                    ids.TryAdd(id, Id(done.Cost, StateCode(done.Receipt)));
                    if (Settled.ContainsKey(id) || ByRequest.ContainsKey(id)) continue;  // this process's own entry answers
                    Settled[id] = done;
                    fresh.Add(id);
                    if (paid is null || done.Receipt is not { Committed: true, Uncertain: false, Taken: > 0, RefundOf: null } ||
                        done.Receipt.Kind is not (CostKind.StackTake or CostKind.GearWear)) continue;
                    var player = done.Cost.CharacterSession != 0;
                    Ledger[id] = new PaidCost(done.Receipt, 0)
                    {
                        Returned = paid["returned"]?.GetValue<int>() ?? 0,
                        Closed = paid["closed"]?.GetValue<bool>() ?? false,
                        Restored = true,
                        NoRefund = player
                            ? "the cost was paid from a player's inventory before the restart: whether the character that came back carries the debit is not known"
                            : !exact ? "the world's data is older than its world file: whether the cost is still paid in the world that came back is not known"
                            : paid["noRefund"]?.GetValue<string>(),  // an earlier load could not prove it, and nothing since does
                    };
                    freshPaid.Add(id);
                }
                Reorder(SettledOrder, fresh, Settled.ContainsKey);
                Reorder(LedgerOrder, freshPaid, Ledger.ContainsKey);
                TrimSettled();
                while (LedgerOrder.Count > LedgerKept) Ledger.Remove(LedgerOrder.Dequeue());
                // a refund that waited at the save ended as the save proves: it gave back nothing (it may be asked again),
                // or it is uncertain (its cost is never refunded again)
                foreach (var (_, done, _, converted) in restored)
                    if (converted && done.Receipt.Uncertain && done.Receipt.RefundOf is { } of && Ledger.TryGetValue(of, out var cost) && cost.Restored)
                        cost.Closed = true;
            }
            var t = Runtime.Current;
            if (t is null) _pendingImport = ids.Values.ToArray();  // imported when kiln.item_costs is found
            else if (t.Durable)
            {
                var rc = t.ImportSettled(ids.Values.ToArray());
                if (rc != ItemCostsNative.Ok) Backend.Current.Log(0, LogLevel.Warn, $"kiln.item_costs refused the world's saved request ids ({rc})");
            }
            Backend.Current.Log(0, LogLevel.Info, $"kiln.item_costs: {restored.Count} receipt(s) and {ids.Count} request id(s) of the world's save restored" +
                                                  (exact ? "" : " (the world file is newer than this save: none of them proves a debit in it)"));
        }

        private static uint Converted(bool settledStaging, bool exact) => settledStaging && exact ? ItemCostsNative.Refused : ItemCostsNative.Uncertain;

        private static (ItemCostsNative.SelectedCost Cost, CostReceipt Receipt, bool Converted) Read(JsonObject o, bool settledStaging, bool exact)
        {
            var id = Guid.Parse(o["request"]!.GetValue<string>());
            var c = o["cost"]!.AsObject();
            var cost = new ItemCostsNative.SelectedCost
            {
                Size = (uint)sizeof(ItemCostsNative.SelectedCost), Kind = U(c, "kind"), Holder = U(c, "holder"), Slot = c["slot"]!.GetValue<ulong>(), Item = U(c, "item"),
                ExpectedCount = U(c, "expected"), ItemEntity = U(c, "itemEntity"), ItemStamp = U(c, "itemStamp"), Amount = U(c, "amount"), AllowBreak = U(c, "allowBreak"),
                CharacterSession = c["session"]!.GetValue<ulong>(), WorldEpoch = c["world"]!.GetValue<ulong>(),
            };
            var (lo, hi) = Halves(id);
            cost.RequestLo = lo;
            cost.RequestHi = hi;
            ItemSelection? selection = null;
            if (o["selection"] is JsonObject s)
            {
                var instance = s["instance"] is JsonArray a
                    ? new ItemInstanceRef(new EntityRef(new EntityId(a[0]!.GetValue<uint>()), a[1]!.GetValue<ulong>()), new ItemId(a[2]!.GetValue<uint>()))
                    : ItemInstanceRef.None;
                selection = new ItemSelection(new EntityRef(new EntityId(U(s, "owner")), s["ownerSerial"]!.GetValue<ulong>()), new SlotId(s["slot"]!.GetValue<ulong>()),
                    new ItemId(U(s, "item")), s["count"]!.GetValue<int>(), instance);
            }
            var state = o["state"]!.GetValue<string>();
            var converted = state == "queued";
            var committed = state == "committed";
            var uncertain = state == "uncertain" || (converted && Converted(settledStaging, exact) == ItemCostsNative.Uncertain);
            var refusal = (CostRefusal)(o["refusal"]?.GetValue<int>() ?? 0);
            var reason = o["reason"]?.GetValue<string>() ?? "";
            if (converted)
            {
                refusal = uncertain ? CostRefusal.None : CostRefusal.WorldEnded;
                reason = !uncertain ? "the world was saved before the cost ran: in the world that came back it never ran"
                    : !exact ? "the cost waited when the world was saved, and the world file is newer than that save: whether it ran is not known"
                    : "the cost waited when the world was saved one simulation step before the game's snapshot: whether it ran is not known";
            }
            var receipt = new CostReceipt(new ItemId(o["item"]!.GetValue<uint>()), o["requested"]!.GetValue<int>(), o["taken"]!.GetValue<int>(), committed)
            {
                RequestId = id, NativeTicket = o["ticket"]?.GetValue<ulong>() ?? 0, Kind = (CostKind)o["kind"]!.GetValue<int>(), Selection = selection,
                Uncertain = uncertain, Disposition = (CostDisposition)(o["disposition"]?.GetValue<int>() ?? 0), Refusal = refusal, Reason = reason,
                DurabilityBefore = o["durabilityBefore"]?.GetValue<int>(), DurabilityAfter = o["durabilityAfter"]?.GetValue<int>(),
                RefundOf = o["refundOf"]?.GetValue<string>() is { } of ? Guid.Parse(of) : null, Step = o["step"]?.GetValue<ulong>() ?? 0,
                WorldEpoch = o["world"]?.GetValue<ulong>() ?? 0,
            };
            return (cost, receipt, converted);
        }

        private static uint U(JsonObject o, string name) => o[name]!.GetValue<uint>();

        // restored ids go first in line (they are older than anything this process did), the rest keep their order
        private static void Reorder(Queue<Guid> order, List<Guid> restored, Func<Guid, bool> present)
        {
            var rest = order.Where(id => present(id) && !restored.Contains(id)).ToList();
            order.Clear();
            foreach (var id in restored) order.Enqueue(id);
            foreach (var id in rest) order.Enqueue(id);
        }

        /// <summary>The world closed (or another generation loads): every restored receipt and request id goes, here and in
        /// kiln.item_costs. This process's own receipts stay (their world epoch keeps them out of another world's save).</summary>
        internal static void Forget()
        {
            var had = false;
            lock (Gate)
            {
                foreach (var id in Settled.Where(kv => kv.Value.Restored).Select(kv => kv.Key).ToList())
                {
                    Settled.Remove(id);
                    had = true;
                }
                foreach (var id in Ledger.Where(kv => kv.Value.Restored).Select(kv => kv.Key).ToList()) Ledger.Remove(id);
                Reorder(SettledOrder, [], Settled.ContainsKey);
                Reorder(LedgerOrder, [], Ledger.ContainsKey);
            }
            _exact = true;
            _pendingImport = null;
            if (Runtime.Current is { Durable: true } t && (had || t.ExportSettled(0, out var left) != ItemCostsNative.Ok || left.Any(e => (e.Flags & ItemCostsNative.SettledRestored) != 0)))
                t.ImportSettled([]);
        }

        // ------------------------------------------------------------------------------------------ request ids ----

        private const int IdBytes = 32;  // lo, hi, fingerprint (8 each), state, kind (4 each); little-endian

        internal static byte[] PackIds(IReadOnlyCollection<ItemCostsNative.CostSettled> ids)
        {
            var b = new byte[ids.Count * IdBytes];
            var at = 0;
            foreach (var e in ids)
            {
                var s = b.AsSpan(at, IdBytes);
                BinaryPrimitives.WriteUInt64LittleEndian(s, e.RequestLo);
                BinaryPrimitives.WriteUInt64LittleEndian(s[8..], e.RequestHi);
                BinaryPrimitives.WriteUInt64LittleEndian(s[16..], e.Fingerprint);
                BinaryPrimitives.WriteUInt32LittleEndian(s[24..], e.State);
                BinaryPrimitives.WriteUInt32LittleEndian(s[28..], e.Kind);
                at += IdBytes;
            }
            return b;
        }

        internal static List<ItemCostsNative.CostSettled> UnpackIds(byte[] b)
        {
            if (b.Length % IdBytes != 0) throw new FormatException($"{b.Length} bytes is no whole number of {IdBytes}-byte request ids");
            var list = new List<ItemCostsNative.CostSettled>(b.Length / IdBytes);
            for (var at = 0; at < b.Length; at += IdBytes)
            {
                var s = b.AsSpan(at, IdBytes);
                var e = new ItemCostsNative.CostSettled
                {
                    Size = (uint)sizeof(ItemCostsNative.CostSettled), RequestLo = BinaryPrimitives.ReadUInt64LittleEndian(s),
                    RequestHi = BinaryPrimitives.ReadUInt64LittleEndian(s[8..]), Fingerprint = BinaryPrimitives.ReadUInt64LittleEndian(s[16..]),
                    State = BinaryPrimitives.ReadUInt32LittleEndian(s[24..]), Kind = BinaryPrimitives.ReadUInt32LittleEndian(s[28..]),
                };
                if (e.RequestLo != 0 || e.RequestHi != 0) list.Add(e);
            }
            return list;
        }
    }
}
