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
        host.Services[AbilitiesNative.Name] = (nint)a;
        foreach (var w in new[] { typeof(SpellsNative), typeof(ReleaseNative), typeof(ResourcesNative), typeof(DamageNative), typeof(AbilitiesNative) })
            Forget(w);
    }

    [Fact]
    public void A_both_mod_that_subscribes_in_OnLoad_on_the_clients_UI_thread_loads_and_its_links_go_in_at_the_hosted_worlds_first_step()
    {
        Install("SampleClientLoad", "sample-client-load");
        lock (Links) Links.Clear();
        var host = new FakeHost();
        var driver = -1;  // Kiln.Host's driver: the UI thread in the menu, the server world's thread while it hosts
        host.TickThread = () => Environment.CurrentManagedThreadId == Volatile.Read(ref driver);
        host.ServerWorldThread = () => OnServer;
        Serve(host);
        ResetDispatchers();
        Swap(typeof(SpellEvents), nameof(SpellEvents.StaffMaskOf), (Func<uint?>)(() => 1u << 1));
        ServiceTick.Reset();
        ServiceTick.AutoStartEnabled = false;
        using var mods = NewManager(host, new ModManagerOptions
        {
            Side = ManifestSide.Client, HostedServerMods = true, KilnVersion = host.Version, HasFeature = host.HasFeature,
            StateFile = Path.Combine(LogsDir, "mods.txt"), TestResultsDirectory = Path.Combine(LogsDir, "tests"),
        });

        // the main menu: the UI thread loads the mods and runs Kiln's service tick (its UI frames)
        OnThread(() =>
        {
            Volatile.Write(ref driver, Environment.CurrentManagedThreadId);
            mods.LoadAll();
            ServiceTick.Run(Tick(1));
            ServiceTick.Run(Tick(2));
        });
        Assert.Equal(ModState.Loaded, Kiln.Mods.Get("sample-client-load")?.State);
        Assert.True(host.Has("sample-client-load: OnLoad done"), host.Dump());
        foreach (var api in new[] { "SpellEvents.OnCastStart", "SpellEvents.OnCastReady", "SpellEvents.OnCast", "Combat.OnRelease", "Combat.OnCost",
                                    "Combat.OnRegen", "Combat.OnDamageCalculated" })
            Assert.True(host.Has($"sample-client-load: {api} subscribed"), host.Dump());
        Assert.False(host.Has(" threw "), host.Dump());
        lock (Links) Assert.Empty(Links);  // nothing reached the core off the server world's thread
        Assert.True(ServerWorldLinks.Waiting >= 6, $"{ServerWorldLinks.Waiting} link(s) waiting");

        // the hosted world's first step, on its own thread: the driver and the core's tick thread
        AbilitiesCaps.Ensure();
        Capabilities.Report(AbilitiesCaps.NativesSync, CapabilityState.Available, CapabilityReason.None, "test");
        OnThread(() =>
        {
            Volatile.Write(ref driver, Environment.CurrentManagedThreadId);
            Volatile.Write(ref _serverThread, Environment.CurrentManagedThreadId);
            ServiceTick.Run(Tick(3));
            GeneratedNatives.Drain();  // the service tick's [ImpactNative] entry, in case an earlier test's reset dropped it
        });
        lock (Links)
        {
            foreach (var link in new[] { "phase", "impact release", "release", "cost", "regen", "damage", "native sample-client-load.Ping",
                                         "sync native sample-client-load.Zap" })
                Assert.True(Links.Contains(link), $"{link} not in: {string.Join(", ", Links)}\n{host.Dump()}");
            Assert.Single(Links, "release");
        }
        Assert.Equal(0, ServerWorldLinks.Waiting);
        Assert.False(host.Has("must be called on the tick thread"), host.Dump());
        Assert.False(host.Has("not on the tick thread"), host.Dump());
        Volatile.Write(ref _serverThread, -1);
    }
}
