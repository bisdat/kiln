// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>
/// Opt-in joined-client attribution relay (<c>kiln:gemdmg</c> v1). Joined clients send a 1-byte subscribe interest
/// message only when subscribing to <see cref="GemDamageEvent"/> or calling <see cref="Gems.EnableClientDamageAttribution"/>;
/// the server streams compact gem-damage hit records only to interested peers. Zero traffic when unused.
/// </summary>
internal static class GemDamageRelay
{
    internal const string ChannelName = "kiln:gemdmg";
    internal const string ChannelVersion = "1";
    internal const ushort MsgInterest = 1;
    internal const ushort MsgDamage = 2;
    internal const int MaxDisplayNameChars = 128;
    internal const int MaxDisplayNameBytes = 512;
    internal const int MaxInterestedPeers = 512;
    internal const int MaxBroadcastsPerStep = 128;

    internal sealed record InterestMsg(bool Subscribed);

    internal sealed record GemDamagePacket(
        uint ImpactId,
        uint Target,
        uint Player,
        uint GemItemId,
        int GemLevel,
        byte Slot,
        byte Kind,
        uint OriginEntity,
        int Amount,
        uint Flags,
        byte Origin,
        bool Lethal,
        ulong Step,
        string DisplayName,
        byte[] TypeIndices,
        int[] TypeAmounts);

    private static readonly object Gate = new();
    private static readonly HashSet<uint> InterestedPeers = new();

    private static NetChannel? _channel;
    private static int _started;
    private static int _hasRemoteSubscribers;
    private static bool _sentClientInterest;
    private static bool _clientTickWatched;
    private static ulong _broadcastStep;
    private static int _broadcastsThisStep;

    // Test hooks (null in production).
    internal static Func<bool> IsJoinedClient = static () => Client.Available && Client.IsRemote;
    internal static Action<InterestMsg>? SendToServerHook;
    internal static Action<uint, GemDamagePacket>? SendToPeerHook;

    internal static bool HasRemoteSubscribers => Volatile.Read(ref _hasRemoteSubscribers) != 0;

    internal static void Start()
    {
        if (Interlocked.Exchange(ref _started, 1) != 0) return;
        GemDamageTracker.EnsureSubscriptionHook();
        ModContext? outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;
        try
        {
            var ch = Network.Channel(ChannelName, ChannelVersion, required: false)
                .Register<InterestMsg>(MsgInterest, EncodeInterest, DecodeInterest, OnInterest, NetDirection.ToServer)
                .Register<GemDamagePacket>(MsgDamage, EncodeDamage, DecodeDamage, OnDamage, NetDirection.ToClient);
            ch.Ready += _ => OnChannelReady();
            Network.ServerReady += _ => SyncInterest();
            Network.Disconnected += _ => OnDisconnected();
            Events.On<NetPeerLeftEvent>(e => OnPeerLeft(e.Peer.Id));
            _channel = ch;
            SyncInterest();
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
        {
            // Headless tests without network table: keep started=0 so tests with seams/lazy start can retry cleanly.
            Volatile.Write(ref _started, 0);
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    }

    internal static void OnLocalSubscriberChanged()
    {
        if (_channel is null) Start();
        SyncInterest();
        GemDamageTracker.SyncCombatTracking();
    }

    internal static void SyncInterest()
    {
        if (!IsJoinedClient())
        {
            StopClientTickWatch();
            return;
        }
        var want = GemDamageTracker.LocalClientAttributionWanted;
        if (want) StartClientTickWatch();
        else StopClientTickWatch();

        if (want == _sentClientInterest) return;
        if (SendInterestMessage(want))
            _sentClientInterest = want;
    }

    private static void OnChannelReady()
    {
        if (!IsJoinedClient()) return;
        _sentClientInterest = false;
        SyncInterest();
    }

    private static void OnDisconnected()
    {
        _sentClientInterest = false;
        StopClientTickWatch();
        GemDamageTracker.ClearClientCache();
        lock (Gate)
        {
            InterestedPeers.Clear();
            Volatile.Write(ref _hasRemoteSubscribers, 0);
        }
        GemDamageTracker.SyncCombatTracking();
    }

    private static void OnPeerLeft(uint peerId)
    {
        bool changed;
        lock (Gate)
        {
            changed = InterestedPeers.Remove(peerId);
            if (changed) Volatile.Write(ref _hasRemoteSubscribers, InterestedPeers.Count > 0 ? 1 : 0);
        }
        if (changed) GemDamageTracker.SyncCombatTracking();
    }

    private static bool SendInterestMessage(bool subscribed)
    {
        var msg = new InterestMsg(subscribed);
        if (SendToServerHook is { } hook)
        {
            hook(msg);
            return true;
        }
        if (_channel is { ReachesServer: true } ch)
            return ch.SendToServer(msg);
        return false;
    }

    private static void StartClientTickWatch()
    {
        if (_clientTickWatched) return;
        try
        {
            Client.Tick += OnClientTick;
            _clientTickWatched = true;
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
        {
            // offline unit tests without native kiln.client tick
        }
    }

    private static void StopClientTickWatch()
    {
        if (!_clientTickWatched) return;
        _clientTickWatched = false;
        try { Client.Tick -= OnClientTick; }
        catch { }
    }

    private static void OnClientTick(in TickInfo _)
    {
        if (!IsJoinedClient())
        {
            StopClientTickWatch();
            return;
        }
        if (!GemDamageTracker.LocalClientAttributionWanted && _sentClientInterest)
            SyncInterest();
    }

    // ---- Server Receive & Broadcast ----

    internal static void ReceiveInterestForTests(uint peerId, bool isServerPeer, InterestMsg msg) =>
        HandleInterest(peerId, isServerPeer, msg);

    private static void OnInterest(InterestMsg msg, NetContext ctx)
    {
        if (ctx.Sender is not { } sender) return;
        HandleInterest(sender.Id, sender.IsServer, msg);
    }

    private static void HandleInterest(uint peerId, bool isServerPeer, InterestMsg msg)
    {
        if (IsJoinedClient() || isServerPeer || peerId == 0) return;
        var becameNonEmpty = false;
        var changed = false;
        lock (Gate)
        {
            if (msg.Subscribed)
            {
                if (InterestedPeers.Count < MaxInterestedPeers)
                {
                    var wasEmpty = InterestedPeers.Count == 0;
                    changed = InterestedPeers.Add(peerId);
                    becameNonEmpty = wasEmpty && changed;
                }
            }
            else
            {
                changed = InterestedPeers.Remove(peerId);
            }
            Volatile.Write(ref _hasRemoteSubscribers, InterestedPeers.Count > 0 ? 1 : 0);
        }
        if (becameNonEmpty) GemDamageTracker.EnsureActivated();
        else if (changed) GemDamageTracker.SyncCombatTracking();
    }

    internal static void Broadcast(GemDamageEvent ev)
    {
        if (IsJoinedClient()) return;
        uint[] targets;
        lock (Gate)
        {
            if (InterestedPeers.Count == 0) return;
            if (ev.Step != _broadcastStep)
            {
                _broadcastStep = ev.Step;
                _broadcastsThisStep = 0;
            }
            if (_broadcastsThisStep >= MaxBroadcastsPerStep) return;
            _broadcastsThisStep++;
            targets = [.. InterestedPeers];
        }

        var packet = ToPacket(ev);
        if (SendToPeerHook is { } hook)
        {
            foreach (var peerId in targets) hook(peerId, packet);
            return;
        }
        if (_channel is not { } ch) return;
        IReadOnlyList<NetPeer> peers;
        try { peers = Network.Peers; }
        catch { return; }

        foreach (var peerId in targets)
        {
            foreach (var peer in peers)
            {
                if (peer.Id != peerId || peer.State != NetPeerState.Ready || !peer.HasChannel(ChannelName)) continue;
                try { ch.SendTo(peer, packet); }
                catch (InvalidOperationException) { }
                break;
            }
        }
    }

    internal static GemDamagePacket ToPacket(GemDamageEvent ev)
    {
        Span<byte> types = stackalloc byte[DamageTypes.Count];
        Span<int> amounts = stackalloc int[DamageTypes.Count];
        var count = 0;
        foreach (var dt in DamageTypes.All)
        {
            var val = ev.DamageByType[dt];
            if (val <= 0) continue;
            types[count] = (byte)dt;
            amounts[count] = val;
            count++;
        }
        var name = ev.DisplayName.Length > MaxDisplayNameChars
            ? ev.DisplayName[..MaxDisplayNameChars]
            : ev.DisplayName;
        return new GemDamagePacket(
            ev.ImpactId,
            ev.Target.Value,
            ev.Player.Value,
            ev.Gem.Socket.Gem.Value,
            ev.Gem.Socket.Level,
            (byte)ev.Gem.Slot,
            (byte)ev.Kind,
            ev.OriginEntity.Value,
            ev.Amount,
            (uint)ev.Flags,
            (byte)ev.Origin,
            ev.Lethal,
            ev.Step,
            name,
            types[..count].ToArray(),
            amounts[..count].ToArray());
    }

    // ---- Client Receive & Dispatch ----

    internal static void ReceiveDamageForTests(GemDamagePacket packet) => HandleDamage(packet);

    private static void OnDamage(GemDamagePacket packet, NetContext ctx)
    {
        if (ctx.Sender is not { IsServer: true }) return;
        HandleDamage(packet);
    }

    private static void HandleDamage(GemDamagePacket packet)
    {
        if (!IsJoinedClient()) return;
        if (!IsValidPacket(packet)) return;

        var gemId = new ItemId(packet.GemItemId);
        var player = new EntityId(packet.Player);
        var equipped = new EquippedGem(
            player,
            (GemImpactSlot)packet.Slot,
            new SocketedGem(ItemInstanceRef.None, gemId, packet.GemLevel),
            EntityId.None);
        var name = !string.IsNullOrWhiteSpace(packet.DisplayName)
            ? packet.DisplayName
            : GemDamageTracker.CachedDisplayName(gemId);
        if (!gemId.IsNone && !string.IsNullOrWhiteSpace(name))
            GemDamageTracker.CacheDisplayName(gemId, name);

        var attrib = new GemAttribution(player, equipped, (GemDamageKind)packet.Kind, new EntityId(packet.OriginEntity), name);
        GemDamageTracker.RecordClientImpact(packet.ImpactId, attrib);

        if (!Events.HasSubscribers<GemDamageEvent>()) return;

        Span<float> weights = stackalloc float[DamageTypes.Count];
        for (var i = 0; i < packet.TypeIndices.Length; i++)
            weights[packet.TypeIndices[i]] = packet.TypeAmounts[i];
        var damageByType = DamageAmounts.Scale(new DamageVector(weights), packet.Amount);

        var ev = new GemDamageEvent(
            attrib,
            new EntityId(packet.Target),
            packet.Amount,
            damageByType,
            (HitFlags)packet.Flags,
            packet.Lethal,
            (CombatOrigin)packet.Origin,
            packet.ImpactId,
            packet.Step);
        ClientEvents.Dispatch(ev);
    }

    private static bool IsValidPacket(GemDamagePacket p)
    {
        if (p.Amount <= 0 || p.GemItemId == 0) return false;
        if (p.Slot > (byte)GemImpactSlot.Spell) return false;
        if (p.Kind > (byte)GemDamageKind.ModHandler) return false;
        if (p.Origin > (byte)CombatOrigin.Other) return false;
        if (p.GemLevel is < 0 or > 1000) return false;
        if (p.DisplayName.Length > MaxDisplayNameChars) return false;
        if (p.TypeIndices.Length > DamageTypes.Count || p.TypeIndices.Length != p.TypeAmounts.Length) return false;
        for (var i = 0; i < p.TypeIndices.Length; i++)
            if (p.TypeIndices[i] >= DamageTypes.Count || p.TypeAmounts[i] <= 0)
                return false;
        return true;
    }

    // ---- Wire Codecs ----

    internal static void EncodeInterest(InterestMsg m, NetWriter w) => w.Bool(m.Subscribed);

    internal static InterestMsg DecodeInterest(ref NetReader r)
    {
        var sub = r.Bool();
        if (!r.End) throw new InvalidOperationException("kiln:gemdmg interest trailing bytes");
        return new InterestMsg(sub);
    }

    internal static void EncodeDamage(GemDamagePacket m, NetWriter w)
    {
        w.UInt32(m.ImpactId)
            .UInt32(m.Target)
            .UInt32(m.Player)
            .UInt32(m.GemItemId)
            .Int32(m.GemLevel)
            .Byte(m.Slot)
            .Byte(m.Kind)
            .UInt32(m.OriginEntity)
            .Int32(m.Amount)
            .UInt32(m.Flags)
            .Byte(m.Origin)
            .Bool(m.Lethal)
            .UInt64(m.Step)
            .String(m.DisplayName);
        var count = (byte)Math.Min(m.TypeIndices.Length, DamageTypes.Count);
        w.Byte(count);
        for (var i = 0; i < count; i++)
            w.Byte(m.TypeIndices[i]).Int32(m.TypeAmounts[i]);
    }

    internal static GemDamagePacket DecodeDamage(ref NetReader r)
    {
        var impactId = r.UInt32();
        var target = r.UInt32();
        var player = r.UInt32();
        var gemItemId = r.UInt32();
        var gemLevel = r.Int32();
        var slot = r.Byte();
        var kind = r.Byte();
        var originEntity = r.UInt32();
        var amount = r.Int32();
        var flags = r.UInt32();
        var origin = r.Byte();
        var lethal = r.Bool();
        var step = r.UInt64();
        var name = r.String(MaxDisplayNameBytes);
        if (name.Length > MaxDisplayNameChars) name = name[..MaxDisplayNameChars];
        var count = r.Byte();
        if (count > DamageTypes.Count)
            throw new InvalidOperationException($"kiln:gemdmg invalid type breakdown count {count}");
        var types = count == 0 ? Array.Empty<byte>() : new byte[count];
        var amounts = count == 0 ? Array.Empty<int>() : new int[count];
        for (var i = 0; i < count; i++)
        {
            types[i] = r.Byte();
            amounts[i] = r.Int32();
        }
        var pkt = new GemDamagePacket(impactId, target, player, gemItemId, gemLevel, slot, kind, originEntity, amount, flags, origin, lethal, step, name, types, amounts);
        if (!IsValidPacket(pkt)) throw new InvalidOperationException("kiln:gemdmg packet failed validation");
        return pkt;
    }

    internal static int InterestedPeerCountForTests
    {
        get { lock (Gate) return InterestedPeers.Count; }
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            InterestedPeers.Clear();
            Volatile.Write(ref _hasRemoteSubscribers, 0);
            _broadcastStep = 0;
            _broadcastsThisStep = 0;
        }
        _sentClientInterest = false;
        StopClientTickWatch();
        IsJoinedClient = static () => Client.Available && Client.IsRemote;
        SendToServerHook = null;
        SendToPeerHook = null;
        GemDamageTracker.SyncCombatTracking();
    }
}
