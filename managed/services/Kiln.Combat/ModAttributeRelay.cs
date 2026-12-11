// SPDX-License-Identifier: MIT
// Mods' own attributes from a server to its Kiln clients (since 0.2.0-dev.32.37): the Kiln channel "kiln:attributes" v1
// (required: false: it never blocks a join; a vanilla client or an older Kiln has no channel and simply sees nothing).
// Messages:
//  - Values (1): (entity, attribute id, effective value) for players (entities 1..1023), the changes of the last steps
//    batched at most every 3rd step, and every player's values at once to a client when it is in game (its first player).
//    12 bytes a value; a batch larger than the channel's message limit goes as several messages (MessagesFor).
// Only the server sends (NetDirection.ToClient: kiln.net drops the message type from a client, and OnValues ignores it
// anywhere but a joined client), so no client can set a value. A client keeps at most MaxRemote values.
// Mod attributes are named by their id (FNV-1a of the GUID made from "<mod>:<name>"), the same on every side, so a client
// with the same mod maps it to its own ModAttribute; a client without the mod keeps the value under the id. A hosting
// client is a peer of its own server: it reads the live values and drops its copies.
namespace Kiln;

internal static class ModAttributeRelay
{
    public const string ChannelName = "kiln:attributes";
    public const string ChannelVersion = "1";
    public const byte WireVersion = 1;
    private const ushort MsgValues = 1;
    internal const int MaxValues = 8192;
    /// <summary>A joined client's cache: (entity, id) pairs it keeps at most (16 players x 256 mod attributes is 4096).</summary>
    internal const int MaxRemote = 65536;
    private const int HeaderBytes = 3, ValueBytes = 12;

    internal sealed record ValuesMsg(byte Version, (uint Entity, uint Id, float Value)[] Values);

    private static readonly object Lock = new();
    private static readonly Dictionary<ulong, float> Queued = new();  // Lock: (entity, id) -> newest value
    private static readonly Dictionary<uint, uint> Served = new();     // server: peer id -> the player it was served with
    private static NetChannel? _channel;
    private static bool _started;
    private static long _sent, _received;

    public static bool Open => _channel is not null;
    public static long Sent => Interlocked.Read(ref _sent);
    public static long Received => Interlocked.Read(ref _received);

    /// <summary>Opens the channel (Kiln's own, not the calling mod's). Idempotent; fails soft without kiln.net.</summary>
    public static void Start()
    {
        lock (Lock)
        {
            if (_started) return;
            _started = true;
            bool net;
            try
            {
                net = Network.Available;
            }
            catch (Exception)
            {
                return;
            }
            if (!net) return;
            var outer = ModContext.CurrentMod;
            ModContext.CurrentMod = null;
            try
            {
                _channel = Network.Channel(ChannelName, ChannelVersion, required: false)
                    .Register<ValuesMsg>(MsgValues, static (m, w) => Encode(w, m), static (ref NetReader r) => Decode(ref r),
                        static (m, ctx) => OnValues(m), NetDirection.ToClient);
                Network.Disconnected += static _ => ModAttributeRegistry.ForgetRemote();
            }
            catch (Exception e)
            {
                ModAttributeLog.Warn($"relay channel {ChannelName} unavailable: {e.Message}");
            }
            finally
            {
                ModContext.CurrentMod = outer;
            }
        }
    }

    // ---- the wire ----

    internal static void Encode(NetWriter w, ValuesMsg m)
    {
        w.Byte(m.Version);
        w.UInt16((ushort)m.Values.Length);
        foreach (var (e, id, v) in m.Values) w.UInt32(e).UInt32(id).Single(v);
    }

    internal static ValuesMsg Decode(ref NetReader r)
    {
        var version = r.Byte();
        if (version != WireVersion) throw new NetFormatException($"{ChannelName}: values version {version}, this Kiln reads {WireVersion}");
        int n = r.UInt16();
        if (n > MaxValues) throw new NetFormatException($"{ChannelName}: {n} values (at most {MaxValues})");
        var values = new (uint, uint, float)[n];
        for (var i = 0; i < n; i++)
        {
            var e = r.UInt32();
            var id = r.UInt32();
            var v = r.Single();
            values[i] = (e, id, v);
        }
        return new ValuesMsg(version, values);
    }

    // ---- the server (tick thread) ----

    /// <summary>A player's changed value, sent with the next batch.</summary>
    internal static void Queue(uint entity, uint id, float value)
    {
        if (entity is 0 or > 1023 || _channel is null) return;
        lock (Lock)
            if (Queued.Count < MaxValues) Queued[ModAttributeRegistry.RemoteKey(entity, id)] = value;
    }

    /// <summary>Tick: the queued changes to every client (at most every 3rd step), and every value to clients newly in
    /// game.</summary>
    internal static void Flush(ulong step)
    {
        if (_channel is not { } ch) return;
        if (step % 25 == 7) ServeNewPeers(ch);
        if (step % 3 != 0) return;
        (uint, uint, float)[] batch;
        lock (Lock)
        {
            if (Queued.Count == 0) return;
            batch = new (uint, uint, float)[Queued.Count];
            var i = 0;
            foreach (var (k, v) in Queued) batch[i++] = ((uint)(k >> 32), (uint)k, v);
            Queued.Clear();
        }
        try
        {
            foreach (var part in MessagesFor(batch, ch.MaxMessageBytes)) Interlocked.Add(ref _sent, ch.SendToAll(part));
        }
        catch (Exception e)
        {
            ModAttributeLog.Warn($"sending values failed: {e.Message}");
        }
    }

    /// <summary><paramref name="values"/> as messages that each fit <paramref name="maxMessageBytes"/> (the channel's
    /// limit: kiln.net's maxMessageBytes may be set as low as 1024).</summary>
    internal static IEnumerable<ValuesMsg> MessagesFor((uint, uint, float)[] values, int maxMessageBytes)
    {
        var per = Math.Clamp((maxMessageBytes - HeaderBytes) / ValueBytes, 1, MaxValues);
        if (values.Length <= per)
        {
            yield return new ValuesMsg(WireVersion, values);
            yield break;
        }
        for (var i = 0; i < values.Length; i += per) yield return new ValuesMsg(WireVersion, values[i..Math.Min(values.Length, i + per)]);
    }

    private static void ServeNewPeers(NetChannel ch)
    {
        IReadOnlyList<NetPeer> peers;
        try
        {
            peers = Network.Peers;
        }
        catch (Exception)
        {
            return;
        }
        if (peers.Count == 0)
        {
            lock (Lock) Served.Clear();
            return;
        }
        List<uint> due;
        lock (Lock) due = ActionSpeedRelay.Due(peers.Select(p => (p.Id, p.Player.Value, p.State == NetPeerState.Ready && p.HasChannel(ChannelName))), Served);
        if (due.Count == 0) return;
        var snapshot = Snapshot();
        if (snapshot.Length == 0) return;
        foreach (var id in due)
            if (peers.FirstOrDefault(p => p.Id == id) is { } peer)
                try
                {
                    foreach (var part in MessagesFor(snapshot, ch.MaxMessageBytes))
                        if (ch.SendTo(peer, part)) Interlocked.Increment(ref _sent);
                }
                catch (Exception e)
                {
                    ModAttributeLog.Warn($"sending values to {peer.Name} failed: {e.Message}");
                }
    }

    /// <summary>Every player's value of every replicated mod attribute that differs from its default.</summary>
    internal static (uint, uint, float)[] Snapshot()
    {
        var list = new List<(uint, uint, float)>();
        IReadOnlyList<Player> players;
        try
        {
            players = Players.All;
        }
        catch (Exception)
        {
            return [];
        }
        foreach (var a in ModAttributeRegistry.All)
        {
            if (!a.Options.Replicated) continue;
            var d = (float)ModAttributeRegistry.DefaultOf(a, ModAttributeSlot.Value);
            foreach (var p in players)
            {
                var v = (float)a.Get(p.Entity);
                if (!v.Equals(d) && list.Count < MaxValues) list.Add((p.Entity.Value, a.Id.Value, v));
            }
        }
        return list.ToArray();
    }

    // ---- the client ----

    private static void OnValues(ValuesMsg m)
    {
        Interlocked.Increment(ref _received);
        if (!ModAttributeRegistry.IsJoinedClient()) return;  // a host's own copy: it reads the live values
        ModAttributeRegistry.ApplyRemote(m.Values);
    }

    /// <summary>Tests only.</summary>
    internal static void ResetForTests()
    {
        lock (Lock)
        {
            Queued.Clear();
            Served.Clear();
            _channel = null;
            _started = false;
        }
    }
}
