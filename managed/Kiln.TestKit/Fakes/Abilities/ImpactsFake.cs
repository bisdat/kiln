// SPDX-License-Identifier: MIT
// The kit's fake of kiln.abilities' impact instances (since 0.2.0-dev.32.37, kiln#116: kiln_abilities.h impact_pool ..
// impact_notes): the server world's impact pool, its instances and their fates, mods' tracks, the notes Kiln.Abilities
// drains, the release requests made in the next Pre and the game's DrainEnds in the step after. The rules are the native
// service's (native/services/abilities/impact_watch.h and impact_watch.cpp).
using System.Runtime.InteropServices;

namespace Kiln.TestKit;

/// <summary>Why the test orphans a fake impact instance (<see cref="HarnessImpacts.Orphan"/>): the values of
/// <c>KILN_IMPACT_ORPHAN_*</c> and of Kiln.Abilities' <c>ImpactOrphanReason</c>.</summary>
public enum FakeImpactOrphan
{
    /// <summary>Its impact entity is gone without the game's end callback (the melee leak of kiln#116).</summary>
    EntityGone = 1,
    /// <summary>An entity of its entity's id lives but has no Impact component.</summary>
    ImpactGone = 2,
    /// <summary>Its entity's Impact runs another instance.</summary>
    Replaced = 3,
}

/// <summary>Mirror of kiln_abilities.h's impact instance structs (sizes pinned to the header's by the kit's tests).</summary>
internal static unsafe class ImpactsAbi
{
    [StructLayout(LayoutKind.Sequential)]
    public struct Instance
    {
        public uint Size, ImpactId, ProgramId, Flags, Self, Root, Parent, Target, Fate, Reason, AgeMs, OrphanedMs;
        public byte HasTemplate, Tracked, HasProgram, R0, R1, R2, R3, R4;
        public Guid Program, Template;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Pool
    {
        public uint Size, Tracks;
        public ulong Live, LivePeak, UsedBytes, PeakBytes, CapacityBytes;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Track
    {
        public uint Size, Release;
        public Guid Guid;
        public uint ReleaseAfterMs, Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Note
    {
        public uint Size, Kind;
        public ulong Track, Owner, Step;
        public Instance Instance;
    }

    public const uint NoteOrphaned = 1, NoteReleased = 2;
    public const uint FateOwned = 0, FateEnding = 1, FateOrphaned = 2;
    public const uint Released = 0, ReleaseEnding = 1, ReleaseOwned = 2, ReleaseEntityAlive = 3;
    public const uint ReleasableBits = 1u << 1;  // a release rule names entity-gone orphans only
    public const byte Initialized = 0x01, ShutdownScheduled = 0x80;
    public const int MaxTracks = 64, MaxNotes = 1024, MaxAsks = 1024;
}

/// <summary>The fake impact instances of one harness (held by its <see cref="AbilitiesModel"/>).</summary>
internal sealed unsafe class ImpactsModel
{
    private sealed class Inst
    {
        public uint Id, Program, Self, Root, Parent, Target;
        public byte Flags = ImpactsAbi.Initialized;
        public Guid ProgramGuid, Template;
        public FakeImpactOrphan? Orphan;
        public long MadeMs, OrphanMs = -1;
        public bool Released;
    }

    private sealed class Track
    {
        public ulong Handle, Owner;
        public Guid Guid;
        public uint Program, Release, AfterMs;
    }

    private readonly object _lock = new();
    private readonly List<Inst> _live = [];
    private readonly List<Track> _tracks = [];
    private readonly Queue<ImpactsAbi.Note> _notes = new();
    private readonly List<(uint Id, uint Program, uint Self, ulong Owner)> _asks = [];
    private readonly List<uint> _ended = [];
    private uint _nextSlot = 1, _nextEntity = 0x10000;
    private ulong _nextTrack = 1, _step;
    private long _nowMs, _livePeak, _peakBytes;
    public bool Available = true;
    public long CapacityBytes = 16L << 20, BytesPerInstance = 4096;
    public long? UsedOverride;

    private static bool OnTick => FakeTables.OnTickThread;

    // ---- the test's side ----

    public uint Add(Guid program, Guid template, uint self, uint root, uint parent, uint target)
    {
        lock (_lock)
        {
            var slot = _nextSlot++;
            var i = new Inst
            {
                Id = (1u << 24) | slot, Program = Fnv(program), ProgramGuid = program, Template = template,
                Self = self != 0 ? self : _nextEntity++, Root = root, Parent = parent, Target = target, MadeMs = _nowMs,
            };
            _live.Add(i);
            _livePeak = Math.Max(_livePeak, _live.Count);
            _peakBytes = Math.Max(_peakBytes, Used());
            return i.Id;
        }
    }

    public void Orphan(uint id, FakeImpactOrphan why)
    {
        lock (_lock) (Find(id) ?? throw new ArgumentException($"no live fake impact {id}", nameof(id))).Orphan = why;
    }

    public void End(uint id)
    {
        lock (_lock)
        {
            var i = Find(id) ?? throw new ArgumentException($"no live fake impact {id}", nameof(id));
            if (i.Orphan is not null) throw new InvalidOperationException($"fake impact {id} is orphaned: the game never ends it");
            _live.Remove(i);
        }
    }

    public int Live
    {
        get { lock (_lock) return _live.Count; }
    }

    public bool IsLive(uint id)
    {
        lock (_lock) return Find(id) is not null;
    }

    public IReadOnlyList<uint> Ended
    {
        get { lock (_lock) return _ended.ToList(); }
    }

    public int Tracks
    {
        get { lock (_lock) return _tracks.Count; }
    }

    // ---- the harness's steps: the game's step between two Pres, then kiln.abilities' Pre around its listener ----

    /// <summary>The game's step since the last Pre: DrainEnds frees every instance on the end list.</summary>
    public void BeforeListener(ulong step, long nowMs)
    {
        lock (_lock)
        {
            _step = step;
            _nowMs = nowMs;
            _live.RemoveAll(i => (i.Flags & ImpactsAbi.ShutdownScheduled) != 0);
        }
    }

    /// <summary>The impact watch's part of the server world's Pre (after the listener): release requests, then the tracked
    /// instances (the native looks every 250 ms; the fake at every step).</summary>
    public void AfterListener()
    {
        lock (_lock)
        {
            if (!Available) return;
            foreach (var (id, program, self, owner) in _asks)
            {
                var i = Find(id);
                if (i is null || i.Program != program || i.Self != self || Verdict(i) != ImpactsAbi.Released) continue;
                ScheduleEnd(i);
                PushNote(ImpactsAbi.NoteReleased, 0, owner, i);
            }
            _asks.Clear();
            foreach (var i in _live.ToList())
            {
                if (!Covered(i) || i.Orphan is null || (i.Flags & ImpactsAbi.ShutdownScheduled) != 0) continue;
                if (i.OrphanMs < 0)
                {
                    i.OrphanMs = _nowMs;
                    PushNote(ImpactsAbi.NoteOrphaned, 0, 0, i);
                }
                if (i.Released || Verdict(i) != ImpactsAbi.Released) continue;
                var rule = _tracks.Where(t => (t.Release & ImpactsAbi.ReleasableBits) != 0 && Covers(t, i)).OrderBy(t => t.AfterMs).FirstOrDefault();
                if (rule is null || _nowMs - i.OrphanMs < rule.AfterMs) continue;
                i.Released = true;
                ScheduleEnd(i);
                PushNote(ImpactsAbi.NoteReleased, rule.Handle, rule.Owner, i);
            }
        }
    }

    public void End() => Reset();

    public void Reset()
    {
        lock (_lock)
        {
            _live.Clear();
            _tracks.Clear();
            _notes.Clear();
            _asks.Clear();
            _ended.Clear();
            _livePeak = _peakBytes = 0;
        }
    }

    public void DropOwner(ulong owner)
    {
        lock (_lock) _tracks.RemoveAll(t => t.Owner == owner);
    }

    // ---- the table ----

    public int Pool(ImpactsAbi.Pool* o)
    {
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock)
        {
            if (!Available) return FakeTables.Unavailable;
            var size = o->Size;
            *o = default;
            o->Size = size;
            o->Tracks = (uint)_tracks.Count;
            o->Live = (ulong)_live.Count;
            o->LivePeak = (ulong)_livePeak;
            o->UsedBytes = (ulong)Used();
            o->PeakBytes = (ulong)Math.Max(_peakBytes, Used());
            o->CapacityBytes = (ulong)CapacityBytes;
            return FakeTables.Ok;
        }
    }

    public int List(uint program, ImpactsAbi.Instance* o, uint cap, uint* count)
    {
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock)
        {
            if (!Available) return FakeTables.Unavailable;
            uint n = 0;
            foreach (var i in _live)
            {
                if (program != 0 && i.Program != program) continue;
                if (n < cap) Fill(i, &o[n]);
                n++;
            }
            *count = n;
            return FakeTables.Ok;
        }
    }

    public int Get(uint id, ImpactsAbi.Instance* o)
    {
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock)
        {
            if (!Available) return FakeTables.Unavailable;
            if (Find(id) is not { } i) return FakeTables.NotFound;
            Fill(i, o);
            return FakeTables.Ok;
        }
    }

    public int Release(ulong owner, uint id, uint* result)
    {
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock)
        {
            if (!Available) return FakeTables.Unavailable;
            if (Find(id) is not { } i) return FakeTables.NotFound;
            *result = Verdict(i);
            if (*result != ImpactsAbi.Released) return FakeTables.Ok;
            if (_asks.Any(a => a.Id == id)) return FakeTables.Ok;
            if (_asks.Count >= ImpactsAbi.MaxAsks) return FakeTables.BufferTooSmall;
            _asks.Add((id, i.Program, i.Self, owner));
            return FakeTables.Ok;
        }
    }

    public int AddTrack(ulong owner, ImpactsAbi.Track* t, ulong* handle)
    {
        if (t->Size < (uint)sizeof(ImpactsAbi.Track) || t->Guid == Guid.Empty || (t->Release & ~ImpactsAbi.ReleasableBits) != 0 || t->Reserved != 0)
            return FakeTables.InvalidArgument;
        *handle = 0;
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock)
        {
            if (_tracks.Count >= ImpactsAbi.MaxTracks) return FakeTables.BufferTooSmall;
            var k = new Track { Handle = _nextTrack++, Owner = owner, Guid = t->Guid, Program = Fnv(t->Guid), Release = t->Release, AfterMs = t->ReleaseAfterMs };
            _tracks.Add(k);
            *handle = k.Handle;
            return FakeTables.Ok;
        }
    }

    public int Untrack(ulong handle)
    {
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock) return _tracks.RemoveAll(t => t.Handle == handle) > 0 ? FakeTables.Ok : FakeTables.NotFound;
    }

    public int Notes(ImpactsAbi.Note* o, uint cap, uint* count)
    {
        *count = 0;
        if (!OnTick) return FakeTables.WrongThread;
        lock (_lock)
        {
            uint n = 0;
            while (n < cap && _notes.TryDequeue(out var note))
            {
                note.Size = o[n].Size;
                o[n++] = note;
            }
            *count = n;
            return FakeTables.Ok;
        }
    }

    // ---- the rules (impact_watch.h) ----

    private Inst? Find(uint id) => _live.FirstOrDefault(i => i.Id == id);

    private long Used() => UsedOverride ?? _live.Count * BytesPerInstance;

    // only an orphan whose entity is gone (every fake instance is Initialized)
    private static uint Verdict(Inst i) =>
        (i.Flags & ImpactsAbi.ShutdownScheduled) != 0 ? ImpactsAbi.ReleaseEnding
        : i.Orphan is null ? ImpactsAbi.ReleaseOwned
        : i.Orphan != FakeImpactOrphan.EntityGone ? ImpactsAbi.ReleaseEntityAlive
        : ImpactsAbi.Released;

    private void ScheduleEnd(Inst i)
    {
        i.Flags |= ImpactsAbi.ShutdownScheduled;
        _ended.Add(i.Id);
    }

    private static bool Covers(Track t, Inst i) => t.Program == i.Program || t.Guid == i.Template;

    private bool Covered(Inst i) => _tracks.Any(t => Covers(t, i));

    private void PushNote(uint kind, ulong track, ulong owner, Inst i)
    {
        var n = new ImpactsAbi.Note { Size = (uint)sizeof(ImpactsAbi.Note), Kind = kind, Track = track, Owner = owner, Step = _step };
        Fill(i, &n.Instance);
        if (_notes.Count >= ImpactsAbi.MaxNotes) _notes.Dequeue();
        _notes.Enqueue(n);
    }

    private void Fill(Inst i, ImpactsAbi.Instance* o)
    {
        *o = new ImpactsAbi.Instance
        {
            Size = (uint)sizeof(ImpactsAbi.Instance), ImpactId = i.Id, ProgramId = i.Program, Flags = i.Flags, Self = i.Self,
            Root = i.Root, Parent = i.Parent, Target = i.Target,
            Fate = (i.Flags & ImpactsAbi.ShutdownScheduled) != 0 ? ImpactsAbi.FateEnding : i.Orphan is null ? ImpactsAbi.FateOwned : ImpactsAbi.FateOrphaned,
            Reason = (i.Flags & ImpactsAbi.ShutdownScheduled) == 0 && i.Orphan is { } r ? (uint)r : 0,
            AgeMs = (uint)Math.Max(0, _nowMs - i.MadeMs),
            OrphanedMs = i.OrphanMs >= 0 && i.Orphan is not null ? (uint)(_nowMs - i.OrphanMs) : uint.MaxValue,
            HasTemplate = (byte)(i.Template != Guid.Empty ? 1 : 0), Tracked = (byte)(Covered(i) ? 1 : 0), HasProgram = 1,
            Program = i.ProgramGuid, Template = i.Template,
        };
    }

    private static uint Fnv(Guid g) => AbilitiesAbi.Fnv(g.ToByteArray());
}

public sealed partial class KilnHarness
{
    private HarnessImpacts? _impacts;

    /// <summary>The kit's fake impact instances of this harness's server world (Kiln.Abilities' <c>Abilities.Impacts</c>).
    /// Since 0.2.0-dev.32.37.</summary>
    public HarnessImpacts Impacts => _impacts ??= new HarnessImpacts(this);
}

/// <summary>
/// The fake impact instances of a harness (<see cref="KilnHarness.Impacts"/>): the test makes instances, orphans them or
/// lets the game end them, and Kiln.Abilities' <c>Abilities.Impacts</c> reads, tracks and releases them as on a server.
/// Since 0.2.0-dev.32.37 (kiln#116).
/// </summary>
/// <remarks>
/// <para><b>Modelled</b> (native/services/abilities/impact_watch.cpp): the pool's live count and bytes
/// (<see cref="BytesPerInstance"/> each, or <see cref="UsedBytes"/>), fates (owned, ending, orphaned and why), tracks by a
/// program's or a template's GUID (64 at most, every owner's; a mod's go when it unloads), the first sight of a tracked
/// orphan as a note, a track's release rule after its wait (in the harness's virtual time; entity-gone orphans only), a
/// release request (refused for an instance whose entity or an entity of its id lives) checked
/// when asked and made in kiln.abilities' next Pre after the listener (the same id, program and entity), and the game's
/// DrainEnds in the step after (the instance leaves the pool; <see cref="Ended"/> lists Kiln's calls).</para>
/// <para><b>Not modelled</b>: the 250 ms between the native's looks (the fake looks every step), the 10 s pool walk (a
/// track covers instances made before it at once), templates unknown because an entity went before Kiln looked (every
/// fake instance has the template it was made with), and the instances' programs.</para>
/// </remarks>
public sealed class HarnessImpacts
{
    private readonly KilnHarness _harness;

    internal HarnessImpacts(KilnHarness harness) => _harness = harness;

    private ImpactsModel Model => AbilitiesFake.ModelOf(_harness).Impacts;

    /// <summary>A new live instance of <paramref name="program"/>, owned by its impact entity (a fresh fake entity id
    /// unless <paramref name="self"/>). Returns its impact id.</summary>
    public uint Add(Guid program, Guid template = default, uint self = 0, uint root = 0, uint parent = 0, uint target = 0) =>
        Model.Add(program, template, self, root, parent, target);

    /// <summary>The instance's entity goes without the game's end callback (or the entity runs another instance): the
    /// game will never end it.</summary>
    public void Orphan(uint impactId, FakeImpactOrphan why = FakeImpactOrphan.EntityGone) => Model.Orphan(impactId, why);

    /// <summary>The game ends an owned instance the normal way (its entity went): it leaves the pool.</summary>
    public void End(uint impactId) => Model.End(impactId);

    /// <summary>Whether the instance is live.</summary>
    public bool IsLive(uint impactId) => Model.IsLive(impactId);

    /// <summary>Live instances.</summary>
    public int Live => Model.Live;

    /// <summary>Tracks live now (every mod's).</summary>
    public int Tracks => Model.Tracks;

    /// <summary>The instances Kiln put on the game's end list (impact/ScheduleEnd), in order.</summary>
    public IReadOnlyList<uint> Ended => Model.Ended;

    /// <summary>False: no server world's pool to read (a joined client, no world): the members answer unavailable.
    /// Default true.</summary>
    public bool Available
    {
        get => Model.Available;
        set => Model.Available = value;
    }

    /// <summary>The impact allocator's size (default 16 MiB).</summary>
    public long CapacityBytes
    {
        get => Model.CapacityBytes;
        set => Model.CapacityBytes = value;
    }

    /// <summary>Bytes each live instance takes (default 4096).</summary>
    public long BytesPerInstance
    {
        get => Model.BytesPerInstance;
        set => Model.BytesPerInstance = value;
    }

    /// <summary>Bytes in use, set by the test; null (the default): <see cref="Live"/> × <see cref="BytesPerInstance"/>.</summary>
    public long? UsedBytes
    {
        get => Model.UsedOverride;
        set => Model.UsedOverride = value;
    }
}
