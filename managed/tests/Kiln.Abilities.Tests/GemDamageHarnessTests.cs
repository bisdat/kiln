// SPDX-License-Identifier: MIT
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace Kiln.AbilitiesTests;

[Collection("GemRegistry")]
public sealed class GemDamageHarnessTests : IDisposable
{
    private sealed class HarnessGemWorld : IGemWorld
    {
        public uint PlayerId { get; set; } = 1;
        public readonly Dictionary<uint, GemImpactRow> Rows = new();
        public readonly Dictionary<uint, GemItemRead> Entities = new();
        public readonly List<ItemInfo> Catalog =
        [
            new(new ItemId(0x75000001u), "T1_Gem_GemOfFire", "Gem of Fire", 1, ItemCategory.WeaponGem, ItemRarity.Common, false, 1, 105, 0, 0, Guid.NewGuid()),
        ];

        public void Equip(uint playerId, ItemId gem, int level, EntityId carrier, EntityId gemEntity, EntityId impact)
        {
            PlayerId = playerId;
            var carrierRef = new ItemInstanceRef(new EntityRef(carrier, 1), new ItemId(0x75000002u));
            Rows[(uint)GemImpactSlot.Held] = new GemImpactRow((int)GemImpactSlot.Held, carrier.Value, carrierRef.Item, impact, gemEntity);
            Entities[carrier.Value] = new GemItemRead(carrierRef, gem, level, 0);
        }

        public IReadOnlyList<ItemInfo> Items() => Catalog;
        public long CatalogKey() => 1;
        public GemData? Data(ItemInfo item) => null;
        public IReadOnlySet<uint> ModItems() => new HashSet<uint>();
        public IReadOnlyList<GemImpactRow>? Impacts(EntityId holder) =>
            holder.Value != PlayerId ? null
                : Enumerable.Range(0, 11).Select(i => Rows.TryGetValue((uint)i, out var r) ? r : new GemImpactRow(i, 0, ItemId.None, EntityId.None, EntityId.None)).ToList();
        public IReadOnlyList<GemItemRead?> ReadEntities(IReadOnlyList<uint> pides) =>
            pides.Select<uint, GemItemRead?>(p => Entities.TryGetValue(p, out var r) ? r : null).ToList();
        public GemItemRead? Read(ItemInstanceRef item) =>
            Entities.TryGetValue(item.Entity.Id.Value, out var r) && r.Item == item ? r : null;
        public IReadOnlyList<GemItemRead>? ReadHolder(EntityId holder) => null;
        public IReadOnlyList<EntityId> Players() => [new EntityId(PlayerId)];
        public EntityId ParentImpact(EntityId impact) => EntityId.None;
    }

    private sealed class FakeBackend(HarnessGemWorld world) : IGemBackend
    {
        public string? ContentMissing => null;
        public string? AssetsMissing => null;
        public long NowMs => Environment.TickCount64;
        public Action<ImpactSignalEvent>? Signals;
        public void ServeProgram(ModContext mod, Guid guid, byte[] blob) { }
        public void DefineItem(ItemDefinition item) { }
        public void ApplyConfigs(ModContext mod, string documentJson, Func<bool> stillWanted) { }
        public IReadOnlyList<EquippedGem> Equipped(EntityId player) => GemReads.Equipped(world, player);
        public IDisposable SubscribeSignals(Action<ImpactSignalEvent> handler)
        {
            Signals = handler;
            return new Sub(this);
        }
        private sealed class Sub(FakeBackend b) : IDisposable { public void Dispose() => b.Signals = null; }
    }

    private readonly IGemWorld _savedWorld;
    private readonly IGemBackend _savedBackend;
    private readonly ModContext? _savedMod;
    private readonly HarnessGemWorld _world = new();
    private readonly FakeBackend _backend;
    private readonly List<ModContext> _mods = new();

    public GemDamageHarnessTests()
    {
        _savedWorld = GemReads.World;
        _savedBackend = GemRegistry.Backend;
        _savedMod = ModContext.CurrentMod;

        GemWatch.Reset();
        GemRegistry.ResetForTests();
        GemReads.World = _world;
        _backend = new FakeBackend(_world);
        GemRegistry.Backend = _backend;
    }

    public void Dispose()
    {
        foreach (var m in _mods) m.Retire();
        GemRegistry.ResetForTests();
        GemWatch.Reset();
        GemReads.World = _savedWorld;
        GemRegistry.Backend = _savedBackend;
        ModContext.CurrentMod = _savedMod;
    }

    [Fact]
    public void KilnHarnessEndToEnd_GemDamageEventAndAttribute_WorkForDirectAndTriggerGemHits()
    {
        using var kiln = new KilnHarness();
        var mod = HostAccess.CreateContext(new ModInfo("hgem", "hgem", "1.0.0", AppContext.BaseDirectory), 0x8801, AppContext.BaseDirectory);
        _mods.Add(mod);

        var ada = kiln.Players.Join("Ada", 76561198000010099);
        var wolf = kiln.Entities.Create(new WorldPosition(4, 0, 0));
        kiln.Combat.SetHealth(wolf, 150, 150);
        kiln.Step();

        var gemImpact = kiln.Entities.Create();
        var carrier = kiln.Entities.Create();
        var gemEntity = kiln.Entities.Create();

        ModContext.CurrentMod = mod;
        var handle = Gems.Register(new GemDefinition
        {
            Id = "hgem:spark",
            BaseOn = "T1_Gem_GemOfFire",
            DisplayName = "Spark Gem",
            Trigger = GemTrigger.OnHit(),
            OnTrigger = ctx => _ = Combat.Damage(ctx.Target, 25, ctx.Player),
        });
        _world.Equip(ada.Entity.Value, handle.Item, 8, carrier, gemEntity, gemImpact);

        var gemEvents = new List<GemDamageEvent>();
        var damagedEvents = new List<EntityDamagedEvent>();
        using var subGem = Events.On<GemDamageEvent>(gemEvents.Add);
        using var subDmg = Events.On<EntityDamagedEvent>(damagedEvents.Add);

        kiln.Run(() =>
        {
            Span<byte> payload = stackalloc byte[GemHit.Size];
            BitConverter.GetBytes(ada.Entity.Value).CopyTo(payload[0..4]);
            BitConverter.GetBytes(wolf.Value).CopyTo(payload[4..8]);
            BitConverter.GetBytes(wolf.Value).CopyTo(payload[8..12]);
            BitConverter.GetBytes(-25).CopyTo(payload[12..16]);
            payload[40] = 1;
            var prog = GemRegistry.ProgramOf(GemTriggerKind.Hit);
            _backend.Signals!(new ImpactSignalEvent(new ImpactRef(0x20001111u, prog.Id, gemImpact, ada.Entity), prog.Tag, 1, 0x32940becu, payload.ToArray(), kiln.CurrentStep));
        });

        kiln.Step();
        Assert.Single(damagedEvents);
        Assert.NotEqual(0u, damagedEvents[0].ImpactId);
        var ev = Assert.Single(gemEvents);
        Assert.Equal(25, ev.Amount);
        Assert.Equal(GemDamageKind.ModHandler, ev.Kind);
        Assert.Equal("Spark Gem", ev.DisplayName);
        Assert.Equal(ev.Attribution, kiln.Run(() => Gems.Attribute(damagedEvents[0])));
    }

    private sealed class OffTickBackend(IKilnBackend inner, int workerId) : IKilnBackend
    {
        public string Version => inner.Version;
        public bool IsTickThread => Environment.CurrentManagedThreadId != workerId && inner.IsTickThread;
        public bool HasFeature(string name) => inner.HasFeature(name);
        public void Log(ulong owner, LogLevel level, string text) => inner.Log(owner, level, text);
        public nint Service(string name, uint minVersion) => inner.Service(name, minVersion);
    }

    [Fact]
    public async Task WorkerThreadFirstActivation_StillPrimesEquippedGems_AndHooksTickAfterServiceTickReset()
    {
        using var kiln = new KilnHarness();
        var ada = kiln.Players.Join("Ada", 76561198000010100);
        var wolf = kiln.Entities.Create(new WorldPosition(4, 0, 0));
        kiln.Combat.SetHealth(wolf, 150, 150);
        kiln.Step();

        var gemImpact = kiln.Entities.Create();
        var carrier = kiln.Entities.Create();
        var gemEntity = kiln.Entities.Create();
        _world.Equip(ada.Entity.Value, new ItemId(0x75000001u), 6, carrier, gemEntity, gemImpact);

        // Activate GemDamageTracker for the first time from a worker thread (e.g. Combat.OnDamageCalculated).
        var savedBackend = Backend.Current;
        try
        {
            await Task.Run(() =>
            {
                Backend.Current = new OffTickBackend(savedBackend, Environment.CurrentManagedThreadId);
                Assert.False(Game.IsTickThread);
                _ = Gems.AttributeHit(ada.Entity, gemImpact, 0);
            });
        }
        finally
        {
            Backend.Current = savedBackend;
        }

        // Tick thread runs ServiceTick -> SyncCombatInterest must still prime Ada's already-equipped gem!
        kiln.Step();

        var attrib = kiln.Run(() => Gems.AttributeEntity(gemImpact));
        Assert.NotNull(attrib);
        Assert.Equal(ada.Entity, attrib!.Player);
        Assert.Equal(new ItemId(0x75000001u), attrib.Gem.Socket.Gem);
    }
}
