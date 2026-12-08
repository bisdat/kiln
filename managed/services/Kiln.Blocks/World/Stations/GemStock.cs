// SPDX-License-Identifier: MIT
// GitHub #210: Shroud Forge Insert and Upgrade essence from the player's links registered with CraftSourceOptions.Gems,
// the managed half. The server pays natively (kiln-items, gems/PayLines -> rules/InventoryPay: the bag and, inside a base,
// its Magic chests first, then the Gems-opted links, all or nothing; also at wilds forges outside any base). On a Kiln
// client, the server sends the player's Gems-opted linked counts on kiln:craftstock (message 13, required: false), and the
// client caches them and hands them to kiln.stations.set_gem_stock (which updates kiln.ui.values' gemforge_linked_stock
// price-test hooks and AvailableListRet) ONLY while HudScreen.ShroudForge is open.
using System.Text;

namespace Kiln;

/// <summary>Server to client: whether the server counts and pays Shroud Forge Insert/Upgrade essence from the player's
/// Gems-opted links, and what those links hold per item (excluding the player's current base's Magic chests).</summary>
internal sealed record GemStockRows(bool Supported, CraftStockRow[] Rows)
{
    internal const ushort Id = 13;  // 1 to 12 are taken on kiln:craftstock

    internal static void Encode(GemStockRows m, NetWriter w)
    {
        var n = Math.Min(m.Rows.Length, GemStock.MaxRows);
        w.Bool(m.Supported).UInt16((ushort)n);
        for (var i = 0; i < n; i++) w.UInt32(m.Rows[i].Item).UInt32(m.Rows[i].Count);
    }

    internal static GemStockRows Decode(ref NetReader r)
    {
        var supported = r.Bool();
        var n = r.UInt16();
        if (n > GemStock.MaxRows) throw new InvalidDataException("too many gem-stock rows");
        var rows = new CraftStockRow[n];
        var seen = new HashSet<uint>();
        for (var i = 0; i < n; i++)
        {
            var item = r.UInt32();
            var count = r.UInt32();
            if (item == 0 || !seen.Add(item)) throw new InvalidDataException("invalid gem-stock row");
            rows[i] = new(item, count);
        }
        return new(supported, supported ? rows : []);
    }
}

internal static class GemStock
{
    internal const int MaxRows = StationsNative.MaxGemStock;
    internal const ulong RefreshSteps = 30;  // ~1.2 s, matching the other linked-source snapshots
    internal static readonly GemStockRows Off = new(false, []);

    private sealed class Session
    {
        public int Links;     // live Gems-opted handles of this player
        public string? Sent;  // key of the last message that went out; null: none or failed
        public bool Due = true;
    }

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, Session> Sessions = [];
    private static NetChannel? _channel;
    private static IDisposable? _tick;
    private static bool _attached, _playersWatched, _clientStarted;
    private static ulong _lastStep;

    // Client state: latest server message + whether HudScreen.ShroudForge is open now.
    private static readonly object ClientGate = new();
    private static GemStockRows _latest = Off;
    private static bool _forgeOpen, _nativeOn;

    /// <summary>Test hooks.</summary>
    internal static Func<EntityId, (int Rc, StationsNative.Stack[] Rows)>? RowsHook;
    internal static Func<EntityId, GemStockRows, bool>? SendHook;
    internal static Func<bool>? SupportedHook;
    internal static Func<bool, StationsNative.Stack[], int>? ApplyHook;
    internal static Func<bool>? ServerSideHook;

    internal static void Attach(NetChannel channel)
    {
        if (_attached) return;
        _attached = true;
        _channel = channel;
        // An older peer has no such message id and drops it.
        channel.Register<GemStockRows>(GemStockRows.Id, GemStockRows.Encode,
            static (ref NetReader r) => GemStockRows.Decode(ref r), static (m, _) => { if (!Client.IsHosting) ClientReceive(m); },
            NetDirection.ToClient);
    }

    // ================================================================ server ====

    internal static object? Track(EntityId player)
    {
        if (player.IsNone) return null;
        Session s;
        lock (Gate)
        {
            if (!Sessions.TryGetValue(player.Value, out var found)) Sessions[player.Value] = found = new Session();
            s = found;
            s.Links++;
            s.Due = true;
            _tick ??= ServiceTick.Add("crafting gem sources", static (in TickInfo t) => Pump(t.Step));
        }
        WatchPlayers();
        return s;
    }

    internal static void Untrack(EntityId player, object? session)
    {
        lock (Gate)
        {
            if (!Sessions.TryGetValue(player.Value, out var s) || !ReferenceEquals(s, session) || s.Links == 0) return;
            if (--s.Links == 0) s.Due = true;
        }
    }

    private static void WatchPlayers()
    {
        lock (Gate)
        {
            if (_playersWatched) return;
            _playersWatched = true;
        }
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;
        try
        {
            Events.On<PlayerLeftEvent>(static e => Gone(e.Player.Entity));
            Events.On<PlayerJoinedEvent>(static e => Joined(e.Player.Entity));
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or TypeInitializationException or FileNotFoundException)
        {
            ModLog.Warn($"crafting: gem sources do not see players leave ({e.Message})");
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    }

    internal static void Gone(EntityId player)
    {
        lock (Gate) Sessions.Remove(player.Value);
    }

    internal static void Joined(EntityId player)
    {
        lock (Gate)
        {
            if (!Sessions.TryGetValue(player.Value, out var s)) return;
            s.Sent = null;
            s.Due = true;
        }
    }

    internal static void Pump(ulong step)
    {
        List<(EntityId Player, Session S)>? due = null;
        lock (Gate)
        {
            var refresh = step >= _lastStep + RefreshSteps || step < _lastStep;
            if (refresh) _lastStep = step;
            foreach (var (p, s) in Sessions)
                if (s.Due || refresh) (due ??= []).Add((new EntityId(p), s));
        }
        if (due is null) return;
        foreach (var (player, s) in due)
        {
            bool closing;
            lock (Gate) closing = s.Links == 0;
            if (closing)
            {
                try { Deliver(player, Off); }
                catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException) { }
                lock (Gate)
                    if (Sessions.TryGetValue(player.Value, out var live) && ReferenceEquals(live, s) && s.Links == 0) Sessions.Remove(player.Value);
                continue;
            }
            GemStockRows m;
            try
            {
                m = Build(player);
            }
            catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or ArgumentException)
            {
                m = Off;
            }
            var key = Key(m);
            string? expectedSent;
            lock (Gate)
            {
                if (!Sessions.TryGetValue(player.Value, out var live) || !ReferenceEquals(live, s)) continue;
                if (!s.Due && s.Sent == key) continue;
                s.Due = false;
                expectedSent = s.Sent;
            }
            var ok = Deliver(player, m);
            lock (Gate)
            {
                if (!ok) s.Sent = null;
                else if (!s.Due && s.Sent == expectedSent) s.Sent = key;
            }
        }
    }

    internal static GemStockRows Build(EntityId player)
    {
        var supported = SupportedHook?.Invoke() ?? (Capabilities.Is(Crafting.GemSourcesCapability) && CraftingCore.HasGems);
        if (!supported) return Off;
        var (rc, rows) = RowsHook?.Invoke(player) ?? CraftingCore.GemStockRows(player);
        if (rc != StationsNative.Ok) return Off;
        var positive = rows.Where(r => r.Item != 0 && r.Count > 0).DistinctBy(r => r.Item).OrderBy(r => r.Item)
            .Select(r => new CraftStockRow(r.Item, r.Count)).ToArray();
        return positive.Length > MaxRows ? Off : new GemStockRows(true, positive);
    }

    internal static string Key(GemStockRows m)
    {
        var b = new StringBuilder(m.Supported ? "on;" : "off;");
        foreach (var r in m.Rows) b.Append(r.Item).Append('=').Append(r.Count).Append(';');
        return b.ToString();
    }

    private static bool Deliver(EntityId player, GemStockRows m)
    {
        if (SendHook is { } hook) return hook(player, m);
        if (Client.IsHosting && Client.HasLocalPlayer && Client.LocalPlayer == player) return ClientReceive(m);
        if (_channel is null || Network.PeerOf(player) is not { } peer || !peer.HasChannel(CraftStock.ChannelName)) return false;
        return _channel.SendTo(player, m);
    }

    internal static (bool Open, int Links) SessionOf(EntityId player)
    {
        lock (Gate) return Sessions.TryGetValue(player.Value, out var s) ? (true, s.Links) : (false, 0);
    }

    // ================================================================ client ====

    private static bool ServerSide() => ServerSideHook?.Invoke() ?? (Client.IsHosting || Network.ServerHasKiln);

    internal static void StartClient()
    {
        if (!CraftingCore.HasGems) return;
        lock (ClientGate)
        {
            if (_clientStarted) return;
            _clientStarted = true;
        }
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;
        try
        {
            Ui.Screens.Changed += ClientChanged;
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or TypeInitializationException)
        {
            ModLog.Warn($"crafting: gem sources client screen watch unavailable ({e.Message})");
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    }

    /// <summary>Caches the server's latest message; applies immediately to native only while ShroudForge is open.</summary>
    internal static bool ClientReceive(GemStockRows m)
    {
        lock (ClientGate)
        {
            if (!ServerSide())
            {
                _latest = Off;
                if (!_nativeOn) return true;
                _nativeOn = false;
                return (ApplyHook?.Invoke(false, []) ?? CraftingCore.SetGemStock(false, [])) == StationsNative.Ok;
            }
            _latest = m;
            var on = _forgeOpen && m.Supported && m.Rows.Length > 0;
            if (!on && !_nativeOn) return true;
            var rows = on ? m.Rows.Take(MaxRows).Select(r => new StationsNative.Stack { Item = r.Item, Count = r.Count }).ToArray() : [];
            _nativeOn = on;
            return (ApplyHook?.Invoke(on, rows) ?? CraftingCore.SetGemStock(on, rows)) == StationsNative.Ok;
        }
    }

    /// <summary>Activates cached linked gem stock when ShroudForge opens, and clears it immediately on close.</summary>
    internal static void ClientChanged(GameScreen before, GameScreen now)
    {
        lock (ClientGate)
        {
            var inKilnWorld = now.State == GameUiState.Play && ServerSide();
            if (!inKilnWorld) _latest = Off;
            var open = inKilnWorld && now.Hud == HudScreen.ShroudForge;
            if (open == _forgeOpen && (open || !_nativeOn)) return;
            _forgeOpen = open;
            var on = open && _latest.Supported && _latest.Rows.Length > 0;
            if (!on && !_nativeOn) return;
            var rows = on ? _latest.Rows.Take(MaxRows).Select(r => new StationsNative.Stack { Item = r.Item, Count = r.Count }).ToArray() : [];
            _nativeOn = on;
            _ = ApplyHook?.Invoke(on, rows) ?? CraftingCore.SetGemStock(on, rows);
        }
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            Sessions.Clear();
            _tick?.Dispose();
            _tick = null;
            _lastStep = 0;
        }
        lock (ClientGate)
        {
            _latest = Off;
            _forgeOpen = false;
            _nativeOn = false;
        }
        RowsHook = null;
        SendHook = null;
        SupportedHook = null;
        ApplyHook = null;
        ServerSideHook = null;
    }
}
