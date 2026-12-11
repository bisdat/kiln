// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Network.Tests;

/// <summary>Other services' handshake comparisons (NetHandshakeChecks; kiln#236: Kiln.Skills' skill-tree layout): their properties go
/// into HELLO and WELCOME, and the server refuses a Kiln client whose properties differ under every modSync but off, which lets it in
/// and logs it. Hellos go through the engine's frame entry on a fake kiln.net, as BootGateTests' do.</summary>
[Collection(nameof(SteamGuardRelayTests))]  // the engine's statics: never at once with the other engine tests
public sealed class HandshakeChecksTests : IDisposable
{
    private const uint P = 0xC3;
    private const string Key = "kiln.test.layout", Mine = "1111111111111111";

    private readonly AdmissionTests.FakeGate _gate = new();
    private readonly AdmissionTests.FakeNet _net = new();
    private readonly LogBackend _log = new();
    private readonly IKilnBackend _previousBackend = Backend.Current;
    private readonly IDisposable _check;

    public HandshakeChecksTests()
    {
        Backend.Current = _log;
        NetNative.TestTransport = _net;
        NetEngine.TestServerRole = true;
        NetAdmission.ResetForTests();
        NetAdmission.TestGate = _gate;
        ModsBackend.Current = new NoMods();
        _check = NetHandshakeChecks.Register(new NetHandshakeChecks.Check("test layout",
            () => new Dictionary<string, string> { [Key] = Mine },
            client => client.TryGetValue(Key, out var theirs) && theirs != Mine ? $"The layouts differ ({theirs})." : null));
    }

    public void Dispose()
    {
        _check.Dispose();
        NetEngine.OnPeer(P, false);
        NetAdmission.ResetForTests();
        NetAdmission.TestGate = null;
        NetEngine.UseConfigForTests(new NetworkConfig());
        NetNative.TestTransport = null;
        NetEngine.TestServerRole = null;
        ModsBackend.Current = null;
        Backend.Current = _previousBackend;
    }

    private sealed class LogBackend : IKilnBackend
    {
        public readonly List<string> Lines = [];
        public string Version => "0.2.0-dev.32";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public void Log(ulong owner, LogLevel level, string text) { lock (Lines) Lines.Add($"[{level}] {text}"); }
        public nint Service(string name, uint minVersion) => 0;
    }

    private sealed class NoMods : IModsBackend
    {
        public IReadOnlyList<ModEntry> All => [];
        public ModSide Side => ModSide.Server;
        public ModEntry? Get(string id) => null;
        public ModStats Stats(string id) => default;
        public bool Send(ModContext? sender, string targetId, string method, object? payload) => false;
        public Task<ModOperationResult> Request(ModOperation op, string arg) => throw new NotSupportedException();
        public void Request(ModOperation op, string arg, Action<ModOperationResult> done, ModContext? caller) => throw new NotSupportedException();
    }

    private void Hello(ModSyncPolicy? policy, string? layout)
    {
        NetEngine.UseConfigForTests(policy is { } p ? new NetworkConfig { ModSync = p, Advertise = false } : new NetworkConfig { Advertise = false });
        NetEngine.OnPeer(P, true);
        var props = new Dictionary<string, string>(StringComparer.Ordinal);
        if (layout != null) props[Key] = layout;
        NetEngine.OnFrame(P, Wire.EncodeHello(new Wire.Hello(Wire.Protocol, "test", 7, [], [], props)));
    }

    private Wire.Reject? LastReject() => _net.Sent.Where(s => s.Peer == P && Wire.TryHeader(s.Frame, out var t) && t == Wire.Type.Reject)
        .Select(s => Wire.DecodeReject(s.Frame)).LastOrDefault();

    private Wire.Welcome? LastWelcome() => _net.Sent.Where(s => s.Peer == P && Wire.TryHeader(s.Frame, out var t) && t == Wire.Type.Welcome)
        .Select(s => Wire.DecodeWelcome(s.Frame)).LastOrDefault();

    private string Log() { lock (_log.Lines) return string.Join("\n", _log.Lines); }

    [Theory]
    [InlineData(ModSyncPolicy.Refuse)]
    [InlineData(ModSyncPolicy.Warn)]
    [InlineData(null)]
    public void A_client_with_another_layout_is_refused_with_the_checks_words(ModSyncPolicy? policy)
    {
        Hello(policy, "2222222222222222");
        var reject = LastReject();
        Assert.NotNull(reject);
        Assert.Contains("The layouts differ (2222222222222222).", reject!.Reason);
    }

    [Fact]
    public void modSync_off_lets_it_in_and_the_log_says_so()
    {
        Hello(ModSyncPolicy.Off, "2222222222222222");
        Assert.Null(LastReject());
        Assert.Contains("joins with another test layout (modSync off): The layouts differ", Log());
    }

    [Theory]
    [InlineData(Mine)]
    [InlineData(null)]  // an older Kiln sends no key: the check can't tell, and passes
    public void The_same_layout_or_none_passes(string? layout)
    {
        Hello(null, layout);
        Assert.Null(LastReject());
        Assert.NotNull(LastWelcome());
    }

    [Fact]
    public void The_welcome_carries_the_checks_properties()
    {
        Hello(null, Mine);
        Assert.Equal(Mine, LastWelcome()!.Properties[Key]);
    }

    [Fact]
    public void A_check_that_throws_adds_nothing_and_passes()
    {
        using var broken = NetHandshakeChecks.Register(new NetHandshakeChecks.Check("broken",
            () => throw new InvalidOperationException("no properties"), _ => throw new InvalidOperationException("no answer")));
        Assert.Contains(NetHandshakeChecks.Properties(), kv => kv.Key == Key);
        Assert.Empty(NetHandshakeChecks.Differences(new Dictionary<string, string> { [Key] = Mine }));
        Assert.Contains("handshake check broken", Log());
    }
}
