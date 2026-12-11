// SPDX-License-Identifier: MIT
// A game client loads its mods in the main menu, on its UI thread (0.2.0-dev.32.37, spell-events-client): Kiln.Host runs
// the mods there (Game.IsTickThread) but the server world does not step on that thread, and the core takes event links
// and natives only on the server world's thread (KilnApi.on_tick_thread). A real mod (mods/samples/SampleClientLoad, side
// "both") is loaded by the ModManager on one thread standing for the UI thread; its OnLoad subscribes to SpellEvents and
// Combat's events and hands over [ImpactNative]-style natives. The fake native tables answer KILN_ERR_WRONG_THREAD off
// the "server world's" thread, as the core does. The mod loads, nothing it subscribes throws, nothing reaches the core in
// the menu, and everything goes in at the hosted server world's first step, on that world's own thread.
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Kiln.Host;
using Xunit;

namespace Kiln.Host.Tests;

public sealed unsafe class ClientLoadThreadTests : ModsFixture
{
    private static readonly List<string> Links = [];
    private static int _serverThread = -1;  // the managed id of the thread the "server world" steps on

    private static bool OnServer => Environment.CurrentManagedThreadId == Volatile.Read(ref _serverThread);
    private const int WrongThread = 4;

    private static void Note(string what)
    {
        lock (Links) Links.Add(what);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Stub() => 3;  // UNAVAILABLE: every slot of the abilities table this test does not prove

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetPhase(delegate* unmanaged[Cdecl]<SpellsNative.Phase*, void*, void> fn, void* user, uint mask)
    {
        if (!OnServer) return WrongThread;
        if (fn != null) Note("phase");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetCastRelease(delegate* unmanaged[Cdecl]<SpellsNative.Release*, void*, void> fn, void* user)
    {
        if (!OnServer) return WrongThread;
        if (fn != null) Note("impact release");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CastStatus(SpellsNative.Status* s)
    {
        s->PhasesAvailable = s->ReleaseAvailable = s->RefundsAvailable = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetRelease(delegate* unmanaged[Cdecl]<ReleaseNative.Event*, void*, void> fn, void* user)
    {
        if (!OnServer) return WrongThread;
        if (fn != null) Note("release");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ReleaseStatus(ReleaseNative.Status* s)
    {
        s->Available = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetCost(delegate* unmanaged[Cdecl]<ResourcesNative.CostRead*, void*, void> fn, void* user)
    {
        if (!OnServer) return WrongThread;
        if (fn != null) Note("cost");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetRegen(delegate* unmanaged[Cdecl]<ResourcesNative.RegenStep*, void*, void> fn, void* user)
    {
        if (!OnServer) return WrongThread;
        if (fn != null) Note("regen");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ResourcesStatus(ResourcesNative.Status* s)
    {
        s->CostAvailable = s->RegenAvailable = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetDamage(delegate* unmanaged[Cdecl]<DamageNative.Hit*, void*, void> fn, void* user)
    {
        if (!OnServer) return WrongThread;
        if (fn != null) Note("damage");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int DamageStatus(DamageNative.Status* s)
    {
        s->Available = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Register(ulong owner, NativeStr name, uint argc, uint* hash)
    {
        if (!OnServer) return WrongThread;
        var full = Encoding.UTF8.GetString(name.Ptr, (int)name.Len);
        *hash = AbilitiesNative.Fnv(full);
        Note($"native {full}");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int RegisterSync(ulong owner, NativeStr name, uint argc, delegate* unmanaged[Cdecl]<AbilitiesNative.NativeCall*, void*, void> fn,
        void* user, uint* hash, uint* refusal)
    {
        *refusal = 0;
        if (!OnServer) return WrongThread;
        var full = Encoding.UTF8.GetString(name.Ptr, (int)name.Len);
        *hash = AbilitiesNative.Fnv(full);
        Note($"sync native {full}");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Attach(ulong owner, uint hash, AbilitiesNative.NativeFilter* filter, int stage, int priority,
        delegate* unmanaged[Cdecl]<AbilitiesNative.NativeCall*, void*, void> fn, void* user, ulong* handle, uint* refusal)
    {
        *refusal = 0;
        *handle = 0;
        if (!OnServer) return WrongThread;
        Note($"attach 0x{hash:x8}");
        *handle = (ulong)Interlocked.Increment(ref _attachIds);
        return 0;
    }

    private static long _attachIds;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Detach(ulong handle) => 0;

    private readonly List<(FieldInfo Field, object? Was)> _restore = [];
    private readonly bool _autoStart = ServiceTick.AutoStartEnabled;

    private static T* Alloc<T>() where T : unmanaged => (T*)NativeMemory.AllocZeroed((nuint)sizeof(T));  // kept: a wrapper may keep it

    // a wrapper's cached table pointer, cleared for this test (it looks the fake up) and put back after
    private void Forget(Type wrapper, string field = "_t")
    {
        var f = wrapper.GetField(field, BindingFlags.Static | BindingFlags.NonPublic) ?? throw new InvalidOperationException($"{wrapper.Name}.{field}");
        _restore.Add((f, f.GetValue(null)));
        f.SetValue(null, Pointer.Box(null, f.FieldType));
    }

    private void Swap(Type owner, string field, object? value)
    {
        var f = owner.GetField(field, BindingFlags.Static | BindingFlags.NonPublic | BindingFlags.Public) ?? throw new InvalidOperationException($"{owner.Name}.{field}");
        _restore.Add((f, f.GetValue(null)));
        f.SetValue(null, value);
    }

    private static void ResetDispatchers()
    {
        SpellEvents.ResetForTest();
        ReleaseDispatch.Reset();
        CostDispatch.Handlers.Reset();
        RegenDispatch.Handlers.Reset();
        DamageDispatch.Reset();
    }

    public override void Dispose()
    {
        ResetDispatchers();
        ServiceTick.Reset();
        ServiceTick.AutoStartEnabled = _autoStart;
        foreach (var (f, was) in Enumerable.Reverse(_restore)) f.SetValue(null, was);
        base.Dispose();
    }

    private static void OnThread(Action body)
    {
        Exception? failed = null;
        var t = new Thread(() =>
        {
            try { body(); }
            catch (Exception e) { failed = e; }
        });
        t.Start();
        t.Join();
        if (failed != null) throw new InvalidOperationException("the thread's work threw", failed);
    }

    private void Serve(FakeHost host)
    {
        var c = Alloc<SpellsNative.Table>();
        c->Header = new ServiceHeader { Size = (uint)sizeof(SpellsNative.Table), Version = SpellsNative.Version };
        c->SetPhaseDispatcher = &SetPhase;
        c->SetReleaseDispatcher = &SetCastRelease;
        c->GetStatus = &CastStatus;
        host.Services[SpellsNative.Name] = (nint)c;
        var r = Alloc<ReleaseNative.Table>();
        r->Header = new ServiceHeader { Size = (uint)sizeof(ReleaseNative.Table), Version = ReleaseNative.Version };
        r->SetDispatcher = &SetRelease;
        r->GetStatus = &ReleaseStatus;
        host.Services[ReleaseNative.Name] = (nint)r;
        var res = Alloc<ResourcesNative.Table>();
        res->Header = new ServiceHeader { Size = (uint)sizeof(ResourcesNative.Table), Version = ResourcesNative.Version };
        res->SetCostDispatcher = &SetCost;
        res->SetRegenDispatcher = &SetRegen;
        res->GetStatus = &ResourcesStatus;
        host.Services[ResourcesNative.Name] = (nint)res;
        var d = Alloc<DamageNative.Table>();
        d->Header = new ServiceHeader { Size = (uint)sizeof(DamageNative.Table), Version = DamageNative.Version };
        d->SetDispatcher = &SetDamage;
        d->GetStatus = &DamageStatus;
        host.Services[DamageNative.Name] = (nint)d;
        var a = Alloc<AbilitiesNative.TableV2>();
        var slots = (nint*)((byte*)a + sizeof(ServiceHeader));
        for (var i = 0; i < (sizeof(AbilitiesNative.TableV2) - sizeof(ServiceHeader)) / sizeof(nint); i++)
            slots[i] = (nint)(delegate* unmanaged[Cdecl]<int>)&Stub;
        a->V1.Header = new ServiceHeader { Size = (uint)sizeof(AbilitiesNative.TableV2), Version = AbilitiesNative.Version };
        a->V1.NativeRegister = &Register;
        a->NativeRegisterSync = &RegisterSync;
        a->NativeAttach = &Attach;
        a->NativeDetach = &Detach;
        host.Services[AbilitiesNative.Name] = (nint)a;
        foreach (var w in new[] { typeof(SpellsNative), typeof(ReleaseNative), typeof(ResourcesNative), typeof(DamageNative), typeof(AbilitiesNative) })
            Forget(w);
    }

    private static readonly string[] Apis =
    [
        "SpellEvents.OnCastStart", "SpellEvents.OnCastReady", "SpellEvents.OnCast", "SpellEvents.OnImpact", "Abilities.OnDamage",
        "Combat.OnRelease", "Combat.OnCost", "Combat.OnRegen", "Combat.OnDamageCalculated",
    ];

    /// <summary>Loads the sample mod and runs one server-world step. <paramref name="client"/>: a game client, which loads
    /// the mods in its main menu on the UI thread (two UI frames of Kiln's service tick there), then hosts a world whose
    /// first step runs on its own thread (Kiln.Host's HostedStarted: ModManager.StartHosting, then the step); else a
    /// dedicated server, whose first step loads the mods on the server world's thread. Returns the links and natives that
    /// reached the core, sorted.</summary>
    private List<string> LoadAndStep(bool client) => LoadAndStep(client, out _);

    private List<string> LoadAndStep(bool client, out FakeHost seen)
    {
        lock (Links) Links.Clear();
        Volatile.Write(ref _serverThread, -1);
        var host = seen = new FakeHost();
        var driver = -1;  // Kiln.Host's driver: the UI thread in a client's menu, the server world's thread when it steps
        host.TickThread = () => Environment.CurrentManagedThreadId == Volatile.Read(ref driver);
        host.ServerWorldThread = () => OnServer;
        Serve(host);
        ResetDispatchers();
        // the game's reflection names the staff's weapon type (a test process has no kiln.types)
        Swap(typeof(SpellEvents), nameof(SpellEvents.StaffMaskOf), (Func<uint?>)(() => 1u << 1));
        ServiceTick.Reset();
        ServiceTick.AutoStartEnabled = false;
        using var mods = NewManager(host, new ModManagerOptions
        {
            Side = client ? ManifestSide.Client : ManifestSide.Server, HostedServerMods = client, KilnVersion = host.Version,
            HasFeature = host.HasFeature, StateFile = Path.Combine(LogsDir, "mods.txt"), TestResultsDirectory = Path.Combine(LogsDir, "tests"),
        });
        // decided before the mods' OnLoad, on both sides (Kiln starts Kiln.Abilities right before it loads them)
        AbilitiesCaps.Ensure();
        Capabilities.Report(AbilitiesCaps.NativesSync, CapabilityState.Available, CapabilityReason.None, "test");
        if (client)
        {
            OnThread(() =>
            {
                Volatile.Write(ref driver, Environment.CurrentManagedThreadId);
                mods.LoadAll();
                ServiceTick.Run(Tick(1));
                GeneratedNatives.Drain();  // the service tick's [ImpactNative] entry (an earlier reset may have dropped it)
                ServiceTick.Run(Tick(2));
            });
            lock (Links) Assert.Empty(Links);  // nothing reached the core off the server world's thread
            Assert.True(ServerWorldLinks.Waiting >= 10, $"{ServerWorldLinks.Waiting} link(s) waiting");  // + the two natives
        }
        // the server world's step on its own thread (a dedicated server loads the mods in it)
        OnThread(() =>
        {
            Volatile.Write(ref driver, Environment.CurrentManagedThreadId);
            Volatile.Write(ref _serverThread, Environment.CurrentManagedThreadId);
            if (!client) mods.LoadAll();
            else
            {
                mods.StartHosting();  // HostedStarted: before the side "server" mods' OnLoad and ServerStartingEvent
                lock (Links) Assert.NotEmpty(Links);
                Assert.Equal(0, ServerWorldLinks.Waiting);  // all in before any mod code of this world
            }
            ServiceTick.Run(Tick(3));
            GeneratedNatives.Drain();  // the service tick's [ImpactNative] entry, in case an earlier reset dropped it
        });
        Assert.Equal(ModState.Loaded, Kiln.Mods.Get("sample-client-load")?.State);
        Assert.True(host.Has("sample-client-load: OnLoad done"), host.Dump());
        foreach (var api in Apis) Assert.True(host.Has($"sample-client-load: {api} subscribed"), host.Dump());
        Assert.False(host.Has(" threw "), host.Dump());
        Assert.False(host.Has("must be called on the tick thread"), host.Dump());
        Assert.False(host.Has("not on the tick thread"), host.Dump());
        Assert.Equal(0, ServerWorldLinks.Waiting);
        Volatile.Write(ref _serverThread, -1);
        lock (Links) return [.. Links.Order(StringComparer.Ordinal)];
    }

    [Fact]
    public void A_both_mod_that_subscribes_in_OnLoad_on_the_clients_UI_thread_loads_and_its_links_go_in_at_the_hosted_worlds_first_step()
    {
        Install("SampleClientLoad", "sample-client-load");
        var links = LoadAndStep(client: true);
        foreach (var link in new[] { "phase", "impact release", "release", "cost", "regen", "damage", $"attach 0x{Abilities.DamageHash:x8}",
                                     "native sample-client-load.Ping", "sync native sample-client-load.Zap" })
            Assert.True(links.Contains(link), $"{link} not in: {string.Join(", ", links)}");
        Assert.Single(links, "release");  // Combat.OnRelease and SpellEvents' bridge: one dispatcher
    }

    // Review (spell-events-client): the hosted world's first step runs mod code before the mods' Pre: the side "server"
    // mods' OnLoad (ModManager.StartHosting) and ServerStartingEvent/ServerStartedEvent (HostedStarted). The links the
    // menu's mods left waiting go in before all of it, as a dedicated server has them at its mods' OnLoad: a server mod
    // that subscribes there joins links already in, and the core gets them in load order.
    [Fact]
    public void At_a_hosted_worlds_first_step_the_menus_links_go_in_before_the_server_side_mods_load()
    {
        Install("SampleClientLoad", "sample-client-load");
        InstallHello();  // side "server": loads with each hosted world
        LoadAndStep(client: true, out var host);
        Assert.Equal(ModState.Loaded, Kiln.Mods.Get("hello")?.State);
        string[] lines;
        lock (host.Lines) lines = [.. host.Lines];
        var links = Array.FindIndex(lines, l => l.Contains("link(s) made off the server world's thread went in", StringComparison.Ordinal));
        var hello = Array.FindIndex(lines, l => l.Contains("hello from C#", StringComparison.Ordinal));
        Assert.True(links >= 0 && hello >= 0, host.Dump());
        Assert.True(links < hello, $"the links went in after a server mod's OnLoad:\n{host.Dump()}");
        Assert.Contains("Abilities.Natives.RegisterSync", lines[links]);  // [ImpactNative]: with the mod's other links
    }

    [Fact]
    public void A_hosted_client_ends_with_the_same_links_and_natives_as_a_dedicated_server()
    {
        Install("SampleClientLoad", "sample-client-load");
        var server = LoadAndStep(client: false);
        var client = LoadAndStep(client: true);
        Assert.NotEmpty(server);
        Assert.Equal(server, client);
    }
}
