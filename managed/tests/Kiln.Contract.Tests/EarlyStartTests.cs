// SPDX-License-Identifier: MIT
// A mod's OnLoad runs before the first service tick (the host loads the mods first in that step), so a row a mod reads
// there must be decided before the mods load: the host starts ServiceTick.EarlyStart right before LoadAll (0.2.0-dev.28
// fix round, the 13b review's minor 3: world.transform_scale read "unknown" in OnLoad; 0.2.0-dev.29: Kiln.Abilities'
// abilities.natives.sync and .attach). Proven on fresh copies of the assemblies, as ServiceStartTests does, with nothing but
// that early start.
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using Xunit;

namespace Kiln.Contract.Tests;

public sealed unsafe class EarlyStartTests
{
    private const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static | BindingFlags.Instance;
    private static uint _types;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint TypeCount() => _types;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void* TypeByName(NativeStr name) => null;  // a build without CurrentTransform: the row is decided off

    private static void StartEarly(IsolatedKiln kiln) =>
        kiln.Type("Kiln.ServiceTick").GetMethod("StartEarlyServices", All)!.Invoke(null, null);

    [Fact]
    public void Kiln_World_is_started_before_the_mods_load()
    {
        Assert.Contains(("Kiln.World", "Kiln.WorldStartup"), ServiceTick.EarlyStart);
        Assert.All(ServiceTick.EarlyStart, e => Assert.Contains(e, IsolatedKiln.AutoStart()));  // the first tick starts them too
        var host = File.ReadAllText(Path.Combine(Repo(), "managed", "Kiln.Host", "Entry.cs"));
        var early = host.IndexOf("ServiceTick.StartEarlyServices();", StringComparison.Ordinal);
        Assert.True(early > 0 && early < host.IndexOf("_mods.LoadAll();", early, StringComparison.Ordinal), "the host starts them right before LoadAll");
    }

    [Theory]
    [InlineData("world.transform_scale", "needs kiln.types")]
    [InlineData("world.tracked_writes", "kiln.world is not loaded")]
    public void Kiln_World_rows_are_decided_by_the_early_start_with_no_tick(string row, string because)
    {
        var kiln = new IsolatedKiln(["Kiln.World"]);
        Assert.Equal("Unknown", kiln.Row(row).Reason);  // what a mod's OnLoad read before the fix
        StartEarly(kiln);
        var (state, reason, text) = kiln.Row(row);
        Assert.Equal("Unavailable", state);
        Assert.NotEqual("Unknown", reason);
        Assert.StartsWith(because, text);
    }

    [Fact]
    public void An_empty_type_table_makes_the_row_pending_until_the_game_fills_it()
    {
        var t = (TypesNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(TypesNative.Table));
        t->Header = new ServiceHeader { Size = (uint)sizeof(TypesNative.Table), Version = TypesNative.Version };
        t->TypeCount = &TypeCount;
        t->TypeByName = &TypeByName;
        _types = 0;
        var kiln = new IsolatedKiln(["Kiln.World"]);
        kiln.Serve(TypesNative.Name, (nint)t);
        StartEarly(kiln);
        var pending = kiln.Row("world.transform_scale");
        Assert.Equal(("Pending", "Session"), (pending.State, pending.Reason));
        Assert.StartsWith("waits for the game's type table", pending.Text);
        _types = 11184;  // the game filled it
        for (var i = 0; i < 26; i++) kiln.Step();
        var decided = kiln.Row("world.transform_scale");
        Assert.Equal(("Unavailable", "SymbolMissing"), (decided.State, decided.Reason));
        Assert.StartsWith("this build has no keen::ecs::CurrentTransform", decided.Text);
        Assert.DoesNotContain(kiln.TickHandlers(), n => n.Contains("waiting for the type table"));  // stops asking once decided
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int AbilitiesStatus(AbilitiesNative.Status* s)
    {
        s->Natives = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int AbilitiesCounters(AbilitiesNative.NativeCounters* c)
    {
        c->Flags = AbilitiesNative.CountersNatives;  // a server's: the RegisterNative hook is in
        c->EcsState = AbilitiesNative.EcsPending;
        return 0;
    }

    /// <summary>0.2.0-dev.29: RegisterSync and Attach are accepted in OnLoad (an attachment made there is Pending until the
    /// world's programs are in), so their rows are decided before the mods load; before, Capabilities.Is read false there
    /// (no row yet) and a mod that asks first skipped a call that works.</summary>
    [Fact]
    public void Kiln_Abilities_native_rows_are_decided_by_the_early_start_with_no_tick()
    {
        Assert.Contains(("Kiln.Abilities", "Kiln.AbilitiesStartup"), ServiceTick.EarlyStart);
        // no kiln.abilities (a build or side without it): off with the reason, not unknown
        var none = new IsolatedKiln(["Kiln.Abilities"]);
        Assert.Equal("Unknown", none.Row("abilities.natives.attach").Reason);
        StartEarly(none);
        Assert.Equal(("Unavailable", "ServiceMissing"), (none.Row("abilities.natives.attach").State, none.Row("abilities.natives.attach").Reason));
        // a dedicated server's dev.29 table: sync and attach on before any tick, the ECS bridge pending (session)
        var t = (AbilitiesNative.TableV2*)NativeMemory.AllocZeroed((nuint)sizeof(AbilitiesNative.TableV2));  // the process's
        t->V1.Header = new ServiceHeader { Size = (uint)sizeof(AbilitiesNative.TableV2), Version = AbilitiesNative.Version };
        t->V1.GetStatus = &AbilitiesStatus;
        t->NativeCountersFn = &AbilitiesCounters;
        var kiln = new IsolatedKiln(["Kiln.Abilities"]);
        kiln.Serve(AbilitiesNative.Name, (nint)t);
        StartEarly(kiln);
        Assert.Equal("Available", kiln.Row("abilities.natives.sync").State);
        Assert.Equal("Available", kiln.Row("abilities.natives.attach").State);
        Assert.Equal(("Pending", "Session"), (kiln.Row("abilities.natives.ecs").State, kiln.Row("abilities.natives.ecs").Reason));
    }

    private static nint _combatListener;
    private static readonly List<uint> _damagedOwners = [];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CombatSetListener(delegate* unmanaged[Cdecl]<CombatNative.Event*, uint, void*, uint> fn, void* user)
    {
        _combatListener = (nint)fn;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CombatStatus(CombatNative.Status* s) => 3;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CombatAttributeIds(uint kind, CombatNative.AttributeIds* ids) => 3;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int CombatHoldFilter(uint* ids, uint count, uint interest) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint SpawnWorldState() => 2u;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint SpawnCapabilities() => 1u << 3;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SpawnOwnerPlayerOf(uint entity, uint* outPlayer)
    {
        uint owner = entity switch
        {
            2556 => 1u, // shot1 owned directly in Spawn
            2557 => 2u, // totem2 owned when shot2 (2558) has no Spawn record
            _ => 0u,
        };
        *outPlayer = owner;
        return owner != 0 ? 0 : 2; // OK : NOT_FOUND
    }

    private static void RecordDamagedOwner<T>(T e)
    {
        var owner = e!.GetType().GetProperty("OwnerPlayer")!.GetValue(e)!;
        _damagedOwners.Add((uint)owner.GetType().GetProperty("Value")!.GetValue(owner)!);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct SpawnOwnerTable
    {
        public ServiceHeader Header;
        private nint _p0, _p1, _p2, _p3, _p4, _p5, _p6, _p7, _p8, _p9;
        private nint _p10, _p11, _p12, _p13;
        public nint WorldState;
        public nint Capabilities;
        private nint _p16, _p17, _p18, _p19;
        public nint OwnerPlayerOf;
        private nint _p21, _p22, _p23;
    }

    private static CombatNative.TableV3* AllocCombatV3()
    {
        var combatTable = (CombatNative.TableV3*)NativeMemory.AllocZeroed((nuint)sizeof(CombatNative.TableV3));
        combatTable->V2.V1.Header = new ServiceHeader { Size = (uint)sizeof(CombatNative.TableV3), Version = 1 };
        combatTable->V2.V1.SetListener = &CombatSetListener;
        combatTable->V2.V1.GetStatus = &CombatStatus;
        combatTable->V2.AttributeIdsFn = &CombatAttributeIds;
        combatTable->HoldFilter = &CombatHoldFilter;
        return combatTable;
    }

    private static SpawnOwnerTable* AllocSpawnOwnerTable()
    {
        var spawnTable = (SpawnOwnerTable*)NativeMemory.AllocZeroed((nuint)sizeof(SpawnOwnerTable));
        spawnTable->Header = new ServiceHeader { Size = (uint)sizeof(SpawnOwnerTable), Version = 1 };
        spawnTable->WorldState = (nint)(delegate* unmanaged[Cdecl]<uint>)&SpawnWorldState;
        spawnTable->Capabilities = (nint)(delegate* unmanaged[Cdecl]<uint>)&SpawnCapabilities;
        spawnTable->OwnerPlayerOf = (nint)(delegate* unmanaged[Cdecl]<uint, uint*, int>)&SpawnOwnerPlayerOf;
        return spawnTable;
    }

    private static IDisposable SubscribeDamagedOnly(IsolatedKiln kiln, Type damagedType)
    {
        var handler = Delegate.CreateDelegate(typeof(Action<>).MakeGenericType(damagedType),
            typeof(EarlyStartTests).GetMethod(nameof(RecordDamagedOwner), All)!.MakeGenericMethod(damagedType));
        var on = kiln.Type("Kiln.Events").GetMethods(All).Single(m => m.Name == "On" && m.GetParameters() is { Length: 3 } p &&
                                                                 p[1].ParameterType.Name == "EventPriority");
        var genericOn = on.MakeGenericMethod(damagedType);
        return (IDisposable)genericOn.Invoke(null, [handler, .. genericOn.GetParameters().Skip(1).Select(p => p.DefaultValue)])!;
    }

    /// <summary>A mod subscribing only to <c>EntityDamagedEvent</c> (without calling <c>Abilities.*</c>) gets summon
    /// ownership on <c>OwnerPlayer</c> automatically via <c>AbilitiesStartup</c> and <c>Spawn.OwnerPlayerOf</c>,
    /// including <c>Attacker</c> fallback when <c>Source</c> has no owner record, while <c>HitCauseTracker</c> stays
    /// inactive.</summary>
    [Fact]
    public void Kiln_Abilities_early_start_wires_EntityDamagedEvent_OwnerPlayer_without_Abilities_calls()
    {
        Assert.Equal(200, sizeof(SpawnOwnerTable));
        _combatListener = 0;
        _damagedOwners.Clear();
        var combatTable = AllocCombatV3();
        var spawnTable = AllocSpawnOwnerTable();
        IDisposable? sub = null;
        try
        {
            // Kiln.Combat is omitted from autostart here so it is still unloaded when AbilitiesStartup runs at EarlyStart.
            var kiln = new IsolatedKiln(["Kiln.Abilities", "Kiln.Spawn"]);
            kiln.Serve(CombatNative.Name, (nint)combatTable);
            kiln.Serve("kiln.spawn", (nint)spawnTable);
            StartEarly(kiln);

            var trackerType = kiln.Services["Kiln.Abilities"].GetType("Kiln.HitCauseTracker", throwOnError: true)!;
            var isActive = trackerType.GetProperty("IsActive", All)!;
            Assert.False((bool)isActive.GetValue(null)!);

            var alc = AssemblyLoadContext.GetLoadContext(kiln.Type("Kiln.Events").Assembly)!;
            var combatAsm = alc.LoadFromAssemblyName(new AssemblyName("Kiln.Combat"));
            var damagedType = combatAsm.GetType("Kiln.EntityDamagedEvent", throwOnError: true)!;
            sub = SubscribeDamagedOnly(kiln, damagedType);

            Assert.NotEqual(0, _combatListener);
            var combatType = combatAsm.GetType("Kiln.Combat", throwOnError: true)!;
            Assert.NotNull(combatType.GetField("OwnerPlayerResolver", All)!.GetValue(null));
            Assert.False((bool)isActive.GetValue(null)!);

            var listener = (delegate* unmanaged[Cdecl]<CombatNative.Event*, uint, void*, uint>)_combatListener;
            var hits = stackalloc CombatNative.Event[4];
            hits[0] = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Kind = CombatNative.Damaged,
                Target = 9002,
                Attacker = 2555,
                Source = 2556,
                Amount = 10,
                HealthBefore = 100,
                HealthAfter = 90,
                HealthMax = 100,
            };
            hits[1] = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Kind = CombatNative.Damaged,
                Target = 9003,
                Attacker = 2557,
                Source = 2558,
                Amount = 12,
                HealthBefore = 100,
                HealthAfter = 88,
                HealthMax = 100,
            };
            hits[2] = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Kind = CombatNative.Damaged,
                Target = 9004,
                Attacker = 3,
                Source = 2559,
                Amount = 15,
                HealthBefore = 100,
                HealthAfter = 85,
                HealthMax = 100,
            };
            hits[3] = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Kind = CombatNative.Damaged,
                Target = 9005,
                Attacker = 9001,
                Source = 2559,
                Amount = 5,
                HealthBefore = 100,
                HealthAfter = 95,
                HealthMax = 100,
            };
            listener(hits, 4, null);

            Assert.Equal([1u, 2u, 3u, 0u], _damagedOwners);
            Assert.False((bool)isActive.GetValue(null)!);
        }
        finally
        {
            sub?.Dispose();
            _combatListener = 0;
            _damagedOwners.Clear();
            NativeMemory.Free(combatTable);
            NativeMemory.Free(spawnTable);
        }
    }

    /// <summary>Even if <c>EntityDamagedEvent</c> is already subscribed before <c>AbilitiesStartup</c> runs, startup
    /// inspects existing subscriptions and attaches <c>Combat.OwnerPlayerResolver</c> at once.</summary>
    [Fact]
    public void Kiln_Abilities_early_start_wires_preexisting_EntityDamagedEvent_subscription()
    {
        _combatListener = 0;
        _damagedOwners.Clear();
        var combatTable = AllocCombatV3();
        var spawnTable = AllocSpawnOwnerTable();
        IDisposable? sub = null;
        try
        {
            var kiln = new IsolatedKiln(["Kiln.Abilities", "Kiln.Spawn"]);
            kiln.Serve(CombatNative.Name, (nint)combatTable);
            kiln.Serve("kiln.spawn", (nint)spawnTable);

            var alc = AssemblyLoadContext.GetLoadContext(kiln.Type("Kiln.Events").Assembly)!;
            var combatAsm = alc.LoadFromAssemblyName(new AssemblyName("Kiln.Combat"));
            var damagedType = combatAsm.GetType("Kiln.EntityDamagedEvent", throwOnError: true)!;
            sub = SubscribeDamagedOnly(kiln, damagedType);

            StartEarly(kiln);

            var trackerType = kiln.Services["Kiln.Abilities"].GetType("Kiln.HitCauseTracker", throwOnError: true)!;
            Assert.False((bool)trackerType.GetProperty("IsActive", All)!.GetValue(null)!);
            var combatType = combatAsm.GetType("Kiln.Combat", throwOnError: true)!;
            Assert.NotNull(combatType.GetField("OwnerPlayerResolver", All)!.GetValue(null));

            var hit = new CombatNative.Event
            {
                Size = (uint)sizeof(CombatNative.Event),
                Kind = CombatNative.Damaged,
                Target = 9003,
                Attacker = 2557,
                Source = 2558,
                Amount = 12,
                HealthBefore = 100,
                HealthAfter = 88,
                HealthMax = 100,
            };
            ((delegate* unmanaged[Cdecl]<CombatNative.Event*, uint, void*, uint>)_combatListener)(&hit, 1, null);

            Assert.Equal([2u], _damagedOwners);
            Assert.False((bool)trackerType.GetProperty("IsActive", All)!.GetValue(null)!);
        }
        finally
        {
            sub?.Dispose();
            _combatListener = 0;
            _damagedOwners.Clear();
            NativeMemory.Free(combatTable);
            NativeMemory.Free(spawnTable);
        }
    }

    private static string Repo([CallerFilePath] string self = "") =>
        Path.GetFullPath(Path.Combine(Path.GetDirectoryName(self)!, "..", "..", ".."));
}
