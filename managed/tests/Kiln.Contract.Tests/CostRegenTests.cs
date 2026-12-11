// SPDX-License-Identifier: MIT
// Combat.OnCost and Combat.OnRegen (kiln.combat.resources, 0.2.0-dev.32.37) on a fake native table: what a handler reads,
// what it may change and how the change reaches the native record, the chain of several mods by priority, a throwing
// handler, the handle and the mod's unload, the capability when the service or the build is off, the names, and the
// mirrors' sizes. The numbers: a staff's fire ball (mana 53), a 10 % attunement; mana at 5 x 0.2 per second.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.Contract.Tests;

[Collection("damage")]
public sealed unsafe class CostRegenTests : FakeTableTest
{
    private static readonly List<string> Calls = [];
    private static int _setRc;
    private static string _detail = "";

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetCost(delegate* unmanaged[Cdecl]<ResourcesNative.CostRead*, void*, void> fn, void* user)
    {
        Calls.Add(fn == null ? "cost null" : "cost set");
        return fn == null ? 0 : _setRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeSetRegen(delegate* unmanaged[Cdecl]<ResourcesNative.RegenStep*, void*, void> fn, void* user)
    {
        Calls.Add(fn == null ? "regen null" : "regen set");
        return fn == null ? 0 : _setRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeStatus(ResourcesNative.Status* s)
    {
        var text = System.Text.Encoding.UTF8.GetBytes(_detail);
        for (var i = 0; i < text.Length && i < ResourcesNative.DetailSize - 1; i++) s->Detail[i] = text[i];
        return 0;
    }

    private readonly ModContext _other;

    public CostRegenTests()
    {
        Calls.Clear();
        _setRc = 0;
        _detail = "";
        CostDispatch.Handlers.Reset();
        RegenDispatch.Handlers.Reset();
        var t = Alloc<ResourcesNative.Table>();
        t->Header = new ServiceHeader { Size = (uint)sizeof(ResourcesNative.Table), Version = 1 };
        t->SetCostDispatcher = &FakeSetCost;
        t->SetRegenDispatcher = &FakeSetRegen;
        t->GetStatus = &FakeStatus;
        Serve("kiln.combat.resources", t, typeof(ResourcesNative), "_t");
        _other = HostAccess.CreateContext(new ModInfo("other", "Other", "1.0.0", "."), 78, ".");
    }

    public override void Dispose()
    {
        CostDispatch.Handlers.Reset();
        RegenDispatch.Handlers.Reset();
        base.Dispose();
    }

    // A staff's fire ball as kiln.combat.resources hands it over: the payer's mana read, entity 3, the spell item.
    private static ResourcesNative.CostRead FireBall(bool payment = true) => new()
    {
        Size = (uint)sizeof(ResourcesNative.CostRead),
        Flags = ResourcesNative.FlagEntity | (payment ? ResourcesNative.FlagPayment | ResourcesNative.FlagItem : 0),
        Entity = 3,
        ItemId = payment ? 0xffdf27a5u : 0,
        ConfigId = 0xaf236ece,
        Resource = (uint)CostResource.Mana,
        GameAmount = 53,
        Amount = 53,
    };

    private static ResourcesNative.RegenStep Mana(float rate = 1f) => new()
    {
        Size = (uint)sizeof(ResourcesNative.RegenStep),
        Entity = 3,
        Pool = (uint)RegenPool.Mana,
        GameRate = rate,
        Rate = rate,
        Seconds = 1f / 30f,
    };

    private static void Run(ref ResourcesNative.CostRead r)
    {
        fixed (ResourcesNative.CostRead* p = &r) CostDispatch.Run(p);
    }

    private static void Run(ref ResourcesNative.RegenStep s)
    {
        fixed (ResourcesNative.RegenStep* p = &s) RegenDispatch.Run(p);
    }

    private static float Attunement(EntityId e) => e == new EntityId(3) ? 0.1f : 0f;

    [Fact]
    public void A_cost_handler_reads_the_cost_and_sets_the_amount()
    {
        var seen = "";
        using var sub = Combat.OnCost((ref CostEvent e) =>
        {
            seen = $"{e.Entity.Value} {e.Resource} {e.Resource.DisplayName} {e.ConfigId:x8} {e.IsPayment} {e.HasItem} {e.Item.Value:x8} {e.GameAmount} {e.Amount}";
            if (e.Resource == CostResource.Mana) e.Amount = (int)(e.Amount * (1 - Attunement(e.Entity)));
        });
        Assert.Equal(["cost set"], Calls);
        var r = FireBall();
        Run(ref r);
        Assert.Equal("3 Mana Mana af236ece True True ffdf27a5 53 53", seen);
        Assert.Equal(47, r.Amount);       // what the game pays
        Assert.Equal(53, r.GameAmount);   // never touched
    }

    [Fact]
    public void The_check_reads_the_same_and_has_no_item()
    {
        var read = (true, true, 0u);
        using var sub = Combat.OnCost((ref CostEvent e) =>
        {
            read = (e.IsPayment, e.HasItem, e.Item.Value);
            if (e.Resource == CostResource.Mana) e.Amount = (int)(e.Amount * (1 - Attunement(e.Entity)));
        });
        var check = FireBall(payment: false);
        var pay = FireBall();
        Run(ref check);
        Assert.Equal((false, false, 0u), read);
        Run(ref pay);
        Assert.Equal(check.Amount, pay.Amount);  // a pure handler answers both alike
    }

    [Fact]
    public void A_cost_without_an_entity_reads_None()
    {
        var who = new EntityId(99);
        using var sub = Combat.OnCost((ref CostEvent e) => who = e.Entity);
        var r = FireBall(payment: false);
        r.Flags = 0;
        r.Entity = 5;  // not flagged: not to be trusted
        Run(ref r);
        Assert.Equal(EntityId.None, who);
    }

    [Fact]
    public void Cost_handlers_chain_by_priority_and_a_thrower_is_skipped()
    {
        var order = new List<string>();
        using var low = Combat.OnCost((ref CostEvent e) => { order.Add($"low {e.Amount}"); e.Amount += 1; });
        using var high = Combat.OnCost((ref CostEvent e) => { order.Add($"high {e.Amount}"); e.Amount = 10; }, priority: 5);
        using var bad = Combat.OnCost((ref CostEvent e) => { e.Amount = 999; throw new InvalidOperationException("boom"); }, priority: 1);
        for (var i = 0; i < 4; i++)
        {
            var r = FireBall();
            Run(ref r);
            Assert.Equal(11, r.Amount);  // the thrower's 999 was taken back
        }
        Assert.Equal(["high 53", "low 10"], order.Take(2));
        Assert.Equal(3, Backend.Lines.Count(l => l.Contains("OnCost handler threw", StringComparison.Ordinal)));
    }

    [Fact]
    public void No_limit_on_the_amount()
    {
        using var sub = Combat.OnCost((ref CostEvent e) => e.Amount = -20);
        var r = FireBall();
        Run(ref r);
        Assert.Equal(-20, r.Amount);  // a refund: the mod's choice
    }

    [Fact]
    public void Disposing_the_last_handler_lets_the_native_dispatchers_go()
    {
        var calls = 0;
        var a = Combat.OnCost((ref CostEvent _) => calls++);
        var b = Combat.OnRegen((ref RegenEvent _) => calls++);
        Assert.Equal(["cost set", "regen set"], Calls);
        a.Dispose();
        a.Dispose();
        b.Dispose();
        Assert.Equal(["cost set", "regen set", "cost null", "regen null"], Calls);
        var r = FireBall();
        Run(ref r);
        var s = Mana();
        Run(ref s);
        Assert.Equal(0, calls);
        Assert.Equal(53, r.Amount);
    }

    [Fact]
    public void A_mod_s_unload_removes_its_handlers()
    {
        var mine = 0;
        var theirs = 0;
        HostAccess.Current = _other;
        _ = Combat.OnCost((ref CostEvent _) => theirs++);
        _ = Combat.OnRegen((ref RegenEvent _) => theirs++);
        HostAccess.Current = Mod;
        using var keep = Combat.OnCost((ref CostEvent _) => mine++);
        using var keep2 = Combat.OnRegen((ref RegenEvent _) => mine++);
        _other.Retire();
        var r = FireBall();
        Run(ref r);
        var s = Mana();
        Run(ref s);
        Assert.Equal((2, 0), (mine, theirs));
    }

    [Fact]
    public void A_regen_handler_reads_the_step_and_sets_the_rate()
    {
        var seen = "";
        using var sub = Combat.OnRegen((ref RegenEvent e) =>
        {
            seen = $"{e.Entity.Value} {e.Pool} {e.Pool.DisplayName} {e.GameRate} {e.Rate} {e.DeltaSeconds * 30:0}";
            if (e.Pool == RegenPool.Mana) e.Rate *= 1 + 0.5f;  // a vigor of 0.5
        });
        var s = Mana();
        Run(ref s);
        Assert.Equal("3 Mana Mana 1 1 1", seen);
        Assert.Equal(1.5f, s.Rate);
        Assert.Equal(1f, s.GameRate);
        var h = Mana();
        h.Pool = (uint)RegenPool.Health;
        Run(ref h);
        Assert.Equal(1f, h.Rate);  // another pool: left as the game's
    }

    [Fact]
    public void Regen_handlers_chain_and_a_thrower_keeps_the_rate_before_it()
    {
        using var a = Combat.OnRegen((ref RegenEvent e) => e.Rate *= 2, priority: 2);
        using var bad = Combat.OnRegen((ref RegenEvent e) => { e.Rate = 1000; throw new InvalidOperationException("boom"); }, priority: 1);
        using var c = Combat.OnRegen((ref RegenEvent e) => e.Rate += 1);
        var s = Mana(1f);
        Run(ref s);
        Assert.Equal(3f, s.Rate);
        Assert.Single(Backend.Lines, l => l.Contains("OnRegen handler threw", StringComparison.Ordinal));
    }

    [Fact]
    public void Off_on_this_build_names_the_row_and_the_reason()
    {
        _setRc = ResourcesNative.ErrUnavailable;
        _detail = "sigdb combat.cost did not resolve on this build (the cost reader, its exit or the payer's reads)";
        var e = Assert.Throws<KilnUnavailableException>(() => Combat.OnCost((ref CostEvent _) => { }));
        Assert.Equal("combat.cost", e.Capability);
        Assert.Contains("cost reader", e.Message);
        Assert.Equal(0, CostDispatch.Handlers.Count);
        _detail = "";
        var r = Assert.Throws<KilnUnavailableException>(() => Combat.OnRegen((ref RegenEvent _) => { }));
        Assert.Equal("combat.regen_rate", r.Capability);
        Assert.Contains("regeneration ramp", r.Message);
    }

    [Fact]
    public void Without_the_service_the_calls_name_the_rows()
    {
        Swap(typeof(ResourcesNative), "_t", Box<ResourcesNative.Table>(null));
        Backend.Tables.Remove("kiln.combat.resources");
        var e = Assert.Throws<KilnUnavailableException>(() => Combat.OnCost((ref CostEvent _) => { }));
        Assert.Equal("combat.cost", e.Capability);
        Assert.Contains("not loaded", e.Message);
        var r = Assert.Throws<KilnUnavailableException>(() => Combat.OnRegen((ref RegenEvent _) => { }));
        Assert.Equal("combat.regen_rate", r.Capability);
    }

    [Fact]
    public void Names_are_never_null()
    {
        Assert.Equal(["Other cost", "Stamina", "Mana", "Fuel", "Fuel charges", "Special ability"],
            CostResources.All.Select(r => r.DisplayName));
        Assert.Equal("Cost resource 42", ((CostResource)42).DisplayName);
        Assert.Equal(["Health", "Stamina", "Mana", "Body heat"], RegenPools.All.Select(p => p.DisplayName));
        Assert.Equal("Pool 0", ((RegenPool)0).DisplayName);
        Assert.Equal("Pool 9", RegenPools.DisplayNameOf((RegenPool)9));
    }

    [Fact]
    public void The_mirrors_are_the_native_sizes()
    {
        Assert.Equal(32, sizeof(ResourcesNative.CostRead));
        Assert.Equal(32, sizeof(ResourcesNative.RegenStep));
        Assert.Equal(264, sizeof(ResourcesNative.Status));
        Assert.Equal(28, (int)Marshal.OffsetOf<ResourcesNative.CostRead>(nameof(ResourcesNative.CostRead.Amount)));
        Assert.Equal(20, (int)Marshal.OffsetOf<ResourcesNative.RegenStep>(nameof(ResourcesNative.RegenStep.Rate)));
        Assert.Equal(32, (int)Marshal.OffsetOf<ResourcesNative.Status>(nameof(ResourcesNative.Status.CostSeen)));
        Assert.Equal(104, (int)Marshal.OffsetOf<ResourcesNative.Status>(nameof(ResourcesNative.Status.CostShared)));
        Assert.Equal(112, (int)Marshal.OffsetOf<ResourcesNative.Status>(nameof(ResourcesNative.Status.Detail)));
    }
}
