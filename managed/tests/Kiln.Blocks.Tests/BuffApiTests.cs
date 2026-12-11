// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Blocks.Tests;

/// <summary>The buff API of 0.2.0-dev.32.37 over a fake game: <see cref="BuffId"/> (one handle for a uint id, a GUID and
/// the registry's text), <see cref="BuffSlots"/> and the cleanse by slot (<see cref="Abilities.RemoveBuffs"/>), the buff
/// watch behind <see cref="BuffGainedEvent"/> and <see cref="BuffEndedEvent"/>, and immunities (the applyBuff refusal and
/// the take-off of a buff that came anyway). What the game's applyBuff and removeBuff do natively is the labs'.</summary>
public sealed class BuffApiTests
{
    private const uint Hemotoxin = 0x5ac4f364, ShroudFatigue = 0x51098401, Poisoned = 0xc1c49a48, Rested = 0xcdbe9c80;
    private static readonly EntityId P1 = new(3), P2 = new(4), Wolf = new(5000);
    private const long Sec = 1_000_000_000;

    // ------------------------------------------------------------------------------------------------ BuffId ----

    [Fact]
    public void BuffId_hashes_a_guid_as_the_game_and_Abilities_IdOf_do()
    {
        var heal = new Guid("be0e7626-e95f-4a14-844a-2af52501698e");  // the potion's heal over time (abilities.md)
        Assert.Equal(0x339519bdu, BuffId.Of(heal).Value);
        Assert.Equal(Abilities.IdOf(heal), BuffId.Of(heal).Value);
        Assert.Equal(BuffId.Of(heal), BuffId.FromGuidBytes(heal.ToByteArray()));
        BuffId implicitFromGuid = heal;
        Assert.Equal(0x339519bdu, implicitFromGuid.Value);
        Assert.True(BuffId.Of(Guid.Empty).IsNone);
        Assert.True(BuffId.FromGuidBytes(new byte[16]).IsNone);
        Assert.Throws<ArgumentException>(() => BuffId.FromGuidBytes(new byte[4]));
        // the 16 bytes Kiln passes for an id (RemoveBuff/ApplyBuffById by id) hash back to it
        Assert.Equal(Hemotoxin, BuffId.Of(Abilities.BuffRefOf(Hemotoxin)).Value);
    }

    [Theory]
    [InlineData("0x5ac4f364")]
    [InlineData("0X5AC4F364")]
    [InlineData("5ac4f364")]
    [InlineData("buff_5ac4f364")]
    [InlineData("game:buff_5ac4f364")]
    [InlineData(" Game:Buff_5AC4F364 ")]
    public void BuffId_parses_every_text_form_of_a_buff(string text)
    {
        Assert.Equal(Hemotoxin, BuffId.Parse(text).Value);
        Assert.True(BuffId.TryParse(text, out var id));
        Assert.Equal(new BuffId(Hemotoxin), id);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("0x0")]
    [InlineData("0x")]
    [InlineData("game:buff_")]
    [InlineData("0x123456789")]
    [InlineData("hemotoxin")]
    [InlineData("00000000-0000-0000-0000-000000000000")]
    public void BuffId_refuses_text_that_names_no_buff(string? text)
    {
        Assert.False(BuffId.TryParse(text, out var id));
        Assert.True(id.IsNone);
        if (text is not null) Assert.Throws<FormatException>(() => BuffId.Parse(text));
    }

    [Fact]
    public void BuffId_parses_a_guid_text_to_its_hash()
    {
        Assert.Equal(0x339519bdu, BuffId.Parse("be0e7626-e95f-4a14-844a-2af52501698e").Value);
    }

    [Fact]
    public void BuffId_converts_both_ways_with_uint_and_compares_with_one()
    {
        BuffId b = Hemotoxin;               // uint -> BuffId
        uint back = b;                      // BuffId -> uint: every uint buff API takes a BuffId
        Assert.Equal(Hemotoxin, back);
        Assert.True(b == Hemotoxin);
        Assert.True(Hemotoxin == b);
        Assert.False(b != Hemotoxin);
        Assert.True(b != ShroudFatigue);
        Assert.True(b == new BuffId(Hemotoxin));
        Assert.Equal("0x5ac4f364", b.ToString());
        Assert.Equal("0x0000000a", new BuffId(10).ToString());
        Assert.True(BuffId.None.IsNone);
        Assert.True(default(BuffId) == BuffId.None);
    }

    [Fact]
    public void BuffId_display_name_is_never_empty()
    {
        BuffId b = 0x0badf00d;  // no game text for it here: the name made from its id
        Assert.False(string.IsNullOrEmpty(b.DisplayName));
        Assert.Contains("0badf00d", b.DisplayName, StringComparison.OrdinalIgnoreCase);
        Assert.False(string.IsNullOrEmpty(b.DisplayNameIn("de-de")));
        Assert.Equal("No buff", BuffId.None.DisplayName);
        Assert.Equal(DisplayNameSource.Derived, BuffId.None.DisplayNameSource);
        Assert.Equal(new EntityBuff(Hemotoxin, "Debuff").DisplayName, new BuffId(Hemotoxin).DisplayName);
    }

    // Shapes a mod writes (compiled, never run: these need a server world). A uint id, a GameBuffs.Ids constant, a
    // BuffId and a GUID reach every buff API with no cast; nothing here may turn ambiguous.
    private static async Task Shapes(EntityId e, Guid guid, BuffId id, uint raw)
    {
        await Abilities.RemoveBuff(e, id);            // the shipped uint overload, through BuffId -> uint
        await Abilities.RemoveBuff(e, raw);
        await Abilities.RemoveBuff(e, guid);
        await Abilities.ApplyBuffById(e, id);
        await Abilities.ApplyBuffById(e, BuffId.Of(guid));
        await Abilities.RenewBuff(e, id, TimeSpan.FromMinutes(1));
        using var a = Abilities.GrantImmunity(e, raw);
        using var b = Abilities.GrantImmunity(e, guid);
        using var c = Abilities.GrantImmunityForAll(Hemotoxin);
        _ = Abilities.IsImmune(e, guid);
        _ = new EntityBuff(raw, "Debuff").Is(id);
        _ = new PlayerBuff(raw, "Debuff").Is(id);
        _ = id == raw || raw == id || id == guid;
        _ = await Abilities.RemoveBuffs(e, BuffSlots.Debuff | BuffSlots.TerrainDebuff);
    }

    [Fact]
    public void The_shapes_mods_write_compile()
    {
        Assert.NotNull((Func<EntityId, Guid, BuffId, uint, Task>)Shapes);
    }

    // ----------------------------------------------------------------------------------------------- slots ------

    [Fact]
    public void Slots_name_the_games_slot_names_and_numbers()
    {
        Assert.True(new EntityBuff(Hemotoxin, "Debuff").IsIn(BuffSlots.Debuff));
        Assert.True(new EntityBuff(Hemotoxin, "Debuff").IsIn(BuffSlots.Debuff | BuffSlots.Food));
        Assert.False(new EntityBuff(Hemotoxin, "Debuff").IsIn(BuffSlots.Buff | BuffSlots.TerrainDebuff));
        Assert.True(new PlayerBuff(Rested, "Rested").IsIn(BuffSlots.All));
        Assert.False(new PlayerBuff(Rested, "Rested").IsIn(BuffSlots.None));
        Assert.False(new EntityBuff(1, "").IsIn(BuffSlots.All));
        Assert.Equal(new BuffId(Hemotoxin), new EntityBuff(Hemotoxin, "Debuff").Buff);
        Assert.Equal(new BuffId(Rested), new PlayerBuff(Rested, "Rested").Buff);
        string[] names = ["Food", "Buff", "Debuff", "Rested", "TerrainDebuff"];
        for (var i = 0u; i < 5; i++) Assert.Equal(BuffSlotNames.Of(names[i]), BuffSlotNames.Of(i));
        Assert.Equal(BuffSlots.None, BuffSlotNames.Of(5u));
    }

    [Fact]
    public async Task A_cleanse_by_slot_removes_each_buff_of_those_slots_once()
    {
        EntityBuff[] buffs =
        [
            new(0x11, "Food"), new(Rested, "Rested"), new(Poisoned, "Debuff"), new(Hemotoxin, "Debuff"),
            new(0x22, "TerrainDebuff"), new(Poisoned, "Debuff"), new(0x33, "Buff"),
        ];
        var asked = new List<uint>();
        Task<BuffRemoveResult> Remove(EntityId t, uint id)
        {
            asked.Add(id);
            return Task.FromResult(new BuffRemoveResult(t, id, id != Hemotoxin, id != Hemotoxin ? null : "refused"));
        }

        var r = await Abilities.RemoveAll(P1, buffs, BuffSlots.Debuff | BuffSlots.TerrainDebuff, Remove);
        Assert.Equal([Poisoned, Hemotoxin, 0x22u], asked);
        Assert.Equal([Poisoned, Hemotoxin, 0x22u], r.Select(x => x.Buff));
        Assert.Equal([true, false, true], r.Select(x => x.Ok));

        asked.Clear();
        Assert.Empty(await Abilities.RemoveAll(P1, buffs, BuffSlots.None, Remove));
        Assert.Empty(await Abilities.RemoveAll(P1, [], BuffSlots.All, Remove));
        Assert.Empty(asked);
    }

    // ----------------------------------------------------------------------------------------------- watch ------

    private sealed class Game : IBuffWatchGame
    {
        public bool Running { get; set; } = true;
        public long Session { get; set; } = 1;
        public ulong RosterVersion { get; set; } = 1;
        public readonly List<EntityId> Players = [P1, P2];
        public readonly Dictionary<EntityId, List<BuffSlotRead>> Slots = new() { [P1] = [], [P2] = [] };
        public readonly HashSet<EntityId> Unreadable = [];
        public long Now = 1000 * Sec;
        public bool WantGained { get; set; } = true;
        public bool WantEnded { get; set; } = true;
        public readonly List<KilnEvent> Posted = [];
        public readonly List<(EntityId, uint)> Removed = [];
        public readonly List<string> Warnings = [];
        public int Reads;

        public void Roster(List<EntityId> into)
        {
            into.Clear();
            foreach (var p in Players) into.Add(p);
        }

        public int Read(EntityId entity, Span<BuffSlotRead> into)
        {
            Reads++;
            if (Unreadable.Contains(entity)) return -2;
            if (!Slots.TryGetValue(entity, out var list)) return -1;
            for (var i = 0; i < list.Count; i++) into[i] = list[i];
            return list.Count;
        }

        public long NowNs(EntityId entity) => Now;
        public Action<KilnEvent>? OnPost;

        public void Post(KilnEvent e)
        {
            Posted.Add(e);
            OnPost?.Invoke(e);
        }
        public void Remove(EntityId target, uint buff) => Removed.Add((target, buff));
        public void Warn(string text) => Warnings.Add(text);

        public void Give(EntityId e, uint id, BuffSlots slot, long endNs, uint buffEntity = 900)
        {
            if (!Slots.TryGetValue(e, out var list)) Slots[e] = list = [];
            list.Add(new BuffSlotRead { Id = id, Entity = buffEntity, Slot = slot, EndNs = endNs, Level = 1 });
        }

        public void Take(EntityId e, uint id) => Slots[e].RemoveAll(b => b.Id == id);
    }

    private sealed class Natives : IImmunityNatives
    {
        public string? Refuse;
        public int Attaches, Detaches;
        public NativeWrapHandler? Handler;
        public readonly List<string> Logs = [];

        public IDisposable? Attach(NativeWrapHandler handler, out string? why)
        {
            Attaches++;
            why = Refuse;
            if (Refuse is not null) return null;
            Handler = handler;
            return new Detach(this);
        }

        public void Log(string text) => Logs.Add(text);

        private sealed class Detach(Natives n) : IDisposable
        {
            public void Dispose() => n.Detaches++;
        }
    }

    private static (Game G, BuffWatch W, BuffImmunities I, Natives N) Setup()
    {
        var g = new Game();
        var n = new Natives();
        var i = new BuffImmunities(n);
        return (g, new BuffWatch(g, i), i, n);
    }

    private static T Only<T>(Game g) where T : KilnEvent => Assert.IsType<T>(Assert.Single(g.Posted));

    [Fact]
    public void Buffs_there_at_the_first_look_are_no_gain_and_a_new_one_is()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, Rested, BuffSlots.Rested, g.Now + 600 * Sec);  // the player's saved buff at the join
        w.Step();
        Assert.Empty(g.Posted);

        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec, buffEntity: 2558);
        w.Step();
        var e = Only<BuffGainedEvent>(g);
        Assert.Equal(P1, e.Target);
        Assert.Equal(Poisoned, e.Buff.Value);
        Assert.Equal(BuffSlots.Debuff, e.Slot);
        Assert.Equal(TimeSpan.FromSeconds(6), e.Remaining);
        Assert.Equal(1, e.Level);
        Assert.Equal(new EntityId(2558), e.BuffEntity);
        Assert.False(string.IsNullOrEmpty(e.ToString()));
    }

    [Fact]
    public void A_buff_gone_at_its_end_expired_and_one_gone_early_was_removed()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        g.Give(P2, Hemotoxin, BuffSlots.Debuff, g.Now + 356_400 * Sec);
        w.Step();
        g.Now += 6 * Sec;
        g.Take(P1, Poisoned);   // ran out
        g.Take(P2, Hemotoxin);  // the antidote, 99 hours early
        w.Step();
        var ends = g.Posted.Cast<BuffEndedEvent>().ToDictionary(e => e.Target);
        Assert.Equal(2, ends.Count);
        Assert.Equal((Poisoned, BuffEndReason.Expired, BuffSlots.Debuff), (ends[P1].Buff.Value, ends[P1].Reason, ends[P1].Slot));
        Assert.Equal((Hemotoxin, BuffEndReason.Removed), (ends[P2].Buff.Value, ends[P2].Reason));
        Assert.Null(ends[P2].Mod);
    }

    [Fact]
    public void A_buff_gone_within_the_slack_of_its_end_expired()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        w.Step();
        g.Now += 6 * Sec - BuffWatch.ExpirySlackNs / 2;
        g.Take(P1, Poisoned);
        w.Step();
        Assert.Equal(BuffEndReason.Expired, Only<BuffEndedEvent>(g).Reason);
    }

    [Fact]
    public void A_removal_by_a_mod_names_the_mod()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, ShroudFatigue, BuffSlots.Debuff, g.Now + 900 * Sec);
        w.Step();
        w.NoteRemoved(P1, ShroudFatigue, "living-legends");  // Kiln's RemoveBuff: the game answered removed
        w.Step();                                             // the slot still holds it a step after the answer
        Assert.Empty(g.Posted);
        g.Take(P1, ShroudFatigue);
        w.Step();
        var e = Only<BuffEndedEvent>(g);
        Assert.Equal((BuffEndReason.Removed, "living-legends"), (e.Reason, e.Mod));
    }

    [Fact]
    public void An_entity_that_leaves_ends_its_buffs_and_is_no_longer_watched()
    {
        var (g, w, _, _) = Setup();
        g.Give(P2, Rested, BuffSlots.Rested, g.Now + 600 * Sec);
        g.Give(P2, Hemotoxin, BuffSlots.Debuff, g.Now + 9000 * Sec);
        w.Step();
        g.Slots.Remove(P2);
        g.Players.Remove(P2);
        w.Step();
        Assert.Equal(2, g.Posted.Count);
        Assert.All(g.Posted.Cast<BuffEndedEvent>(), e => Assert.Equal((P2, BuffEndReason.TargetGone), (e.Target, e.Reason)));
        Assert.False(w.IsWatching(P2));
    }

    [Fact]
    public void A_player_who_leaves_the_roster_first_ends_its_buffs_too()
    {
        var (g, w, _, _) = Setup();
        g.Give(P2, Hemotoxin, BuffSlots.Debuff, g.Now + 9000 * Sec);
        w.Step();
        g.Players.Remove(P2);  // the leave event: the roster changes, the entity may linger for a step
        g.RosterVersion++;
        w.Step();
        var e = Only<BuffEndedEvent>(g);
        Assert.Equal((P2, Hemotoxin, BuffEndReason.TargetGone), (e.Target, e.Buff.Value, e.Reason));
        Assert.False(w.IsWatching(P2));
        g.WantEnded = false;  // nobody listens any more: players dropped from the watch end nothing
        g.Players.Add(P2);
        g.RosterVersion++;
        w.Step();
        g.WantGained = false;
        w.Step();
        Assert.Single(g.Posted);
    }

    [Fact]
    public void A_renewal_or_replacement_of_a_buff_kept_is_no_event_and_an_unreadable_step_changes_nothing()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec, buffEntity: 10);
        w.Step();
        g.Slots[P1][0] = new BuffSlotRead { Id = Poisoned, Entity = 11, Slot = BuffSlots.Debuff, EndNs = g.Now + 12 * Sec, Level = 2 };
        w.Step();
        g.Unreadable.Add(P1);
        g.Take(P1, Poisoned);
        w.Step();
        Assert.Empty(g.Posted);
        g.Unreadable.Clear();
        w.Step();  // read again: gone now, early (its end moved to +12 s by the renewal)
        Assert.Equal(BuffEndReason.Removed, Only<BuffEndedEvent>(g).Reason);
    }

    [Fact]
    public void Nothing_is_read_or_posted_while_nobody_listens()
    {
        var (g, w, _, _) = Setup();
        g.WantGained = g.WantEnded = false;
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        for (var i = 0; i < 10; i++) w.Step();
        Assert.Equal(0, g.Reads);
        Assert.Equal(0, w.WatchedCount);
        g.WantEnded = true;  // ended only: a buff gained meanwhile is read as there, not posted
        w.Step();
        g.Give(P1, Hemotoxin, BuffSlots.Debuff, g.Now + 60 * Sec);
        w.Step();
        Assert.Empty(g.Posted);
        g.Take(P1, Hemotoxin);
        w.Step();
        Assert.IsType<BuffEndedEvent>(Assert.Single(g.Posted));
    }

    [Fact]
    public void A_step_where_nothing_changed_allocates_nothing()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, Rested, BuffSlots.Rested, g.Now + 600 * Sec);
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        g.Give(P2, Hemotoxin, BuffSlots.Debuff, g.Now + 9000 * Sec);
        for (var i = 0; i < 300; i++) w.Step();  // warm: the roster's list, the dictionaries
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var i = 0; i < 1000; i++) w.Step();
        var allocated = GC.GetAllocatedBytesForCurrentThread() - before;
        Assert.Empty(g.Posted);
        Assert.Equal(0, allocated);
    }

    [Fact]
    public void A_new_world_starts_over_and_a_stopped_one_is_not_read()
    {
        var (g, w, _, _) = Setup();
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        w.Step();
        g.Running = false;
        var reads = g.Reads;
        w.Step();
        Assert.Equal(reads, g.Reads);
        Assert.Equal(0, w.WatchedCount);
        g.Running = true;
        g.Session = 2;
        g.Give(P1, Hemotoxin, BuffSlots.Debuff, g.Now + 60 * Sec);  // the next world's player, with its saved buffs
        w.Step();
        Assert.Empty(g.Posted);
    }

    [Fact]
    public void A_watched_creature_is_read_only_while_a_mod_asks()
    {
        var (g, w, _, _) = Setup();
        g.Give(Wolf, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        w.Step();
        Assert.False(w.IsWatching(Wolf));
        w.Ask(Wolf, true);
        w.Step();
        g.Give(Wolf, ShroudFatigue, BuffSlots.Debuff, g.Now + 900 * Sec);
        w.Step();
        Assert.Equal(Wolf, Only<BuffGainedEvent>(g).Target);
        w.Unask(Wolf, onTickThread: false);  // a handle disposed off the tick thread: let go at the next step
        Assert.True(w.IsWatching(Wolf));
        w.Step();
        Assert.False(w.IsWatching(Wolf));
    }

    [Fact]
    public void A_handler_that_asks_for_another_entity_changes_the_watched_set_at_the_next_step()
    {
        var (g, w, _, _) = Setup();
        w.Step();
        g.Slots[Wolf] = [];
        g.OnPost = _ => w.Ask(Wolf, true);  // events are delivered inside the step
        g.Give(P1, Poisoned, BuffSlots.Debuff, g.Now + 6 * Sec);
        w.Step();
        Assert.False(w.IsWatching(Wolf));
        g.OnPost = null;
        w.Step();
        Assert.True(w.IsWatching(Wolf));
    }

    // -------------------------------------------------------------------------------------------- immunities ----

    [Fact]
    public void An_immunity_refuses_the_games_applyBuff_for_its_target_only()
    {
        var (_, _, im, n) = Setup();
        var hemo = Abilities.BuffRefOf(Hemotoxin).ToByteArray();
        var immunity = im.Grant(P1, Hemotoxin, null);
        Assert.Equal(1, n.Attaches);
        Assert.True(immunity.BlocksApplication);
        Assert.True(BuffImmunities.Refuses(im.Table, hemo, P1.Value));
        Assert.False(BuffImmunities.Refuses(im.Table, hemo, P2.Value));
        Assert.False(BuffImmunities.Refuses(im.Table, Abilities.BuffRefOf(Poisoned).ToByteArray(), P1.Value));
        Assert.False(BuffImmunities.Refuses(im.Table, hemo.AsSpan(0, 4), P1.Value));
        Assert.False(BuffImmunities.Refuses(im.Table, hemo, 0));  // no target: the game's own answer stands
        Assert.True(im.IsImmune(P1.Value, Hemotoxin));

        immunity.Dispose();
        Assert.False(immunity.Active);
        Assert.Equal(BuffImmunityEnd.Disposed, immunity.EndedBy);
        Assert.False(immunity.BlocksApplication);
        Assert.False(BuffImmunities.Refuses(im.Table, hemo, P1.Value));
        im.Sync();
        Assert.Equal(1, n.Detaches);
    }

    [Fact]
    public void An_immunity_for_all_refuses_every_target_and_outlives_a_world()
    {
        var (g, w, im, _) = Setup();
        var all = im.Grant(EntityId.None, ShroudFatigue, null);
        var mine = im.Grant(P1, Hemotoxin, null);
        Assert.True(all.ForEveryEntity);
        Assert.True(BuffImmunities.Refuses(im.Table, Abilities.BuffRefOf(ShroudFatigue).ToByteArray(), Wolf.Value));
        w.Step();
        g.Session = 2;
        w.Step();
        Assert.True(all.Active);
        Assert.Equal(BuffImmunityEnd.WorldEnded, mine.EndedBy);
        Assert.False(im.IsImmune(P1.Value, Hemotoxin));
        Assert.True(im.IsImmune(P1.Value, ShroudFatigue));
    }

    [Fact]
    public void A_buff_an_immune_entity_gets_anyway_or_had_is_taken_off_once_per_retry()
    {
        var (g, w, im, _) = Setup();
        g.WantGained = g.WantEnded = false;  // immunities watch their targets with nobody listening
        g.Give(Wolf, Hemotoxin, BuffSlots.Debuff, g.Now + 9000 * Sec);  // it had it before
        im.Grant(Wolf, Hemotoxin, null);
        w.Step();
        Assert.Equal([(Wolf, Hemotoxin)], g.Removed);
        for (var i = 0; i < (int)BuffWatch.RemoveRetrySteps - 2; i++) w.Step();
        Assert.Single(g.Removed);  // the removal runs: not asked again
        g.Take(Wolf, Hemotoxin);
        w.Step();
        g.Give(Wolf, Hemotoxin, BuffSlots.Debuff, g.Now + 9000 * Sec);  // a food's or potion's path, past the attachment
        w.Step();
        Assert.Equal(2, g.Removed.Count);
        Assert.Equal(2, im.TakenOff);
        Assert.False(w.IsWatching(P1));  // nobody listens and no immunity for all: players are not read
    }

    [Fact]
    public void An_immunity_granted_later_takes_off_a_buff_already_watched()
    {
        var (g, w, im, _) = Setup();
        g.Give(P1, ShroudFatigue, BuffSlots.Debuff, g.Now + 900 * Sec);
        w.Step();
        Assert.Empty(g.Removed);
        im.Grant(EntityId.None, ShroudFatigue, null);
        w.Step();
        Assert.Equal([(P1, ShroudFatigue)], g.Removed);
    }

    [Fact]
    public void An_immune_targets_departure_ends_its_immunity()
    {
        var (g, w, im, _) = Setup();
        var i = im.Grant(Wolf, Poisoned, null);
        g.Slots[Wolf] = [];
        w.Step();
        Assert.True(w.IsWatching(Wolf));
        g.Slots.Remove(Wolf);
        w.Step();
        Assert.Equal(BuffImmunityEnd.TargetGone, i.EndedBy);
        Assert.False(w.IsWatching(Wolf));
    }

    [Fact]
    public void Where_the_attachment_is_refused_the_immunity_still_takes_buffs_off_and_says_so()
    {
        var (g, w, im, n) = Setup();
        n.Refuse = "kiln.abilities has no natives on this build";
        var i = im.Grant(P1, Hemotoxin, null);
        Assert.False(i.BlocksApplication);
        Assert.Equal(n.Refuse, im.WhyNotAttached);
        for (var k = 0; k < 5; k++) w.Step();
        Assert.Equal(1, n.Attaches);  // tried again only when the immunities change
        im.Grant(P2, Hemotoxin, null);
        Assert.Equal(2, n.Attaches);
        g.Give(P1, Hemotoxin, BuffSlots.Debuff, g.Now + 9000 * Sec);
        w.Step();
        Assert.Equal([(P1, Hemotoxin)], g.Removed);
    }

    [Fact]
    public void An_immunity_ends_with_the_mod_that_granted_it()
    {
        var (_, _, im, _) = Setup();
        var mod = HostAccess.CreateContext(new ModInfo("immune-mod", "immune-mod", "1.0.0", "no-such-folder"), 0, "no-such-folder");
        var i = im.Grant(P1, Hemotoxin, mod);
        Assert.Equal("immune-mod", i.Owner);
        mod.Retire();
        Assert.Equal(BuffImmunityEnd.OwnerUnloaded, i.EndedBy);
        Assert.Empty(im.Active);
    }
}
