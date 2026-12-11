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
        (_server, _releaseRc, _releaseAvailable, _attachRefusal) = (true, 0, 1, 0);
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
