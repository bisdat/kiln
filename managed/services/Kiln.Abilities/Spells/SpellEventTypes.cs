// SPDX-License-Identifier: MIT
// The four spell lifecycle events (0.2.0-dev.32.37): a staff spell's start, ready, release and every impact. Each is a ref
// struct handed to synchronous handlers on the game's job thread (SpellEvents.OnCastStart / OnCastReady / OnCast / OnImpact),
// valid only inside the handler: no event allocates. docs/kiln/modding/spell-events.md.
using System.Numerics;

namespace Kiln;

/// <summary>A handler of <see cref="SpellEvents.OnCastStart"/>. Since 0.2.0-dev.32.37.</summary>
public delegate void SpellCastStartHandler(ref SpellCastStartEvent cast);

/// <summary>A handler of <see cref="SpellEvents.OnCastReady"/>. Since 0.2.0-dev.32.37.</summary>
public delegate void SpellCastReadyHandler(ref SpellCastReadyEvent cast);

/// <summary>A handler of <see cref="SpellEvents.OnCast"/>. Since 0.2.0-dev.32.37.</summary>
public delegate void SpellCastHandler(ref SpellCastEvent cast);

/// <summary>A handler of <see cref="SpellEvents.OnImpact"/>. Since 0.2.0-dev.32.37.</summary>
public delegate void SpellImpactHandler(ref SpellImpactEvent impact);

/// <summary>A staff spell begins to charge (<see cref="SpellEvents.OnCastStart"/>): the player holds the button with a spell in
/// the staff and the staff's state machine is about to enter its charge. Nothing is spent yet and the spell's sequence has
/// not started. Valid only inside the handler. Since 0.2.0-dev.32.37.</summary>
/// <remarks>
/// <para><see cref="Cancel"/> refuses the start the way the game refuses a cast it cannot pay for: the staff goes back to
/// aiming (holstered when the player no longer aims), no sequence starts, no mana goes. The game tries again in the next
/// step while the button is held, so the event comes again then: a cooldown keeps cancelling until it is over and the held
/// button then casts.</para>
/// <para>Server world only (a dedicated server or a host). The caster's own client predicted the start and shows the charge
/// beginning; the server's state, which every client follows, brings it back.</para>
/// </remarks>
public readonly unsafe ref struct SpellCastStartEvent
{
    private readonly SpellsNative.Phase* _p;
    internal SpellCastStartEvent(SpellsNative.Phase* p) => _p = p;

    /// <summary>The player who casts.</summary>
    public EntityId Caster => new(_p->Caster);
    /// <summary>The staff the spell is cast with.</summary>
    public ItemId Staff => new(_p->Weapon);
    /// <summary>The spell: the staff's ammunition (the spell item).</summary>
    public ItemId Spell => new(_p->Ammo);
    /// <summary>The spell's name as the player's game shows it (never null).</summary>
    public string SpellName => SpellEvents.NameOf(Spell);
    /// <summary>The staff's name (never null).</summary>
    public string StaffName => SpellEvents.NameOf(Staff);
    /// <summary>The spell channels (a beam or a channel spell: it goes on while the button is held).</summary>
    public bool IsChanneling => _p->Channeling != 0;
    /// <summary>True when this start follows a cast that just fired: the button is still held and the staff charges again
    /// for the next one.</summary>
    public bool IsRepeat => SpellEvents.IsFiringState(_p->OldState);

    /// <summary>How long the charge takes: the larger of the staff's and the spell's charge time, after the player's charge
    /// speed (skills, perks, Kiln's <c>ActionSpeed</c>). Set it to change this cast's charge (0: ready at once); the
    /// player's client predicts with its own number, the server's decides.</summary>
    public TimeSpan ChargeTime
    {
        get => TimeSpan.FromTicks(_p->ChargeNs / 100);
        set => _p->ChargeNs = value < TimeSpan.Zero ? 0 : value.Ticks * 100;
    }

    /// <summary>How long the release takes once charged (the fire phase), set like <see cref="ChargeTime"/>.</summary>
    public TimeSpan FireTime
    {
        get => TimeSpan.FromTicks(_p->FireNs / 100);
        set => _p->FireNs = value < TimeSpan.Zero ? 0 : value.Ticks * 100;
    }

    /// <summary>Where the caster looked at the start of this step (their camera, as their client sent it; null when no
    /// camera has come yet or the read is off on this build).</summary>
    public PlayerAim? Aim => SpellEvents.AimOf(Caster);

    /// <summary>Refuses the start for this step (see the remarks).</summary>
    public void Cancel() => _p->Decision = SpellsNative.DecisionCancel;
    /// <summary>A handler (this one or one before it) refused the start.</summary>
    public bool IsCanceled => _p->Decision == SpellsNative.DecisionCancel;

    /// <summary>The caster, the spell and the charge time, for a log line.</summary>
    public override string ToString() => $"{Caster} starts {SpellName} with {StaffName} (charge {ChargeTime.TotalSeconds:0.###} s)";
}

/// <summary>A staff spell is charged and about to be released (<see cref="SpellEvents.OnCastReady"/>): its charge time has
/// passed and the staff goes to fire; the spell's sequence then plays its release (the projectile, beam or effect a moment
/// later, <see cref="SpellEvents.OnCast"/>). Valid only inside the handler. Since 0.2.0-dev.32.37.</summary>
/// <remarks><see cref="Cancel"/> holds the charge for this step: the staff stays charged and is asked again in the next
/// step (hold a spell longer than its charge time, wait for a condition); letting go of the button still ends the charge
/// (Kiln never holds a staff the player puts away). <see cref="Abort"/> ends the cast instead: the staff goes back to
/// aiming (holstered when the player no longer aims) and the spell's sequence ends at its next gate without releasing or
/// spending anything; a held button then starts a new cast (a new <see cref="SpellCastStartEvent"/>). Server world only;
/// the caster's client predicted the release and is brought back by the server's state.</remarks>
public readonly unsafe ref struct SpellCastReadyEvent
{
    private readonly SpellsNative.Phase* _p;
    internal SpellCastReadyEvent(SpellsNative.Phase* p) => _p = p;

    /// <summary>The player who casts.</summary>
    public EntityId Caster => new(_p->Caster);
    /// <summary>The staff.</summary>
    public ItemId Staff => new(_p->Weapon);
    /// <summary>The spell (the staff's ammunition).</summary>
    public ItemId Spell => new(_p->Ammo);
    /// <summary>The spell's name (never null).</summary>
    public string SpellName => SpellEvents.NameOf(Spell);
    /// <summary>The staff's name (never null).</summary>
    public string StaffName => SpellEvents.NameOf(Staff);
    /// <summary>The spell channels.</summary>
    public bool IsChanneling => _p->Channeling != 0;
    /// <summary>The charge time this cast ran with.</summary>
    public TimeSpan ChargeTime => TimeSpan.FromTicks(_p->ChargeNs / 100);
    /// <summary>How long the spell has been charging (at least <see cref="ChargeTime"/>; longer while handlers hold it).</summary>
    public TimeSpan Charged => TimeSpan.FromTicks(Math.Max(0, _p->Now - _p->StateStart) / 100);
    /// <summary>Where the caster looked at the start of this step (null when unknown).</summary>
    public PlayerAim? Aim => SpellEvents.AimOf(Caster);

    /// <summary>Holds the charge for this step (see the remarks).</summary>
    public void Cancel() => _p->Decision = SpellsNative.DecisionCancel;
    /// <summary>Ends the cast: back to aiming, nothing released or spent (see the remarks).</summary>
    public void Abort() => _p->Decision = SpellsNative.DecisionAbort;
    /// <summary>A handler held the charge.</summary>
    public bool IsCanceled => _p->Decision == SpellsNative.DecisionCancel;
    /// <summary>A handler ended the cast.</summary>
    public bool IsAborted => _p->Decision == SpellsNative.DecisionAbort;

    /// <summary>The caster, the spell and how long it charged, for a log line.</summary>
    public override string ToString() => $"{Caster} readies {SpellName} after {Charged.TotalSeconds:0.###} s";
}

/// <summary>How a spell's release spawns what it delivers (<see cref="SpellCastEvent.Kind"/>). Since 0.2.0-dev.32.37.</summary>
public enum SpellReleaseKind
{
    /// <summary>The spell's own projectile (its item's projectile, flying at the item's speed): bolts and balls.</summary>
    Projectile = 0,
    /// <summary>A fixed entity the sequence names: a beam, a zone or totem at the cursor, an explosion, a summon.</summary>
    Entity = 1,
    /// <summary>A short impact at the aim (the game's SpawnImpact): channel ticks, chain spells, wisps.</summary>
    Impact = 2,
}

/// <summary>A spell is released (<see cref="SpellEvents.OnCast"/>): one release event of the spell's sequence fires, before
/// anything is spawned. A bolt is one release; a meteor is ten; a channel releases every tick while it is held. Valid only
/// inside the handler. Since 0.2.0-dev.32.37.</summary>
/// <remarks>
/// <para><see cref="Cancel"/> launches nothing for this release, and with <see cref="Refund"/> (the default) the costs the
/// sequence pays in this same step are not paid: the mana, the stamina and the spell's consumed charge, which a cast pays
/// at the moment of its release (a bolt's, a meteor's). A cancelled cast feels like it never happened. Costs at another
/// moment are paid either way (a channel's later ticks, a cost before the release); to refuse a channel, or any spell before
/// anything is spent, cancel its start or ready. A channel's next tick comes as its own event.</para>
/// <para><see cref="Direction"/> and <see cref="SpeedScale"/> steer what the release launches: the spell's own projectile
/// and fixed entities (<see cref="SpellReleaseKind.Projectile"/>, <see cref="SpellReleaseKind.Entity"/>); an
/// <see cref="SpellReleaseKind.Impact"/> appears where its program aims (null and 1, setting them does nothing).</para>
/// <para>Releases of the spell's own projectile and of fixed entities are <c>Combat.OnRelease</c>'s events: the spell
/// handlers run after every <c>Combat.OnRelease</c> handler, so <see cref="Count"/>, <see cref="Spread"/>,
/// <see cref="Direction"/> and <see cref="SpeedScale"/> show (and have the last word over) what they decided. Server world
/// only: what it spawns replicates to every client.</para>
/// </remarks>
public readonly unsafe ref struct SpellCastEvent
{
    private readonly SpellsNative.Release* _impact;
    private readonly ReleaseEvent _release;

    internal SpellCastEvent(SpellsNative.Release* impact) => _impact = impact;
    internal SpellCastEvent(ReleaseEvent release) => _release = release;

    private bool IsImpact => _impact != null;

    /// <summary>The actor whose sequence releases the spell: the player, or a creature casting with a spell item.</summary>
    public EntityId Caster => IsImpact ? new EntityId(_impact->Shooter) : _release.Shooter;
    /// <summary>True when the caster is a creature (not a player; false when the caster is not known).</summary>
    public bool IsNpc => !Caster.IsPlayer && !Caster.IsNone;
    /// <summary>The staff (the sequence's used item; <see cref="ItemId.None"/> when it has none).</summary>
    public ItemId Staff => IsImpact ? new ItemId(_impact->Weapon) : _release.Weapon;
    /// <summary>The spell (the sequence's ammunition).</summary>
    public ItemId Spell => IsImpact ? new ItemId(_impact->Ammo) : _release.Ammo;
    /// <summary>The spell's name (never null).</summary>
    public string SpellName => SpellEvents.NameOf(Spell);
    /// <summary>The staff's name (never null; "Nothing" when the sequence has no used item).</summary>
    public string StaffName => SpellEvents.NameOf(Staff);
    /// <summary>What the release spawns.</summary>
    public SpellReleaseKind Kind => IsImpact ? SpellReleaseKind.Impact : _release.IsOwnProjectile ? SpellReleaseKind.Projectile : SpellReleaseKind.Entity;
    /// <summary>The playing sequence: FNV-1a-32 of its ActorSequenceResource GUID (<see cref="Abilities.IdOf"/>).</summary>
    public uint SequenceId => IsImpact ? _impact->Sequence : _release.SequenceId;
    /// <summary>This release among the sequence part's releases of its kind (0-based: the registry's
    /// <c>SpawnEntityEvent#k</c> / <c>SpawnImpact#k</c>); -1 when unknown.</summary>
    public int EventIndex => IsImpact ? _impact->EventIndex : _release.EventIndex;
    /// <summary>The impact program a <see cref="SpellReleaseKind.Impact"/> release starts (empty for the other kinds).</summary>
    public Guid Program => IsImpact ? new Guid(new ReadOnlySpan<byte>(_impact->Program, 16)) : Guid.Empty;
    /// <summary>Where an <see cref="SpellReleaseKind.Impact"/> release appears, by the game's own name (<c>Spawner</c>,
    /// <c>Cursor</c>, <c>Crosshair</c>, <c>RangedCrosshairOrTowardsCombatTarget</c>, ...); empty for the other kinds
    /// (their mode is the sequence event's, in the abilities registry).</summary>
    public string SpawnMode => IsImpact ? SpellEvents.SpawnModeName(_impact->SpawnTransform) : "";
    /// <summary>How many the game rolled (1 for every spell in the game).</summary>
    public int GameCount => IsImpact ? _impact->GameCount : _release.GameCount;

    /// <summary>How many it spawns (0: nothing). Projectiles and entities: <c>Combat.OnRelease</c>'s count (extras fan out
    /// by <see cref="Spread"/>); impacts: that many impacts at the same place. Kept in 0..255, what the event can hold.</summary>
    public int Count
    {
        get => IsImpact ? _impact->Count : _release.Count;
        set
        {
            if (IsImpact) _impact->Count = Math.Clamp(value, 0, 255);
            else
            {
                var r = _release;
                r.Count = value;
            }
        }
    }

    /// <summary>Degrees of yaw between extra projectiles (<c>Combat.OnRelease</c>'s spread); 0 for impacts, which have
    /// none.</summary>
    public float Spread
    {
        get => IsImpact ? 0f : _release.Spread;
        set
        {
            if (IsImpact) return;
            var r = _release;
            r.Spread = value;
        }
    }

    /// <summary>The world direction what the release launches flies along (any length; null: the game's aim, toward the
    /// crosshair, the cursor or the combat target). Its forward points along it with no roll and its launch velocity turns
    /// with it; extra projectiles fan out from it by <see cref="Spread"/>. A vector that is not finite or is shorter than
    /// 1e-6 sets null. <see cref="SpellReleaseKind.Impact"/> releases: always null, setting it does nothing (they appear
    /// where their program aims). Aim at a point with <c>Direction = target - origin</c> (the caster's
    /// <see cref="Aim"/> gives the camera's origin; the spell leaves from the hand).</summary>
    public Vector3? Direction
    {
        get => IsImpact ? null : _release.Direction;
        set
        {
            if (IsImpact) return;
            var r = _release;
            r.Direction = value;
        }
    }

    /// <summary>The factor of the launch velocity: 1 (the game's speed), 2 twice as fast, 0 dropped where it spawns,
    /// below 0 backwards; not a finite number counts as 1. The projectile's gravity and lifetime stay its own (a faster bolt
    /// also reaches further). <see cref="SpellReleaseKind.Impact"/> releases: always 1, setting it does nothing.</summary>
    public float SpeedScale
    {
        get => IsImpact ? 1f : _release.SpeedScale;
        set
        {
            if (IsImpact) return;
            var r = _release;
            r.SpeedScale = value;
        }
    }

    /// <summary>When the release is cancelled: true (the default) skips the costs the sequence pays in this same step
    /// (mana, stamina, the consumed charge), false leaves them paid. A release a <c>Combat.OnRelease</c> handler already
    /// cancelled keeps that handler's choice (its default: paid). Off on a build where capability
    /// <c>combat.cast_refund</c> is (<see cref="SpellEvents.Status"/>): the costs are paid.</summary>
    public bool Refund
    {
        get => IsImpact ? _impact->Refund != 0 : _release.Refund;
        set
        {
            if (IsImpact) _impact->Refund = value ? (byte)1 : (byte)0;
            else
            {
                var r = _release;
                r.Refund = value;
            }
        }
    }

    /// <summary>Where the caster looked at the start of this step (players; null when unknown).</summary>
    public PlayerAim? Aim => SpellEvents.AimOf(Caster);

    /// <summary>Launches nothing for this release (<see cref="Count"/> 0; with <see cref="Refund"/> its costs of this step
    /// are not paid; see the remarks).</summary>
    public void Cancel() => Count = 0;
    /// <summary>Nothing is launched (the count is 0).</summary>
    public bool IsCanceled => Count == 0;

    /// <summary>The caster, the spell and what it spawns, for a log line.</summary>
    public override string ToString() => $"{Caster} releases {SpellName} ({Kind}, x{Count})";
}

/// <summary>What a spell impact is (<see cref="SpellImpactEvent.Kind"/>). Since 0.2.0-dev.32.37.</summary>
public enum SpellImpactKind
{
    /// <summary>A hit that deals damage to <see cref="SpellImpactEvent.Target"/> (the game's applyDamage).</summary>
    Hit = 0,
    /// <summary>A hit whose damage is healing (a heal beam, chain heal, healing channel).</summary>
    Heal = 1,
    /// <summary>A buff or debuff given to <see cref="SpellImpactEvent.Target"/> (root, slow, shield; the game's applyBuff).</summary>
    Buff = 2,
    /// <summary>The spell's delivery touched the world (terrain, water, a wall, a prop the game marks as no combat target): where
    /// a bolt lands, where a beam ends. Once per delivery and step: a second touch in the same step (the ground and a wall) is the
    /// same landing and is not reported (since 0.2.0-dev.32.37).</summary>
    Landed = 3,
}

/// <summary>What happened when a spell impact ran (<see cref="SpellImpactEvent.Apply"/>). Since 0.2.0-dev.32.37.</summary>
/// <param name="Ran">The game's effect ran (false when a handler cancelled it).</param>
/// <param name="Landed">The game's answer: a hit landed, a buff was given (the program then adds its follow-ups).</param>
/// <param name="Blocked">The target blocked the hit (hits only).</param>
public readonly record struct SpellImpactOutcome(bool Ran, bool Landed, bool Blocked);

/// <summary>One impact of a spell (<see cref="SpellEvents.OnImpact"/>): a hit, a heal or a buff on a creature, or the delivery
/// touching the world. One cast can make many: an explosion hits everyone inside it, a beam hits every 0.25 s, a blizzard
/// for 12 s. Raised inside the delivery's own program, before the game applies it. Valid only inside the handler. Since
/// 0.2.0-dev.32.37.</summary>
/// <remarks>
/// <para><see cref="Cancel"/> ignores this impact: a hit deals no damage or healing and the program's follow-ups for a
/// landed hit (its debuffs) do not happen; a buff is not given. Other impacts of the same cast go on. A world touch
/// (<see cref="SpellImpactKind.Landed"/>) is passed through: the delivery's collision loop ends for this step (the game's
/// collision stream gives one collision per call), so a bolt flies on and may touch again next step, and a collision
/// later in the same step's stream (a creature the bolt reached in the same step) is not handled; every game spell's
/// delivery still ends by its lifetime (4 to 12 s), so one whose touches are all cancelled cannot fly forever.</para>
/// <para><see cref="Apply"/> runs the game's effect now and tells whether it landed or was blocked. The damage the target
/// takes and a kill are decided later in the same step: <c>EntityDamagedEvent</c> and <c>EntityDiedEvent</c> carry them,
/// with <c>Abilities.CauseOf(e).Item</c> the spell.</para>
/// <para>Counts as a spell: a delivery whose ammunition is in the game's Spell equipment slot (player staff spells, and a
/// creature's spell ammunition), and a creature's hit with the game's Magic attack category. Server only (impacts run only
/// there).</para>
/// </remarks>
public readonly unsafe ref struct SpellImpactEvent
{
    private readonly NativeCall _call;
    private readonly SpellImpactKind _kind;
    private readonly EntityId _caster;
    private readonly uint _spell, _staff;
    private readonly ref bool _canceled;
    private readonly EntityId _root, _part;
    private readonly bool _repeat;

    internal SpellImpactEvent(NativeCall call, SpellImpactKind kind, EntityId caster, uint spell, uint staff, ref bool canceled,
        EntityId root = default, EntityId hit = default, bool repeat = false)
    {
        _call = call;
        _kind = kind;
        _caster = caster;
        _spell = spell;
        _staff = staff;
        _canceled = ref canceled;
        _root = root;
        _part = hit != root ? hit : EntityId.None;
        _repeat = repeat;
    }

    /// <summary>What the impact is.</summary>
    public SpellImpactKind Kind => _kind;
    /// <summary>Who cast it (the delivery's root: the player or the creature).</summary>
    public EntityId Caster => _caster;
    /// <summary>True when the caster is not a player.</summary>
    public bool IsNpc => !_caster.IsPlayer;
    /// <summary>The spell (<see cref="ItemId.None"/> for a creature's magic hit with no spell item).</summary>
    public ItemId Spell => new(_spell);
    /// <summary>The staff (<see cref="ItemId.None"/> when none).</summary>
    public ItemId Staff => new(_staff);
    /// <summary>The spell's name (never null: "Magic" for a creature's hit with no spell item).</summary>
    public string SpellName => _spell != 0 ? SpellEvents.NameOf(Spell) : SpellEvents.NpcMagicName;
    /// <summary>The staff's name (never null; "Nothing" when the delivery has none).</summary>
    public string StaffName => SpellEvents.NameOf(Staff);
    /// <summary>The entity whose program makes the impact: the bolt, the explosion, the beam, the zone.</summary>
    public EntityId Delivery => _call.Self;
    /// <summary>That program's id (FNV-1a-32 of its GUID).</summary>
    public uint ProgramId => _call.ProgramId;

    /// <summary>The creature hit or buffed: for a hit on a weak spot (or another of its parts), the creature it belongs to (the part is
    /// <see cref="Part"/>); <see cref="EntityId.None"/> for <see cref="SpellImpactKind.Landed"/>.</summary>
    public EntityId Target => _kind == SpellImpactKind.Landed ? EntityId.None
        : !_root.IsNone ? _root
        : _kind == SpellImpactKind.Buff ? _call.GetEntity(1) : _call.GetEntity(2);

    /// <summary>The weak spot (or other part) of <see cref="Target"/> that the delivery touched, when it was one: the entity the game's hit
    /// names. <see cref="EntityId.None"/> for a hit on the creature itself. Since 0.2.0-dev.32.37.</summary>
    public EntityId Part => _part;

    /// <summary>The delivery touched a weak spot (or another part) of <see cref="Target"/>: <see cref="Part"/> is set. Since 0.2.0-dev.32.37.</summary>
    public bool IsWeakSpot => !_part.IsNone;

    /// <summary>Another part's impact of a hit already reported on the same creature in this step: only handlers registered with
    /// <c>eachPart</c> see these (<see cref="SpellEvents.OnImpact"/>). Since 0.2.0-dev.32.37.</summary>
    public bool IsRepeat => _repeat;

    /// <summary>Where it happened (the hit's or the touch's point; a buff: default).</summary>
    public WorldPosition Position => _kind switch
    {
        SpellImpactKind.Hit or SpellImpactKind.Heal => SpellEvents.Float3(_call.BytesCore(3)) is { } v ? new WorldPosition(v.X, v.Y, v.Z) : default,
        SpellImpactKind.Landed => SpellEvents.Float3(_call.BytesCore(2)) is { } v ? new WorldPosition(v.X, v.Y, v.Z) : default,
        _ => default,
    };

    /// <summary>The surface normal or hit direction there (zero when the program passes none).</summary>
    public Vector3 Normal => _kind switch
    {
        SpellImpactKind.Hit or SpellImpactKind.Heal => SpellEvents.Float3(_call.BytesCore(4)) ?? Vector3.Zero,
        SpellImpactKind.Landed => SpellEvents.Float3(_call.BytesCore(3)) ?? Vector3.Zero,
        _ => Vector3.Zero,
    };

    /// <summary>The hit's damage setup (per-type factors before the caster's and target's attributes; hits only).</summary>
    public DamageSetup Damage => _kind is SpellImpactKind.Hit or SpellImpactKind.Heal ? DamageSetup.From(_call.BytesCore(14)) : default;
    /// <summary>The hit's attack categories (bit n is the game's AttackCategory n; hits only).</summary>
    public uint AttackCategoryMask => _kind is SpellImpactKind.Hit or SpellImpactKind.Heal ? SpellEvents.Mask(_call.BytesCore(15)) : 0;
    /// <summary>The buff's GUID (buffs only).</summary>
    public Guid Buff => _kind == SpellImpactKind.Buff && _call.BytesCore(0) is { Length: 16 } b ? new Guid(b) : Guid.Empty;

    /// <summary>Ignores this impact (see the remarks). After <see cref="Apply"/> (this handler's or an earlier one's) the
    /// effect has happened and a cancel changes nothing.</summary>
    public void Cancel()
    {
        if (_kind != SpellImpactKind.Landed && _call.OriginalRan) return;
        _canceled = true;
        if (_kind != SpellImpactKind.Landed && !_call.Decided) _call.Cancel();
    }

    /// <summary>A handler ignored this impact.</summary>
    public bool IsCanceled => _canceled;

    /// <summary>Runs the game's effect now (once) and tells what happened; later handlers see it done. A cancelled impact
    /// answers <c>Ran: false</c>; a world touch has run already (it is reported after the game found it).</summary>
    public SpellImpactOutcome Apply()
    {
        if (_canceled) return new(false, false, false);
        if (_kind == SpellImpactKind.Landed) return new(true, true, false);
        if (!_call.Decided) _call.CallOriginal();
        var landed = _call.ResultValue != 0;
        var blocked = _kind != SpellImpactKind.Buff && _call.IsConnected(0) && _call.BytesCore(0) is { Length: >= 1 } w && w[0] != 0;
        return new(true, landed, blocked);
    }

    /// <summary>The kind, caster, spell and target, for a log line.</summary>
    public override string ToString() => $"{SpellName} {Kind} from {Caster} on {Target} at {Position}";
}
