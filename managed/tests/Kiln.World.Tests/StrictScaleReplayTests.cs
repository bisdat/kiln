// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.CompilerServices;
using Xunit;
namespace Kiln.WorldTests;
[Collection("kiln.world backend")]
public sealed class StrictScaleReplayTests : IDisposable
{
    private static readonly Guid Chest = Guid.Parse("00000002-0000-0000-0000-000000000002");
    private readonly EntityTable table = new();
    private readonly ServiceEntityData.IStore? previous = ServiceEntityData.Store;
    private readonly IKilnBackend backend = Backend.Current;
    private sealed class Capture : IKilnBackend {
        public List<string> Lines = [];
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public void Log(ulong owner, LogLevel level, string text) => Lines.Add(text);
        public nint WorldTable;
        public nint Service(string name, uint version) => name == "kiln.world" ? WorldTable : 0;
    }
    private readonly Capture capture = new();
    public StrictScaleReplayTests() {
        TestWorld.Reset(); TestWorld.Templates[Chest]=new(3,9,"Chest");
        Backend.Current=capture; ServiceEntityData.Store=new ServiceEntities(table);
        TransformScaleKeeper.OnWorldChanged();
        TransformScaleKeeper.Record(Place(2000), Scale3.One, Scale3.Uniform(2), "m");
        table.Clear(); TestWorld.World.Clear();
    }
    private static EntityId Place(uint id, long? generation=null, double x=42) {
        var e=new EntityId(id); TestWorld.World[id]=new(e,Chest,null,new(x,0,0),0,generation); return e;
    }
    [Theory]
    [InlineData(null, 2L)]
    [InlineData(1L, 2L)]
    [InlineData(1L, null)]
    public void Same_template_id_reuse_drops_record_before_periodic_check(long? before, long? after) {
        var e=Place(2001, before); Assert.True(TransformScaleKeeper.Record(e,Scale3.One,Scale3.Uniform(2),"m"));
        TransformScaleKeeper.Queue(e,new("m",Scale3.Uniform(2),Scale3.One));
        Place(2001,after); TransformScaleKeeper.ApplyWaiting();
        Assert.Equal(0,TransformScaleKeeper.Counts.Waiting);
        Assert.Empty(ServiceEntityData.Store!.Replays("kiln:world", "transform-scale"));
    }
    // Lab (dev29-scaleid, boot 2): the keeper's check ran before the chest had loaded and kiln.log said "kept, not
    // re-applied: waiting for a unique entity" ten seconds before the scale was set again. A record whose entity has
    // only not been found yet is the ordinary case at every start: listed for the mod, never logged as a refusal.
    [Fact] public void A_record_whose_entity_has_not_loaded_yet_is_listed_but_not_logged_as_refused() {
        table.Absorb("kiln:world",JsonNode.Parse("""{"entities":[{"template":"CHEST","pos":[42,0,0],"keys":{"transform-scale":{"mod":"m","scale":{"x":2,"y":2,"z":2},"base":{"x":1,"y":1,"z":1}}}}]}""".Replace("CHEST",Chest.ToString()))!.AsObject());
        table.StartMatching(); table.Tick(); table.HandOverServiceValues(); TransformScaleKeeper.ApplyWaiting();
        Assert.DoesNotContain(capture.Lines, l => l.Contains("kept, not re-applied"));
        var waiting = Assert.Single(World.GetWaitingTransformScales());
        Assert.Contains("has not been found", waiting.Reason);
        var replay = Assert.Single(ServiceEntityData.Store!.Replays("kiln:world", "transform-scale"));
        Assert.False(replay.Refused);
        Place(2001);  // the chest loads; a lookup matches it at once (the periodic matching has its own pace)
        Assert.NotNull(ServiceEntityData.Store!.Get(new EntityId(2001), "kiln:world", "transform-scale"));
        Assert.Empty(World.GetWaitingTransformScales());
        Assert.DoesNotContain(capture.Lines, l => l.Contains("kept, not re-applied"));
    }
    [Fact] public void Restart_neighbours_wait_even_after_one_disappears() {
        Place(2001); Place(2002,x:42.2);
        table.Absorb("kiln:world",JsonNode.Parse("""{"entities":[{"template":"CHEST","pos":[42,0,0],"keys":{"transform-scale":{"mod":"m","scale":{"x":2,"y":2,"z":2},"base":{"x":1,"y":1,"z":1}}}}]}""".Replace("CHEST",Chest.ToString()))!.AsObject());
        table.StartMatching(); table.Tick(); table.HandOverServiceValues(); TransformScaleKeeper.ApplyWaiting();
        Assert.Equal(0,table.Strict("kiln:world").LiveCount);
        Assert.Contains(capture.Lines,l=>l.Contains("two entities of this kind") && l.Contains("m") && l.Contains(Chest.ToString()));
        TestWorld.World.Remove(2002); table.Tick(); TransformScaleKeeper.ApplyWaiting();
        Assert.Equal(0,table.Strict("kiln:world").LiveCount);
        var waiting = Assert.Single(World.GetWaitingTransformScales());
        Assert.Equal("m", waiting.Mod);
        Assert.Equal(Chest, waiting.Template);
        Assert.Equal(new WorldPosition(42, 0, 0), waiting.Position);
        Assert.Equal(Scale3.Uniform(2), waiting.Scale);
        Assert.Contains("two entities of this kind", waiting.Reason);
        Assert.Single(capture.Lines, l => l.Contains("two entities of this kind"));
        Assert.True(TransformScaleKeeper.Record(new EntityId(2001), Scale3.One, Scale3.Uniform(3), "m"));
        Assert.Empty(World.GetWaitingTransformScales());
        Assert.True(ServiceEntityData.Store!.Holds(new EntityId(2001), "kiln:world", "transform-scale"));
    }
    [Fact]
    public void Waiting_scale_has_typed_actionable_fields()
    {
        var method = typeof(World).GetMethod("GetWaitingTransformScales");
        Assert.NotNull(method);
        var record = typeof(World).Assembly.GetType("Kiln.WaitingTransformScale");
        Assert.NotNull(record);
        Assert.Equal(new[] { "Mod", "Template", "Position", "Scale", "Reason" }, record.GetProperties().Select(p => p.Name).ToArray());
        Assert.Equal(typeof(IReadOnlyList<>).MakeGenericType(record), method.ReturnType);
    }

    private sealed class LoadedMod(ModInfo info) : IModsBackend
    {
        private readonly ModEntry entry = new(info.Id, info.Name, info.Version, info.Directory, ModSide.Server, ModState.Loaded, null, [], 0, info);
        public IReadOnlyList<ModEntry> All => [entry];
        public ModSide Side => ModSide.Server;
        public ModEntry? Get(string id) => id == info.Id ? entry : null;
        public ModStats Stats(string id) => default;
        public bool Send(ModContext? sender, string targetId, string method, object? payload) => false;
        public Task<ModOperationResult> Request(ModOperation op, string arg) => throw new NotSupportedException();
        public void Request(ModOperation op, string arg, Action<ModOperationResult> done, ModContext? caller) => throw new NotSupportedException();
    }

    private static Scale3 replayed, loadedScale;
    private static int writes;
    private static readonly Dictionary<uint, Scale3> LiveScales = new();
    private static readonly byte[] TransformBuffer = new byte[56];
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe uint CompHash(NativeStr name) => 0x027ac564u;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe void* CompBytes(uint entity, uint hash, uint* size)
    {
        if (!LiveScales.TryGetValue(entity, out var scale)) { *size = 0; return null; }
        Array.Clear(TransformBuffer);
        MemoryMarshal.Write(TransformBuffer.AsSpan(40), in scale);
        *size = 56;
        return Unsafe.AsPointer(ref MemoryMarshal.GetArrayDataReference(TransformBuffer));
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe uint Caps() => WorldWritesAbi.CapTrackedWrites;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int Status(WriteStatusNative* status) { status->Program = WorldWritesAbi.ProgramActive; status->Declared = 1; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int Info(NativeStr mod, uint component, WriteInfoNative* info) { info->State = 0; info->ComponentSize = 56; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int Submit(ulong owner, WriteRequestNative* request, ulong* ticket)
    {
        writes++; replayed = *(Scale3*)request->Data; *ticket = 1;
        var before = loadedScale;
        var result = new WriteResultNative { Size = (uint)sizeof(WriteResultNative), Entity = request->Entity,
            Length = 12, ComponentSize = 56, Before = &before, After = request->Data, Status = 0 };
        request->Callback(&result, request->User);
        return 0;
    }

    [Theory]
    // Literal legacy records: do not let the current serializer hide a format change.
    [InlineData("""{"mod":"m","scale":{"x":2,"y":2,"z":2},"base":{"x":1,"y":1,"z":1}}""", 1f)]
    [InlineData("""{"mod":"m","scale":{"x":2.8,"y":0.7,"z":4.2},"base":{"x":1.4,"y":1.4,"z":1.4}}""", 1.4f)]
    [InlineData("""{"mod":"m","scale":{"x":1,"y":1,"z":1},"base":null}""", 1.4f)]
    [InlineData("""{"mod":"m","scale":{"x":2,"y":2,"z":2},"base":null}""", 1.4f)]
    public unsafe void Restart_without_SpawnTime_replays_the_kept_scale_through_the_tracked_write(string keptJson, float templateScale)
    {
        var priorMods = ModsBackend.Current;
        var layoutField = typeof(TransformScale).GetField("_layout", BindingFlags.Static | BindingFlags.NonPublic)!;
        var oldLayout = layoutField.GetValue(null);
        var native = new WorldWritesTable();
        native.V1.Header = new ServiceHeader { Size = (uint)sizeof(WorldWritesTable), Version = 3 };
        native.Capabilities = &Caps; native.WriteStatus = &Status; native.WriteInfo = &Info; native.WriteSubmit = &Submit;
        var info = new ModInfo("m", "Scale mod", "1.0.0", AppContext.BaseDirectory);
        var mod = HostAccess.CreateContext(info, 777, AppContext.BaseDirectory);
        try
        {
            _ = World.GetWaitingTransformScales(); // initialise the facade before supplying its reflected layout
            capture.WorldTable = (nint)(&native);
            WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset(); Capabilities.Reset();
            TransformScale.Rows.Ensure();
            ModsBackend.Current = new LoadedMod(info);
            layoutField.SetValue(null, new TransformScale.Layout(40, "test float3"));
            Capabilities.Report(TransformScale.Capability, CapabilityState.Available);
            WorldCapabilities.Refresh();
            writes = 0; replayed = default; loadedScale = Scale3.Uniform(templateScale);
            Place(2001); // loaded entities have no SpawnTime
            var kept = TransformScaleKeeper.Parse(keptJson);
            Assert.NotNull(kept);
            table.Absorb("kiln:world", JsonNode.Parse("""{"entities":[{"template":"CHEST","pos":[42,0,0],"keys":{"transform-scale":KEPT}}]}"""
                .Replace("CHEST", Chest.ToString()).Replace("KEPT", keptJson))!.AsObject());
            table.StartMatching(); table.Tick(); table.HandOverServiceValues();
            Assert.True(writes == 1, string.Join("\n", capture.Lines));
            Assert.Equal(kept.Scale, replayed);
            Assert.Equal(kept, TransformScaleKeeper.Parse(ServiceEntityData.Store!.Get(new EntityId(2001), "kiln:world", "transform-scale")));
        }
        finally
        {
            mod.Retire(); ModsBackend.Current = priorMods; capture.WorldTable = 0;
            layoutField.SetValue(null, oldLayout);
            WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset(); Capabilities.Reset();
        }
    }

    [Fact]
    public unsafe void Staging_unchanged_loaded_scales_does_not_rescan_the_world()
    {
        var priorMods = ModsBackend.Current;
        var layoutField = typeof(TransformScale).GetField("_layout", BindingFlags.Static | BindingFlags.NonPublic)!;
        var oldLayout = layoutField.GetValue(null);
        var native = new WorldWritesTable();
        native.V1.Header = new ServiceHeader { Size = (uint)sizeof(WorldWritesTable), Version = 3 };
        native.V1.ComponentHash = &CompHash;
        native.V1.Component = &CompBytes;
        native.Capabilities = &Caps; native.WriteStatus = &Status; native.WriteInfo = &Info; native.WriteSubmit = &Submit;
        var info = new ModInfo("m", "Scale mod", "1.0.0", AppContext.BaseDirectory);
        var mod = HostAccess.CreateContext(info, 778, AppContext.BaseDirectory);
        var pinned = GCHandle.Alloc(TransformBuffer, GCHandleType.Pinned);
        try
        {
            _ = World.GetWaitingTransformScales();
            capture.WorldTable = (nint)(&native);
            WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset(); Capabilities.Reset();
            TransformScale.Rows.Ensure();
            ModsBackend.Current = new LoadedMod(info);
            layoutField.SetValue(null, new TransformScale.Layout(40, "test float3"));
            Capabilities.Report(TransformScale.Capability, CapabilityState.Available);
            WorldCapabilities.Refresh();
            LiveScales.Clear();
            TransformScaleKeeper.OnWorldChanged();
            writes = 0; loadedScale = Scale3.One;

            // Reproduce KR-PMSU: 19 loaded props (no SpawnTime) across multiple templates, replayed into Applied.
            var templates = new Guid[19];
            var entitiesJson = new List<string>();
            for (var i = 0; i < 19; i++)
            {
                // 10 share Chest, 9 have distinct templates so even per-template caching would not hide O(N) staging scans.
                var g = i < 10 ? Chest : Guid.Parse($"00000002-0000-0000-0000-{i + 100:000000000000}");
                templates[i] = g;
                TestWorld.Templates[g] = new(3, 9, $"Prop{i}");
                var id = (uint)(3000 + i);
                var x = 100.0 + i * 5.0;
                TestWorld.World[id] = new(new EntityId(id), g, null, new(x, 0, 0), 0, null);
                LiveScales[id] = Scale3.Uniform(2f);
                entitiesJson.Add($"{{\"template\":\"{g}\",\"pos\":[{x},0,0],\"keys\":{{\"transform-scale\":{{\"mod\":\"m\",\"scale\":{{\"x\":2,\"y\":2,\"z\":2}},\"base\":null}}}}}}");
            }
            table.Absorb("kiln:world", JsonNode.Parse("{\"entities\":[" + string.Join(",", entitiesJson) + "]}")!.AsObject());

            TestWorld.FindCalls = 0;
            table.StartMatching();
            table.Tick();
            table.HandOverServiceValues();
            Assert.Equal(19, writes);
            Assert.Equal(19, TransformScaleKeeper.Counts.Applied);
            // MatchLoaded + HandOverServiceValues should not double-scan or rescan repeated templates per record:
            // 10 templates (1 shared + 9 distinct) across matching and replay handover.
            Assert.True(TestWorld.FindCalls <= 20, $"match+replay scanned the world {TestWorld.FindCalls} times for 19 loaded scales");

            // Three stagings per autosave (Request, Snapshot, CapturesDone) with unchanged scales must do zero world scans.
            TestWorld.FindCalls = 0;
            ServiceEntityData.RaiseStaging();
            ServiceEntityData.RaiseStaging();
            ServiceEntityData.RaiseStaging();
            Assert.Equal(0, TestWorld.FindCalls);

            // External scale change on one prop still checks strict identity and updates the kept record;
            // an ambiguous neighbour on another externally changed prop refuses to overwrite its record.
            LiveScales[3000] = Scale3.Uniform(3f);
            LiveScales[3001] = Scale3.Uniform(4f);
            TestWorld.World[9999] = new(new EntityId(9999), Chest, null, new(105.2, 0, 0), 0, null);
            TestWorld.FindCalls = 0;
            ServiceEntityData.RaiseStaging();
            Assert.Equal(Scale3.Uniform(3f), TransformScaleKeeper.Parse(ServiceEntityData.Store!.Get(new EntityId(3000), "kiln:world", "transform-scale"))!.Scale);
            Assert.Contains("two entities", Assert.Single(World.GetWaitingTransformScales()).Reason);
            Assert.True(TestWorld.FindCalls <= 2, $"staging scanned {TestWorld.FindCalls} times for two changed props of the same template");
        }
        finally
        {
            pinned.Free();
            LiveScales.Clear();
            mod.Retire(); ModsBackend.Current = priorMods; capture.WorldTable = 0;
            layoutField.SetValue(null, oldLayout);
            WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset(); Capabilities.Reset();
        }
    }

    public void Dispose(){TransformScaleKeeper.OnWorldChanged();ServiceEntityData.Store=previous;Backend.Current=backend;TestWorld.Reset();}
}
