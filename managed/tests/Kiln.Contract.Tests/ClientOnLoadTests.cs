// SPDX-License-Identifier: MIT
// A game client's OnLoad (0.2.0-dev.32.37, spell-events-client). A client loads the mods in its main menu, on the UI thread:
// Kiln runs their code there (Game.IsTickThread) but the server world does not step on that thread, and the core takes an
// event link only on the server world's thread (KilnApi.on_tick_thread; a dedicated server runs OnLoad there). The fakes
// below answer KILN_ERR_WRONG_THREAD off that thread as the core does, so a subscription that still asked the core in the
// menu fails here. Every subscription is accepted in the menu (its handler is in at once), its link waits
// (ServerWorldLinks) and goes in at the hosted server world's first step, before the mods' Pre; what is off on the build
// still throws at once, a link nobody wants any more stays out, and one the core refuses then is logged.
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("damage")]
public sealed unsafe class ClientOnLoadTests : FakeTableTest
{
    private static readonly List<string> Calls = [];
    private static bool _server;          // the core's on_tick_thread: this thread steps the server world
    private static int _releaseRc;        // what the release link answers on the server world's thread
    private static byte _releaseAvailable = 1;
    private static uint _attachRefusal;   // KILN_NATIVE_REFUSED_* the core gives an attachment (0: none)
    private static ulong _attachIds;
    private static readonly HashSet<uint> Registered = [];

    private const int WrongThread = 4;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Stub() => 3;  // UNAVAILABLE: every slot of the abilities table no test here asks for

    // ---- kiln.combat.cast ----
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetPhase(delegate* unmanaged[Cdecl]<SpellsNative.Phase*, void*, void> fn, void* user, uint mask)
    {
        if (!_server) return WrongThread;
        Calls.Add(fn == null ? "phase null" : $"phase mask {mask}");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetCastRelease(delegate* unmanaged[Cdecl]<SpellsNative.Release*, void*, void> fn, void* user)
    {
        if (!_server) return WrongThread;
        Calls.Add(fn == null ? "impact release null" : "impact release");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CastStatus(SpellsNative.Status* s)
    {
        s->PhasesAvailable = s->ReleaseAvailable = s->RefundsAvailable = 1;
        return 0;
    }

    // ---- kiln.combat.release ----
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetRelease(delegate* unmanaged[Cdecl]<ReleaseNative.Event*, void*, void> fn, void* user)
    {
        if (!_server) return WrongThread;
        if (_releaseRc != 0) return _releaseRc;
        Calls.Add(fn == null ? "release null" : "release");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ReleaseStatus(ReleaseNative.Status* s)
    {
        s->Available = _releaseAvailable;
        return 0;
    }

    // ---- kiln.combat.resources ----
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetCost(delegate* unmanaged[Cdecl]<ResourcesNative.CostRead*, void*, void> fn, void* user)
    {
        if (!_server) return WrongThread;
        Calls.Add(fn == null ? "cost null" : "cost");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetRegen(delegate* unmanaged[Cdecl]<ResourcesNative.RegenStep*, void*, void> fn, void* user)
    {
        if (!_server) return WrongThread;
        Calls.Add(fn == null ? "regen null" : "regen");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ResourcesStatus(ResourcesNative.Status* s)
    {
        s->CostAvailable = s->RegenAvailable = 1;
        return 0;
    }

    // ---- kiln.combat.damage ----
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetDamage(delegate* unmanaged[Cdecl]<DamageNative.Hit*, void*, void> fn, void* user)
    {
        if (!_server) return WrongThread;
        Calls.Add(fn == null ? "damage null" : "damage");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int DamageStatus(DamageNative.Status* s)
    {
        s->Available = 1;
        return 0;
    }

    // ---- kiln.abilities: attachments and natives ----
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Attach(ulong owner, uint hash, AbilitiesNative.NativeFilter* filter, int stage, int priority,
        delegate* unmanaged[Cdecl]<AbilitiesNative.NativeCall*, void*, void> fn, void* user, ulong* handle, uint* refusal)
    {
        *refusal = 0;
        *handle = 0;
        if (!_server) return WrongThread;
        if (_attachRefusal != 0)
        {
            *refusal = _attachRefusal;
            return AbilitiesNative.InvalidArgument;
        }
        Calls.Add($"attach 0x{hash:x8}");
        *handle = ++_attachIds;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Detach(ulong handle) => _server ? 0 : WrongThread;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int AttachState(ulong handle, uint* state)
    {
        *state = (uint)NativeAttachmentState.Active;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int RegisterSync(ulong owner, NativeStr name, uint argc, delegate* unmanaged[Cdecl]<AbilitiesNative.NativeCall*, void*, void> fn,
        void* user, uint* hash, uint* refusal)
    {
        *refusal = 0;
        if (!_server) return WrongThread;
        var full = Encoding.UTF8.GetString(name.Ptr, (int)name.Len);
        *hash = AbilitiesNative.Fnv(full);
        Registered.Add(*hash);
        Calls.Add($"sync {full}");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Register(ulong owner, NativeStr name, uint argc, uint* hash)
    {
        if (!_server) return WrongThread;
        var full = Encoding.UTF8.GetString(name.Ptr, (int)name.Len);
        *hash = AbilitiesNative.Fnv(full);
        Registered.Add(*hash);
        Calls.Add($"managed {full}");
        return 0;
    }

    private static int _programRc;  // what kiln.abilities' ProgramRegister answers

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ProgramRegister(ulong owner, void* blob, nuint len, uint* id, byte* err, nuint cap)
    {
        Calls.Add("program");
        *id = 0x5eed0001u;
        return _programRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int NativeState(uint hash, uint* state)
    {
        *state = Registered.Contains(hash) ? (uint)Kiln.NativeState.Live : 0;
        return 0;
    }

    public ClientOnLoadTests()
    {
        Calls.Clear();
        Registered.Clear();
        (_server, _releaseRc, _releaseAvailable, _attachRefusal, _programRc) = (true, 0, 1, 0, 0);
        SpellEvents.ResetForTest();
        ReleaseDispatch.Reset();
        CostDispatch.Handlers.Reset();
        RegenDispatch.Handlers.Reset();
        DamageDispatch.Reset();

        var c = Alloc<SpellsNative.Table>();
        c->Header = new ServiceHeader { Size = (uint)sizeof(SpellsNative.Table), Version = 1 };
        c->SetPhaseDispatcher = &SetPhase;
        c->SetReleaseDispatcher = &SetCastRelease;
        c->GetStatus = &CastStatus;
        Serve("kiln.combat.cast", c, typeof(SpellsNative), "_t");
        var r = Alloc<ReleaseNative.Table>();
        r->Header = new ServiceHeader { Size = (uint)sizeof(ReleaseNative.Table), Version = 1 };
        r->SetDispatcher = &SetRelease;
        r->GetStatus = &ReleaseStatus;
        Serve("kiln.combat.release", r, typeof(ReleaseNative), "_t");
        var res = Alloc<ResourcesNative.Table>();
        res->Header = new ServiceHeader { Size = (uint)sizeof(ResourcesNative.Table), Version = 1 };
        res->SetCostDispatcher = &SetCost;
        res->SetRegenDispatcher = &SetRegen;
        res->GetStatus = &ResourcesStatus;
        Serve("kiln.combat.resources", res, typeof(ResourcesNative), "_t");
        var d = Alloc<DamageNative.Table>();
        d->Header = new ServiceHeader { Size = (uint)sizeof(DamageNative.Table), Version = DamageNative.Version };
        d->SetDispatcher = &SetDamage;
        d->GetStatus = &DamageStatus;
        Serve("kiln.combat.damage", d, typeof(DamageNative), "_t");

        // kiln.abilities: every slot a harmless "unavailable" (a zero-argument cdecl function: the arguments are ignored),
        // then the members these tests prove
        var a = Alloc<AbilitiesNative.TableV2>();
        var slots = (nint*)((byte*)a + sizeof(ServiceHeader));
        for (var i = 0; i < (sizeof(AbilitiesNative.TableV2) - sizeof(ServiceHeader)) / sizeof(nint); i++)
            slots[i] = (nint)(delegate* unmanaged[Cdecl]<int>)&Stub;
        a->V1.Header = new ServiceHeader { Size = (uint)sizeof(AbilitiesNative.TableV2), Version = AbilitiesNative.Version };
        a->V1.NativeRegister = &Register;
        a->V1.ProgramRegister = &ProgramRegister;
        a->NativeAttach = &Attach;
        a->NativeDetach = &Detach;
        a->NativeAttachStateFn = &AttachState;
        a->NativeRegisterSync = &RegisterSync;
        a->NativeStateFn = &NativeState;
        Serve(AbilitiesNative.Name, (AbilitiesNative.Table*)a, typeof(AbilitiesNative), "_t");

        Swap(typeof(SpellEvents), nameof(SpellEvents.StaffMaskOf), (Func<uint?>)(() => 1u << 1));
        Swap(typeof(ActionSpeedState), nameof(ActionSpeedState.IsJoinedClient), (Func<bool>)(() => false));
    }

    public override void Dispose()
    {
        SpellEvents.ResetForTest();
        ReleaseDispatch.Reset();
        CostDispatch.Handlers.Reset();
        RegenDispatch.Handlers.Reset();
        DamageDispatch.Reset();
        base.Dispose();
    }

    // The game client's main menu: Kiln runs the mods on this thread, the server world does not step here
    private void Menu() => (_server, Backend.ServerWorldThread) = (false, false);

    // A world the client hosts steps on this thread now (or a dedicated server)
    private void Hosted() => (_server, Backend.ServerWorldThread) = (true, true);

    private static readonly uint ApplyDamage = Abilities.DamageHash;

    // What a mod's OnLoad subscribes to (More Spells': every spell event, a release and a cost rule, a damage hook)
    private List<IDisposable> SubscribeAll() =>
    [
        SpellEvents.OnCastStart((ref SpellCastStartEvent e) => e.Cancel()),
        SpellEvents.OnCastReady((ref SpellCastReadyEvent e) => { }),
        SpellEvents.OnCast((ref SpellCastEvent e) => { }),
        SpellEvents.OnImpact((ref SpellImpactEvent e) => { }),
        Combat.OnRelease((ref ReleaseEvent e) => { }),
        Combat.OnCost((ref CostEvent e) => { }),
        Combat.OnRegen((ref RegenEvent e) => { }),
        Combat.OnDamageCalculated((ref DamageCalculation e) => { }),
        Abilities.OnDamage((ref DamageCall e) => { }),
    ];

    [Fact]
    public void Every_subscription_made_in_a_client_OnLoad_is_accepted_and_its_link_goes_in_at_the_hosted_worlds_first_step()
    {
        Menu();
        var subs = SubscribeAll();             // the mod's OnLoad in the main menu: nothing throws
        Assert.Empty(Calls);                   // and nothing asked the core off the server world's thread
        Assert.True(ServerWorldLinks.Waiting >= 8, $"{ServerWorldLinks.Waiting} link(s) waiting");
        Assert.False(ReleaseDispatch.LinkInstalled);
        Step(3);                               // the menu's UI frames run Kiln's service tick: still not the server world's
        Assert.Empty(Calls);

        Hosted();
        Step();                                // the hosted world's first step, before the mods' Pre
        Assert.Contains("phase mask 2", Calls);
        Assert.Contains("impact release", Calls);
        Assert.Contains("release", Calls);    // Combat.OnRelease and SpellEvents' bridge share one dispatcher
        Assert.Contains("cost", Calls);
        Assert.Contains("regen", Calls);
        Assert.Contains("damage", Calls);
        Assert.Contains($"attach 0x{ApplyDamage:x8}", Calls);  // Abilities.OnDamage and SpellEvents.OnImpact's applyDamage
        Assert.Equal(4, Calls.Count(x => x.StartsWith("attach ", StringComparison.Ordinal)));  // + applyBuff, collisions
        Assert.Single(Calls, "release");      // each link once
        Assert.Equal(0, ServerWorldLinks.Waiting);
        Assert.True(ReleaseDispatch.LinkInstalled && CostDispatch.Handlers.LinkInstalled && RegenDispatch.Handlers.LinkInstalled &&
                    DamageDispatch.LinkInstalled);
        Assert.Contains(Backend.Lines, l => l.Contains("link(s) made off the server world's thread went in", StringComparison.Ordinal));

        // the handlers were in all along: the start handler refuses the cast now
        SpellEvents.SetCatalogForTest([0x5c0ffee1u], new Dictionary<uint, string> { [0x5c0ffee1u] = "Ammo_T1_Spell_Fire_Ball_lvl10" });
        var p = new SpellsNative.Phase
        {
            Size = (uint)sizeof(SpellsNative.Phase), Kind = SpellsNative.PhaseStart, Caster = 1, Weapon = 0x57aff001u, Ammo = 0x5c0ffee1u,
            OldState = 1, NewState = 2, Decision = SpellsNative.DecisionGo,
        };
        SpellEvents.RunPhase(&p);
        Assert.Equal(SpellsNative.DecisionCancel, p.Decision);
        foreach (var s in subs) s.Dispose();
    }

    [Fact]
    public void On_the_server_worlds_thread_the_link_goes_in_at_once_as_before()
    {
        Hosted();  // a dedicated server's OnLoad, or a mod loaded while the client hosts
        using var sub = Combat.OnRelease((ref ReleaseEvent e) => { });
        using var cast = SpellEvents.OnCastStart((ref SpellCastStartEvent e) => { });
        Assert.Equal(["release", "phase mask 2"], Calls);
        Assert.Equal(0, ServerWorldLinks.Waiting);
    }

    [Fact]
    public void A_link_whose_last_handler_left_before_the_world_stays_out()
    {
        Menu();
        Combat.OnRelease((ref ReleaseEvent e) => { }).Dispose();
        SpellEvents.OnCastStart((ref SpellCastStartEvent e) => { }).Dispose();
        Combat.OnCost((ref CostEvent e) => { }).Dispose();
        Hosted();
        Step();
        Assert.Empty(Calls);
        Assert.False(ReleaseDispatch.LinkInstalled);
    }

    [Fact]
    public void What_is_off_on_this_build_still_throws_in_the_menu()
    {
        _releaseAvailable = 0;
        Menu();
        var e = AssertUnavailable("combat.release", () => Combat.OnRelease((ref ReleaseEvent r) => { }));
        Assert.Contains("did not resolve on this build", e.Message);
        Assert.Equal(0, ServerWorldLinks.Waiting);
    }

    [Fact]
    public void A_link_the_core_refuses_at_the_worlds_step_is_logged_not_thrown_into_the_step()
    {
        Menu();
        using var sub = Combat.OnRelease((ref ReleaseEvent e) => { });
        _releaseRc = 3;
        Hosted();
        Step();
        Assert.Contains(Backend.Lines, l => l.Contains("Combat.OnRelease: its link could not go in at the server world's step", StringComparison.Ordinal));
        Assert.False(ReleaseDispatch.LinkInstalled);
    }

    [Fact]
    public void A_native_attachment_made_in_the_menu_is_pending_then_attached_or_off_with_the_reason()
    {
        Menu();
        var ok = AbilitiesDispatch.Attach(ApplyDamage, 0, 0, NativeStage.Before, 0, (ref NativeCall c) => { }, Mod);
        Assert.True(ok.Ok);
        Assert.Equal(NativeAttachmentState.Pending, ok.Handle!.State);
        Hosted();
        Step();
        Assert.Equal(NativeAttachmentState.Active, ok.Handle.State);
        ok.Handle.Dispose();

        Menu();
        var refused = AbilitiesDispatch.Attach(0x12345678u, 0, 0, NativeStage.Before, 0, (ref NativeCall c) => { }, Mod);
        _attachRefusal = AbilitiesNative.RefusedNotANative;
        Hosted();
        Step();
        Assert.Equal(NativeAttachmentState.Off, refused.Handle!.State);
        Assert.Contains(Backend.Lines, l => l.Contains("(made before the server world) was refused", StringComparison.Ordinal));
    }

    [Fact]
    public void Natives_registered_in_the_menu_wait_and_go_in_at_the_hosted_worlds_first_step()
    {
        AbilitiesCaps.Ensure();
        Capabilities.Report(AbilitiesCaps.NativesSync, CapabilityState.Available, CapabilityReason.None, "test");
        Menu();
        var sync = Abilities.Natives.RegisterSync("Zap", 1, (ref NativeCall c) => 1);  // what [ImpactNative] registers
        var managed = Abilities.Natives.Register("Ping", 0, _ => 0);
        Assert.True(sync.Ok);
        Assert.Equal(AbilitiesNative.Fnv("writer.Zap"), sync.Hash);
        Assert.Equal(AbilitiesNative.Fnv("writer.Ping"), managed);
        Assert.Equal(Kiln.NativeState.Waiting, Abilities.Natives.StateOf(sync.Hash));
        Assert.Empty(Calls);
        Hosted();
        Step();
        Assert.Equal(["sync writer.Zap", "managed writer.Ping"], Calls);
        Assert.Equal(Kiln.NativeState.Live, Abilities.Natives.StateOf(sync.Hash));
    }

    // Review (spell-events-client): the last OnCast handler leaving takes SpellEvents' OnRelease bridge off on any thread,
    // the SpawnImpact link only on the server world's thread. A later OnCast must get the bridge back whatever state the
    // other link is in (waiting, or in from an earlier world), or projectile spells never reach OnCast again.
    [Fact]
    public void OnCast_subscribed_again_off_the_server_worlds_thread_gets_its_OnRelease_bridge_back()
    {
        // in the menu, before any world (the SpawnImpact link waiting): a mod reloaded there
        Menu();
        SpellEvents.OnCast((ref SpellCastEvent e) => { }).Dispose();
        Assert.Equal(0, ReleaseDispatch.Count);
        var cast = SpellEvents.OnCast((ref SpellCastEvent e) => { });
        Assert.Equal(1, ReleaseDispatch.Count);  // the bridge is back at once
        Hosted();
        Step();
        Assert.Contains("impact release", Calls);
        Assert.Contains("release", Calls);
        Assert.True(ReleaseDispatch.LinkInstalled);

        // back in the menu after that world, the handler leaves there: the bridge goes, the SpawnImpact link stays in (it
        // comes off on the world's thread only)
        Menu();
        cast.Dispose();
        Assert.Equal(0, ReleaseDispatch.Count);
        Assert.DoesNotContain("impact release null", Calls);
        using var again = SpellEvents.OnCast((ref SpellCastEvent e) => { });
        Assert.Equal(1, ReleaseDispatch.Count);
        Assert.Equal(0, ServerWorldLinks.Waiting);  // both links are in already: nothing waits
    }

    // Review: a client that leaves its hosted world and hosts another (or joins one in between) needs nothing again; the
    // native services keep a link for the process, so nothing goes in twice, and a link first wanted in the menu between
    // the worlds goes in at the next one.
    [Fact]
    public void Hosting_a_second_world_installs_nothing_twice_and_takes_what_the_menu_added()
    {
        Menu();
        var subs = SubscribeAll();
        Hosted();
        Step();                                   // world 1
        var first = Calls.ToList();
        Assert.Equal(0, ServerWorldLinks.Waiting);

        Menu();                                   // back to the menu, the mods stay loaded
        Step(3);
        subs.Add(Combat.OnRelease((ref ReleaseEvent e) => { }));  // a link that is in: the handler joins it, nothing waits
        Assert.Equal(0, ServerWorldLinks.Waiting);
        Hosted();
        Step(2);                                  // world 2
        Assert.Equal(first, Calls);               // no link went in twice
        Assert.True(ReleaseDispatch.LinkInstalled && DamageDispatch.LinkInstalled && CostDispatch.Handlers.LinkInstalled);

        foreach (var x in subs) x.Dispose();      // on the world's thread: the dispatchers come off
        Assert.Contains("release null", Calls);
        Assert.False(ReleaseDispatch.LinkInstalled);
        Menu();
        using var later = Combat.OnRelease((ref ReleaseEvent e) => { });  // first wanted again in the menu: waits
        Assert.Equal(1, ServerWorldLinks.Waiting);
        Hosted();
        Step();                                   // world 3
        Assert.Equal(2, Calls.Count(x => x == "release"));
        Assert.True(ReleaseDispatch.LinkInstalled);
    }

    // Review: links a mod made in the menu wait as that mod's. When it unloads first (a reload in the menu, or turned
    // off), nothing of it goes in later, StateOf no longer says Waiting, and the queue holds none of its handlers (its load
    // context could not be collected otherwise, and Kiln's unload check would name the leak).
    [Fact]
    public void A_mod_unloaded_before_the_world_takes_its_waiting_links_and_handlers_with_it()
    {
        AbilitiesCaps.Ensure();
        Capabilities.Report(AbilitiesCaps.NativesSync, CapabilityState.Available, CapabilityReason.None, "test");
        Menu();
        HostAccess.Current = null;
        using var kiln = Combat.OnCost((ref CostEvent e) => { });  // no mod's: stays
        HostAccess.Current = Mod;
        var held = WaitInMenu();
        Assert.Equal(4, ServerWorldLinks.Waiting);
        Assert.Equal(Kiln.NativeState.Waiting, Abilities.Natives.StateOf(AbilitiesNative.Fnv("writer.Held")));

        Mod.Retire();
        Assert.Equal(1, ServerWorldLinks.Waiting);
        Assert.NotEqual(Kiln.NativeState.Waiting, Abilities.Natives.StateOf(AbilitiesNative.Fnv("writer.Held")));
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        Assert.False(held.IsAlive, "a waiting link keeps the unloaded mod's handler alive");

        Hosted();
        Step();
        Assert.Equal(["cost"], Calls);           // only Kiln's own link; nothing of the unloaded mod
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private WeakReference WaitInMenu()
    {
        var state = new object();
        Abilities.Natives.RegisterSync("Held", 0, (ref NativeCall c) => { GC.KeepAlive(state); return 0; });
        Abilities.Natives.Register("HeldToo", 0, _ => { GC.KeepAlive(state); return 0; });
        Assert.True(AbilitiesDispatch.Attach(ApplyDamage, 0, 0, NativeStage.Before, 0, (ref NativeCall c) => GC.KeepAlive(state), Mod).Ok);
        return new WeakReference(state);
    }

    // Review: Programs.Register is not deferred (it answers with the verifier's result). Off the server world's thread it
    // says so with an InvalidOperationException naming ServerStartingEvent, and never an ArgumentException: Kiln's own
    // callers (Harvest, Explosions) take that as "the program was refused" and turn their row off for the process.
    [Fact]
    public void Programs_Register_off_the_server_worlds_thread_says_where_to_register_and_is_no_refusal()
    {
        Menu();
        var e = Assert.Throws<InvalidOperationException>(() => Abilities.Programs.RegisterCore([1, 2, 3], out _));
        Assert.Contains("ServerStartingEvent", e.Message);
        Assert.Empty(Calls);                     // the core was not asked

        Hosted();
        _programRc = WrongThread;                // the core's own answer (a dedicated server whose tick stopped)
        e = Assert.Throws<InvalidOperationException>(() => Abilities.Programs.RegisterCore([1, 2, 3], out _));
        Assert.Contains("ServerStartingEvent", e.Message);
        _programRc = AbilitiesNative.InvalidArgument;
        Assert.Throws<ArgumentException>(() => Abilities.Programs.RegisterCore([1, 2, 3], out _));  // a refusal stays one
        _programRc = 0;
        Assert.Equal(0x5eed0001u, Abilities.Programs.RegisterCore([1, 2, 3], out _));
    }

    // Review: the queue is written from the UI thread (and any thread a link is made on) and drained on the server world's
    // thread. Many writers at once while the server world drains: every link goes in once, each writer's in its order.
    [Fact]
    public void Links_made_on_many_threads_while_the_server_world_drains_go_in_once_each_in_order()
    {
        Hosted();
        const int writers = 8, each = 3000;
        var ran = new int[writers * each];
        var last = Enumerable.Repeat(-1, writers).ToArray();  // the drainer's alone
        var outOfOrder = 0;
        using var go = new ManualResetEventSlim();
        var threads = Enumerable.Range(0, writers).Select(w => new Thread(() =>
        {
            go.Wait();
            for (var i = 0; i < each; i++)
            {
                var n = i;
                ServerWorldLinks.Wait("stress", () =>
                {
                    Interlocked.Increment(ref ran[w * each + n]);
                    if (last[w] != n - 1) outOfOrder++;
                    last[w] = n;
                    return true;
                });
            }
        })).ToList();
        var drainer = new Thread(() =>
        {
            go.Wait();
            while (threads.Exists(t => t.IsAlive) || ServerWorldLinks.Waiting > 0) ServerWorldLinks.Run();
        });
        threads.ForEach(t => t.Start());
        drainer.Start();
        go.Set();
        threads.ForEach(t => t.Join());
        drainer.Join();
        Assert.Equal(0, ServerWorldLinks.Waiting);
        Assert.All(ran, x => Assert.Equal(1, x));
        Assert.Equal(0, outOfOrder);
    }

    // The contract: every tick-thread subscription of Kiln.Combat and Kiln.Abilities is proven above, or needs no native
    // link. A new one fails here until it is added to SubscribeAll (or the list below with why).
    [Fact]
    public void Every_tick_thread_subscription_of_Combat_and_Abilities_is_proven_from_a_client_OnLoad()
    {
        var found = new[] { typeof(Combat).Assembly, typeof(SpellEvents).Assembly }
            .SelectMany(a => a.GetExportedTypes())
            .SelectMany(t => t.GetMethods(BindingFlags.Public | BindingFlags.Static | BindingFlags.DeclaredOnly))
            .Where(m => m.Name.StartsWith("On", StringComparison.Ordinal) && m.ReturnType == typeof(IDisposable) &&
                        m.GetCustomAttribute<TickThreadOnlyAttribute>() is not null)
            .Select(m => $"{m.DeclaringType!.Name}.{m.Name}")
            .ToHashSet(StringComparer.Ordinal);
        string[] proven =
        [
            "SpellEvents.OnCastStart", "SpellEvents.OnCastReady", "SpellEvents.OnCast", "SpellEvents.OnImpact", "Combat.OnRelease",
            "Combat.OnCost", "Combat.OnRegen", "Combat.OnDamageCalculated", "Abilities.OnDamage",
        ];
        string[] managedOnly = ["Abilities.OnHitDealtWhile"];  // counts hits from Kiln.Combat's events: no native link of its own
        Assert.Empty(found.Except(proven).Except(managedOnly));
        Assert.Empty(proven.Except(found));
    }
}
